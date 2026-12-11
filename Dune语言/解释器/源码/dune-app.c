/*
 * Dune 解释器 · 可双击的交互式程序（macOS）
 *
 * 整个程序只有一个 C 翻译单元：dune.c 被直接包含进来，窗口、输入框、
 * 输出框、菜单都由 C 调用 Objective-C 运行时创建。没有 nib、没有
 * AppleScript、没有 shell/Python/JavaScript 启动脚本，也没有 WebView。
 *
 * 构建：
 *   clang -std=c11 -O2 -Wall -Wextra -Werror -Wno-unused-function \
 *         -Wno-unused-variable -I源码 源码/dune-app.c -framework Cocoa -lm \
 *         -o "Dune 解释器.app/Contents/MacOS/dune-interpreter"
 *
 * 窗口层只使用 macOS 自带的 AppKit；语言解析、求值、错误诊断全部在
 * dune.c 里，和命令行解释器是同一份代码。
 */

#define DUNE_EMBED 1

#include <objc/message.h>
#include <objc/runtime.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "dune.c"

/* ------------------------------------------------------------------ */
/* 最小 AppKit 绑定                                                    */
/* ------------------------------------------------------------------ */

typedef unsigned long NSUInteger;
typedef long NSInteger;

typedef struct {
    double x;
    double y;
} NSPoint;

typedef struct {
    double width;
    double height;
} NSSize;

typedef struct {
    NSPoint origin;
    NSSize size;
} NSRect;

typedef struct {
    NSUInteger location;
    NSUInteger length;
} NSRange;

enum {
    NSWindowStyleMaskTitled = 1,
    NSWindowStyleMaskClosable = 2,
    NSWindowStyleMaskMiniaturizable = 4,
    NSWindowStyleMaskResizable = 8
};

enum {
    NSBackingStoreBuffered = 2,
    NSBorderTypeNoBorder = 0,
    NSBezelStyleRounded = 1,
    NSTextAlignmentLeft = 0,
    NSTextAlignmentCenter = 2,
    NSFocusRingTypeNone = 1,
    NSModalResponseOK = 1
};

enum {
    NSViewMinXMargin = 1,
    NSViewWidthSizable = 2,
    NSViewMaxXMargin = 4,
    NSViewMinYMargin = 8,
    NSViewHeightSizable = 16,
    NSViewMaxYMargin = 32
};

enum {
    NSEventModifierFlagShift = 1 << 17,
    NSEventModifierFlagControl = 1 << 18,
    NSEventModifierFlagOption = 1 << 19,
    NSEventModifierFlagCommand = 1 << 20
};

static id cls(const char *name) { return (id)objc_getClass(name); }
static SEL sel(const char *name) { return sel_registerName(name); }
static id msg0(id o, const char *name) {
    return ((id(*)(id, SEL))objc_msgSend)(o, sel(name));
}
static id msg1(id o, const char *name, id a) {
    return ((id(*)(id, SEL, id))objc_msgSend)(o, sel(name), a);
}
static void vmsg1(id o, const char *name, id a) {
    ((void(*)(id, SEL, id))objc_msgSend)(o, sel(name), a);
}
static void vmsg_i(id o, const char *name, long a) {
    ((void(*)(id, SEL, long))objc_msgSend)(o, sel(name), a);
}
static void vmsg_b(id o, const char *name, signed char a) {
    ((void(*)(id, SEL, signed char))objc_msgSend)(o, sel(name), a);
}
static long lmsg0(id o, const char *name) {
    return ((long(*)(id, SEL))objc_msgSend)(o, sel(name));
}
static id nsstr_n(const char *s, size_t n) {
    id obj = ((id(*)(id, SEL))objc_msgSend)(cls("NSString"), sel("alloc"));
    obj = ((id(*)(id, SEL, const void *, NSUInteger, NSUInteger))objc_msgSend)(
        obj, sel("initWithBytes:length:encoding:"), s, (NSUInteger)n,
        (NSUInteger)4);
    if (!obj)
        obj = ((id(*)(id, SEL, const char *))objc_msgSend)(
            cls("NSString"), sel("stringWithUTF8String:"),
            "(\xe6\x97\xa0\xe6\xb3\x95\xe6\x98\xbe\xe7\xa4\xba\xe7\x9a\x84"
            "\xe9\x9d\x9e UTF-8 \xe6\x96\x87\xe6\x9c\xac)");
    return obj;
}
static id nsstr(const char *s) { return nsstr_n(s, strlen(s)); }

static id make_color(double r, double g, double b) {
    return ((id(*)(id, SEL, double, double, double, double))objc_msgSend)(
        cls("NSColor"), sel("colorWithSRGBRed:green:blue:alpha:"), r, g, b,
        1.0);
}

static double r8(unsigned rgb) { return (double)((rgb >> 16) & 0xFF) / 255.0; }
static double g8(unsigned rgb) { return (double)((rgb >> 8) & 0xFF) / 255.0; }
static double b8(unsigned rgb) { return (double)(rgb & 0xFF) / 255.0; }
static id color8(unsigned rgb) { return make_color(r8(rgb), g8(rgb), b8(rgb)); }

