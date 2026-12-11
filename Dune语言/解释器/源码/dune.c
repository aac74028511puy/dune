/*
 * Dune 语言的 C11 实现 —— 单文件、零第三方依赖。
 *
 * 前端：按行切分、把缩进变成 INDENT/DEDENT 记号，再递归下降解析成 AST。
 * 后端：带词法作用域与闭包的树遍历求值器，值用引用计数管理。
 *
 * 不依赖外部语言运行时、脚本解释器、网络或 WebView。编译：
 *     clang -std=c11 -O2 -Wall -Wextra -Werror dune.c -lm -o dune
 *
 * 无参数启动进入交互式解释器（REPL）；也可以：
 *     ./dune run 示例/01-问候.dune
 *     ./dune eval '说 2 加 3 乘 4'
 *
 * 1.1 起支持多国语言关键字包（中文 / English / Español / Français /
 * Deutsch / 日本語 / Русский），以及十六进制颜色字面量与 “载入” 语句。
 */

#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifdef DUNE_WITH_UI
#include "dune-ui.h"
#endif

#include "dune-langpacks.h"

/* ------------------------------------------------------------------ */
/* 基础工具                                                            */
/* ------------------------------------------------------------------ */

static void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) {
        fputs("Dune 错误：内存不足\n", stderr);
        exit(1);
    }
    return p;
}

static void *xcalloc(size_t n, size_t size) {
    void *p = calloc(n ? n : 1, size ? size : 1);
    if (!p) {
        fputs("Dune 错误：内存不足\n", stderr);
        exit(1);
    }
    return p;
}

static void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) {
        fputs("Dune 错误：内存不足\n", stderr);
        exit(1);
    }
    return q;
}

static char *xstrdup(const char *s) {
    size_t n = strlen(s);
    char *p = xmalloc(n + 1);
    memcpy(p, s, n + 1);
    return p;
}