/* ------------------------------------------------------------------ */
/* 应用状态                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    Interp ip;
    id window;
    id output;
    id output_scroll;
    id input;
    id input_scroll;
    id prompt;
    id status;
    id hint;
    id font_mono;
    id font_ui;
    id font_title;
    id color_bg;
    id color_panel;
    id color_panel_alt;
    id color_text;
    id color_dim;
    id color_gold;
    id color_error;
    id color_cursor;
    int block_mode;
    int hist_pos;
    char *history[64];
    int nhistory;
} App;

static App A;
static id g_controller;

#define APP_TITLE "Dune 解释器"
#define APP_VERSION "1.1"

/* ------------------------------------------------------------------ */
/* 输出框                                                              */
/* ------------------------------------------------------------------ */

static void scroll_output_to_end(void) {
    if (!A.output) return;
    id str = msg0(A.output, "string");
    NSUInteger len = (NSUInteger)lmsg0(str, "length");
    ((void(*)(id, SEL, NSRange))objc_msgSend)(A.output,
                                              sel("scrollRangeToVisible:"),
                                              (NSRange){len, 0});
}

static void append_attr(const char *s, size_t n, id color) {
    if (n == 0 || !A.output) return;
    id text = nsstr_n(s, n);
    id keys[2];
    id vals[2];
    keys[0] = nsstr("NSFont");
    vals[0] = A.font_mono;
    keys[1] = nsstr("NSColor");
    vals[1] = color ? color : A.color_text;
    id attrs = ((id(*)(id, SEL, id *, id *, NSUInteger))objc_msgSend)(
        cls("NSDictionary"), sel("dictionaryWithObjects:forKeys:count:"), vals,
        keys, 2);
    id as = ((id(*)(id, SEL))objc_msgSend)(cls("NSAttributedString"),
                                           sel("alloc"));
    as = ((id(*)(id, SEL, id, id))objc_msgSend)(
        as, sel("initWithString:attributes:"), text, attrs);
    id storage = msg0(A.output, "textStorage");
    vmsg1(storage, "appendAttributedString:", as);
    ((void(*)(id, SEL))objc_msgSend)(as, sel("release"));
    scroll_output_to_end();
}

static void append_text(const char *s) {
    append_attr(s, strlen(s), A.color_text);
}
static void append_dim(const char *s) {
    append_attr(s, strlen(s), A.color_dim);
}
static void append_gold(const char *s) {
    append_attr(s, strlen(s), A.color_gold);
}
static void append_error(const char *s) {
    append_attr(s, strlen(s), A.color_error);
}

static void append_banner(void) {
    append_gold("Dune 解释器 " APP_VERSION "\n");
    append_dim("C11 解释器 · 中文关键字 · 缩进分块 · 同一份 dune.c\n");
    append_dim("输入代码回车执行。块以空行或 :end 结束；Shift+回车换行，"
               "⌘+回车直接执行。\n");
    append_dim(":帮助 命令列表   :语言 English 切换关键字包   "
               ":清空 重置会话\n\n");
}

static void append_help(void) {
    append_gold("交互命令\n");
    append_dim("  :帮助            显示这段帮助\n"
               "  :运行 <文件>     运行一个 .dune 文件\n"
               "  :语言 <名称>     中文 / English / Español / Français / "
               "Deutsch / 日本語 / Русский\n"
               "  :清空            清空会话里的变量、函数与输出\n"
               "  :退出            离开解释器（⌘Q 也可以）\n\n");
    append_gold("输入规则\n");
    append_dim("  · 单行语句直接回车执行。\n"
               "  · 以 定义 / 如果 / 重复 / 遍历 / 当 开头的块进入续行模式，\n"
               "    空行或 :end 结束并执行；也可以 ⌘+回车立即执行。\n"
               "  · 语言包在会话内保持；载入的文件默认继承当前语言包。\n"
               "  · 变量与函数在本次会话内跨行保留。\n\n");
}

/* ------------------------------------------------------------------ */
/* 会话                                                                */
/* ------------------------------------------------------------------ */

static void update_status(void) {
    if (!A.status) return;
    char buf[512];
    if (A.block_mode) {
        snprintf(buf, sizeof(buf), "块输入中 · 空行或 :end 执行 · 语言：%s",
                 A.ip.language ? A.ip.language->name : "中文");
    } else {
        snprintf(buf, sizeof(buf), "就绪 · 语言：%s（%s） · 会话内的变量会保留",
                 A.ip.language ? A.ip.language->name : "中文",
                 A.ip.language ? A.ip.language->code : "zh");
    }
    vmsg1(A.status, "setStringValue:", nsstr(buf));
}

static void update_prompt(void) {
    if (!A.prompt) return;
    vmsg1(A.prompt, "setStringValue:",
          nsstr(A.block_mode ? "...  \xe2\x80\xba" : "dune \xe2\x80\xba"));
    vmsg1(A.prompt, "setTextColor:",
          A.block_mode ? A.color_dim : A.color_gold);
    update_status();
}

static void eval_source(const char *src, size_t len) {
    int code = interp_run(&A.ip, src, len);
    if (A.ip.out.len) {
        append_attr(A.ip.out.data, A.ip.out.len, A.color_text);
        A.ip.out.len = 0;
        if (A.ip.out.data) A.ip.out.data[0] = '\0';
    }
    if (code != 0) {
        char buf[4608];
        if (A.ip.err.line > 0) {
            snprintf(buf, sizeof(buf), "Dune 错误 [第 %d 行]：%s\n",
                     A.ip.err.line, A.ip.err.msg);
        } else {
            snprintf(buf, sizeof(buf), "Dune 错误：%s\n", A.ip.err.msg);
        }
        append_error(buf);
    }
}

static void echo_source(const char *src) {
    const char *p = src;
    int first = 1;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        if (n > 0 || first) {
            append_gold(first ? "dune \xe2\x80\xba " : "...  \xe2\x80\xba ");
            append_attr(p, n, A.color_dim);
            append_text("\n");
        }
        first = 0;
        if (!nl) break;
        p = nl + 1;
    }
}

static void input_set(const char *text) {
    vmsg1(A.input, "setString:", nsstr(text ? text : ""));
}

static char *input_copy(void) {
    id str = msg0(A.input, "string");
    const char *utf8 = ((const char *(*)(id, SEL))objc_msgSend)(
        str, sel("UTF8String"));
    if (!utf8) return strdup("");
    return strdup(utf8);
}

static void input_focus(void) {
    if (A.window && A.input)
        vmsg1(A.window, "makeFirstResponder:", A.input);
}

static void history_add(const char *text) {
    if (!text || !*text) return;
    if (A.nhistory > 0 && strcmp(A.history[A.nhistory - 1], text) == 0) {
        A.hist_pos = A.nhistory;
        return;
    }
    if (A.nhistory == (int)(sizeof(A.history) / sizeof(A.history[0]))) {
        free(A.history[0]);
        memmove(&A.history[0], &A.history[1],
                sizeof(A.history[0]) * (size_t)(A.nhistory - 1));
        A.nhistory--;
    }
    A.history[A.nhistory++] = strdup(text);
    A.hist_pos = A.nhistory;
}

static void trim_trailing_newlines(char *s) {
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' ||
                     s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = '\0';
    }
}

static int last_line_is_end(const char *s) {
    const char *last = strrchr(s, '\n');
    last = last ? last + 1 : s;
    while (*last == ' ' || *last == '\t') last++;
    return strcmp(last, ":end") == 0;
}

static void remove_last_line_if_end(char *s) {
    char *last = strrchr(s, '\n');
    if (!last) {
        s[0] = '\0';
        return;
    }
    char *line = last + 1;
    while (*line == ' ' || *line == '\t') line++;
    if (strcmp(line, ":end") == 0) *last = '\0';
}

static int text_has_newline(const char *s) { return strchr(s, '\n') != NULL; }

static int text_is_block_start(const char *s) {
    char *copy = strdup(s);
    if (!copy) return 0;
    char *nl = strchr(copy, '\n');
    if (nl) *nl = '\0';
    int result = is_block_start(copy, A.ip.language);
    free(copy);
    return result;
}

static int handle_command(const char *raw);

static void run_current(void) {
    char *text = input_copy();
    if (!text) return;
    trim_trailing_newlines(text);
    if (A.block_mode && last_line_is_end(text)) remove_last_line_if_end(text);
    if (!*text) {
        free(text);
        input_set("");
        A.block_mode = 0;
        update_prompt();
        return;
    }
    if (!A.block_mode) {
        const char *q = text;
        while (*q == ' ' || *q == '\t') q++;
        if (*q == ':') {
            handle_command(q);
            free(text);
            input_set("");
            A.block_mode = 0;
            update_prompt();
            input_focus();
            return;
        }
    }
    history_add(text);
    echo_source(text);
    eval_source(text, strlen(text));
    free(text);
    input_set("");
    A.block_mode = 0;
    update_prompt();
    input_focus();
}

static void session_reset(void) {
    interp_free(&A.ip);
    interp_init(&A.ip);
    A.block_mode = 0;
    vmsg1(A.output, "setString:", nsstr(""));
    for (int i = 0; i < A.nhistory; i++) {
        free(A.history[i]);
        A.history[i] = NULL;
    }
    A.nhistory = 0;
    A.hist_pos = 0;
    input_set("");
    append_banner();
    update_prompt();
}

static int read_file_bytes(const char *path, char **out, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    Buf b;
    buf_init(&b);
    char tmp[8192];
    size_t n;
    while ((n = fread(tmp, 1, sizeof(tmp), f)) > 0) buf_add(&b, tmp, n);
    if (ferror(f)) {
        fclose(f);
        buf_free(&b);
        return -1;
    }
    fclose(f);
    *out = b.data ? b.data : xstrdup("");
    *out_len = b.len;
    return 0;
}

static void run_file_path(const char *path) {
    char *data = NULL;
    size_t len = 0;
    if (read_file_bytes(path, &data, &len) != 0) {
        append_error("Dune 错误：无法读取“");
        append_error(path);
        append_error("”\n");
        return;
    }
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
    char saved[PATH_MAX];
    snprintf(saved, sizeof(saved), "%s", A.ip.base_dir);
    snprintf(A.ip.base_dir, sizeof(A.ip.base_dir), "%s", base);

    append_gold(":运行 ");
    append_dim(path);
    append_text("\n");
    eval_source(data, len);

    snprintf(A.ip.base_dir, sizeof(A.ip.base_dir), "%s", saved);
    free(data);
    update_status();
    input_focus();
}

/* ------------------------------------------------------------------ */
/* 命令                                                                */
/* ------------------------------------------------------------------ */

static void action_quit(id self, SEL cmd, id sender);

static const char *skip_space(const char *p) {
    while (*p == ' ' || *p == '\t') p++;
    return p;
}