static char *xstrndup(const char *s, size_t n) {
    char *p = xmalloc(n + 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

typedef struct {
    jmp_buf jb;
    int line;
    char msg[4096];
} ErrCtx;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((noreturn, format(printf, 3, 4)))
#endif
static void fail_at(ErrCtx *err, int line, const char *fmt, ...) {
    va_list ap;
    err->line = line;
    va_start(ap, fmt);
    vsnprintf(err->msg, sizeof(err->msg), fmt, ap);
    va_end(ap);
    longjmp(err->jb, 1);
}

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} Buf;

static void buf_init(Buf *b) {
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static void buf_reserve(Buf *b, size_t extra) {
    if (b->len + extra + 1 <= b->cap) return;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < b->len + extra + 1) cap *= 2;
    b->data = xrealloc(b->data, cap);
    b->cap = cap;
}

static void buf_add(Buf *b, const void *data, size_t n) {
    buf_reserve(b, n);
    if (n) memcpy(b->data + b->len, data, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void buf_puts(Buf *b, const char *s) {
    buf_add(b, s, strlen(s));
}

static void buf_putc(Buf *b, char c) {
    buf_add(b, &c, 1);
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static void buf_printf(Buf *b, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(ap2);
        return;
    }
    buf_reserve(b, (size_t)n);
    vsnprintf(b->data + b->len, b->cap - b->len, fmt, ap2);
    va_end(ap2);
    b->len += (size_t)n;
}

static char *buf_take(Buf *b) {
    if (!b->data) return xstrdup("");
    char *p = b->data;
    b->data = NULL;
    b->len = b->cap = 0;
    return p;
}

static void buf_free(Buf *b) {
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

/* UTF-8 解码：成功返回字节数，失败返回 -1。 */
static int utf8_decode(const unsigned char *s, int *cp) {
    unsigned char c = s[0];
    if (c < 0x80) {
        *cp = c;
        return 1;
    }
    if ((c & 0xE0) == 0xC0) {
        if ((s[1] & 0xC0) != 0x80) return -1;
        int v = ((c & 0x1F) << 6) | (s[1] & 0x3F);
        if (v < 0x80) return -1;
        *cp = v;
        return 2;
    }
    if ((c & 0xF0) == 0xE0) {
        if ((s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80) return -1;
        int v = ((c & 0x0F) << 12) | ((s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        if (v < 0x800) return -1;
        if (v >= 0xD800 && v <= 0xDFFF) return -1;
        *cp = v;
        return 3;
    }
    if ((c & 0xF8) == 0xF0) {
        if ((s[1] & 0xC0) != 0x80 || (s[2] & 0xC0) != 0x80 ||
            (s[3] & 0xC0) != 0x80)
            return -1;
        int v = ((c & 0x07) << 18) | ((s[1] & 0x3F) << 12) |
                ((s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        if (v < 0x10000 || v > 0x10FFFF) return -1;
        *cp = v;
        return 4;
    }
    return -1;
}

static void utf8_encode(Buf *b, int cp) {
    unsigned char out[4];
    if (cp < 0x80) {
        out[0] = (unsigned char)cp;
        buf_add(b, out, 1);
    } else if (cp < 0x800) {
        out[0] = (unsigned char)(0xC0 | (cp >> 6));
        out[1] = (unsigned char)(0x80 | (cp & 0x3F));
        buf_add(b, out, 2);
    } else if (cp < 0x10000) {
        out[0] = (unsigned char)(0xE0 | (cp >> 12));
        out[1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (unsigned char)(0x80 | (cp & 0x3F));
        buf_add(b, out, 3);
    } else {
        out[0] = (unsigned char)(0xF0 | (cp >> 18));
        out[1] = (unsigned char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (unsigned char)(0x80 | (cp & 0x3F));
        buf_add(b, out, 4);
    }
}

static bool is_han(int cp) {
    return (cp >= 0x3400 && cp <= 0x4DBF) || (cp >= 0x4E00 && cp <= 0x9FFF) ||
           (cp >= 0xF900 && cp <= 0xFAFF) || (cp >= 0x20000 && cp <= 0x2FA1F);
}

static bool is_word_start_cp(int cp) {
    if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z') || cp == '_' ||
        is_han(cp))
        return true;
    /* 让带有变音符号的拉丁字母、希腊字母、西里尔字母、日文假名与
     * 韩文音节也能作为词的一部分，否则法语、俄语、日语包无法书写。 */
    if (cp >= 0x00C0 && cp <= 0x02AF && cp != 0x00D7 && cp != 0x00F7)
        return true;
    if (cp >= 0x0370 && cp <= 0x052F) return true;
    if (cp >= 0x3040 && cp <= 0x30FF) return true;
    if (cp >= 0xAC00 && cp <= 0xD7AF) return true;
    return false;
}

static bool is_word_continue_cp(int cp) {
    return is_word_start_cp(cp) || (cp >= '0' && cp <= '9');
}

static bool cp_is_space(int cp) {
    if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' || cp == '\v' ||
        cp == '\f')
        return true;
    return cp == 0x0085 || cp == 0x00A0 || cp == 0x1680 ||
           (cp >= 0x2000 && cp <= 0x200A) || cp == 0x2028 || cp == 0x2029 ||
           cp == 0x202F || cp == 0x205F || cp == 0x3000;
}

static size_t trim_end_utf8(char *s, size_t len) {
    size_t end = len;
    while (end > 0) {
        size_t start = end - 1;
        while (start > 0 && ((unsigned char)s[start] & 0xC0) == 0x80) start--;
        int cp;
        int w = utf8_decode((const unsigned char *)s + start, &cp);
        if (w < 0 || start + (size_t)w != end || !cp_is_space(cp)) break;
        end = start;
    }
    s[end] = '\0';
    return end;
}

static size_t utf8_count(const char *s, size_t len) {
    size_t n = 0;
    size_t i = 0;
    while (i < len) {
        int cp;
        int w = utf8_decode((const unsigned char *)s + i, &cp);
        if (w < 0) {
            i++;
        } else {
            i += (size_t)w;
        }
        n++;
    }
    return n;
}

/* ------------------------------------------------------------------ */
/* 字符串（引用计数）                                                  */
/* ------------------------------------------------------------------ */

typedef struct Str {
    size_t refs;
    size_t len;
    char *data;
} Str;

static Str *str_new_len(const char *data, size_t len) {
    Str *s = xmalloc(sizeof(*s));
    s->refs = 1;
    s->len = len;
    s->data = xmalloc(len + 1);
    if (len) memcpy(s->data, data, len);
    s->data[len] = '\0';
    return s;
}

static Str *str_new(const char *data) {
    return str_new_len(data, strlen(data));
}

static Str *str_ref(Str *s) {
    if (s) s->refs++;
    return s;
}

static void str_unref(Str *s) {
    if (!s) return;
    if (--s->refs == 0) {
        free(s->data);
        free(s);
    }
}

static bool str_eq(Str *a, Str *b) {
    return a->len == b->len && memcmp(a->data, b->data, a->len) == 0;
}

static bool cstr_has_prefix(const char *s, const char *prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

/* ------------------------------------------------------------------ */
/* 值、环境、AST                                                       */
/* ------------------------------------------------------------------ */

typedef struct Value Value;
typedef struct List List;
typedef struct Map Map;
typedef struct Func Func;
typedef struct Env Env;
typedef struct Stmt Stmt;

typedef enum {
    V_NIL,
    V_BOOL,
    V_NUM,
    V_TEXT,
    V_LIST,
    V_MAP,
    V_FUNC,
    V_BUILTIN
} VType;

struct Value {
    VType type;
    union {
        int boolean;
        double number;
        Str *text;
        List *list;
        Map *map;
        Func *func;
        const char *builtin;
    } u;
};


struct List {
    size_t refs;
    size_t len;
    size_t cap;
    Value *items;
};

typedef struct {
    Str *key;
    Value value;
} Pair;

struct Map {
    size_t refs;
    size_t len;
    size_t cap;
    Pair *pairs;
};

struct Func {
    size_t refs;
    char *name;
    int nparams;
    char **params;
    Stmt **body;
    int nbody;
    Env *closure;
};

static Value v_nil(void) {
    Value v;
    v.type = V_NIL;
    v.u.number = 0;
    return v;
}

static Value v_bool(int b) {
    Value v;
    v.type = V_BOOL;
    v.u.boolean = b ? 1 : 0;
    return v;
}

static Value v_num(double n) {
    Value v;
    v.type = V_NUM;
    v.u.number = n;
    return v;
}

static Value v_text_take(Str *s) {
    Value v;
    v.type = V_TEXT;
    v.u.text = s;
    return v;
}

static Value v_text_cstr(const char *s) {
    return v_text_take(str_new(s));
}

static Value v_builtin(const char *name) {
    Value v;
    v.type = V_BUILTIN;
    v.u.builtin = name;
    return v;
}

static Value v_list_take(List *l) {
    Value v;
    v.type = V_LIST;
    v.u.list = l;
    return v;
}

static Value v_map_take(Map *m) {
    Value v;
    v.type = V_MAP;
    v.u.map = m;
    return v;
}

static Value v_func_take(Func *f) {
    Value v;
    v.type = V_FUNC;
    v.u.func = f;
    return v;
}

static const char *type_name(Value v) {
    switch (v.type) {
        case V_NIL: return "空";
        case V_BOOL: return "布尔值";
        case V_NUM: return "数字";
        case V_TEXT: return "文本";
        case V_LIST: return "列表";
        case V_MAP: return "映射";
        case V_FUNC: return "函数";
        case V_BUILTIN: return "内建函数";
    }
    return "未知";
}

static void value_release(Value v);

static void env_release(Env *e);

static List *list_new(void) {
    List *l = xmalloc(sizeof(*l));
    l->refs = 1;
    l->len = 0;
    l->cap = 0;
    l->items = NULL;
    return l;
}

static void list_push(List *l, Value v) {
    if (l->len == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 8;
        l->items = xrealloc(l->items, l->cap * sizeof(Value));
    }
    l->items[l->len++] = v;
}

static Map *map_new(void) {
    Map *m = xmalloc(sizeof(*m));
    m->refs = 1;
    m->len = 0;
    m->cap = 0;
    m->pairs = NULL;
    return m;
}

static void map_set(Map *m, Str *key, Value value) {
    for (size_t i = 0; i < m->len; i++) {
        if (str_eq(m->pairs[i].key, key)) {
            value_release(m->pairs[i].value);
            m->pairs[i].value = value;
            str_unref(key);
            return;
        }
    }
    if (m->len == m->cap) {
        m->cap = m->cap ? m->cap * 2 : 8;
        m->pairs = xrealloc(m->pairs, m->cap * sizeof(Pair));
    }
    m->pairs[m->len].key = key;
    m->pairs[m->len].value = value;
    m->len++;
}

static Value value_copy(Value v) {
    switch (v.type) {
        case V_TEXT: str_ref(v.u.text); break;
        case V_LIST: v.u.list->refs++; break;
        case V_MAP: v.u.map->refs++; break;
        case V_FUNC: v.u.func->refs++; break;
        default: break;
    }
    return v;
}

static void func_unref(Func *f);

static void value_release(Value v) {
    switch (v.type) {
        case V_TEXT: str_unref(v.u.text); break;
        case V_LIST:
            if (--v.u.list->refs == 0) {
                for (size_t i = 0; i < v.u.list->len; i++)
                    value_release(v.u.list->items[i]);
                free(v.u.list->items);
                free(v.u.list);
            }
            break;
        case V_MAP:
            if (--v.u.map->refs == 0) {
                for (size_t i = 0; i < v.u.map->len; i++) {
                    str_unref(v.u.map->pairs[i].key);
                    value_release(v.u.map->pairs[i].value);
                }
                free(v.u.map->pairs);
                free(v.u.map);
            }
            break;
        case V_FUNC: func_unref(v.u.func); break;
        default: break;
    }
}

typedef struct {
    char *name;
    Value value;
} Binding;

struct Env {
    size_t refs;
    Env *parent;
    Binding *binds;
    size_t len;
    size_t cap;
};

static Env *env_new(Env *parent) {
    Env *e = xmalloc(sizeof(*e));
    e->refs = 1;
    e->parent = parent;
    if (parent) parent->refs++;
    e->binds = NULL;
    e->len = 0;
    e->cap = 0;
    return e;
}

static void env_define(Env *e, const char *name, Value value) {
    for (size_t i = 0; i < e->len; i++) {
        if (strcmp(e->binds[i].name, name) == 0) {
            value_release(e->binds[i].value);
            e->binds[i].value = value;
            return;
        }
    }
    if (e->len == e->cap) {
        e->cap = e->cap ? e->cap * 2 : 8;
        e->binds = xrealloc(e->binds, e->cap * sizeof(Binding));
    }
    e->binds[e->len].name = xstrdup(name);
    e->binds[e->len].value = value;
    e->len++;
}

static int env_lookup(Env *e, const char *name, Value *out) {
    for (Env *cur = e; cur; cur = cur->parent) {
        for (size_t i = 0; i < cur->len; i++) {
            if (strcmp(cur->binds[i].name, name) == 0) {
                *out = value_copy(cur->binds[i].value);
                return 1;
            }
        }
    }
    return 0;
}

static void env_assign(Env *e, const char *name, Value value) {
    for (Env *cur = e; cur; cur = cur->parent) {
        for (size_t i = 0; i < cur->len; i++) {
            if (strcmp(cur->binds[i].name, name) == 0) {
                value_release(cur->binds[i].value);
                cur->binds[i].value = value;
                return;
            }
        }
    }
    env_define(e, name, value);
}

static void env_release(Env *e) {
    if (!e) return;
    if (--e->refs != 0) return;
    for (size_t i = 0; i < e->len; i++) {
        free(e->binds[i].name);
        value_release(e->binds[i].value);
    }
    free(e->binds);
    if (e->parent) env_release(e->parent);
    free(e);
}

static Func *func_new(const char *name, char **params, int nparams,
                      Stmt **body, int nbody, Env *closure) {
    Func *f = xmalloc(sizeof(*f));
    f->refs = 1;
    f->name = xstrdup(name);
    f->nparams = nparams;
    f->params = xmalloc((size_t)(nparams ? nparams : 1) * sizeof(char *));
    for (int i = 0; i < nparams; i++) f->params[i] = xstrdup(params[i]);
    f->body = body;
    f->nbody = nbody;
    f->closure = closure;
    if (closure) closure->refs++;
    return f;
}

static void func_unref(Func *f) {
    if (!f) return;
    if (--f->refs != 0) return;
    free(f->name);
    for (int i = 0; i < f->nparams; i++) free(f->params[i]);
    free(f->params);
    if (f->closure) env_release(f->closure);
    free(f);
}

typedef enum {
    E_NUM,
    E_TEXT,
    E_BOOL,
    E_NIL,
    E_LIST,
    E_MAP,
    E_VAR,
    E_CALL,
    E_ITEM,
    E_VALUEOF,
    E_LENGTH,
    E_KEYS,
    E_NEG,
    E_NOT,
    E_BIN
} ExprKind;

typedef enum {
    B_OR,
    B_AND,
    B_IS,
    B_ISNOT,
    B_GREATER,
    B_LESS,
    B_ATLEAST,
    B_ATMOST,
    B_ADD,
    B_SUB,
    B_MUL,
    B_DIV,
    B_MOD
} BinOp;

typedef struct Expr Expr;

struct Expr {
    ExprKind kind;
    int line;
    double num;
    char *text;
    int boolean;
    char *name;
    Expr **items;
    int nitems;
    char **keys;
    Expr *a;
    Expr *b;
    BinOp op;
};

typedef enum {
    S_SET,
    S_SAY,
    S_DEFINE,
    S_IF,
    S_REPEAT,
    S_FOREACH,
    S_WHILE,
    S_STOP,
    S_GIVE,
    S_LOAD,
    S_EXPR
} StmtKind;

typedef struct {
    Expr *cond; /* NULL 表示“否则” */
    Stmt **body;
    int nbody;
} Branch;

struct Stmt {
    StmtKind kind;
    int line;
    char *name;
    char **params;
    int nparams;
    Expr *expr;
    Stmt **body;
    int nbody;
    Branch *branches;
    int nbranches;
};

typedef struct {
    Stmt **body;
    int nbody;
} Program;

static Expr *expr_new(ExprKind kind, int line) {
    Expr *e = xcalloc(1, sizeof(*e));
    e->kind = kind;
    e->line = line;
    return e;
}

static Stmt *stmt_new(StmtKind kind, int line) {
    Stmt *s = xcalloc(1, sizeof(*s));
    s->kind = kind;
    s->line = line;
    return s;
}

/* ------------------------------------------------------------------ */
/* 词法器                                                              */
/* ------------------------------------------------------------------ */

typedef enum {
    T_INDENT,
    T_DEDENT,
    T_NEWLINE,
    T_NUM,
    T_STR,
    T_WORD,
    T_PUNCT
} TokKind;

typedef struct {
    TokKind kind;
    int line;
    double num;
    char *text;
    char punct;
} Token;

typedef struct {
    Token *items;
    int len;
    int cap;
} TokVec;

static void tok_push(TokVec *tv, Token t) {
    if (tv->len == tv->cap) {
        tv->cap = tv->cap ? tv->cap * 2 : 64;
        tv->items = xrealloc(tv->items, (size_t)tv->cap * sizeof(Token));
    }
    tv->items[tv->len++] = t;
}

static Token tok_simple(TokKind kind, int line) {
    Token t;
    memset(&t, 0, sizeof(t));
    t.kind = kind;
    t.line = line;
    return t;
}

static void tokvec_free(TokVec *tv) {
    for (int i = 0; i < tv->len; i++) {
        if (tv->items[i].kind == T_WORD || tv->items[i].kind == T_STR)
            free(tv->items[i].text);
    }
    free(tv->items);
    tv->items = NULL;
    tv->len = tv->cap = 0;
}

/* 返回（显示列，首个非缩进字符的字节偏移）。tab 固定算 4 列。 */
static void measure_indent(const char *line, size_t len, size_t *width,
                           size_t *offset) {
    size_t w = 0;
    size_t i = 0;
    while (i < len) {
        if (line[i] == ' ') {
            w++;
            i++;
        } else if (line[i] == '\t') {
            w += 4;
            i++;
        } else {
            break;
        }
    }
    *width = w;
    *offset = i;
}

/* 在字符串之外去掉 `--` 注释，返回新的字节长度。 */
static size_t strip_comment(char *line, size_t len) {
    bool in_string = false;
    bool escaped = false;
    for (size_t i = 0; i < len; i++) {
        char c = line[i];
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                in_string = false;
            }
        } else if (c == '"') {
            in_string = true;
        } else if (c == '-' && i + 1 < len && line[i + 1] == '-') {
            line[i] = '\0';
            return i;
        }
    }
    return len;
}

static void lex_line(const char *line, size_t len, int line_no, TokVec *out,
                     ErrCtx *err) {
    size_t i = 0;
    while (i < len) {
        int cp;
        int w = utf8_decode((const unsigned char *)line + i, &cp);
        if (w < 0) {
            fail_at(err, line_no, "意外的字符 '\\x%02x'",
                    (unsigned char)line[i]);
        }
        if (cp == ' ' || cp == '\t') {
            i += (size_t)w;
            continue;
        }
        if (cp == '"') {
            Buf b;
            buf_init(&b);
            size_t j = i + 1;
            bool closed = false;
            while (j < len) {
                int c2;
                int w2 = utf8_decode((const unsigned char *)line + j, &c2);
                if (w2 < 0) {
                    buf_free(&b);
                    fail_at(err, line_no, "意外的字符 '\\x%02x'",
                            (unsigned char)line[j]);
                }
                if (c2 == '"') {
                    j += (size_t)w2;
                    closed = true;
                    break;
                }
                if (c2 == '\\') {
                    j += (size_t)w2;
                    if (j >= len) {
                        buf_free(&b);
                        fail_at(err, line_no, "字符串字面量以悬空的转义符结尾");
                    }
                    int esc;
                    int we = utf8_decode((const unsigned char *)line + j, &esc);
                    if (we < 0) {
                        buf_free(&b);
                        fail_at(err, line_no, "意外的字符 '\\x%02x'",
                                (unsigned char)line[j]);
                    }
                    switch (esc) {
                        case 'n': buf_putc(&b, '\n'); break;
                        case 't': buf_putc(&b, '\t'); break;
                        case 'r': buf_putc(&b, '\r'); break;
                        case '\\': buf_putc(&b, '\\'); break;
                        case '"': buf_putc(&b, '"'); break;
                        default: {
                            Buf ch;
                            buf_init(&ch);
                            utf8_encode(&ch, esc);
                            buf_putc(&ch, '\0');
                            char *shown = buf_take(&ch);
                            char msg[300];
                            snprintf(msg, sizeof(msg), "未知的字符串转义“\\%s”",
                                     shown);
                            free(shown);
                            buf_free(&b);
                            fail_at(err, line_no, "%s", msg);
                        }
                    }
                    j += (size_t)we;
                    continue;
                }
                buf_add(&b, line + j, (size_t)w2);
                j += (size_t)w2;
            }
            if (!closed) {
                buf_free(&b);
                fail_at(err, line_no, "字符串字面量没有闭合");
            }
            Token t;
            memset(&t, 0, sizeof(t));
            t.kind = T_STR;
            t.line = line_no;
            t.text = buf_take(&b);
            tok_push(out, t);
            i = j;
            continue;
        }
        if (cp == '0' && i + 2 < len && (line[i + 1] == 'x' || line[i + 1] == 'X') &&
            isxdigit((unsigned char)line[i + 2])) {
            size_t start = i;
            i += 2;
            unsigned long long v = 0;
            int digits = 0;
            while (i < len && isxdigit((unsigned char)line[i])) {
                unsigned long long d =
                    (unsigned long long)(isdigit((unsigned char)line[i])
                                             ? line[i] - '0'
                                             : tolower((unsigned char)line[i]) -
                                                   'a' + 10);
                /* 2^53 是双精度能精确表示的最大连续整数；超过就报错，
                 * 不能让 0x20000000000001 被静默舍入成 2^53。 */
                if (v > (9007199254740992ULL - d) / 16ULL)
                    fail_at(err, line_no, "十六进制字面量过大");
                v = v * 16ULL + d;
                digits++;
                i++;
            }
            if (digits == 0) {
                fail_at(err, line_no, "十六进制字面量缺少数字");
            }
            (void)start;
            Token t = tok_simple(T_NUM, line_no);
            t.num = (double)v;
            tok_push(out, t);
            continue;
        }
        if (cp >= '0' && cp <= '9') {
            size_t start = i;
            while (i < len && line[i] >= '0' && line[i] <= '9') i++;
            if (i + 1 < len && line[i] == '.' && line[i + 1] >= '0' &&
                line[i + 1] <= '9') {
                i++;
                while (i < len && line[i] >= '0' && line[i] <= '9') i++;
            }
            char *text = xstrndup(line + start, i - start);
            errno = 0;
            char *endp = NULL;
            double n = strtod(text, &endp);
            bool ok = endp && *endp == '\0' && isfinite(n);
            if (!ok) {
                fail_at(err, line_no, "无效的数字字面量“%s”", text);
            }
            free(text);
            Token t = tok_simple(T_NUM, line_no);
            t.num = n;
            tok_push(out, t);
            continue;
        }
        if (cp == '-' && i + 1 < len && line[i + 1] >= '0' &&
            line[i + 1] <= '9') {
            size_t start = i;
            i++;
            while (i < len && line[i] >= '0' && line[i] <= '9') i++;
            if (i + 1 < len && line[i] == '.' && line[i + 1] >= '0' &&
                line[i + 1] <= '9') {
                i++;
                while (i < len && line[i] >= '0' && line[i] <= '9') i++;
            }
            char *text = xstrndup(line + start, i - start);
            char *endp = NULL;
            double n = strtod(text, &endp);
            bool ok = endp && *endp == '\0' && isfinite(n);
            if (!ok) {
                fail_at(err, line_no, "无效的数字字面量“%s”", text);
            }
            free(text);
            Token t = tok_simple(T_NUM, line_no);
            t.num = n;
            tok_push(out, t);
            continue;
        }
        if (cp == '[' || cp == ']' || cp == '{' || cp == '}' || cp == '(' ||
            cp == ')' || cp == ',' || cp == ':') {
            Token t = tok_simple(T_PUNCT, line_no);
            t.punct = (char)cp;
            tok_push(out, t);
            i += (size_t)w;
            continue;
        }
        if (cp == '+') fail_at(err, line_no, "符号 '+' 不属于 Dune；请写成“加”");
        if (cp == '*') fail_at(err, line_no, "符号 '*' 不属于 Dune；请写成“乘”");
        if (cp == '/')
            fail_at(err, line_no, "符号 '/' 不属于 Dune；请写成“除以”");
        if (cp == '<')
            fail_at(err, line_no, "符号 '<' 不属于 Dune；请写成“小于”");
        if (cp == '>')
            fail_at(err, line_no, "符号 '>' 不属于 Dune；请写成“大于”");
        if (cp == '=')
            fail_at(err, line_no,
                    "符号 '=' 不属于 Dune；请写成“设 名字 为 表达式”");
        if (cp == '-') fail_at(err, line_no, "符号 '-' 不属于 Dune；请写成“减”");
        if (is_word_start_cp(cp)) {
            size_t start = i;
            i += (size_t)w;
            while (i < len) {
                int c2;
                int w2 = utf8_decode((const unsigned char *)line + i, &c2);
                if (w2 < 0 || !is_word_continue_cp(c2)) break;
                i += (size_t)w2;
            }
            Token t = tok_simple(T_WORD, line_no);
            t.text = xstrndup(line + start, i - start);
            tok_push(out, t);
            continue;
        }
        {
            Buf ch;
            buf_init(&ch);
            utf8_encode(&ch, cp);
            buf_putc(&ch, '\0');
            char *shown = buf_take(&ch);
            char msg[300];
            snprintf(msg, sizeof(msg), "意外的字符 '%s'", shown);
            free(shown);
            fail_at(err, line_no, "%s", msg);
        }
    }
}

static TokVec *lex(const char *source, size_t source_len, ErrCtx *err) {
    TokVec *tv = xcalloc(1, sizeof(*tv));
    size_t *indents = xmalloc(64 * sizeof(size_t));
    size_t nind = 0;
    size_t cap_ind = 64;
    indents[nind++] = 0;

    size_t pos = 0;
    int line_no = 0;
    int last_line = 1;
    while (pos <= source_len) {
        const char *nl = NULL;
        if (pos < source_len)
            nl = memchr(source + pos, '\n', source_len - pos);
        size_t len = nl ? (size_t)(nl - (source + pos)) : source_len - pos;
        line_no++;
        last_line = line_no;
        char *line = xstrndup(source + pos, len);
        if (len && line[len - 1] == '\r') line[--len] = '\0';

        size_t indent, offset;
        measure_indent(line, len, &indent, &offset);
        char *content = line + offset;
        size_t clen = len >= offset ? len - offset : 0;
        clen = strip_comment(content, clen);
        clen = trim_end_utf8(content, clen);

        if (clen > 0) {
            bool all_space = true;
            size_t k = 0;
            while (k < clen) {
                int cp = 0;
                int w = utf8_decode((const unsigned char *)content + k, &cp);
                if (w < 0) {
                    all_space = false;
                    break;
                }
                if (!cp_is_space(cp)) {
                    all_space = false;
                    break;
                }
                k += (size_t)w;
            }
            if (all_space) clen = 0;
        }

        if (clen > 0) {
            size_t current = indents[nind - 1];
            if (indent > current) {
                if (indent != current + 4) {
                    fail_at(err, line_no,
                            "缩进必须每层恰好 4 个空格：应为 %zu 列，实际 %zu 列",
                            current + 4, indent);
                }
                if (nind == cap_ind) {
                    cap_ind *= 2;
                    indents = xrealloc(indents, cap_ind * sizeof(size_t));
                }
                indents[nind++] = indent;
                tok_push(tv, tok_simple(T_INDENT, line_no));
            } else if (indent < current) {
                while (nind > 1 && indents[nind - 1] > indent) {
                    nind--;
                    tok_push(tv, tok_simple(T_DEDENT, line_no));
                }
                if (indents[nind - 1] != indent) {
                    fail_at(err, line_no,
                            "缩进不一致：这一行缩进 %zu 列，但没有以该列开始的上级块",
                            indent);
                }
            }
            lex_line(content, clen, line_no, tv, err);
            tok_push(tv, tok_simple(T_NEWLINE, line_no));
        }

        free(line);
        if (!nl) break;
        pos = (size_t)(nl - source) + 1;
    }

    while (nind > 1) {
        nind--;
        tok_push(tv, tok_simple(T_DEDENT, last_line));
    }
    free(indents);
    return tv;
}

/* ------------------------------------------------------------------ */
/* 解析器                                                              */
/* ------------------------------------------------------------------ */

static const char *const RESERVED[] = {
    "说",   "设",   "为",     "定义", "接收", "给出", "如果", "否则",
    "重复", "次",   "作为",   "遍历", "每个", "于",   "当",   "停止",
    "载入", "且",   "或",     "非",   "是",   "不是", "大于", "小于", "至少",
    "至多", "加",   "减",     "乘",   "除以", "取余", "项",   "之",
    "值",   "长度", "键",     "真",   "假",   "空",
};

static bool is_reserved(const char *word) {
    size_t n = sizeof(RESERVED) / sizeof(RESERVED[0]);
    for (size_t i = 0; i < n; i++) {
        if (strcmp(RESERVED[i], word) == 0) return true;
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* 多国语言关键字包                                                    */
/* ------------------------------------------------------------------ */


static int lower_cp(int cp) {
    if (cp >= 'A' && cp <= 'Z') return cp + 32;
    if (cp >= 0x00C0 && cp <= 0x00DE && cp != 0x00D7) return cp + 32;
    if (cp >= 0x0400 && cp <= 0x040F) return cp + 80;
    if (cp >= 0x0410 && cp <= 0x042F) return cp + 32;
    if (cp >= 0x0391 && cp <= 0x03A9 && cp != 0x03A2) return cp + 32;
    return cp;
}

static bool cstr_equal_ci(const char *a, const char *b) {
    while (*a && *b) {
        int ca = 0, cb = 0;
        int wa = utf8_decode((const unsigned char *)a, &ca);
        int wb = utf8_decode((const unsigned char *)b, &cb);
        if (wa < 0) wa = 1;
        if (wb < 0) wb = 1;
        if (lower_cp(ca) != lower_cp(cb)) return false;
        a += wa;
        b += wb;
    }
    return *a == '\0' && *b == '\0';
}

static const DuneLangPack *lang_pack_by_name(const char *name) {
    static const char *const extra[][2] = {
        {"zh", "中文"},      {"zh", "汉语"},      {"zh", "chinese"},
        {"zh", "中国語"},    {"en", "英语"},      {"en", "英文"},
        {"en", "english"},   {"es", "西班牙语"},  {"es", "espanol"},
        {"es", "español"},   {"es", "spanish"},  {"fr", "法语"},
        {"fr", "francais"},  {"fr", "français"}, {"fr", "french"},
        {"de", "德语"},      {"de", "deutsch"},  {"de", "german"},
        {"ja", "日语"},      {"ja", "日本語"},    {"ja", "japanese"},
        {"ru", "俄语"},      {"ru", "русский"},  {"ru", "russian"},
    };
    for (int i = 0; i < kLangPackCount; i++) {
        if (cstr_equal_ci(kLangPacks[i].code, name) ||
            cstr_equal_ci(kLangPacks[i].name, name) ||
            cstr_equal_ci(kLangPacks[i].native_name, name))
            return &kLangPacks[i];
    }
    for (size_t i = 0; i < sizeof(extra) / sizeof(extra[0]); i++) {
        if (cstr_equal_ci(name, extra[i][0]) ||
            cstr_equal_ci(name, extra[i][1])) {
            for (int k = 0; k < kLangPackCount; k++)
                if (cstr_equal_ci(kLangPacks[k].code, extra[i][0]))
                    return &kLangPacks[k];
        }
    }
    return NULL;
}

/* 在文件开头寻找 “语言 English” / “language English” 指令。
 * 找到后把该行内容替换成空格，保持行号不变。 */
static const DuneLangPack *detect_language(const char *source, size_t len,
                                           char **out_copy, size_t *out_len,
                                           bool *had_directive,
                                           int *directive_line) {
    *out_copy = NULL;
    *out_len = len;
    *had_directive = false;
    if (directive_line) *directive_line = 0;
    const char *keywords[] = {"语言", "language", "lang", "言語",
                              "idioma", "langue", "sprache", "язык"};
    size_t pos = 0;
    int line_no = 0;
    while (pos < len && line_no < 40) {
        const char *nl = (const char *)memchr(source + pos, '\n', len - pos);
        size_t line_len = nl ? (size_t)(nl - (source + pos)) : len - pos;
        line_no++;
        size_t i = 0;
        while (i < line_len && (source[pos + i] == ' ' || source[pos + i] == '\t'))
            i++;
        const char *line = source + pos + i;
        size_t rest = line_len - i;
        int matched = -1;
        for (size_t k = 0; k < sizeof(keywords) / sizeof(keywords[0]); k++) {
            size_t kl = strlen(keywords[k]);
            if (rest > kl && memcmp(line, keywords[k], kl) == 0 &&
                (line[kl] == ' ' || line[kl] == '\t')) {
                matched = (int)k;
                break;
            }
        }
        if (matched >= 0) {
            size_t kl = strlen(keywords[matched]);
            size_t j = kl;
            while (j < rest && (line[j] == ' ' || line[j] == '\t')) j++;
            size_t ns = j;
            while (j < rest && line[j] != ' ' && line[j] != '\t' &&
                   !(line[j] == '-' && j + 1 < rest && line[j + 1] == '-'))
                j++;
            if (j > ns) {
                char name[64];
                size_t nn = j - ns;
                if (nn >= sizeof(name)) nn = sizeof(name) - 1;
                memcpy(name, line + ns, nn);
                name[nn] = '\0';
                const DuneLangPack *pack = lang_pack_by_name(name);
                *had_directive = true;
                if (directive_line) *directive_line = line_no;
                char *copy = xmalloc(len + 1);
                memcpy(copy, source, len);
                copy[len] = '\0';
                size_t blank_start = pos + i;
                size_t blank_end = pos + line_len;
                for (size_t b = blank_start; b < blank_end; b++) copy[b] = ' ';
                *out_copy = copy;
                *out_len = len;
                return pack;
            }
        }
        if (!nl) break;
        pos = (size_t)(nl - source) + 1;
    }
    return &kLangPacks[0];
}

/* 把表面词序列原地替换成规范关键字序列。 */
static void localize_tokens(TokVec *tv, const DuneLangPack *pack) {
    if (!pack || pack->count <= 0) return;
    TokVec out;
    memset(&out, 0, sizeof(out));
    for (int i = 0; i < tv->len;) {
        Token *t = &tv->items[i];
        if (t->kind != T_WORD) {
            tok_push(&out, *t);
            i++;
            continue;
        }
        const DuneLangAlias *best = NULL;
        int best_words = 0;
        for (int a = 0; a < pack->count; a++) {
            const char *from = pack->aliases[a].from;
            const char *sp = strchr(from, ' ');
            int n = 1;
            const char *p = from;
            while ((p = strchr(p, ' ')) != NULL) {
                n++;
                p++;
            }
            (void)sp;
            if (n > 3 || i + n > tv->len) continue;
            bool ok = true;
            const char *w = from;
            for (int k = 0; k < n; k++) {
                const char *we = strchr(w, ' ');
                size_t wl = we ? (size_t)(we - w) : strlen(w);
                Token *cand = &tv->items[i + k];
                if (cand->kind != T_WORD || strlen(cand->text) != wl ||
                    memcmp(cand->text, w, wl) != 0) {
                    ok = false;
                    break;
                }
                w = we ? we + 1 : w + wl;
            }
            if (ok && n > best_words) {
                best = &pack->aliases[a];
                best_words = n;
            }
        }
        if (best) {
            /* 规范词可能不止一个词，逐个展开。 */
            const char *to = best->to;
            while (*to) {
                const char *sp = strchr(to, ' ');
                size_t wl = sp ? (size_t)(sp - to) : strlen(to);
                Token nt;
                memset(&nt, 0, sizeof(nt));
                nt.kind = T_WORD;
                nt.line = t->line;
                nt.text = xstrndup(to, wl);
                tok_push(&out, nt);
                if (!sp) break;
                to = sp + 1;
            }
            for (int k = 0; k < best_words; k++) free(tv->items[i + k].text);
            i += best_words;
        } else {
            tok_push(&out, *t);
            i++;
        }
    }
    free(tv->items);
    tv->items = out.items;
    tv->len = out.len;
    tv->cap = out.cap;
}

typedef struct {
    TokVec *tv;
    int pos;
    int depth;
    bool stop_times;
    ErrCtx *err;
} Parser;

static Token *peek(Parser *p) {
    if (p->pos >= p->tv->len) return NULL;
    return &p->tv->items[p->pos];
}

static int parser_line(Parser *p) {
    Token *t = peek(p);
    if (t) return t->line;
    if (p->tv->len > 0) return p->tv->items[p->tv->len - 1].line;
    return 1;
}

static void bump(Parser *p) {
    if (p->pos < p->tv->len) p->pos++;
}

static const char *word_at(Parser *p, int offset) {
    if (p->pos + offset >= p->tv->len) return NULL;
    Token *t = &p->tv->items[p->pos + offset];
    if (t->kind != T_WORD) return NULL;
    return t->text;
}

static bool is_word(Parser *p, const char *word) {
    const char *w = word_at(p, 0);
    return w && strcmp(w, word) == 0;
}

static void tok_desc(Token *t, char *out, size_t cap) {
    if (!t) {
        snprintf(out, cap, "输入的结尾");
        return;
    }
    switch (t->kind) {
        case T_INDENT: snprintf(out, cap, "一个缩进块"); break;
        case T_DEDENT: snprintf(out, cap, "块的结束"); break;
        case T_NEWLINE: snprintf(out, cap, "行尾"); break;
        case T_NUM: {
            char nb[64];
            /* 与错误信息里的数字风格保持一致在这里并不重要 */
            snprintf(nb, sizeof(nb), "%g", t->num);
            snprintf(out, cap, "数字 %s", nb);
            break;
        }
        case T_STR: snprintf(out, cap, "字符串“%s”", t->text); break;
        case T_WORD: snprintf(out, cap, "“%s”", t->text); break;
        case T_PUNCT: snprintf(out, cap, "“%c”", t->punct); break;
    }
}

static void expect_word(Parser *p, const char *word, int line) {
    if (is_word(p, word)) {
        bump(p);
        return;
    }
    char d[256];
    tok_desc(peek(p), d, sizeof(d));
    fail_at(p->err, line, "应为“%s”，却发现 %s", word, d);
}

static void expect_punct(Parser *p, char ch) {
    Token *t = peek(p);
    if (t && t->kind == T_PUNCT && t->punct == ch) {
        bump(p);
        return;
    }
    char d[256];
    tok_desc(t, d, sizeof(d));
    fail_at(p->err, parser_line(p), "应为“%c”，却发现 %s", ch, d);
}

static void expect_newline(Parser *p) {
    Token *t = peek(p);
    if (t && t->kind == T_NEWLINE) {
        bump(p);
        return;
    }
    char d[256];
    tok_desc(t, d, sizeof(d));
    fail_at(p->err, parser_line(p), "语句结尾出现了意外的 %s", d);
}

static char *expect_name(Parser *p) {
    Token *t = peek(p);
    if (t && t->kind == T_WORD && !is_reserved(t->text)) {
        char *name = xstrdup(t->text);
        bump(p);
        return name;
    }
    char d[256];
    tok_desc(t, d, sizeof(d));
    if (!t)
        fail_at(p->err, parser_line(p), "应为名字，却已到输入结尾");
    fail_at(p->err, parser_line(p), "应为名字，却发现 %s", d);
}

static Stmt **parse_statements(Parser *p, int *count);

static Stmt **expect_block(Parser *p, int header_line, int *count) {
    Token *t = peek(p);
    if (!t || t->kind != T_INDENT) {
        fail_at(p->err, header_line,
                "第 %d 行之后应为缩进块（每层四个空格）", header_line);
    }
    bump(p);
    int n = 0;
    Stmt **body = parse_statements(p, &n);
    t = peek(p);
    if (!t || t->kind != T_DEDENT) {
        fail_at(p->err, parser_line(p), "应为缩进块的结束");
    }
    bump(p);
    *count = n;
    return body;
}

static Expr *parse_expression(Parser *p);
static Expr *parse_expression_nested(Parser *p);

static void parse_statement(Parser *p, Stmt ***out, int *count, int *cap) {
    int line = parser_line(p);
    Token *t = peek(p);
    if (!t || t->kind != T_WORD) {
        char d[256];
        tok_desc(t, d, sizeof(d));
        if (!t)
            fail_at(p->err, line, "语句未完成，输入已结束");
        fail_at(p->err, line, "语句必须以一个词开头，却发现 %s", d);
    }
    char *word = xstrdup(t->text);
    Stmt *s = NULL;

    if (strcmp(word, "设") == 0) {
        bump(p);
        char *name = expect_name(p);
        expect_word(p, "为", parser_line(p));
        Expr *value = parse_expression(p);
        expect_newline(p);
        s = stmt_new(S_SET, line);
        s->name = name;
        s->expr = value;
    } else if (strcmp(word, "说") == 0) {
        bump(p);
        Expr *value = parse_expression(p);
        expect_newline(p);
        s = stmt_new(S_SAY, line);
        s->expr = value;
    } else if (strcmp(word, "定义") == 0) {
        bump(p);
        char *name = expect_name(p);
        char **params = NULL;
        int nparams = 0;
        int cap = 0;
        if (is_word(p, "接收")) {
            bump(p);
            for (;;) {
                char *param = expect_name(p);
                for (int i = 0; i < nparams; i++) {
                    if (strcmp(params[i], param) == 0) {
                        fail_at(p->err, line, "定义 %s 中的参数“%s”重复", name,
                                param);
                    }
                }
                if (nparams == cap) {
                    cap = cap ? cap * 2 : 4;
                    params = xrealloc(params, (size_t)cap * sizeof(char *));
                }
                params[nparams++] = param;
                t = peek(p);
                if (t && t->kind == T_PUNCT && t->punct == ',') {
                    bump(p);
                    continue;
                }
                break;
            }
        }
        expect_newline(p);
        int nbody = 0;
        Stmt **body = expect_block(p, line, &nbody);
        s = stmt_new(S_DEFINE, line);
        s->name = name;
        s->params = params;
        s->nparams = nparams;
        s->body = body;
        s->nbody = nbody;
    } else if (strcmp(word, "如果") == 0) {
        bump(p);
        Expr *cond = parse_expression(p);
        expect_newline(p);
        int nbody = 0;
        Stmt **body = expect_block(p, line, &nbody);
        Branch *branches = NULL;
        int nb = 0;
        int cap = 0;
        Branch first;
        first.cond = cond;
        first.body = body;
        first.nbody = nbody;
        cap = 2;
        branches = xmalloc((size_t)cap * sizeof(Branch));
        branches[nb++] = first;
        for (;;) {
            if (!is_word(p, "否则")) break;
            int branch_line = parser_line(p);
            bump(p);
            if (is_word(p, "如果")) {
                bump(p);
                Expr *c = parse_expression(p);
                expect_newline(p);
                int bn = 0;
                Stmt **bb = expect_block(p, branch_line, &bn);
                if (nb == cap) {
                    cap *= 2;
                    branches = xrealloc(branches, (size_t)cap * sizeof(Branch));
                }
                branches[nb].cond = c;
                branches[nb].body = bb;
                branches[nb].nbody = bn;
                nb++;
            } else {
                expect_newline(p);
                int bn = 0;
                Stmt **bb = expect_block(p, branch_line, &bn);
                if (nb == cap) {
                    cap *= 2;
                    branches = xrealloc(branches, (size_t)cap * sizeof(Branch));
                }
                branches[nb].cond = NULL;
                branches[nb].body = bb;
                branches[nb].nbody = bn;
                nb++;
                break;
            }
        }
        s = stmt_new(S_IF, line);
        s->branches = branches;
        s->nbranches = nb;
    } else if (strcmp(word, "重复") == 0) {
        bump(p);
        bool saved = p->stop_times;
        p->stop_times = true;
        Expr *count_expr = parse_expression(p);
        p->stop_times = saved;
        expect_word(p, "次", parser_line(p));
        expect_word(p, "作为", parser_line(p));
        char *name = expect_name(p);
        expect_newline(p);
        int nbody = 0;
        Stmt **body = expect_block(p, line, &nbody);
        s = stmt_new(S_REPEAT, line);
        s->name = name;
        s->expr = count_expr;
        s->body = body;
        s->nbody = nbody;
    } else if (strcmp(word, "遍历") == 0) {
        bump(p);
        expect_word(p, "每个", parser_line(p));
        char *name = expect_name(p);
        expect_word(p, "于", parser_line(p));
        Expr *iter = parse_expression(p);
        expect_newline(p);
        int nbody = 0;
        Stmt **body = expect_block(p, line, &nbody);
        s = stmt_new(S_FOREACH, line);
        s->name = name;
        s->expr = iter;
        s->body = body;
        s->nbody = nbody;
    } else if (strcmp(word, "当") == 0) {
        bump(p);
        Expr *cond = parse_expression(p);
        expect_newline(p);
        int nbody = 0;
        Stmt **body = expect_block(p, line, &nbody);
        s = stmt_new(S_WHILE, line);
        s->expr = cond;
        s->body = body;
        s->nbody = nbody;
    } else if (strcmp(word, "停止") == 0) {
        bump(p);
        expect_newline(p);
        s = stmt_new(S_STOP, line);
    } else if (strcmp(word, "载入") == 0) {
        bump(p);
        Expr *value = parse_expression(p);
        expect_newline(p);
        s = stmt_new(S_LOAD, line);
        s->expr = value;
    } else if (strcmp(word, "给出") == 0) {
        bump(p);
        Expr *value = parse_expression(p);
        expect_newline(p);
        s = stmt_new(S_GIVE, line);
        s->expr = value;
    } else if (strcmp(word, "否则") == 0) {
        fail_at(p->err, line, "“否则”必须紧跟在同一缩进层的 if 块之后");
    } else if (is_reserved(word)) {
        fail_at(p->err, line, "“%s”不能作为语句的开头", word);
    } else {
        /* 表达式语句：调用零参数内建（结束帧、关窗）或普通函数。 */
        Expr *value = parse_expression(p);
        expect_newline(p);
        s = stmt_new(S_EXPR, line);
        s->expr = value;
    }

    free(word);
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 8;
        *out = xrealloc(*out, (size_t)*cap * sizeof(Stmt *));
    }
    (*out)[(*count)++] = s;
}

static Stmt **parse_statements(Parser *p, int *count) {
    Stmt **out = NULL;
    int n = 0;
    int cap = 0;
    for (;;) {
        Token *t = peek(p);
        if (!t || t->kind == T_DEDENT) break;
        if (t->kind == T_INDENT) {
            fail_at(p->err, t->line, "意外的缩进：这里不能开始一个块");
        }
        if (t->kind == T_NEWLINE) {
            bump(p);
            continue;
        }
        parse_statement(p, &out, &n, &cap);
    }
    *count = n;
    return out;
}

static Expr *parse_expression(Parser *p);
static Expr *parse_expression_nested(Parser *p);
static Expr *parse_primary(Parser *p);
static Expr *parse_list(Parser *p, int line);
static Expr *parse_map(Parser *p, int line);
static Expr *parse_word_primary(Parser *p, const char *word, int line);
static Expr *parse_unary(Parser *p);
static Expr *parse_multiplicative(Parser *p);
static Expr *parse_additive(Parser *p);
static Expr *parse_comparison(Parser *p);
static Expr *parse_not(Parser *p);
static Expr *parse_and(Parser *p);
static Expr *parse_or(Parser *p);

static Expr *parse_expression(Parser *p) {
    return parse_or(p);
}

static Expr *parse_expression_nested(Parser *p) {
    bool saved = p->stop_times;
    p->stop_times = false;
    Expr *e = parse_expression(p);
    p->stop_times = saved;
    return e;
}

static Expr *parse_or(Parser *p) {
    Expr *left = parse_and(p);
    while (is_word(p, "或")) {
        int line = parser_line(p);
        bump(p);
        Expr *right = parse_and(p);
        Expr *e = expr_new(E_BIN, line);
        e->op = B_OR;
        e->a = left;
        e->b = right;
        left = e;
    }
    return left;
}

static Expr *parse_and(Parser *p) {
    Expr *left = parse_not(p);
    while (is_word(p, "且")) {
        int line = parser_line(p);
        bump(p);
        Expr *right = parse_not(p);
        Expr *e = expr_new(E_BIN, line);
        e->op = B_AND;
        e->a = left;
        e->b = right;
        left = e;
    }
    return left;
}

static Expr *parse_not(Parser *p) {
    p->depth++;
    if (p->depth > 400) {
        p->depth--;
        fail_at(p->err, parser_line(p), "表达式嵌套过深");
    }
    Expr *result;
    if (is_word(p, "非")) {
        int line = parser_line(p);
        bump(p);
        Expr *value = parse_not(p);
        Expr *e = expr_new(E_NOT, line);
        e->a = value;
        result = e;
    } else {
        result = parse_comparison(p);
    }
    p->depth--;
    return result;
}

static Expr *parse_comparison(Parser *p) {
    Expr *left = parse_additive(p);
    BinOp op;
    bool has = true;
    if (is_word(p, "大于"))
        op = B_GREATER;
    else if (is_word(p, "小于"))
        op = B_LESS;
    else if (is_word(p, "至少"))
        op = B_ATLEAST;
    else if (is_word(p, "至多"))
        op = B_ATMOST;
    else if (is_word(p, "不是"))
        op = B_ISNOT;
    else if (is_word(p, "是"))
        op = B_IS;
    else
        has = false;
    if (has) {
        int line = parser_line(p);
        bump(p);
        Expr *right = parse_additive(p);
        Expr *e = expr_new(E_BIN, line);
        e->op = op;
        e->a = left;
        e->b = right;
        left = e;
    }
    return left;
}

static Expr *parse_additive(Parser *p) {
    Expr *left;
    if (is_word(p, "减")) {
        int line = parser_line(p);
        bump(p);
        Expr *value = parse_multiplicative(p);
        Expr *e = expr_new(E_NEG, line);
        e->a = value;
        left = e;
    } else {
        left = parse_multiplicative(p);
    }
    for (;;) {
        BinOp op;
        if (is_word(p, "加"))
            op = B_ADD;
        else if (is_word(p, "减"))
            op = B_SUB;
        else
            break;
        int line = parser_line(p);
        bump(p);
        Expr *right = parse_multiplicative(p);
        Expr *e = expr_new(E_BIN, line);
        e->op = op;
        e->a = left;
        e->b = right;
        left = e;
    }
    return left;
}

static Expr *parse_multiplicative(Parser *p) {
    Expr *left = parse_unary(p);
    for (;;) {
        BinOp op;
        if (is_word(p, "乘")) {
            if (p->stop_times) break;
            op = B_MUL;
        } else if (is_word(p, "除以")) {
            op = B_DIV;
        } else if (is_word(p, "取余")) {
            op = B_MOD;
        } else {
            break;
        }
        int line = parser_line(p);
        bump(p);
        Expr *right = parse_unary(p);
        Expr *e = expr_new(E_BIN, line);
        e->op = op;
        e->a = left;
        e->b = right;
        left = e;
    }
    return left;
}

static Expr *parse_unary(Parser *p) {
    p->depth++;
    if (p->depth > 400) {
        p->depth--;
        fail_at(p->err, parser_line(p), "表达式嵌套过深");
    }
    Expr *result;
    if (is_word(p, "减")) {
        int line = parser_line(p);
        bump(p);
        Expr *value = parse_unary(p);
        Expr *e = expr_new(E_NEG, line);
        e->a = value;
        result = e;
    } else {
        result = parse_primary(p);
    }
    p->depth--;
    return result;
}


static Expr *parse_word_primary(Parser *p, const char *word, int line) {
    if (strcmp(word, "真") == 0) {
        bump(p);
        Expr *e = expr_new(E_BOOL, line);
        e->boolean = 1;
        return e;
    }
    if (strcmp(word, "假") == 0) {
        bump(p);
        Expr *e = expr_new(E_BOOL, line);
        e->boolean = 0;
        return e;
    }
    if (strcmp(word, "空") == 0) {
        bump(p);
        return expr_new(E_NIL, line);
    }
    if (strcmp(word, "项") == 0) {
        bump(p);
        Expr *index = parse_additive(p);
        expect_word(p, "之", parser_line(p));
        Expr *collection = parse_unary(p);
        Expr *e = expr_new(E_ITEM, line);
        e->a = index;
        e->b = collection;
        return e;
    }
    if (strcmp(word, "值") == 0) {
        bump(p);
        expect_word(p, "之", parser_line(p));
        Expr *key = parse_additive(p);
        expect_word(p, "于", parser_line(p));
        Expr *map = parse_unary(p);
        Expr *e = expr_new(E_VALUEOF, line);
        e->a = key;
        e->b = map;
        return e;
    }
    if (strcmp(word, "长度") == 0) {
        bump(p);
        expect_word(p, "之", parser_line(p));
        Expr *value = parse_unary(p);
        Expr *e = expr_new(E_LENGTH, line);
        e->a = value;
        return e;
    }
    if (strcmp(word, "键") == 0) {
        bump(p);
        expect_word(p, "之", parser_line(p));
        Expr *value = parse_unary(p);
        Expr *e = expr_new(E_KEYS, line);
        e->a = value;
        return e;
    }
    if (is_reserved(word)) {
        fail_at(p->err, line, "表达式中出现了意外的关键字“%s”", word);
    }
    bump(p);
    Expr *e;
    if (is_word(p, "接收")) {
        bump(p);
        Expr **args = NULL;
        int nargs = 0;
        int cap = 0;
        for (;;) {
            Expr *arg = parse_expression_nested(p);
            if (nargs == cap) {
                cap = cap ? cap * 2 : 4;
                args = xrealloc(args, (size_t)cap * sizeof(Expr *));
            }
            args[nargs++] = arg;
            Token *t = peek(p);
            if (t && t->kind == T_PUNCT && t->punct == ',') {
                bump(p);
                continue;
            }
            break;
        }
        e = expr_new(E_CALL, line);
        e->name = xstrdup(word);
        e->items = args;
        e->nitems = nargs;
    } else {
        e = expr_new(E_VAR, line);
        e->name = xstrdup(word);
    }
    return e;
}

static Expr *parse_list(Parser *p, int line) {
    bump(p);
    Expr **items = NULL;
    int n = 0;
    int cap = 0;
    Token *t = peek(p);
    if (t && t->kind == T_PUNCT && t->punct == ']') {
        bump(p);
        Expr *e = expr_new(E_LIST, line);
        e->items = items;
        e->nitems = 0;
        return e;
    }
    for (;;) {
        Expr *item = parse_expression_nested(p);
        if (n == cap) {
            cap = cap ? cap * 2 : 4;
            items = xrealloc(items, (size_t)cap * sizeof(Expr *));
        }
        items[n++] = item;
        t = peek(p);
        if (t && t->kind == T_PUNCT && t->punct == ',') {
            bump(p);
            t = peek(p);
            if (t && t->kind == T_PUNCT && t->punct == ']') {
                bump(p);
                break;
            }
            continue;
        }
        expect_punct(p, ']');
        break;
    }
    Expr *e = expr_new(E_LIST, line);
    e->items = items;
    e->nitems = n;
    return e;
}

static Expr *parse_map(Parser *p, int line) {
    bump(p);
    Expr **values = NULL;
    char **keys = NULL;
    int n = 0;
    int cap = 0;
    Token *t = peek(p);
    if (t && t->kind == T_PUNCT && t->punct == '}') {
        bump(p);
        Expr *e = expr_new(E_MAP, line);
        e->items = values;
        e->keys = keys;
        e->nitems = 0;
        return e;
    }
    for (;;) {
        t = peek(p);
        char *key = NULL;
        if (t && t->kind == T_WORD) {
            key = xstrdup(t->text);
            bump(p);
        } else if (t && t->kind == T_STR) {
            key = xstrdup(t->text);
            bump(p);
        } else {
            char d[256];
            tok_desc(t, d, sizeof(d));
            fail_at(p->err, parser_line(p), "映射的键应为词或字符串，却发现 %s", d);
        }
        expect_punct(p, ':');
        Expr *value = parse_expression_nested(p);
        if (n == cap) {
            cap = cap ? cap * 2 : 4;
            values = xrealloc(values, (size_t)cap * sizeof(Expr *));
            keys = xrealloc(keys, (size_t)cap * sizeof(char *));
        }
        keys[n] = key;
        values[n] = value;
        n++;
        t = peek(p);
        if (t && t->kind == T_PUNCT && t->punct == ',') {
            bump(p);
            t = peek(p);
            if (t && t->kind == T_PUNCT && t->punct == '}') {
                bump(p);
                break;
            }
            continue;
        }
        expect_punct(p, '}');
        break;
    }
    Expr *e = expr_new(E_MAP, line);
    e->items = values;
    e->keys = keys;
    e->nitems = n;
    return e;
}

static Expr *parse_primary(Parser *p) {
    int line = parser_line(p);
    Token *t = peek(p);
    if (!t) fail_at(p->err, line, "表达式未完成，输入已结束");
    if (t->kind == T_NUM) {
        double n = t->num;
        bump(p);
        Expr *e = expr_new(E_NUM, line);
        e->num = n;
        return e;
    }
    if (t->kind == T_STR) {
        char *text = xstrdup(t->text);
        bump(p);
        Expr *e = expr_new(E_TEXT, line);
        e->text = text;
        return e;
    }
    if (t->kind == T_PUNCT && t->punct == '(') {
        bump(p);
        Expr *value = parse_expression_nested(p);
        expect_punct(p, ')');
        return value;
    }
    if (t->kind == T_PUNCT && t->punct == '[') return parse_list(p, line);
    if (t->kind == T_PUNCT && t->punct == '{') return parse_map(p, line);
    if (t->kind == T_WORD) {
        char *word = xstrdup(t->text);
        Expr *e = parse_word_primary(p, word, line);
        free(word);
        return e;
    }
    char d[256];
    tok_desc(t, d, sizeof(d));
    fail_at(p->err, line, "这里应为表达式，却发现 %s", d);
}

static Program parse_program(TokVec *tv, ErrCtx *err) {
    Parser p;
    p.tv = tv;
    p.pos = 0;
    p.depth = 0;
    p.stop_times = false;
    p.err = err;
    Program prog;
    prog.body = parse_statements(&p, &prog.nbody);
    if (p.pos < tv->len) {
        Token *t = &tv->items[p.pos];
        char d[256];
        tok_desc(t, d, sizeof(d));
        fail_at(err, t->line, "程序结束后出现了意外的 %s", d);
    }
    return prog;
}

/* ------------------------------------------------------------------ */
/* 值的文本表示                                                        */
/* ------------------------------------------------------------------ */

/* 把一个浮点数格式化成分十进制文本：不使用指数记号，
 * 尽量短，但要能精确回读。 */
static void format_number(double n, Buf *out) {
    if (n == 0.0) {
        buf_putc(out, '0');
        return;
    }
    if (!isfinite(n)) {
        if (isnan(n))
            buf_puts(out, "NaN");
        else if (n < 0)
            buf_puts(out, "-inf");
        else
            buf_puts(out, "inf");
        return;
    }
    if (n == trunc(n) && fabs(n) < 1e18) {
        char tmp[64];
        snprintf(tmp, sizeof(tmp), "%.0f", n);
        buf_puts(out, tmp);
        return;
    }
    char tmp[64];
    tmp[0] = '\0';
    for (int p = 1; p <= 17; p++) {
        snprintf(tmp, sizeof(tmp), "%.*g", p, n);
        char *end = NULL;
        double back = strtod(tmp, &end);
        if (end && *end == '\0' && back == n) break;
    }
    /* 把 %g 的指数形式展开成普通十进制。 */
    const char *s = tmp;
    bool neg = false;
    if (*s == '-') {
        neg = true;
        s++;
    }
    char digits[64];
    int nd = 0;
    int before = 0;
    bool seen_dot = false;
    int exp10 = 0;
    while (*s && *s != 'e' && *s != 'E') {
        if (*s == '.') {
            seen_dot = true;
        } else if (*s >= '0' && *s <= '9') {
            if (nd < (int)sizeof(digits) - 1) digits[nd++] = *s;
            if (!seen_dot) before++;
        }
        s++;
    }
    if (*s == 'e' || *s == 'E') exp10 = atoi(s + 1);
    digits[nd] = '\0';
    int pos = (seen_dot ? before : nd) + exp10;
    if (neg) buf_putc(out, '-');
    if (pos <= 0) {
        buf_puts(out, "0.");
        for (int i = 0; i < -pos; i++) buf_putc(out, '0');
        buf_puts(out, digits);
    } else if (pos >= nd) {
        buf_puts(out, digits);
        for (int i = 0; i < pos - nd; i++) buf_putc(out, '0');
    } else {
        buf_add(out, digits, (size_t)pos);
        buf_putc(out, '.');
        buf_puts(out, digits + pos);
    }
}

static void repr_escape(Str *s, Buf *out) {
    for (size_t i = 0; i < s->len; i++) {
        char c = s->data[i];
        switch (c) {
            case '"': buf_puts(out, "\\\""); break;
            case '\\': buf_puts(out, "\\\\"); break;
            case '\n': buf_puts(out, "\\n"); break;
            case '\r': buf_puts(out, "\\r"); break;
            case '\t': buf_puts(out, "\\t"); break;
            default: buf_putc(out, c); break;
        }
    }
}

static void value_repr(Value v, Buf *out);

static void value_repr_map(Value v, Buf *out) {
    Map *m = v.u.map;
    buf_putc(out, '{');
    for (size_t i = 0; i < m->len; i++) {
        if (i) buf_puts(out, ", ");
        buf_putc(out, '"');
        repr_escape(m->pairs[i].key, out);
        buf_puts(out, "\": ");
        value_repr(m->pairs[i].value, out);
    }
    buf_putc(out, '}');
}

static void value_repr(Value v, Buf *out) {
    switch (v.type) {
        case V_NIL: buf_puts(out, "空"); break;
        case V_BOOL: buf_puts(out, v.u.boolean ? "真" : "假"); break;
        case V_NUM: format_number(v.u.number, out); break;
        case V_TEXT:
            buf_putc(out, '"');
            repr_escape(v.u.text, out);
            buf_putc(out, '"');
            break;
        case V_LIST:
            buf_putc(out, '[');
            for (size_t i = 0; i < v.u.list->len; i++) {
                if (i) buf_puts(out, ", ");
                value_repr(v.u.list->items[i], out);
            }
            buf_putc(out, ']');
            break;
        case V_MAP: value_repr_map(v, out); break;
        case V_FUNC: buf_printf(out, "<定义 %s>", v.u.func->name); break;
        case V_BUILTIN: buf_printf(out, "<内建 %s>", v.u.builtin); break;
    }
}

static Str *value_to_text(Value v) {
    if (v.type == V_TEXT) return str_ref(v.u.text);
    Buf b;
    buf_init(&b);
    value_repr(v, &b);
    Str *s = str_new_len(b.data ? b.data : "", b.len);
    buf_free(&b);
    return s;
}

static bool value_truthy(Value v) {
    return !(v.type == V_BOOL && !v.u.boolean) && v.type != V_NIL;
}

static bool values_equal(Value a, Value b) {
    if (a.type != b.type) return false;
    switch (a.type) {
        case V_NIL: return true;
        case V_BOOL: return a.u.boolean == b.u.boolean;
        case V_NUM: return a.u.number == b.u.number;
        case V_TEXT: return str_eq(a.u.text, b.u.text);
        case V_LIST:
            if (a.u.list->len != b.u.list->len) return false;
            for (size_t i = 0; i < a.u.list->len; i++) {
                if (!values_equal(a.u.list->items[i], b.u.list->items[i]))
                    return false;
            }
            return true;
        case V_MAP: {
            Map *x = a.u.map;
            Map *y = b.u.map;
            if (x->len != y->len) return false;
            for (size_t i = 0; i < x->len; i++) {
                bool found = false;
                for (size_t j = 0; j < y->len; j++) {
                    if (str_eq(x->pairs[i].key, y->pairs[j].key)) {
                        if (!values_equal(x->pairs[i].value, y->pairs[j].value))
                            return false;
                        found = true;
                        break;
                    }
                }
                if (!found) return false;
            }
            return true;
        }
        case V_FUNC: return a.u.func == b.u.func;
        case V_BUILTIN: return strcmp(a.u.builtin, b.u.builtin) == 0;
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* 解释器                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
    ErrCtx err;
    Env *globals;
    Buf out;
    int depth;
    char base_dir[PATH_MAX];
    char **loaded;
    int nloaded;
    int load_depth;
    uint64_t rand_state;
    char *run_copy;
    /* 当前会话的关键字包。interp_run 遇到语言指令时更新它；
     * 没有指令时用它作为默认包，交互式解释器因此可以跨行保持语言。 */
    const DuneLangPack *language;
} Interp;

typedef enum { F_NORMAL, F_RETURN, F_STOP } FlowKind;

typedef struct {
    FlowKind kind;
    Value value;
    int line;
} Flow;

static Flow flow_normal(void) {
    Flow f;
    f.kind = F_NORMAL;
    f.value = v_nil();
    f.line = 0;
    return f;
}

static Flow flow_return(Value v, int line) {
    Flow f;
    f.kind = F_RETURN;
    f.value = v;
    f.line = line;
    return f;
}

static Flow flow_stop(int line) {
    Flow f;
    f.kind = F_STOP;
    f.value = v_nil();
    f.line = line;
    return f;
}

static const int MAX_CALL_DEPTH = 500;
static const int MAX_LOOP_STEPS = 1000000;
static const long long MAX_RANGE = 1000000;
static const size_t MAX_REPEATED_TEXT_BYTES = 8000000;


static Value eval_expr(Interp *ip, Expr *e, Env *env);
static Flow exec_block(Interp *ip, Stmt **body, int nbody, Env *env);
static Value call_function(Interp *ip, Func *f, Value *args, int nargs,
                           int line);

static double op_sub(double a, double b) { return a - b; }
static double op_mul(double a, double b) { return a * b; }
static double op_div(double a, double b) { return a / b; }
static double op_mod(double a, double b) { return fmod(a, b); }

static Value numeric_binary(Interp *ip, Value left, Value right, int line,
                            const char *context, double (*op)(double, double)) {
    if (left.type == V_NUM && right.type == V_NUM) {
        return v_num(op(left.u.number, right.u.number));
    }
    fail_at(&ip->err, line, "“%s”需要两个数字，而不是%s和%s", context,
            type_name(left), type_name(right));
}

static Value repeat_text(Interp *ip, Str *text, Value count_value, int line) {
    long long count;
    if (count_value.type != V_NUM) {
        fail_at(&ip->err, line, "“乘”需要一个数字，而不是%s",
                type_name(count_value));
    }
    double n = count_value.u.number;
    if (!isfinite(n) || n != trunc(n)) {
        fail_at(&ip->err, line, "“乘”需要一个整数");
    }
    if (fabs(n) > 9007199254740992.0) {
        fail_at(&ip->err, line, "“乘”太大，无法作为整数");
    }
    count = (long long)n;
    if (count < 0) fail_at(&ip->err, line, "文本重复次数不能为负");
    if ((unsigned long long)text->len * (unsigned long long)count >
        MAX_REPEATED_TEXT_BYTES) {
        fail_at(&ip->err, line, "文本重复会超过 %zu 字节上限",
                MAX_REPEATED_TEXT_BYTES);
    }
    size_t total = text->len * (size_t)count;
    char *data = xmalloc(total + 1);
    for (long long i = 0; i < count; i++)
        memcpy(data + (size_t)i * text->len, text->data, text->len);
    data[total] = '\0';
    Str *s = str_new_len(data, total);
    free(data);
    return v_text_take(s);
}

static Value add_values(Interp *ip, Value left, Value right, int line) {
    if (left.type == V_NUM && right.type == V_NUM)
        return v_num(left.u.number + right.u.number);
    if (left.type == V_TEXT || right.type == V_TEXT) {
        Str *a = value_to_text(left);
        Str *b = value_to_text(right);
        size_t total = a->len + b->len;
        char *data = xmalloc(total + 1);
        memcpy(data, a->data, a->len);
        memcpy(data + a->len, b->data, b->len);
        data[total] = '\0';
        Str *s = str_new_len(data, total);
        free(data);
        str_unref(a);
        str_unref(b);
        return v_text_take(s);
    }
    if (left.type == V_LIST && right.type == V_LIST) {
        List *l = list_new();
        for (size_t i = 0; i < left.u.list->len; i++)
            list_push(l, value_copy(left.u.list->items[i]));
        for (size_t i = 0; i < right.u.list->len; i++)
            list_push(l, value_copy(right.u.list->items[i]));
        return v_list_take(l);
    }
    fail_at(&ip->err, line, "“加”需要数字、列表或文本；却得到%s和%s",
            type_name(left), type_name(right));
}

static Value item_at(Interp *ip, Value index, Value collection, int line) {
    if (index.type != V_NUM) {
        fail_at(&ip->err, line, "“项”的下标必须是数字，而不是%s",
                type_name(index));
    }
    double raw = index.u.number;
    if (!isfinite(raw) || raw != trunc(raw))
        fail_at(&ip->err, line, "“项”的下标必须是整数");
    if (raw < 0) {
        Buf b;
        buf_init(&b);
        format_number(raw, &b);
        Str *s = str_new_len(b.data ? b.data : "", b.len);
        buf_free(&b);
        fail_at(&ip->err, line, "“项”的下标 %s 不能为负", s->data);
    }
    if (collection.type == V_LIST) {
        double len = (double)collection.u.list->len;
        if (raw >= len) {
            Buf b;
            buf_init(&b);
            format_number(raw, &b);
            fail_at(&ip->err, line,
                    "“项”的下标 %s 超出长度为 %zu 的列表",
                    b.data ? b.data : "", collection.u.list->len);
        }
        return value_copy(collection.u.list->items[(size_t)raw]);
    }
    if (collection.type == V_TEXT) {
        Str *t = collection.u.text;
        size_t count = utf8_count(t->data, t->len);
        if (raw >= (double)count) {
            Buf b;
            buf_init(&b);
            format_number(raw, &b);
            fail_at(&ip->err, line, "“项”的下标 %s 超出长度为 %zu 的文本",
                    b.data ? b.data : "", count);
        }
        size_t want = (size_t)raw;
        size_t i = 0;
        size_t cp_index = 0;
        while (i < t->len) {
            int cp;
            int w = utf8_decode((const unsigned char *)t->data + i, &cp);
            if (w < 0) w = 1;
            if (cp_index == want) {
                Buf b;
                buf_init(&b);
                buf_add(&b, t->data + i, (size_t)w);
                Str *s = str_new_len(b.data, b.len);
                buf_free(&b);
                return v_text_take(s);
            }
            i += (size_t)w;
            cp_index++;
        }
        return v_text_cstr("");
    }
    fail_at(&ip->err, line, "“项”需要列表或文本，而不是%s",
            type_name(collection));
}

/* 把可遍历的值展开成数组；调用者负责释放每个元素与数组本身。 */
static Value *iterable_items(Interp *ip, Value v, int line, int *count) {
    if (v.type == V_LIST) {
        int n = (int)v.u.list->len;
        Value *items = xmalloc((size_t)(n ? n : 1) * sizeof(Value));
        for (int i = 0; i < n; i++)
            items[i] = value_copy(v.u.list->items[i]);
        *count = n;
        return items;
    }
    if (v.type == V_TEXT) {
        Str *t = v.u.text;
        int n = (int)utf8_count(t->data, t->len);
        Value *items = xmalloc((size_t)(n ? n : 1) * sizeof(Value));
        size_t i = 0;
        int k = 0;
        while (i < t->len && k < n) {
            int cp;
            int w = utf8_decode((const unsigned char *)t->data + i, &cp);
            if (w < 0) w = 1;
            items[k++] = v_text_take(str_new_len(t->data + i, (size_t)w));
            i += (size_t)w;
        }
        *count = k;
        return items;
    }
    if (v.type == V_MAP) {
        int n = (int)v.u.map->len;
        Value *items = xmalloc((size_t)(n ? n : 1) * sizeof(Value));
        for (int i = 0; i < n; i++)
            items[i] = v_text_take(str_ref(v.u.map->pairs[i].key));
        *count = n;
        return items;
    }
    fail_at(&ip->err, line, "“遍历”无法走过%s：它不是列表、映射或文本",
            type_name(v));
}

static Value call_builtin(Interp *ip, const char *name, Value *args, int nargs,
                          int line);

#ifdef DUNE_WITH_UI
static bool ui_builtin_nullary(const char *name);
#endif

static Value eval_binary(Interp *ip, BinOp op, Expr *left_expr,
                         Expr *right_expr, Env *env, int line) {
    if (op == B_OR) {
        Value left = eval_expr(ip, left_expr, env);
        if (value_truthy(left)) return left;
        value_release(left);
        return eval_expr(ip, right_expr, env);
    }
    if (op == B_AND) {
        Value left = eval_expr(ip, left_expr, env);
        if (!value_truthy(left)) return left;
        value_release(left);
        return eval_expr(ip, right_expr, env);
    }

    Value left = eval_expr(ip, left_expr, env);
    Value right = eval_expr(ip, right_expr, env);
    Value result;

    switch (op) {
        case B_IS:
            result = v_bool(values_equal(left, right));
            break;
        case B_ISNOT:
            result = v_bool(!values_equal(left, right));
            break;
        case B_GREATER:
        case B_LESS:
        case B_ATLEAST:
        case B_ATMOST: {
            int cmp;
            if (left.type == V_NUM && right.type == V_NUM) {
                if (!isfinite(left.u.number) || !isfinite(right.u.number)) {
                    fail_at(&ip->err, line, "无法比较非有限数字");
                }
                cmp = left.u.number < right.u.number
                          ? -1
                          : (left.u.number > right.u.number ? 1 : 0);
            } else if (left.type == V_TEXT && right.type == V_TEXT) {
                size_t n = left.u.text->len < right.u.text->len
                               ? left.u.text->len
                               : right.u.text->len;
                int c = memcmp(left.u.text->data, right.u.text->data, n);
                if (c == 0)
                    cmp = left.u.text->len < right.u.text->len
                              ? -1
                              : (left.u.text->len > right.u.text->len ? 1 : 0);
                else
                    cmp = c < 0 ? -1 : 1;
            } else {
                fail_at(&ip->err, line, "无法比较 %s 与 %s", type_name(left),
                        type_name(right));
            }
            if (op == B_GREATER)
                result = v_bool(cmp > 0);
            else if (op == B_LESS)
                result = v_bool(cmp < 0);
            else if (op == B_ATLEAST)
                result = v_bool(cmp >= 0);
            else
                result = v_bool(cmp <= 0);
            break;
        }
        case B_ADD:
            result = add_values(ip, left, right, line);
            break;
        case B_SUB:
            result = numeric_binary(ip, left, right, line, "减", op_sub);
            break;
        case B_DIV:
            if (right.type == V_NUM && right.u.number == 0.0)
                fail_at(&ip->err, line, "除以零");
            result = numeric_binary(ip, left, right, line, "除以", op_div);
            break;
        case B_MOD:
            if (right.type == V_NUM && right.u.number == 0.0)
                fail_at(&ip->err, line, "取余的除数为零");
            result = numeric_binary(ip, left, right, line, "取余", op_mod);
            break;
        case B_MUL:
            if (left.type == V_TEXT) {
                result = repeat_text(ip, left.u.text, right, line);
                break;
            }
            if (right.type == V_TEXT) {
                result = repeat_text(ip, right.u.text, left, line);
                break;
            }
            result = numeric_binary(ip, left, right, line, "乘", op_mul);
            break;
        case B_OR:
        case B_AND:
        default:
            result = v_nil();
            break;
    }
    value_release(left);
    value_release(right);
    return result;
}

static Value call_function(Interp *ip, Func *f, Value *args, int nargs,
                           int line) {
    if (nargs != f->nparams) {
        fail_at(&ip->err, line, "函数“%s”需要 %d 个参数，却收到 %d 个",
                f->name, f->nparams, nargs);
    }
    if (ip->depth >= MAX_CALL_DEPTH) {
        fail_at(&ip->err, line, "调用“%s”时超过最大调用深度（%d）", f->name,
                MAX_CALL_DEPTH);
    }
    ip->depth++;
    Env *scope = env_new(f->closure);
    for (int i = 0; i < nargs; i++)
        env_define(scope, f->params[i], value_copy(args[i]));
    Flow flow = exec_block(ip, f->body, f->nbody, scope);
    env_release(scope);
    ip->depth--;
    if (flow.kind == F_RETURN) {
        Value result = flow.value;
        flow.value = v_nil();
        return result;
    }
    if (flow.kind == F_STOP) {
        fail_at(&ip->err, flow.line, "“停止”用在了循环之外");
    }
    return v_nil();
}

static Value eval_expr(Interp *ip, Expr *e, Env *env) {
    int line = e->line;
    switch (e->kind) {
        case E_NUM: return v_num(e->num);
        case E_TEXT: return v_text_cstr(e->text);
        case E_BOOL: return v_bool(e->boolean);
        case E_NIL: return v_nil();
        case E_LIST: {
            List *l = list_new();
            for (int i = 0; i < e->nitems; i++)
                list_push(l, eval_expr(ip, e->items[i], env));
            return v_list_take(l);
        }
        case E_MAP: {
            Map *m = map_new();
            for (int i = 0; i < e->nitems; i++) {
                Value v = eval_expr(ip, e->items[i], env);
                map_set(m, str_new(e->keys[i]), v);
            }
            return v_map_take(m);
        }
        case E_VAR: {
            Value value;
            if (!env_lookup(env, e->name, &value)) {
                fail_at(&ip->err, line, "名字“%s”尚未定义", e->name);
            }
            if (value.type == V_FUNC && value.u.func->nparams == 0) {
                Value result =
                    call_function(ip, value.u.func, NULL, 0, line);
                value_release(value);
                return result;
            }
#ifdef DUNE_WITH_UI
            if (value.type == V_BUILTIN &&
                ui_builtin_nullary(value.u.builtin)) {
                Value result =
                    call_builtin(ip, value.u.builtin, NULL, 0, line);
                value_release(value);
                return result;
            }
#endif
            return value;
        }
        case E_CALL: {
            Value callee;
            if (!env_lookup(env, e->name, &callee)) {
                fail_at(&ip->err, line, "名字“%s”尚未定义", e->name);
            }
            int n = e->nitems;
            Value *args = xmalloc((size_t)(n ? n : 1) * sizeof(Value));
            for (int i = 0; i < n; i++)
                args[i] = eval_expr(ip, e->items[i], env);

            Value result;
            if (callee.type == V_FUNC) {
                result = call_function(ip, callee.u.func, args, n, line);
            } else if (callee.type == V_BUILTIN) {
                result = call_builtin(ip, callee.u.builtin, args, n, line);
            } else {
                fail_at(&ip->err, line, "“%s”不是函数，而是%s", e->name,
                        type_name(callee));
            }
            for (int i = 0; i < n; i++) value_release(args[i]);
            free(args);
            value_release(callee);
            return result;
        }
        case E_ITEM: {
            Value index = eval_expr(ip, e->a, env);
            Value collection = eval_expr(ip, e->b, env);
            Value result = item_at(ip, index, collection, line);
            value_release(index);
            value_release(collection);
            return result;
        }
        case E_VALUEOF: {
            Value key = eval_expr(ip, e->a, env);
            Value map = eval_expr(ip, e->b, env);
            if (key.type != V_TEXT) {
                fail_at(&ip->err, line, "映射的键必须是文本，而不是%s",
                        type_name(key));
            }
            if (map.type != V_MAP) {
                fail_at(&ip->err, line, "“值 之”需要一个映射，而不是%s",
                        type_name(map));
            }
            Value result = v_nil();
            bool found = false;
            for (size_t i = 0; i < map.u.map->len; i++) {
                if (str_eq(map.u.map->pairs[i].key, key.u.text)) {
                    result = value_copy(map.u.map->pairs[i].value);
                    found = true;
                    break;
                }
            }
            if (!found) {
                fail_at(&ip->err, line, "映射中没有键“%s”", key.u.text->data);
            }
            value_release(key);
            value_release(map);
            return result;
        }
        case E_LENGTH: {
            Value v = eval_expr(ip, e->a, env);
            double n;
            if (v.type == V_TEXT)
                n = (double)utf8_count(v.u.text->data, v.u.text->len);
            else if (v.type == V_LIST)
                n = (double)v.u.list->len;
            else if (v.type == V_MAP)
                n = (double)v.u.map->len;
            else {
                fail_at(&ip->err, line, "“长度 之”需要列表、映射或文本，而不是%s",
                        type_name(v));
            }
            value_release(v);
            return v_num(n);
        }
        case E_KEYS: {
            Value v = eval_expr(ip, e->a, env);
            if (v.type != V_MAP) {
                fail_at(&ip->err, line, "“键 之”需要一个映射，而不是%s",
                        type_name(v));
            }
            List *l = list_new();
            for (size_t i = 0; i < v.u.map->len; i++)
                list_push(l, v_text_take(str_ref(v.u.map->pairs[i].key)));
            value_release(v);
            return v_list_take(l);
        }
        case E_NEG: {
            Value v = eval_expr(ip, e->a, env);
            if (v.type != V_NUM) {
                fail_at(&ip->err, line, "“减”需要一个数字，而不是%s",
                        type_name(v));
            }
            Value result = v_num(-v.u.number);
            value_release(v);
            return result;
        }
        case E_NOT: {
            Value v = eval_expr(ip, e->a, env);
            bool result = !value_truthy(v);
            value_release(v);
            return v_bool(result);
        }
        case E_BIN:
            return eval_binary(ip, e->op, e->a, e->b, env, line);
    }
    return v_nil();
}

static Str *read_entire_file(Interp *ip, Str *path, int line,
                             const char *verb);

/* 载入：把另一个源文件解析后直接在当前环境里执行。
 * 同一路径只执行一次，避免循环载入。 */
static Flow load_library(Interp *ip, const char *path, int line, Env *env) {
    if (ip->load_depth >= 32) {
        fail_at(&ip->err, line, "“载入”嵌套超过 32 层");
    }
    char full[PATH_MAX * 2];
    if (path[0] == '/' || strcmp(ip->base_dir, ".") == 0) {
        snprintf(full, sizeof(full), "%s", path);
    } else {
        snprintf(full, sizeof(full), "%s/%s", ip->base_dir, path);
    }
    char canon[PATH_MAX * 2];
    if (!realpath(full, canon)) {
        snprintf(canon, sizeof(canon), "%s", full);
    }
    for (int i = 0; i < ip->nloaded; i++) {
        if (strcmp(ip->loaded[i], canon) == 0) return flow_normal();
    }
    Str *p = str_new(canon);
    Str *text = read_entire_file(ip, p, line, "载入");
    str_unref(p);
    ip->loaded = xrealloc(ip->loaded,
                          (size_t)(ip->nloaded + 1) * sizeof(char *));
    ip->loaded[ip->nloaded++] = xstrdup(canon);

    char *copy = NULL;
    size_t use_len = text->len;
    bool had = false;
    int dline = 0;
    const DuneLangPack *pack =
        detect_language(text->data, text->len, &copy, &use_len, &had, &dline);
    if (had && !pack) {
        str_unref(text);
        free(copy);
        fail_at(&ip->err, dline, "未知的语言包；可用：中文 / English / Español / "
                                "Français / Deutsch / 日本語 / Русский");
    }
    /* 被载入的文件默认继承当前会话的语言包；如果它自己写了语言指令，
     * 则只在该文件及其嵌套载入中生效，执行完恢复外层语言。 */
    const DuneLangPack *saved_language = ip->language;
    if (had && pack) ip->language = pack;
    pack = ip->language;
    const char *src = copy ? copy : text->data;
    TokVec *tv = lex(src, use_len, &ip->err);
    localize_tokens(tv, pack);
    Program prog = parse_program(tv, &ip->err);

    /* 被载入文件里的相对路径（包括嵌套载入与读写文件）以该文件所在目录
     * 为基准，而不是顶层脚本目录。 */
    char saved_base[PATH_MAX];
    snprintf(saved_base, sizeof(saved_base), "%s", ip->base_dir);
    char file_dir[PATH_MAX * 2];
    snprintf(file_dir, sizeof(file_dir), "%s", canon);
    char *slash = strrchr(file_dir, '/');
    if (slash) {
        if (slash == file_dir)
            slash[1] = '\0';
        else
            *slash = '\0';
    } else {
        snprintf(file_dir, sizeof(file_dir), ".");
    }
    snprintf(ip->base_dir, sizeof(ip->base_dir), "%s", file_dir);

    ip->load_depth++;
    Flow flow = exec_block(ip, prog.body, prog.nbody, env);
    ip->load_depth--;
    snprintf(ip->base_dir, sizeof(ip->base_dir), "%s", saved_base);
    ip->language = saved_language;
    tokvec_free(tv);
    free(copy);
    str_unref(text);
    return flow;
}

static Flow exec_statement(Interp *ip, Stmt *s, Env *env) {
    switch (s->kind) {
        case S_SET: {
            Value v = eval_expr(ip, s->expr, env);
            env_assign(env, s->name, v);
            return flow_normal();
        }
        case S_SAY: {
            Value v = eval_expr(ip, s->expr, env);
            Str *text = value_to_text(v);
            buf_add(&ip->out, text->data, text->len);
            buf_putc(&ip->out, '\n');
            str_unref(text);
            value_release(v);
            return flow_normal();
        }
        case S_DEFINE: {
            Func *f = func_new(s->name, s->params, s->nparams, s->body,
                               s->nbody, env);
            env_define(env, s->name, v_func_take(f));
            return flow_normal();
        }
        case S_IF: {
            for (int i = 0; i < s->nbranches; i++) {
                bool matched = true;
                Value cond = v_nil();
                if (s->branches[i].cond) {
                    cond = eval_expr(ip, s->branches[i].cond, env);
                    matched = value_truthy(cond);
                }
                if (matched) {
                    if (s->branches[i].cond) value_release(cond);
                    return exec_block(ip, s->branches[i].body,
                                      s->branches[i].nbody, env);
                }
                if (s->branches[i].cond) value_release(cond);
            }
            return flow_normal();
        }
        case S_REPEAT: {
            Value cv = eval_expr(ip, s->expr, env);
            if (cv.type != V_NUM) {
                fail_at(&ip->err, s->line, "重复次数必须是数字，而不是%s",
                        type_name(cv));
            }
            double n = cv.u.number;
            if (n < 0) {
                fail_at(&ip->err, s->line, "重复次数不能为负");
            }
            if (!isfinite(n) || n != trunc(n)) {
                fail_at(&ip->err, s->line, "重复次数必须是整数");
            }
            if (n > (double)MAX_LOOP_STEPS) {
                Buf b;
                buf_init(&b);
                format_number(n, &b);
                fail_at(&ip->err, s->line,
                        "重复次数 %s 超过循环上限（%d）", b.data ? b.data : "",
                        MAX_LOOP_STEPS);
            }
            long long times = (long long)n;
            value_release(cv);
            for (long long i = 0; i < times; i++) {
                Env *scope = env_new(env);
                env_define(scope, s->name, v_num((double)i));
                Flow flow = exec_block(ip, s->body, s->nbody, scope);
                env_release(scope);
                if (flow.kind == F_STOP) break;
                if (flow.kind == F_RETURN) return flow;
            }
            return flow_normal();
        }
        case S_FOREACH: {
            Value iter = eval_expr(ip, s->expr, env);
            int count = 0;
            Value *items = iterable_items(ip, iter, s->line, &count);
            value_release(iter);
            for (int i = 0; i < count; i++) {
                Env *scope = env_new(env);
                env_define(scope, s->name, value_copy(items[i]));
                Flow flow = exec_block(ip, s->body, s->nbody, scope);
                env_release(scope);
                value_release(items[i]);
                if (flow.kind == F_STOP) {
                    for (int j = i + 1; j < count; j++)
                        value_release(items[j]);
                    free(items);
                    return flow_normal();
                }
                if (flow.kind == F_RETURN) {
                    for (int j = i + 1; j < count; j++)
                        value_release(items[j]);
                    free(items);
                    return flow;
                }
            }
            free(items);
            return flow_normal();
        }
        case S_WHILE: {
            int steps = 0;
            for (;;) {
                Value cond = eval_expr(ip, s->expr, env);
                bool truthy = value_truthy(cond);
                value_release(cond);
                if (!truthy) break;
                steps++;
                if (steps > MAX_LOOP_STEPS) {
                    fail_at(&ip->err, s->line, "“当”循环超过迭代上限");
                }
                Env *scope = env_new(env);
                Flow flow = exec_block(ip, s->body, s->nbody, scope);
                env_release(scope);
                if (flow.kind == F_STOP) break;
                if (flow.kind == F_RETURN) return flow;
            }
            return flow_normal();
        }
        case S_STOP:
            return flow_stop(s->line);
        case S_GIVE: {
            Value v = eval_expr(ip, s->expr, env);
            return flow_return(v, s->line);
        }
        case S_LOAD: {
            Value v = eval_expr(ip, s->expr, env);
            if (v.type != V_TEXT) {
                value_release(v);
                fail_at(&ip->err, s->line, "“载入”需要一个文件路径文本");
            }
            Flow flow = load_library(ip, v.u.text->data, s->line, env);
            value_release(v);
            return flow;
        }
        case S_EXPR: {
            Value v = eval_expr(ip, s->expr, env);
            value_release(v);
            return flow_normal();
        }
    }
    return flow_normal();
}

static Flow exec_block(Interp *ip, Stmt **body, int nbody, Env *env) {
    for (int i = 0; i < nbody; i++) {
        Flow flow = exec_statement(ip, body[i], env);
        if (flow.kind != F_NORMAL) return flow;
    }
    return flow_normal();
}

/* ------------------------------------------------------------------ */
/* 内建函数                                                            */
/* ------------------------------------------------------------------ */

static const char *const BUILTIN_NAMES[] = {
    "文本",   "数字",   "绝对值", "平方根", "四舍五入", "最小",
    "最大",   "范围",   "读文件", "写文件", "追加文件", "文件存在",
    "列目录", "删除文件", "切分",   "合并",   "替换",     "去空白",
    "包含",   "找",     "开头是", "结尾是", "取子串",   "转小写",
    "转大写", "HTML转义", "URL编码", "URL解码", "JSON编码",
    "加键",   "合并映射", "正弦",   "余弦",   "正切",   "反正切",
    "幂",     "向下取整", "向上取整", "随机", "随机种子",
};

static void expect_arity(Interp *ip, const char *name, int nargs,
                         int expected, int line) {
    if (nargs != expected) {
        fail_at(&ip->err, line, "“%s”需要 %d 个参数，却收到 %d 个", name,
                expected, nargs);
    }
}

static Str *expect_text_arg(Interp *ip, const char *name, Value *args,
                            int nargs, int index, int line) {
    if (index >= nargs) {
        fail_at(&ip->err, line, "“%s”缺少参数", name);
    }
    if (args[index].type != V_TEXT) {
        fail_at(&ip->err, line, "“%s”需要文本，而不是%s", name,
                type_name(args[index]));
    }
    return args[index].u.text;
}

/* 只接受十进制数字文本（可带符号、小数点和指数），拒绝十六进制、
 * inf/nan 与下划线；小数点的两侧允许缺一边。 */
static bool parse_decimal_text(const char *s, double *out) {
    const char *p = s;
    if (*p == '+' || *p == '-') p++;
    int digits = 0;
    while (*p >= '0' && *p <= '9') {
        p++;
        digits++;
    }
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') {
            p++;
            digits++;
        }
    }
    if (digits == 0) return false;
    if (*p == 'e' || *p == 'E') {
        p++;
        if (*p == '+' || *p == '-') p++;
        int ed = 0;
        while (*p >= '0' && *p <= '9') {
            p++;
            ed++;
        }
        if (ed == 0) return false;
    }
    if (*p != '\0') return false;
    errno = 0;
    char *end = NULL;
    double n = strtod(s, &end);
    if (!end || *end != '\0' || !isfinite(n)) return false;
    *out = n;
    return true;
}

static double expect_number(Interp *ip, const char *name, Value v, int line) {
    if (v.type != V_NUM) {
        fail_at(&ip->err, line, "“%s”需要一个数字，而不是%s", name,
                type_name(v));
    }
    return v.u.number;
}

static long long whole_number(Interp *ip, const char *name, Value v, int line) {
    if (v.type != V_NUM) {
        fail_at(&ip->err, line, "“%s”需要一个数字，而不是%s", name,
                type_name(v));
    }
    double n = v.u.number;
    if (!isfinite(n) || n != trunc(n)) {
        fail_at(&ip->err, line, "“%s”需要一个整数", name);
    }
    if (fabs(n) > 9007199254740992.0) {
        fail_at(&ip->err, line, "“%s”太大，无法作为整数", name);
    }
    return (long long)n;
}

/* 返回去掉两端空白后的新字符串。 */
static Str *trim_text(Str *s) {
    size_t start = 0;
    size_t end = s->len;
    size_t i = 0;
    while (i < s->len) {
        int cp = 0;
        int w = utf8_decode((const unsigned char *)s->data + i, &cp);
        if (w < 0) w = 1;
        if (!cp_is_space(cp)) break;
        i += (size_t)w;
        start = i;
    }
    i = start;
    while (i < s->len) {
        int cp = 0;
        int w = utf8_decode((const unsigned char *)s->data + i, &cp);
        if (w < 0) w = 1;
        i += (size_t)w;
        if (!cp_is_space(cp)) end = i;
    }
    return str_new_len(s->data + start, end - start);
}

static size_t find_bytes(const char *hay, size_t hlen, const char *needle,
                         size_t nlen) {
    if (nlen == 0) return 0;
    if (nlen > hlen) return (size_t)-1;
    for (size_t i = 0; i + nlen <= hlen; i++) {
        if (memcmp(hay + i, needle, nlen) == 0) return i;
    }
    return (size_t)-1;
}

static void mkdir_parents(const char *path) {
    char *copy = xstrdup(path);
    char *slash = strrchr(copy, '/');
    if (!slash) {
        free(copy);
        return;
    }
    *slash = '\0';
    if (copy[0] == '\0') {
        free(copy);
        return;
    }
    for (char *p = copy + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(copy, 0755);
            *p = '/';
        }
    }
    mkdir(copy, 0755);
    free(copy);
}

static const char *resolve_script_path(Interp *ip, const char *path, char *out,
                                       size_t cap) {
    if (!path || path[0] == '/' || !ip || strcmp(ip->base_dir, ".") == 0) {
        snprintf(out, cap, "%s", path ? path : "");
        return out;
    }
    snprintf(out, cap, "%s/%s", ip->base_dir, path);
    return out;
}

static Str *read_entire_file(Interp *ip, Str *path, int line,
                             const char *verb) {
    char full[PATH_MAX * 2];
    resolve_script_path(ip, path->data, full, sizeof(full));
    FILE *f = fopen(full, "rb");
    if (!f) {
        fail_at(&ip->err, line, "无法读取“%.*s”：%s", (int)path->len,
                path->data, strerror(errno));
    }
    Buf b;
    buf_init(&b);
    char tmp[8192];
    size_t n;
    while ((n = fread(tmp, 1, sizeof(tmp), f)) > 0) buf_add(&b, tmp, n);
    if (ferror(f)) {
        fclose(f);
        int e = errno;
        buf_free(&b);
        fail_at(&ip->err, line, "无法%s“%.*s”：%s", verb, (int)path->len,
                path->data, strerror(e));
    }
    fclose(f);
    Str *s = str_new_len(b.data ? b.data : "", b.len);
    buf_free(&b);
    return s;
}

static int cmp_cstr_ptr(const void *a, const void *b) {
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

static void json_encode_value(Value v, Buf *out) {
    switch (v.type) {
        case V_NIL: buf_puts(out, "null"); break;
        case V_BOOL: buf_puts(out, v.u.boolean ? "true" : "false"); break;
        case V_NUM: format_number(v.u.number, out); break;
        case V_TEXT: {
            Str *s = v.u.text;
            buf_putc(out, '"');
            for (size_t i = 0; i < s->len; i++) {
                unsigned char c = (unsigned char)s->data[i];
                switch (c) {
                    case '"': buf_puts(out, "\\\""); break;
                    case '\\': buf_puts(out, "\\\\"); break;
                    case '\n': buf_puts(out, "\\n"); break;
                    case '\r': buf_puts(out, "\\r"); break;
                    case '\t': buf_puts(out, "\\t"); break;
                    default:
                        if (c < 32)
                            buf_printf(out, "\\u%04x", c);
                        else
                            buf_putc(out, (char)c);
                        break;
                }
            }
            buf_putc(out, '"');
            break;
        }
        case V_LIST:
            buf_putc(out, '[');
            for (size_t i = 0; i < v.u.list->len; i++) {
                if (i) buf_putc(out, ',');
                json_encode_value(v.u.list->items[i], out);
            }
            buf_putc(out, ']');
            break;
        case V_MAP: {
            Map *m = v.u.map;
            buf_putc(out, '{');
            for (size_t i = 0; i < m->len; i++) {
                if (i) buf_putc(out, ',');
                Value key = v_text_take(str_ref(m->pairs[i].key));
                json_encode_value(key, out);
                value_release(key);
                buf_putc(out, ':');
                json_encode_value(m->pairs[i].value, out);
            }
            buf_putc(out, '}');
            break;
        }
        default: {
            Str *s = value_to_text(v);
            Value text;
            text.type = V_TEXT;
            text.u.text = s;
            json_encode_value(text, out);
            value_release(text);
            break;
        }
    }
}

static Map *map_copy(Map *m) {
    Map *n = map_new();
    for (size_t i = 0; i < m->len; i++)
        map_set(n, str_ref(m->pairs[i].key), value_copy(m->pairs[i].value));
    return n;
}

static const struct {
    const char *alias;
    const char *canonical;
} kCoreEnglish[] = {
    {"to_text", "文本"},        {"number", "数字"},
    {"abs", "绝对值"},          {"sqrt", "平方根"},
    {"round", "四舍五入"},      {"min", "最小"},
    {"max", "最大"},            {"range", "范围"},
    {"read_file", "读文件"},    {"write_file", "写文件"},
    {"append_file", "追加文件"}, {"file_exists", "文件存在"},
    {"list_dir", "列目录"},     {"delete_file", "删除文件"},
    {"split", "切分"},          {"join", "合并"},
    {"replace", "替换"},        {"trim", "去空白"},
    {"contains", "包含"},       {"find", "找"},
    {"sin", "正弦"},            {"cos", "余弦"},
    {"tan", "正切"},            {"atan2", "反正切"},
    {"pow", "幂"},              {"floor", "向下取整"},
    {"ceil", "向上取整"},       {"random", "随机"},
    {"random_seed", "随机种子"},
    {"starts_with", "开头是"},  {"ends_with", "结尾是"},
    {"substring", "取子串"},    {"lower", "转小写"},
    {"upper", "转大写"},        {"url_encode", "URL编码"},
    {"url_decode", "URL解码"},  {"json_encode", "JSON编码"},
    {"map_set", "加键"},        {"map_merge", "合并映射"},
};

static void register_core_english(Env *env) {
    for (size_t i = 0; i < sizeof(kCoreEnglish) / sizeof(kCoreEnglish[0]);
         i++) {
        env_define(env, kCoreEnglish[i].alias,
                   v_builtin(kCoreEnglish[i].canonical));
    }
}

#ifdef DUNE_WITH_UI
#include "dune-ui-builtins.inc"
#endif

static Value call_builtin(Interp *ip, const char *name, Value *args, int nargs,
                          int line) {
    if (strcmp(name, "文本") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        return v_text_take(value_to_text(args[0]));
    }
    if (strcmp(name, "数字") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        if (args[0].type == V_NUM) return v_num(args[0].u.number);
        if (args[0].type == V_TEXT) {
            Str *trimmed = trim_text(args[0].u.text);
            double n = 0;
            if (!parse_decimal_text(trimmed->data, &n)) {
                fail_at(&ip->err, line, "无法把“%.*s”转换为数字",
                        (int)args[0].u.text->len, args[0].u.text->data);
            }
            str_unref(trimmed);
            return v_num(n);
        }
        fail_at(&ip->err, line, "“数字”需要文本或数字，而不是%s",
                type_name(args[0]));
    }
    if (strcmp(name, "绝对值") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        return v_num(fabs(expect_number(ip, name, args[0], line)));
    }
    if (strcmp(name, "平方根") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        double n = expect_number(ip, name, args[0], line);
        if (n < 0) fail_at(&ip->err, line, "“平方根”需要一个非负数字");
        return v_num(sqrt(n));
    }
    if (strcmp(name, "四舍五入") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        return v_num(round(expect_number(ip, name, args[0], line)));
    }
    if (strcmp(name, "最小") == 0 || strcmp(name, "最大") == 0) {
        if (nargs == 0) {
            fail_at(&ip->err, line, "“%s”至少需要 1 个参数", name);
        }
        double best = expect_number(ip, name, args[0], line);
        for (int i = 1; i < nargs; i++) {
            double v = expect_number(ip, name, args[i], line);
            if (strcmp(name, "最小") == 0)
                best = best < v ? best : v;
            else
                best = best > v ? best : v;
        }
        return v_num(best);
    }
    if (strcmp(name, "范围") == 0) {
        expect_arity(ip, name, nargs, 2, line);
        long long start = whole_number(ip, name, args[0], line);
        long long end = whole_number(ip, name, args[1], line);
        if (end > start && end - start > MAX_RANGE) {
            fail_at(&ip->err, line, "“范围”最多生成 %lld 个值", MAX_RANGE);
        }
        List *l = list_new();
        for (long long i = start; i < end; i++) list_push(l, v_num((double)i));
        return v_list_take(l);
    }
    if (strcmp(name, "读文件") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        Str *path = expect_text_arg(ip, name, args, nargs, 0, line);
        return v_text_take(read_entire_file(ip, path, line, "读取"));
    }
    if (strcmp(name, "写文件") == 0) {
        expect_arity(ip, name, nargs, 2, line);
        Str *path = expect_text_arg(ip, name, args, nargs, 0, line);
        Str *text = expect_text_arg(ip, name, args, nargs, 1, line);
        char full[PATH_MAX * 2];
        resolve_script_path(ip, path->data, full, sizeof(full));
        mkdir_parents(full);
        FILE *f = fopen(full, "wb");
        if (!f) {
            fail_at(&ip->err, line, "无法写入“%.*s”：%s", (int)path->len,
                    path->data, strerror(errno));
        }
        if (text->len && fwrite(text->data, 1, text->len, f) != text->len) {
            int e = errno;
            fclose(f);
            fail_at(&ip->err, line, "无法写入“%.*s”：%s", (int)path->len,
                    path->data, strerror(e));
        }
        fclose(f);
        return v_nil();
    }
    if (strcmp(name, "追加文件") == 0) {
        expect_arity(ip, name, nargs, 2, line);
        Str *path = expect_text_arg(ip, name, args, nargs, 0, line);
        Str *text = expect_text_arg(ip, name, args, nargs, 1, line);
        char full[PATH_MAX * 2];
        resolve_script_path(ip, path->data, full, sizeof(full));
        mkdir_parents(full);
        FILE *f = fopen(full, "ab");
        if (!f) {
            fail_at(&ip->err, line, "无法打开“%.*s”：%s", (int)path->len,
                    path->data, strerror(errno));
        }
        if (text->len && fwrite(text->data, 1, text->len, f) != text->len) {
            int e = errno;
            fclose(f);
            fail_at(&ip->err, line, "无法追加“%.*s”：%s", (int)path->len,
                    path->data, strerror(e));
        }
        fclose(f);
        return v_nil();
    }
    if (strcmp(name, "文件存在") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        Str *path = expect_text_arg(ip, name, args, nargs, 0, line);
        char full[PATH_MAX * 2];
        resolve_script_path(ip, path->data, full, sizeof(full));
        struct stat st;
        return v_bool(stat(full, &st) == 0);
    }
    if (strcmp(name, "列目录") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        Str *path = expect_text_arg(ip, name, args, nargs, 0, line);
        char full[PATH_MAX * 2];
        resolve_script_path(ip, path->data, full, sizeof(full));
        char **names = NULL;
        int count = 0;
        int cap = 0;
        DIR *d = opendir(full);
        if (d) {
            struct dirent *ent;
            while ((ent = readdir(d)) != NULL) {
                if (strcmp(ent->d_name, ".") == 0 ||
                    strcmp(ent->d_name, "..") == 0)
                    continue;
                if (count == cap) {
                    cap = cap ? cap * 2 : 16;
                    names = xrealloc(names, (size_t)cap * sizeof(char *));
                }
                names[count++] = xstrdup(ent->d_name);
            }
            closedir(d);
        }
        if (count > 1)
            qsort(names, (size_t)count, sizeof(char *), cmp_cstr_ptr);
        List *l = list_new();
        for (int i = 0; i < count; i++) {
            list_push(l, v_text_cstr(names[i]));
            free(names[i]);
        }
        free(names);
        return v_list_take(l);
    }
    if (strcmp(name, "删除文件") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        Str *path = expect_text_arg(ip, name, args, nargs, 0, line);
        char full[PATH_MAX * 2];
        resolve_script_path(ip, path->data, full, sizeof(full));
        if (unlink(full) == 0) return v_nil();
        return v_bool(0);
    }
    if (strcmp(name, "切分") == 0) {
        expect_arity(ip, name, nargs, 2, line);
        Str *text = expect_text_arg(ip, name, args, nargs, 0, line);
        Str *sep = expect_text_arg(ip, name, args, nargs, 1, line);
        List *l = list_new();
        if (sep->len == 0) {
            size_t i = 0;
            while (i < text->len) {
                int cp;
                int w = utf8_decode((const unsigned char *)text->data + i, &cp);
                if (w < 0) w = 1;
                list_push(l,
                          v_text_take(str_new_len(text->data + i, (size_t)w)));
                i += (size_t)w;
            }
        } else {
            size_t start = 0;
            while (start <= text->len) {
                size_t pos = find_bytes(text->data + start, text->len - start,
                                        sep->data, sep->len);
                if (pos == (size_t)-1) {
                    list_push(l, v_text_take(str_new_len(text->data + start,
                                                        text->len - start)));
                    break;
                }
                list_push(l,
                          v_text_take(str_new_len(text->data + start, pos)));
                start += pos + sep->len;
            }
        }
        return v_list_take(l);
    }
    if (strcmp(name, "合并") == 0) {
        expect_arity(ip, name, nargs, 2, line);
        if (args[0].type != V_LIST) {
            fail_at(&ip->err, line, "“合并”需要列表，而不是%s",
                    type_name(args[0]));
        }
        Str *sep = expect_text_arg(ip, name, args, nargs, 1, line);
        Buf b;
        buf_init(&b);
        for (size_t i = 0; i < args[0].u.list->len; i++) {
            if (i) buf_add(&b, sep->data, sep->len);
            Str *piece = value_to_text(args[0].u.list->items[i]);
            buf_add(&b, piece->data, piece->len);
            str_unref(piece);
        }
        Str *s = str_new_len(b.data ? b.data : "", b.len);
        buf_free(&b);
        return v_text_take(s);
    }
    if (strcmp(name, "替换") == 0) {
        expect_arity(ip, name, nargs, 3, line);
        Str *text = expect_text_arg(ip, name, args, nargs, 0, line);
        Str *old = expect_text_arg(ip, name, args, nargs, 1, line);
        Str *neu = expect_text_arg(ip, name, args, nargs, 2, line);
        Buf b;
        buf_init(&b);
        if (old->len == 0) {
            size_t i = 0;
            for (;;) {
                buf_add(&b, neu->data, neu->len);
                if (i >= text->len) break;
                int cp;
                int w = utf8_decode((const unsigned char *)text->data + i, &cp);
                if (w < 0) w = 1;
                buf_add(&b, text->data + i, (size_t)w);
                i += (size_t)w;
            }
        } else {
            size_t start = 0;
            for (;;) {
                size_t pos = find_bytes(text->data + start, text->len - start,
                                        old->data, old->len);
                if (pos == (size_t)-1) {
                    buf_add(&b, text->data + start, text->len - start);
                    break;
                }
                buf_add(&b, text->data + start, pos);
                buf_add(&b, neu->data, neu->len);
                start += pos + old->len;
            }
        }
        Str *s = str_new_len(b.data ? b.data : "", b.len);
        buf_free(&b);
        return v_text_take(s);
    }
    if (strcmp(name, "去空白") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        Str *text = expect_text_arg(ip, name, args, nargs, 0, line);
        return v_text_take(trim_text(text));
    }
    if (strcmp(name, "包含") == 0) {
        expect_arity(ip, name, nargs, 2, line);
        Str *text = expect_text_arg(ip, name, args, nargs, 0, line);
        Str *needle = expect_text_arg(ip, name, args, nargs, 1, line);
        return v_bool(find_bytes(text->data, text->len, needle->data,
                                 needle->len) != (size_t)-1);
    }
    if (strcmp(name, "找") == 0) {
        expect_arity(ip, name, nargs, 2, line);
        Str *text = expect_text_arg(ip, name, args, nargs, 0, line);
        Str *needle = expect_text_arg(ip, name, args, nargs, 1, line);
        size_t pos =
            find_bytes(text->data, text->len, needle->data, needle->len);
        if (pos == (size_t)-1) return v_num(-1);
        return v_num((double)utf8_count(text->data, pos));
    }
    if (strcmp(name, "开头是") == 0) {
        expect_arity(ip, name, nargs, 2, line);
        Str *text = expect_text_arg(ip, name, args, nargs, 0, line);
        Str *needle = expect_text_arg(ip, name, args, nargs, 1, line);
        bool ok = needle->len <= text->len &&
                  memcmp(text->data, needle->data, needle->len) == 0;
        return v_bool(ok);
    }
    if (strcmp(name, "结尾是") == 0) {
        expect_arity(ip, name, nargs, 2, line);
        Str *text = expect_text_arg(ip, name, args, nargs, 0, line);
        Str *needle = expect_text_arg(ip, name, args, nargs, 1, line);
        bool ok = needle->len <= text->len &&
                  memcmp(text->data + text->len - needle->len, needle->data,
                         needle->len) == 0;
        return v_bool(ok);
    }
    if (strcmp(name, "取子串") == 0) {
        expect_arity(ip, name, nargs, 3, line);
        Str *text = expect_text_arg(ip, name, args, nargs, 0, line);
        long long start = whole_number(ip, name, args[1], line);
        long long end = whole_number(ip, name, args[2], line);
        if (start < 0) start = 0;
        if (end < 0) end = 0;
        size_t count = utf8_count(text->data, text->len);
        if ((unsigned long long)start > count) start = (long long)count;
        if ((unsigned long long)end > count) end = (long long)count;
        if (end < start) end = start;
        size_t byte_start = 0;
        size_t byte_end = text->len;
        size_t i = 0;
        size_t idx = 0;
        while (i < text->len) {
            int cp;
            int w = utf8_decode((const unsigned char *)text->data + i, &cp);
            if (w < 0) w = 1;
            if (idx == (size_t)start) byte_start = i;
            if (idx == (size_t)end) {
                byte_end = i;
                break;
            }
            i += (size_t)w;
            idx++;
        }
        if ((size_t)end == count) byte_end = text->len;
        if ((size_t)start == count) byte_start = text->len;
        return v_text_take(
            str_new_len(text->data + byte_start, byte_end - byte_start));
    }
    if (strcmp(name, "转小写") == 0 || strcmp(name, "转大写") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        Str *text = expect_text_arg(ip, name, args, nargs, 0, line);
        bool upper = strcmp(name, "转大写") == 0;
        Buf b;
        buf_init(&b);
        for (size_t i = 0; i < text->len; i++) {
            unsigned char c = (unsigned char)text->data[i];
            if (c < 0x80)
                buf_putc(&b, (char)(upper ? toupper(c) : tolower(c)));
            else
                buf_putc(&b, (char)c);
        }
        Str *s = str_new_len(b.data ? b.data : "", b.len);
        buf_free(&b);
        return v_text_take(s);
    }
    if (strcmp(name, "HTML转义") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        Str *text = expect_text_arg(ip, name, args, nargs, 0, line);
        Buf b;
        buf_init(&b);
        for (size_t i = 0; i < text->len; i++) {
            switch (text->data[i]) {
                case '&': buf_puts(&b, "&amp;"); break;
                case '<': buf_puts(&b, "&lt;"); break;
                case '>': buf_puts(&b, "&gt;"); break;
                case '"': buf_puts(&b, "&quot;"); break;
                case '\'': buf_puts(&b, "&#39;"); break;
                default: buf_putc(&b, text->data[i]); break;
            }
        }
        Str *s = str_new_len(b.data ? b.data : "", b.len);
        buf_free(&b);
        return v_text_take(s);
    }
    if (strcmp(name, "URL编码") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        Str *text = expect_text_arg(ip, name, args, nargs, 0, line);
        Buf b;
        buf_init(&b);
        for (size_t i = 0; i < text->len; i++) {
            unsigned char c = (unsigned char)text->data[i];
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
                c == '~') {
                buf_putc(&b, (char)c);
            } else {
                buf_printf(&b, "%%%02X", c);
            }
        }
        Str *s = str_new_len(b.data ? b.data : "", b.len);
        buf_free(&b);
        return v_text_take(s);
    }
    if (strcmp(name, "URL解码") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        Str *text = expect_text_arg(ip, name, args, nargs, 0, line);
        Buf b;
        buf_init(&b);
        size_t i = 0;
        while (i < text->len) {
            unsigned char c = (unsigned char)text->data[i];
            if (c == '%' && i + 2 < text->len &&
                isxdigit((unsigned char)text->data[i + 1]) &&
                isxdigit((unsigned char)text->data[i + 2])) {
                char hex[3] = {text->data[i + 1], text->data[i + 2], '\0'};
                buf_putc(&b, (char)strtol(hex, NULL, 16));
                i += 3;
            } else if (c == '+') {
                buf_putc(&b, ' ');
                i++;
            } else {
                buf_putc(&b, (char)c);
                i++;
            }
        }
        Str *s = str_new_len(b.data ? b.data : "", b.len);
        buf_free(&b);
        return v_text_take(s);
    }
    if (strcmp(name, "JSON编码") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        Buf b;
        buf_init(&b);
        json_encode_value(args[0], &b);
        Str *s = str_new_len(b.data ? b.data : "", b.len);
        buf_free(&b);
        return v_text_take(s);
    }
    if (strcmp(name, "加键") == 0) {
        expect_arity(ip, name, nargs, 3, line);
        if (args[0].type != V_MAP) {
            fail_at(&ip->err, line, "“加键”需要映射，而不是%s",
                    type_name(args[0]));
        }
        Str *key = expect_text_arg(ip, name, args, nargs, 1, line);
        Map *m = map_copy(args[0].u.map);
        map_set(m, str_new_len(key->data, key->len), value_copy(args[2]));
        return v_map_take(m);
    }
    if (strcmp(name, "合并映射") == 0) {
        expect_arity(ip, name, nargs, 2, line);
        if (args[0].type != V_MAP || args[1].type != V_MAP) {
            fail_at(&ip->err, line, "“合并映射”需要两个映射");
        }
        Map *m = map_copy(args[0].u.map);
        Map *right = args[1].u.map;
        for (size_t i = 0; i < right->len; i++)
            map_set(m, str_ref(right->pairs[i].key),
                    value_copy(right->pairs[i].value));
        return v_map_take(m);
    }
    if (strcmp(name, "正弦") == 0 || strcmp(name, "余弦") == 0 ||
        strcmp(name, "正切") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        double n = expect_number(ip, name, args[0], line);
        if (strcmp(name, "正弦") == 0) return v_num(sin(n));
        if (strcmp(name, "余弦") == 0) return v_num(cos(n));
        return v_num(tan(n));
    }
    if (strcmp(name, "反正切") == 0) {
        expect_arity(ip, name, nargs, 2, line);
        double y = expect_number(ip, name, args[0], line);
        double x = expect_number(ip, name, args[1], line);
        return v_num(atan2(y, x));
    }
    if (strcmp(name, "幂") == 0) {
        expect_arity(ip, name, nargs, 2, line);
        double a = expect_number(ip, name, args[0], line);
        double b = expect_number(ip, name, args[1], line);
        return v_num(pow(a, b));
    }
    if (strcmp(name, "向下取整") == 0 || strcmp(name, "向上取整") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        double n = expect_number(ip, name, args[0], line);
        return v_num(strcmp(name, "向下取整") == 0 ? floor(n) : ceil(n));
    }
    if (strcmp(name, "随机种子") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        long long seed = whole_number(ip, name, args[0], line);
        ip->rand_state = (uint64_t)(seed ? seed : 1);
        return v_nil();
    }
    if (strcmp(name, "随机") == 0) {
        expect_arity(ip, name, nargs, 1, line);
        double span = expect_number(ip, name, args[0], line);
        if (!isfinite(span) || span < 0)
            fail_at(&ip->err, line, "“随机”需要一个非负的有限上界");
        uint64_t x = ip->rand_state ? ip->rand_state : 0x9E3779B97F4A7C15ULL;
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        ip->rand_state = x;
        double unit = (double)(x >> 11) / 9007199254740992.0;
        return v_num(unit * span);
    }
#ifdef DUNE_WITH_UI
    {
        bool handled = false;
        Value ui_result =
            ui_builtin_call(ip, name, args, nargs, line, &handled);
        if (handled) return ui_result;
    }
#endif
    fail_at(&ip->err, line, "“%s”不是内建函数", name);
}

/* ------------------------------------------------------------------ */
/* 运行入口                                                            */
/* ------------------------------------------------------------------ */

static void interp_init(Interp *ip) {
    memset(ip, 0, sizeof(*ip));
    buf_init(&ip->out);
    ip->globals = env_new(NULL);
    ip->depth = 0;
    ip->load_depth = 0;
    ip->language = &kLangPacks[0];
    snprintf(ip->base_dir, sizeof(ip->base_dir), ".");
    for (size_t i = 0; i < sizeof(BUILTIN_NAMES) / sizeof(BUILTIN_NAMES[0]);
         i++) {
        env_define(ip->globals, BUILTIN_NAMES[i],
                   v_builtin(BUILTIN_NAMES[i]));
    }
    register_core_english(ip->globals);
    env_define(ip->globals, "圆周率", v_num(3.14159265358979323846));
    env_define(ip->globals, "pi", v_num(3.14159265358979323846));
#ifdef DUNE_WITH_UI
    ui_register_builtins(ip->globals);
#endif
}

static void interp_free(Interp *ip) {
    env_release(ip->globals);
    buf_free(&ip->out);
    for (int i = 0; i < ip->nloaded; i++) free(ip->loaded[i]);
    free(ip->loaded);
    free(ip->run_copy);
    ip->globals = NULL;
    ip->loaded = NULL;
    ip->nloaded = 0;
    ip->run_copy = NULL;
}

/* 返回 0 表示成功，-1 表示语言错误（错误信息在 ip->err）。 */
static int interp_run(Interp *ip, const char *source, size_t source_len) {
    ip->depth = 0;
    ip->load_depth = 0;
    ip->out.len = 0;
    if (ip->out.data) ip->out.data[0] = '\0';

    char *copy = NULL;
    size_t use_len = source_len;
    bool had_directive = false;
    int directive_line = 0;
    const DuneLangPack *pack =
        detect_language(source, source_len, &copy, &use_len, &had_directive,
                        &directive_line);
    if (had_directive && !pack) {
        ip->err.line = directive_line;
        snprintf(ip->err.msg, sizeof(ip->err.msg),
                 "未知的语言包；可用：中文 / English / Español / Français / "
                 "Deutsch / 日本語 / Русский");
        free(copy);
        return -1;
    }
    if (had_directive && pack) ip->language = pack;
    if (!ip->language) ip->language = &kLangPacks[0];
    pack = ip->language;
    ip->run_copy = copy;
    const char *src = copy ? copy : source;

    char saved_base[PATH_MAX];
    snprintf(saved_base, sizeof(saved_base), "%s", ip->base_dir);
    if (setjmp(ip->err.jb) != 0) {
        /* 错误可能发生在被载入文件的子目录里；恢复顶层基准目录，
         * 避免交互式会话后续的相对路径漂移到出错文件。 */
        snprintf(ip->base_dir, sizeof(ip->base_dir), "%s", saved_base);
        free(ip->run_copy);
        ip->run_copy = NULL;
        return -1;
    }

    ErrCtx *err = &ip->err;
    TokVec *tv = lex(src, use_len, err);
    localize_tokens(tv, pack);
    Program prog = parse_program(tv, err);
    Flow flow = exec_block(ip, prog.body, prog.nbody, ip->globals);
    if (flow.kind == F_RETURN) {
        fail_at(err, flow.line, "“给出”用在了函数之外");
    } else if (flow.kind == F_STOP) {
        fail_at(err, flow.line, "“停止”用在了循环之外");
    }
    tokvec_free(tv);
    free(ip->run_copy);
    ip->run_copy = NULL;
    return 0;
}

static void print_error(ErrCtx *err) {
    if (err->line == 0)
        fprintf(stderr, "Dune 错误：%s\n", err->msg);
    else
        fprintf(stderr, "Dune 错误 [第 %d 行]：%s\n", err->line, err->msg);
}

/* 读取整个 stdin（管道模式）。 */
static Str *read_stdin_all(void) {
    Buf b;
    buf_init(&b);
    char tmp[8192];
    size_t n;
    while ((n = fread(tmp, 1, sizeof(tmp), stdin)) > 0) buf_add(&b, tmp, n);
    Str *s = str_new_len(b.data ? b.data : "", b.len);
    buf_free(&b);
    return s;
}

static int run_source_once_base(const char *source, size_t len,
                                const char *base_dir) {
    Interp ip;
    interp_init(&ip);
    if (base_dir && *base_dir)
        snprintf(ip.base_dir, sizeof(ip.base_dir), "%s", base_dir);
    int code = interp_run(&ip, source, len);
    if (ip.out.len) fwrite(ip.out.data, 1, ip.out.len, stdout);
    fflush(stdout);
    if (code != 0) print_error(&ip.err);
    interp_free(&ip);
    return code == 0 ? 0 : 1;
}

static int run_source_once(const char *source, size_t len) {
    return run_source_once_base(source, len, ".");
}

static int run_file_once(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "Dune 错误：无法读取“%s”：%s\n", path, strerror(errno));
        return 2;
    }
    Buf b;
    buf_init(&b);
    char tmp[8192];
    size_t n;
    while ((n = fread(tmp, 1, sizeof(tmp), f)) > 0) buf_add(&b, tmp, n);
    if (ferror(f)) {
        int e = errno;
        fclose(f);
        buf_free(&b);
        fprintf(stderr, "Dune 错误：无法读取“%s”：%s\n", path, strerror(e));
        return 2;
    }
    fclose(f);
    char base[PATH_MAX];
    snprintf(base, sizeof(base), "%s", path);
    char *slash = strrchr(base, '/');
    if (slash) {
        if (slash == base)
            slash[1] = '\0';
        else
            *slash = '\0';
    } else {
        snprintf(base, sizeof(base), ".");
    }
    int code = run_source_once_base(b.data ? b.data : "", b.len, base);
    buf_free(&b);
    return code;
}

/* ------------------------------------------------------------------ */
/* 可嵌入 API（dune-ui / dune-browse 使用）                            */
/* ------------------------------------------------------------------ */

static void set_error_text(char **error_out, const ErrCtx *err) {
    if (!error_out) return;
    char buf[4608];
    if (err->line > 0)
        snprintf(buf, sizeof(buf), "第 %d 行：%s", err->line, err->msg);
    else
        snprintf(buf, sizeof(buf), "%s", err->msg);
    *error_out = xstrdup(buf);
}

int dune_embed_source(const char *source, size_t len, const char *base_dir,
                      char **error_out) {
    Interp ip;
    interp_init(&ip);
    if (base_dir && *base_dir)
        snprintf(ip.base_dir, sizeof(ip.base_dir), "%s", base_dir);
    int code = interp_run(&ip, source, len);
    if (ip.out.len) {
        fwrite(ip.out.data, 1, ip.out.len, stdout);
        fflush(stdout);
    }
    if (code != 0) set_error_text(error_out, &ip.err);
    interp_free(&ip);
    return code;
}

int dune_embed_file(const char *path, const char *base_dir,
                    char **error_out) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (error_out) {
            char buf[1200];
            snprintf(buf, sizeof(buf), "无法读取“%s”：%s", path,
                     strerror(errno));
            *error_out = xstrdup(buf);
        }
        return 2;
    }
    Buf b;
    buf_init(&b);
    char tmp[8192];
    size_t n;
    while ((n = fread(tmp, 1, sizeof(tmp), f)) > 0) buf_add(&b, tmp, n);
    if (ferror(f)) {
        fclose(f);
        buf_free(&b);
        if (error_out) {
            char buf[1200];
            snprintf(buf, sizeof(buf), "无法读取“%s”：%s", path,
                     strerror(errno));
            *error_out = xstrdup(buf);
        }
        return 2;
    }
    fclose(f);
    char dir[PATH_MAX];
    if (base_dir && *base_dir) {
        snprintf(dir, sizeof(dir), "%s", base_dir);
    } else {
        snprintf(dir, sizeof(dir), "%s", path);
        char *slash = strrchr(dir, '/');
        if (slash)
            *slash = '\0';
        else
            snprintf(dir, sizeof(dir), ".");
    }
    int code =
        dune_embed_source(b.data ? b.data : "", b.len, dir, error_out);
    buf_free(&b);
    return code;
}

/* ------------------------------------------------------------------ */
/* 命令行与交互式解释器                                                */
/* ------------------------------------------------------------------ */

static const char *USAGE =
    "Dune 1.1（C 实现）— 一门以缩进分块的中文关键字语言\n"
    "\n"
    "用法：\n"
    "  dune                      进入终端交互式解释器\n"
    "  dune repl                 强制进入交互式解释器（含管道输入）\n"
    "  dune run <文件.dune>      运行一个 Dune 源文件\n"
    "  dune eval '<源码>'        直接运行源码文本\n"
    "  dune --help               显示本帮助\n"
    "  dune --version            显示版本\n"
    "\n"
    "双击运行请打开 解释器/Dune 解释器.app；它不依赖终端。\n"
    "\n"
    "示例：\n"
    "  ./dune run 示例/01-问候.dune\n"
    "  ./dune eval '说 2 加 3 乘 4'\n"
    "  printf '说 6 乘 7\\n' | ./dune\n";

static const char *REPL_HELP =
    "交互命令：\n"
    "  :帮助            显示这段帮助\n"
    "  :运行 <文件>     运行一个 .dune 文件\n"
    "  :清空            清空当前会话里的变量与函数\n"
    "  :语言 <名称>     切换关键字包（中文 / English / 日本語 …）\n"
    "  :退出 / :q       离开解释器（Ctrl-D 也可以）\n"
    "\n"
    "输入规则：\n"
    "  · 单行语句直接回车执行。\n"
    "  · 以 定义、如果、重复、遍历、当 开头的块会进入续行模式，\n"
    "    再以一个空行或 :end 结束并执行。\n"
    "  · 变量、函数与语言包在本次会话内跨行保留。\n"
    "  · 也可以直接输入 语言 English 切换关键字包。\n";

static void print_usage(void) {
    fputs(USAGE, stdout);
    fflush(stdout);
}

static bool starts_with_word(const char *p, const char *word) {
    size_t n = strlen(word);
    if (strncmp(p, word, n) != 0) return false;
    return p[n] == '\0' || p[n] == ' ' || p[n] == '\t';
}

/* 块头判断要认识当前语言包里的表面词，例如 English 的 if / define。
 * 中文规范词始终识别，方便多语言混写。 */
static bool is_block_start(const char *line, const DuneLangPack *pack) {
    const char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    static const char *const words[] = {"定义", "如果", "重复", "遍历", "当"};
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); i++) {
        if (starts_with_word(p, words[i])) return true;
    }
    if (pack) {
        for (int i = 0; i < pack->count; i++) {
            const char *to = pack->aliases[i].to;
            for (size_t j = 0; j < sizeof(words) / sizeof(words[0]); j++) {
                size_t wl = strlen(words[j]);
                bool maps_to_block = strcmp(to, words[j]) == 0 ||
                                     (strncmp(to, words[j], wl) == 0 &&
                                      to[wl] == ' ');
                if (maps_to_block &&
                    starts_with_word(p, pack->aliases[i].from)) {
                    return true;
                }
            }
        }
    }
    return false;
}

static void repl_exec(Interp *ip, const char *source, size_t len) {
    int code = interp_run(ip, source, len);
    if (ip->out.len) fwrite(ip->out.data, 1, ip->out.len, stdout);
    fflush(stdout);
    if (code != 0) print_error(&ip->err);
}

static int repl(void) {
    Interp ip;
    interp_init(&ip);

    printf("Dune 1.1（C 实现）— 中文关键字 · 缩进分块\n");
    printf("单行直接回车执行；块以空行或 :end 结束。输入 :帮助 查看命令。\n\n");
    fflush(stdout);

    Buf buffer;
    buf_init(&buffer);
    bool multiline = false;
    char *line = NULL;
    size_t line_cap = 0;

    for (;;) {
        printf("%s", multiline ? "...  › " : "dune › ");
        fflush(stdout);
        ssize_t n = getline(&line, &line_cap, stdin);
        if (n < 0) {
            if (buffer.len > 0) {
                repl_exec(&ip, buffer.data, buffer.len);
                buffer.len = 0;
            }
            printf("\n");
            break;
        }
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = '\0';
        while (n > 0 && (line[n - 1] == ' ' || line[n - 1] == '\t'))
            line[--n] = '\0';

        if (!multiline) {
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (*p == '\0') continue;
            if (*p == ':') {
                if (strcmp(p, ":退出") == 0 || strcmp(p, ":quit") == 0 ||
                    strcmp(p, ":q") == 0) {
                    break;
                }
                if (strcmp(p, ":帮助") == 0 || strcmp(p, ":help") == 0 ||
                    strcmp(p, ":?") == 0) {
                    fputs(REPL_HELP, stdout);
                    fflush(stdout);
                    continue;
                }
                if (strcmp(p, ":清空") == 0 || strcmp(p, ":reset") == 0) {
                    interp_free(&ip);
                    interp_init(&ip);
                    printf("会话已清空。\n");
                    fflush(stdout);
                    continue;
                }
                if (cstr_has_prefix(p, ":语言 ") || cstr_has_prefix(p, ":language ") ||
                    cstr_has_prefix(p, ":lang ")) {
                    const char *name = cstr_has_prefix(p, ":语言 ")    ? p + 8
                                       : cstr_has_prefix(p, ":language ")
                                           ? p + 10
                                           : p + 6;
                    while (*name == ' ' || *name == '\t') name++;
                    const DuneLangPack *pk = lang_pack_by_name(name);
                    if (!pk) {
                        printf("未知的语言包“%s”；可用：中文 / English / "
                               "Español / Français / Deutsch / 日本語 / "
                               "Русский\n",
                               name);
                    } else {
                        ip.language = pk;
                        printf("语言包已切换为 %s（%s）。\n", pk->name,
                               pk->code);
                    }
                    fflush(stdout);
                    continue;
                }
                if (strcmp(p, ":运行") == 0 || strcmp(p, ":run") == 0) {
                    printf("用法：:运行 <文件.dune>\n");
                    fflush(stdout);
                    continue;
                }
                if (cstr_has_prefix(p, ":运行 ") || cstr_has_prefix(p, ":run ")) {
                    char *path = cstr_has_prefix(p, ":运行 ") ? p + 8 : p + 5;
                    while (*path == ' ' || *path == '\t') path++;
                    if (*path == '\0') {
                        printf("用法：:运行 <文件.dune>\n");
                        fflush(stdout);
                        continue;
                    }
                    run_file_once(path);
                    continue;
                }
                printf("未知命令“%s”；输入 :帮助 查看命令。\n", p);
                fflush(stdout);
                continue;
            }

            if (is_block_start(line, ip.language) || line[0] == ' ' ||
                line[0] == '\t') {
                multiline = true;
                buf_add(&buffer, line, (size_t)n);
                buf_putc(&buffer, '\n');
                continue;
            }
            repl_exec(&ip, line, (size_t)n);
        } else {
            const char *end_word = line;
            while (*end_word == ' ' || *end_word == '\t') end_word++;
            if (n == 0 || strcmp(end_word, ":end") == 0) {
                multiline = false;
                repl_exec(&ip, buffer.data ? buffer.data : "", buffer.len);
                buffer.len = 0;
                if (buffer.data) buffer.data[0] = '\0';
                continue;
            }
            buf_add(&buffer, line, (size_t)n);
            buf_putc(&buffer, '\n');
        }
    }

    free(line);
    buf_free(&buffer);
    interp_free(&ip);
    return 0;
}

#ifndef DUNE_EMBED
int main(int argc, char **argv) {
    if (argc < 2) {
        if (isatty(fileno(stdin))) return repl();
        Str *source = read_stdin_all();
        int code = run_source_once(source->data, source->len);
        str_unref(source);
        return code;
    }

    const char *cmd = argv[1];
    if (strcmp(cmd, "repl") == 0) return repl();
    if (strcmp(cmd, "run") == 0) {
        if (argc < 3) {
            fputs("Dune 错误：“run”需要一个文件路径，例如：dune run "
                  "示例/01-问候.dune\n",
                  stderr);
            return 2;
        }
        return run_file_once(argv[2]);
    }
    if (strcmp(cmd, "eval") == 0) {
        if (argc < 3) {
            fputs("Dune 错误：“eval”需要源码文本，例如：dune eval '说 1 加 "
                  "1'\n",
                  stderr);
            return 2;
        }
        Buf src;
        buf_init(&src);
        for (int i = 2; i < argc; i++) {
            if (i > 2) buf_putc(&src, ' ');
            buf_puts(&src, argv[i]);
        }
        int code = run_source_once(src.data ? src.data : "", src.len);
        buf_free(&src);
        return code;
    }
    if (strcmp(cmd, "-h") == 0 || strcmp(cmd, "--help") == 0 ||
        strcmp(cmd, "help") == 0) {
        print_usage();
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-v") == 0) {
        printf("Dune 1.1（C 实现）\n");
        return 0;
    }

    fprintf(stderr, "Dune 错误：未知命令“%s”\n", cmd);
    print_usage();
    return 2;
}
#endif /* DUNE_EMBED */