static int handle_command(const char *raw) {
    const char *p = skip_space(raw);
    if (*p != ':') return 0;
    if (strcmp(p, ":帮助") == 0 || strcmp(p, ":help") == 0 ||
        strcmp(p, ":?") == 0) {
        append_help();
        return 1;
    }
    if (strcmp(p, ":清空") == 0 || strcmp(p, ":reset") == 0) {
        session_reset();
        append_dim("会话已清空。\n");
        return 1;
    }
    if (strcmp(p, ":退出") == 0 || strcmp(p, ":quit") == 0 ||
        strcmp(p, ":q") == 0) {
        action_quit(nil, nil, nil);
        return 1;
    }
    if (cstr_has_prefix(p, ":语言 ") || cstr_has_prefix(p, ":language ") ||
        cstr_has_prefix(p, ":lang ")) {
        const char *name = cstr_has_prefix(p, ":语言 ")      ? p + 8
                           : cstr_has_prefix(p, ":language ") ? p + 10
                                                              : p + 6;
        name = skip_space(name);
        const DuneLangPack *pack = lang_pack_by_name(name);
        if (!pack) {
            append_error("未知的语言包“");
            append_error(name);
            append_error("”；可用：中文 / English / Español / Français / "
                         "Deutsch / 日本語 / Русский\n");
        } else {
            A.ip.language = pack;
            append_dim("语言包已切换为 ");
            append_gold(pack->name);
            append_dim("。\n");
            update_status();
        }
        return 1;
    }
    if (strcmp(p, ":运行") == 0 || strcmp(p, ":run") == 0) {
        append_dim("用法：:运行 <文件.dune>\n");
        return 1;
    }
    if (cstr_has_prefix(p, ":运行 ") || cstr_has_prefix(p, ":run ")) {
        const char *path = cstr_has_prefix(p, ":运行 ") ? p + 8 : p + 5;
        path = skip_space(path);
        if (!*path) {
            append_dim("用法：:运行 <文件.dune>\n");
        } else {
            char *clean = strdup(path);
            trim_trailing_newlines(clean);
            run_file_path(clean);
            free(clean);
        }
        return 1;
    }
    append_error("未知命令“");
    append_error(p);
    append_error("”；输入 :帮助 查看命令。\n");
    return 1;
}

/* ------------------------------------------------------------------ */
/* 输入框事件                                                          */
/* ------------------------------------------------------------------ */

static int input_has_marked_text(void) {
    return ((signed char(*)(id, SEL))objc_msgSend)(A.input,
                                                   sel("hasMarkedText")) != 0;
}

static void input_insert(const char *s) {
    vmsg1(A.input, "insertText:", nsstr(s));
}

static void input_scroll_to_caret(void) {
    NSRange r = ((NSRange(*)(id, SEL))objc_msgSend)(A.input,
                                                    sel("selectedRange"));
    ((void(*)(id, SEL, NSRange))objc_msgSend)(A.input,
                                              sel("scrollRangeToVisible:"), r);
}

static int current_last_line_empty(const char *s) {
    const char *last = strrchr(s, '\n');
    last = last ? last + 1 : s;
    while (*last == ' ' || *last == '\t' || *last == '\r') last++;
    return *last == '\0';
}

static void history_move(int delta) {
    if (A.nhistory == 0) return;
    int pos = A.hist_pos + delta;
    if (pos < 0) pos = 0;
    if (pos > A.nhistory) pos = A.nhistory;
    A.hist_pos = pos;
    if (pos == A.nhistory)
        input_set("");
    else
        input_set(A.history[pos]);
    input_scroll_to_caret();
}

static signed char input_do_command(id self, SEL cmd, id textView, SEL command) {
    (void)self;
    (void)cmd;
    (void)textView;
    const char *name = sel_getName(command);
    if (input_has_marked_text()) return 0;

    if (strcmp(name, "insertNewline:") == 0) {
        id event = msg0(msg0(cls("NSApplication"), "sharedApplication"),
                        "currentEvent");
        unsigned long flags = 0;
        if (event)
            flags = ((unsigned long(*)(id, SEL))objc_msgSend)(
                event, sel("modifierFlags"));
        if (flags & NSEventModifierFlagCommand) {
            run_current();
            return 1;
        }
        char *text = input_copy();
        if (flags & NSEventModifierFlagShift) {
            if (text_is_block_start(text)) A.block_mode = 1;
            input_insert("\n");
            free(text);
            update_prompt();
            input_scroll_to_caret();
            return 1;
        }
        if (A.block_mode) {
            if (last_line_is_end(text) || current_last_line_empty(text)) {
                free(text);
                run_current();
                return 1;
            }
            input_insert("\n");
            free(text);
            input_scroll_to_caret();
            return 1;
        }
        if (text_is_block_start(text)) {
            A.block_mode = 1;
            input_insert("\n");
            free(text);
            update_prompt();
            input_scroll_to_caret();
            return 1;
        }
        free(text);
        run_current();
        return 1;
    }
    if (strcmp(name, "insertTab:") == 0) {
        input_insert("    ");
        input_scroll_to_caret();
        return 1;
    }
    if ((strcmp(name, "moveUp:") == 0 || strcmp(name, "moveDown:") == 0) &&
        !A.block_mode) {
        char *text = input_copy();
        int single = !text_has_newline(text);
        free(text);
        if (single) {
            history_move(strcmp(name, "moveUp:") == 0 ? -1 : 1);
            return 1;
        }
    }
    if (strcmp(name, "cancelOperation:") == 0) {
        input_set("");
        A.block_mode = 0;
        update_prompt();
        return 1;
    }
    return 0;
}

static void input_did_change(id self, SEL cmd, id notification) {
    (void)self;
    (void)cmd;
    (void)notification;
    update_status();
}

/* ------------------------------------------------------------------ */
/* 按钮动作                                                            */
/* ------------------------------------------------------------------ */

static void action_run_current(id self, SEL cmd, id sender) {
    (void)self;
    (void)cmd;
    (void)sender;
    run_current();
}

static void action_clear(id self, SEL cmd, id sender) {
    (void)self;
    (void)cmd;
    (void)sender;
    session_reset();
}

static void action_help(id self, SEL cmd, id sender) {
    (void)self;
    (void)cmd;
    (void)sender;
    append_help();
}

static void action_about(id self, SEL cmd, id sender) {
    (void)self;
    (void)cmd;
    (void)sender;
    append_gold("Dune 解释器 " APP_VERSION "\n");
    append_dim("单一 C11 翻译单元 · 词法 / 语法 / 闭包 / 求值 / 内建全在 "
               "dune.c\n"
               "窗口由 C 通过 Objective-C 运行时创建，没有 nib、WebView、"
               "AppleScript 或启动脚本。\n\n");
}

static void action_quit(id self, SEL cmd, id sender) {
    (void)self;
    (void)cmd;
    (void)sender;
    ((void(*)(id, SEL, id))objc_msgSend)(msg0(cls("NSApplication"),
                                              "sharedApplication"),
                                         sel("terminate:"), nil);
}

static void action_run_file(id self, SEL cmd, id sender) {
    (void)self;
    (void)cmd;
    (void)sender;
    id panel = msg0(cls("NSOpenPanel"), "openPanel");
    vmsg_b(panel, "setCanChooseFiles:", 1);
    vmsg_b(panel, "setCanChooseDirectories:", 0);
    vmsg_b(panel, "setAllowsMultipleSelection:", 0);
    vmsg1(panel, "setMessage:", nsstr("选择一个 .dune 源文件"));
    vmsg1(panel, "setPrompt:", nsstr("运行"));
    long response = ((long(*)(id, SEL))objc_msgSend)(panel, sel("runModal"));
    if (response != NSModalResponseOK) {
        input_focus();
        return;
    }
    id url = msg0(panel, "URL");
    id path = msg0(url, "path");
    if (!path) {
        input_focus();
        return;
    }
    const char *utf8 = ((const char *(*)(id, SEL))objc_msgSend)(
        path, sel("UTF8String"));
    if (utf8) run_file_path(utf8);
    input_focus();
}

/* ------------------------------------------------------------------ */
/* 窗口与控件                                                          */
/* ------------------------------------------------------------------ */

static id make_label(NSRect frame, const char *text, id font, id color,
                     int alignment) {
    id label = ((id(*)(id, SEL))objc_msgSend)(cls("NSTextField"),
                                              sel("alloc"));
    label = ((id(*)(id, SEL, NSRect))objc_msgSend)(
        label, sel("initWithFrame:"), frame);
    vmsg1(label, "setStringValue:", nsstr(text));
    vmsg_b(label, "setBezeled:", 0);
    vmsg_b(label, "setDrawsBackground:", 0);
    vmsg_b(label, "setEditable:", 0);
    vmsg_b(label, "setSelectable:", 0);
    vmsg_b(label, "setFocusRingType:", NSFocusRingTypeNone);
    vmsg_i(label, "setAlignment:", alignment);
    if (font) vmsg1(label, "setFont:", font);
    if (color) vmsg1(label, "setTextColor:", color);
    return label;
}

static id make_scroll(NSRect frame, int scroller) {
    id scroll = ((id(*)(id, SEL))objc_msgSend)(cls("NSScrollView"),
                                               sel("alloc"));
    scroll = ((id(*)(id, SEL, NSRect))objc_msgSend)(
        scroll, sel("initWithFrame:"), frame);
    vmsg_b(scroll, "setBorderType:", NSBorderTypeNoBorder);
    vmsg_b(scroll, "setDrawsBackground:", 1);
    vmsg1(scroll, "setBackgroundColor:", A.color_panel);
    vmsg_b(scroll, "setHasVerticalScroller:", scroller ? 1 : 0);
    vmsg_b(scroll, "setAutohidesScrollers:", 1);
    return scroll;
}

static id make_text_view(NSRect frame, id background, id text_color,
                         int editable) {
    id tv = ((id(*)(id, SEL))objc_msgSend)(cls("NSTextView"), sel("alloc"));
    tv = ((id(*)(id, SEL, NSRect))objc_msgSend)(tv, sel("initWithFrame:"),
                                                frame);
    vmsg1(tv, "setFont:", A.font_mono);
    vmsg1(tv, "setTextColor:", text_color);
    vmsg1(tv, "setBackgroundColor:", background);
    vmsg_b(tv, "setDrawsBackground:", 1);
    vmsg_b(tv, "setEditable:", editable ? 1 : 0);
    vmsg_b(tv, "setSelectable:", 1);
    vmsg_b(tv, "setRichText:", 0);
    vmsg_b(tv, "setAllowsUndo:", editable ? 1 : 0);
    vmsg_b(tv, "setVerticallyResizable:", 1);
    vmsg_b(tv, "setHorizontallyResizable:", 0);
    vmsg_i(tv, "setAutoresizingMask:", NSViewWidthSizable);
    vmsg_b(tv, "setFocusRingType:", NSFocusRingTypeNone);
    ((void(*)(id, SEL, NSSize))objc_msgSend)(tv,
                                             sel("setTextContainerInset:"),
                                             (NSSize){16, 14});
    id container = msg0(tv, "textContainer");
    vmsg_b(container, "setWidthTracksTextView:", 1);
    ((void(*)(id, SEL, NSSize))objc_msgSend)(container,
                                             sel("setContainerSize:"),
                                             (NSSize){frame.size.width,
                                                      10000000});
    vmsg_b(tv, "setAutomaticQuoteSubstitutionEnabled:", 0);
    vmsg_b(tv, "setAutomaticDashSubstitutionEnabled:", 0);
    vmsg_b(tv, "setAutomaticTextReplacementEnabled:", 0);
    vmsg_b(tv, "setAutomaticSpellingCorrectionEnabled:", 0);
    vmsg_b(tv, "setContinuousSpellCheckingEnabled:", 0);
    vmsg_b(tv, "setGrammarCheckingEnabled:", 0);
    return tv;
}

static id make_button(NSRect frame, const char *title, SEL action,
                      id target) {
    id button = ((id(*)(id, SEL, id, id, SEL))objc_msgSend)(
        cls("NSButton"), sel("buttonWithTitle:target:action:"), nsstr(title),
        target, action);
    ((void(*)(id, SEL, NSRect))objc_msgSend)(button, sel("setFrame:"), frame);
    vmsg_i(button, "setBezelStyle:", NSBezelStyleRounded);
    vmsg1(button, "setFont:", A.font_ui);
    return button;
}

static void add_menu_item(id menu, const char *title, SEL action, id target,
                          const char *key) {
    id item = ((id(*)(id, SEL))objc_msgSend)(cls("NSMenuItem"),
                                             sel("alloc"));
    item = ((id(*)(id, SEL, id, SEL, id))objc_msgSend)(
        item, sel("initWithTitle:action:keyEquivalent:"), nsstr(title),
        action, nsstr(key ? key : ""));
    if (target) vmsg1(item, "setTarget:", target);
    vmsg1(menu, "addItem:", item);
    ((void(*)(id, SEL))objc_msgSend)(item, sel("release"));
}

static void build_menu(id controller) {
    id menubar = ((id(*)(id, SEL))objc_msgSend)(cls("NSMenu"),
                                                sel("alloc"));
    menubar = ((id(*)(id, SEL))objc_msgSend)(menubar, sel("init"));

    id app_item = ((id(*)(id, SEL))objc_msgSend)(cls("NSMenuItem"),
                                                 sel("alloc"));
    app_item = ((id(*)(id, SEL))objc_msgSend)(app_item, sel("init"));
    vmsg1(menubar, "addItem:", app_item);
    id app_menu = ((id(*)(id, SEL))objc_msgSend)(cls("NSMenu"),
                                                 sel("alloc"));
    app_menu = ((id(*)(id, SEL, id))objc_msgSend)(
        app_menu, sel("initWithTitle:"), nsstr(APP_TITLE));
    vmsg1(app_item, "setSubmenu:", app_menu);
    add_menu_item(app_menu, "关于 Dune 解释器", sel("actionAbout:"),
                  controller, "");
    vmsg1(app_menu, "addItem:", msg0(cls("NSMenuItem"), "separatorItem"));
    add_menu_item(app_menu, "隐藏 Dune 解释器", sel("hide:"), nil, "h");
    add_menu_item(app_menu, "退出 Dune 解释器", sel("terminate:"), nil, "q");

    id edit_item = ((id(*)(id, SEL))objc_msgSend)(cls("NSMenuItem"),
                                                  sel("alloc"));
    edit_item = ((id(*)(id, SEL))objc_msgSend)(edit_item, sel("init"));
    vmsg1(menubar, "addItem:", edit_item);
    id edit_menu = ((id(*)(id, SEL))objc_msgSend)(cls("NSMenu"),
                                                  sel("alloc"));
    edit_menu = ((id(*)(id, SEL, id))objc_msgSend)(
        edit_menu, sel("initWithTitle:"), nsstr("编辑"));
    vmsg1(edit_item, "setSubmenu:", edit_menu);
    add_menu_item(edit_menu, "撤销", sel("undo:"), nil, "z");
    vmsg1(edit_menu, "addItem:", msg0(cls("NSMenuItem"), "separatorItem"));
    add_menu_item(edit_menu, "剪切", sel("cut:"), nil, "x");
    add_menu_item(edit_menu, "复制", sel("copy:"), nil, "c");
    add_menu_item(edit_menu, "粘贴", sel("paste:"), nil, "v");
    add_menu_item(edit_menu, "全选", sel("selectAll:"), nil, "a");

    id run_item = ((id(*)(id, SEL))objc_msgSend)(cls("NSMenuItem"),
                                                 sel("alloc"));
    run_item = ((id(*)(id, SEL))objc_msgSend)(run_item, sel("init"));
    vmsg1(menubar, "addItem:", run_item);
    id run_menu = ((id(*)(id, SEL))objc_msgSend)(cls("NSMenu"),
                                                 sel("alloc"));
    run_menu = ((id(*)(id, SEL, id))objc_msgSend)(
        run_menu, sel("initWithTitle:"), nsstr("运行"));
    vmsg1(run_item, "setSubmenu:", run_menu);
    add_menu_item(run_menu, "运行文件…", sel("runFile:"), controller, "o");
    add_menu_item(run_menu, "执行当前输入", sel("runCurrent:"), controller,
                  "");
    add_menu_item(run_menu, "清空会话", sel("clearSession:"), controller, "k");
    add_menu_item(run_menu, "语法帮助", sel("showHelp:"), controller, "/");

    vmsg1(msg0(cls("NSApplication"), "sharedApplication"), "setMainMenu:",
          menubar);
}

static void build_window(void) {
    id app = msg0(cls("NSApplication"), "sharedApplication");
    vmsg_i(app, "setActivationPolicy:", 0);
    ((void(*)(id, SEL))objc_msgSend)(app, sel("finishLaunching"));

    A.font_mono = ((id(*)(id, SEL, id, double))objc_msgSend)(
        cls("NSFont"), sel("fontWithName:size:"), nsstr("Menlo"), 13.0);
    if (!A.font_mono)
        A.font_mono = ((id(*)(id, SEL, double))objc_msgSend)(
            cls("NSFont"), sel("userFixedPitchFontOfSize:"), 13.0);
    A.font_ui = ((id(*)(id, SEL, double))objc_msgSend)(
        cls("NSFont"), sel("systemFontOfSize:"), 12.0);
    A.font_title = ((id(*)(id, SEL, double))objc_msgSend)(
        cls("NSFont"), sel("boldSystemFontOfSize:"), 24.0);

    A.color_bg = color8(0x0E0F13);
    A.color_panel = color8(0x14161D);
    A.color_panel_alt = color8(0x1B1E27);
    A.color_text = color8(0xE8E3D8);
    A.color_dim = color8(0x9AA0AE);
    A.color_gold = color8(0xE8C37A);
    A.color_error = color8(0xE87878);
    A.color_cursor = color8(0xE8C37A);

    unsigned long style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                          NSWindowStyleMaskMiniaturizable |
                          NSWindowStyleMaskResizable;
    NSRect frame = {{0, 0}, {1020, 720}};
    id window = ((id(*)(id, SEL))objc_msgSend)(cls("NSWindow"),
                                               sel("alloc"));
    window = ((id(*)(id, SEL, NSRect, unsigned long, unsigned long,
                     signed char))objc_msgSend)(
        window, sel("initWithContentRect:styleMask:backing:defer:"), frame,
        style, NSBackingStoreBuffered, 0);
    A.window = window;
    vmsg1(window, "setTitle:", nsstr(APP_TITLE));
    vmsg1(window, "setBackgroundColor:", A.color_bg);
    vmsg1(window, "setDelegate:", g_controller);
    ((void(*)(id, SEL, NSSize))objc_msgSend)(window, sel("setMinSize:"),
                                             (NSSize){760, 560});
    ((void(*)(id, SEL))objc_msgSend)(window, sel("center"));

    id content = msg0(window, "contentView");

    double W = frame.size.width;
    double H = frame.size.height;

    id title = make_label((NSRect){{28, H - 58}, {360, 32}}, "DUNE",
                          A.font_title, A.color_text, NSTextAlignmentLeft);
    vmsg_i(title, "setAutoresizingMask:", NSViewMinYMargin);
    vmsg1(content, "addSubview:", title);

    id subtitle =
        make_label((NSRect){{30, H - 80}, {560, 18}},
                   "解释器 · C11 · " APP_VERSION " · 交互式会话", A.font_ui,
                   A.color_dim, NSTextAlignmentLeft);
    vmsg_i(subtitle, "setAutoresizingMask:", NSViewMinYMargin);
    vmsg1(content, "addSubview:", subtitle);

    id run_button = make_button((NSRect){{W - 268, H - 64}, {112, 30}},
                                "运行文件…", sel("runFile:"), g_controller);
    vmsg_i(run_button, "setAutoresizingMask:",
           NSViewMinXMargin | NSViewMinYMargin);
    vmsg1(content, "addSubview:", run_button);

    id clear_button = make_button((NSRect){{W - 146, H - 64}, {88, 30}},
                                  "清空", sel("clearSession:"), g_controller);
    vmsg_i(clear_button, "setAutoresizingMask:",
           NSViewMinXMargin | NSViewMinYMargin);
    vmsg1(content, "addSubview:", clear_button);

    A.output_scroll =
        make_scroll((NSRect){{22, 136}, {W - 44, H - 238}}, 1);
    vmsg_i(A.output_scroll, "setAutoresizingMask:",
           NSViewWidthSizable | NSViewHeightSizable);
    vmsg1(content, "addSubview:", A.output_scroll);

    NSRect output_frame = {{0, 0}, {W - 44, H - 238}};
    A.output = make_text_view(output_frame, A.color_panel, A.color_text, 0);
    vmsg1(A.output_scroll, "setDocumentView:", A.output);

    A.hint = make_label((NSRect){{24, 112}, {W - 48, 16}},
                        "回车执行 · Shift+回车换行 · 空行结束块 · ⌘+回车立即执行",
                        A.font_ui, A.color_dim, NSTextAlignmentLeft);
    vmsg_i(A.hint, "setAutoresizingMask:", NSViewWidthSizable);
    vmsg1(content, "addSubview:", A.hint);

    A.prompt =
        make_label((NSRect){{26, 58}, {64, 22}}, "dune \xe2\x80\xba",
                   A.font_mono, A.color_gold, NSTextAlignmentLeft);
    vmsg_i(A.prompt, "setAutoresizingMask:", NSViewMaxYMargin);
    vmsg1(content, "addSubview:", A.prompt);

    A.input_scroll = make_scroll((NSRect){{98, 40}, {W - 124, 66}}, 0);
    vmsg_i(A.input_scroll, "setAutoresizingMask:",
           NSViewWidthSizable | NSViewMaxYMargin);
    vmsg1(content, "addSubview:", A.input_scroll);

    NSRect input_frame = {{0, 0}, {W - 124, 66}};
    A.input = make_text_view(input_frame, A.color_panel_alt, A.color_text, 1);
    ((void(*)(id, SEL, NSSize))objc_msgSend)(A.input,
                                             sel("setTextContainerInset:"),
                                             (NSSize){10, 8});
    vmsg1(A.input, "setDelegate:", g_controller);
    vmsg1(A.input, "setInsertionPointColor:", A.color_cursor);
    vmsg1(A.input_scroll, "setDocumentView:", A.input);

    A.status = make_label((NSRect){{26, 16}, {W - 52, 16}},
                          "就绪 · 语言：中文（zh）", A.font_ui, A.color_dim,
                          NSTextAlignmentLeft);
    vmsg_i(A.status, "setAutoresizingMask:", NSViewWidthSizable);
    vmsg1(content, "addSubview:", A.status);

    append_banner();
    update_prompt();
    vmsg1(window, "makeKeyAndOrderFront:", nil);
    ((void(*)(id, SEL, signed char))objc_msgSend)(
        app, sel("activateIgnoringOtherApps:"), 1);
    vmsg1(window, "makeFirstResponder:", A.input);
}

/* ------------------------------------------------------------------ */
/* Objective-C 类注册                                                  */
/* ------------------------------------------------------------------ */

static signed char app_should_terminate_after_last_window(id self, SEL cmd,
                                                          id sender) {
    (void)self;
    (void)cmd;
    (void)sender;
    return 1;
}

static void app_window_will_close(id self, SEL cmd, id notification) {
    (void)self;
    (void)cmd;
    (void)notification;
    ((void(*)(id, SEL, id))objc_msgSend)(
        msg0(cls("NSApplication"), "sharedApplication"), sel("terminate:"),
        nil);
}

static void register_controller_class(void) {
    Class c = objc_allocateClassPair((Class)cls("NSObject"), "DuneController", 0);
    class_addMethod(c, sel("runCurrent:"), (IMP)action_run_current, "v@:@");
    class_addMethod(c, sel("clearSession:"), (IMP)action_clear, "v@:@");
    class_addMethod(c, sel("showHelp:"), (IMP)action_help, "v@:@");
    class_addMethod(c, sel("actionAbout:"), (IMP)action_about, "v@:@");
    class_addMethod(c, sel("runFile:"), (IMP)action_run_file, "v@:@");
    class_addMethod(c, sel("textView:doCommandBySelector:"),
                    (IMP)input_do_command, "c@:@:");
    class_addMethod(c, sel("textDidChange:"), (IMP)input_did_change, "v@:@");
    class_addMethod(c,
                    sel("applicationShouldTerminateAfterLastWindowClosed:"),
                    (IMP)app_should_terminate_after_last_window, "c@:@");
    class_addMethod(c, sel("windowWillClose:"), (IMP)app_window_will_close,
                    "v@:@");
    objc_registerClassPair(c);
    g_controller = ((id(*)(id, SEL))objc_msgSend)((id)c, sel("new"));
}

/* ------------------------------------------------------------------ */
/* 隐藏的界面自检：模拟回车、块输入与执行                              */
/* ------------------------------------------------------------------ */

static void demo_enter(void) {
    input_do_command(nil, nil, A.input, sel("insertNewline:"));
}

static void run_demo(void) {
    input_set("说 2 加 3 乘 4");
    demo_enter();

    input_set("设 名字 为 \"沙丘\"");
    demo_enter();

    input_set("定义 阶乘 接收 n");
    demo_enter();
    input_insert("    如果 n 至多 1");
    demo_enter();
    input_insert("        给出 1");
    demo_enter();
    input_insert("    给出 n 乘 阶乘 接收 n 减 1");
    demo_enter();
    demo_enter();

    input_set("说 \"5! = \" 加 阶乘 接收 5");
    demo_enter();

    input_set(":语言 English");
    demo_enter();
    input_set("say minus 2 multiplied by 3");
    demo_enter();
}

/* ------------------------------------------------------------------ */
/* 入口                                                                */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv) {
    id pool = ((id(*)(id, SEL))objc_msgSend)(cls("NSAutoreleasePool"),
                                             sel("alloc"));
    pool = ((id(*)(id, SEL))objc_msgSend)(pool, sel("init"));

    register_controller_class();
    vmsg1(msg0(cls("NSApplication"), "sharedApplication"), "setDelegate:",
          g_controller);
    build_menu(g_controller);
    interp_init(&A.ip);
    if (getenv("HOME"))
        snprintf(A.ip.base_dir, sizeof(A.ip.base_dir), "%s", getenv("HOME"));
    build_window();

    if (argc > 1) {
        for (int i = 1; i < argc; i++) {
            if (argv[i][0] == '-') continue;
            run_file_path(argv[i]);
            break;
        }
    }
    if (getenv("DUNE_APP_DEMO")) run_demo();

    ((void(*)(id, SEL))objc_msgSend)(
        msg0(cls("NSApplication"), "sharedApplication"), sel("run"));

    interp_free(&A.ip);
    ((void(*)(id, SEL))objc_msgSend)(pool, sel("drain"));
    return 0;
}
