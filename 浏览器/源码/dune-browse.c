/*
 * 沙丘语言浏览器 —— 纯 C11 终端界面。
 *
 * 它只做三件事：列出示例、显示源码、调用解释器运行。
 * 没有 WebView、没有 HTML/CSS/JS、没有网络请求。
 *
 * 编译：
 *     clang -std=c11 -O2 -Wall -Wextra -Werror dune-browse.c -o dune-browse
 */

#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define MAX_EXAMPLES 64
#define MAX_PATH_LEN 1024
#define MAX_OUTPUT_BYTES (1024 * 1024)
#define RUN_TIMEOUT_SECONDS 10

#define COLOR_RESET "\x1b[0m"
#define COLOR_BOLD "\x1b[1m"
#define COLOR_DIM "\x1b[2m"
#define COLOR_REVERSE "\x1b[7m"
#define COLOR_ACCENT "\x1b[38;2;173;79;45m"
#define COLOR_ERROR "\x1b[38;2;184;72;52m"

typedef struct {
    char **items;
    int count;
} Lines;

typedef struct {
    char *name;
    char *path;
    Lines source;
} Example;

typedef struct {
    Example examples[MAX_EXAMPLES];
    int count;
    int current;
    int source_scroll;
    Lines output;
    char status[512];
    int show_help;
    int width;
    int height;
    const char *interpreter;
} App;

/* ------------------------------------------------------------------ */
/* 小工具                                                              */
/* ------------------------------------------------------------------ */

static void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) {
        fputs("浏览器错误：内存不足\n", stderr);
        exit(1);
    }
    return p;
}

static char *xstrdup(const char *s) {
    size_t n = strlen(s);
    char *p = xmalloc(n + 1);
    memcpy(p, s, n + 1);
    return p;
}

static char *read_text_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 4096;
    size_t len = 0;
    char *data = xmalloc(cap);
    for (;;) {
        if (len + 1024 + 1 > cap) {
            cap *= 2;
            data = realloc(data, cap);
            if (!data) {
                fclose(f);
                fputs("浏览器错误：内存不足\n", stderr);
                exit(1);
            }
        }
        size_t n = fread(data + len, 1, 1024, f);
        len += n;
        if (n == 0) break;
    }
    if (ferror(f)) {
        fclose(f);
        free(data);
        return NULL;
    }
    fclose(f);
    data[len] = '\0';
    return data;
}

static void lines_free(Lines *lines) {
    if (!lines) return;
    for (int i = 0; i < lines->count; i++) free(lines->items[i]);
    free(lines->items);
    lines->items = NULL;
    lines->count = 0;
}

static void lines_push(Lines *lines, const char *start, size_t len) {
    while (len > 0 && (start[len - 1] == '\r')) len--;
    char *piece = xmalloc(len + 1);
    memcpy(piece, start, len);
    piece[len] = '\0';
    lines->items = realloc(lines->items,
                           (size_t)(lines->count + 1) * sizeof(char *));
    if (!lines->items) {
        fputs("浏览器错误：内存不足\n", stderr);
        exit(1);
    }
    lines->items[lines->count++] = piece;
}

static void lines_split(Lines *lines, const char *text) {
    memset(lines, 0, sizeof(*lines));
    if (!text) return;
    const char *p = text;
    const char *start = text;
    while (*p) {
        if (*p == '\n') {
            lines_push(lines, start, (size_t)(p - start));
            start = p + 1;
        }
        p++;
    }
    if (p > start) lines_push(lines, start, (size_t)(p - start));
}

static bool has_suffix(const char *s, const char *suffix) {
    size_t n = strlen(s);
    size_t m = strlen(suffix);
    return n >= m && strcmp(s + n - m, suffix) == 0;
}

static bool is_directory(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool is_executable(const char *path) {
    return access(path, X_OK) == 0;
}

/* ------------------------------------------------------------------ */
/* UTF-8 显示宽度                                                      */
/* ------------------------------------------------------------------ */

static int utf8_decode(const char *s, unsigned *cp) {
    const unsigned char *p = (const unsigned char *)s;
    if (p[0] < 0x80) {
        *cp = p[0];
        return 1;
    }
    if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80) {
        *cp = ((unsigned)(p[0] & 0x1F) << 6) | (unsigned)(p[1] & 0x3F);
        return 2;
    }
    if ((p[0] & 0xF0) == 0xE0 && (p[1] & 0xC0) == 0x80 &&
        (p[2] & 0xC0) == 0x80) {
        *cp = ((unsigned)(p[0] & 0x0F) << 12) |
              ((unsigned)(p[1] & 0x3F) << 6) | (unsigned)(p[2] & 0x3F);
        return 3;
    }
    if ((p[0] & 0xF8) == 0xF0 && (p[1] & 0xC0) == 0x80 &&
        (p[2] & 0xC0) == 0x80 && (p[3] & 0xC0) == 0x80) {
        *cp = ((unsigned)(p[0] & 0x07) << 18) |
              ((unsigned)(p[1] & 0x3F) << 12) |
              ((unsigned)(p[2] & 0x3F) << 6) | (unsigned)(p[3] & 0x3F);
        return 4;
    }
    *cp = p[0];
    return 1;
}

static int codepoint_width(unsigned cp) {
    if (cp == 0) return 0;
    if (cp < 0x20 || cp == 0x7F) return 0;
    if (cp >= 0x0300 && cp <= 0x036F) return 0;
    if (cp >= 0x200B && cp <= 0x200F) return 0;
    if (cp >= 0xFE00 && cp <= 0xFE0F) return 0;
    if (cp >= 0x1100 && cp <= 0x115F) return 2;
    if (cp >= 0x2E80 && cp <= 0x303E) return 2;
    if (cp >= 0x3041 && cp <= 0x33FF) return 2;
    if (cp >= 0x3400 && cp <= 0x4DBF) return 2;
    if (cp >= 0x4E00 && cp <= 0x9FFF) return 2;
    if (cp >= 0xA000 && cp <= 0xA4CF) return 2;
    if (cp >= 0xAC00 && cp <= 0xD7A3) return 2;
    if (cp >= 0xF900 && cp <= 0xFAFF) return 2;
    if (cp >= 0xFE30 && cp <= 0xFE4F) return 2;
    if (cp >= 0xFF00 && cp <= 0xFF60) return 2;
    if (cp >= 0xFFE0 && cp <= 0xFFE6) return 2;
    if (cp >= 0x1F300 && cp <= 0x1FAFF) return 2;
    if (cp >= 0x20000 && cp <= 0x3FFFD) return 2;
    return 1;
}

static int text_width(const char *s) {
    int width = 0;
    while (*s) {
        unsigned cp;
        int n = utf8_decode(s, &cp);
        width += codepoint_width(cp);
        s += n;
    }
    return width;
}

/*
 * 打印一段文本，最多占 width 列，不足处补空格。
 * pad 为 false 时不补空格，用于行尾。
 */
static void print_cell(const char *s, int width, const char *style, bool color,
                       bool plain, bool pad) {
    if (width <= 0) return;
    if (color && !plain && style && *style) fputs(style, stdout);
    int used = 0;
    const char *p = s;
    while (*p) {
        unsigned cp;
        int n = utf8_decode(p, &cp);
        int w = codepoint_width(cp);
        if (used + w > width) break;
        fwrite(p, 1, (size_t)n, stdout);
        used += w;
        p += n;
    }
    if (pad && used < width) {
        for (int i = used; i < width; i++) putchar(' ');
    }
    if (color && !plain && style && *style) fputs(COLOR_RESET, stdout);
}

/* ------------------------------------------------------------------ */
/* 示例与输出                                                          */
/* ------------------------------------------------------------------ */

static int example_cmp(const void *a, const void *b) {
    const Example *x = a;
    const Example *y = b;
    return strcmp(x->name, y->name);
}

static void load_examples(App *app, const char *dir) {
    for (int i = 0; i < app->count; i++) {
        free(app->examples[i].name);
        free(app->examples[i].path);
        lines_free(&app->examples[i].source);
    }
    app->count = 0;
    app->current = 0;
    app->source_scroll = 0;

    DIR *d = opendir(dir);
    if (!d) {
        snprintf(app->status, sizeof(app->status), "无法打开示例目录：%s", dir);
        return;
    }
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && app->count < MAX_EXAMPLES) {
        if (ent->d_name[0] == '.') continue;
        if (!has_suffix(ent->d_name, ".dune")) continue;
        char path[MAX_PATH_LEN];
        snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
        char *text = read_text_file(path);
        if (!text) continue;
        Example *e = &app->examples[app->count];
        e->name = xstrdup(ent->d_name);
        e->path = xstrdup(path);
        lines_split(&e->source, text);
        free(text);
        app->count++;
    }
    closedir(d);
    if (app->count > 1)
        qsort(app->examples, (size_t)app->count, sizeof(Example), example_cmp);
}

static void free_app(App *app) {
    for (int i = 0; i < app->count; i++) {
        free(app->examples[i].name);
        free(app->examples[i].path);
        lines_free(&app->examples[i].source);
    }
    lines_free(&app->output);
}

static const char *display_name(const char *name) {
    if (name[0] >= '0' && name[0] <= '9' && name[1] >= '0' && name[1] <= '9' &&
        name[2] == '-')
        return name + 3;
    return name;
}

static const char *current_name(App *app) {
    if (app->count == 0) return "（无示例）";
    return app->examples[app->current].name;
}

static int body_rows(App *app) {
    int rows = app->height - 6;
    return rows > 1 ? rows : 1;
}

static void set_default_status(App *app) {
    snprintf(app->status, sizeof(app->status),
             "就绪 · 示例 %d/%d · %s · 源码 %d 行 · %d×%d",
             app->count ? app->current + 1 : 0,
             app->count, current_name(app),
             app->count ? app->examples[app->current].source.count : 0,
             app->width, app->height);
}

static const char *resolve_interpreter(const char *wanted) {
    static const char *candidates[] = {
        "../解释器/dune", "解释器/dune", "./dune", "../dune", "dune",
    };
    static char fallback[MAX_PATH_LEN];
    if (wanted && *wanted && is_executable(wanted)) return wanted;
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        if (is_executable(candidates[i])) return candidates[i];
    }
    if (wanted && *wanted) {
        snprintf(fallback, sizeof(fallback), "%s", wanted);
        return fallback;
    }
    return candidates[0];
}

static void run_current(App *app) {
    lines_free(&app->output);
    if (app->count == 0) {
        snprintf(app->status, sizeof(app->status), "没有可运行的示例");
        return;
    }
    if (!app->interpreter || !is_executable(app->interpreter)) {
        snprintf(app->status, sizeof(app->status),
                 "找不到解释器；请用 --interpreter 指定路径");
        return;
    }

    char tmpl[] = "/tmp/dune-browse-XXXXXX";
    int fd = mkstemp(tmpl);
    if (fd < 0) {
        snprintf(app->status, sizeof(app->status), "无法创建临时文件：%s",
                 strerror(errno));
        return;
    }
    Example *e = &app->examples[app->current];
    char *source = NULL;
    size_t source_len = 0;
    {
        FILE *f = fopen(e->path, "rb");
        if (!f) {
            close(fd);
            unlink(tmpl);
            snprintf(app->status, sizeof(app->status), "无法读取：%s",
                     e->path);
            return;
        }
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (n < 0) n = 0;
        source = xmalloc((size_t)n + 1);
        source_len = fread(source, 1, (size_t)n, f);
        source[source_len] = '\0';
        fclose(f);
    }
    size_t written = 0;
    while (written < source_len) {
        ssize_t n = write(fd, source + written, source_len - written);
        if (n <= 0) break;
        written += (size_t)n;
    }
    free(source);
    close(fd);
    if (written != source_len) {
        unlink(tmpl);
        snprintf(app->status, sizeof(app->status), "无法写入临时文件");
        return;
    }

    int pipefd[2];
    if (pipe(pipefd) != 0) {
        unlink(tmpl);
        snprintf(app->status, sizeof(app->status), "无法创建管道：%s",
                 strerror(errno));
        return;
    }

    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);

    pid_t pid = fork();
    if (pid == 0) {
        close(pipefd[0]);
        dup2(pipefd[1], STDOUT_FILENO);
        dup2(pipefd[1], STDERR_FILENO);
        close(pipefd[1]);
        alarm(RUN_TIMEOUT_SECONDS);
        execl(app->interpreter, app->interpreter, "run", tmpl, (char *)NULL);
        fprintf(stderr, "无法启动解释器：%s\n", strerror(errno));
        _exit(127);
    }
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        unlink(tmpl);
        snprintf(app->status, sizeof(app->status), "无法启动解释器：%s",
                 strerror(errno));
        return;
    }

    close(pipefd[1]);
    size_t cap = 8192;
    size_t len = 0;
    char *data = xmalloc(cap);
    ssize_t n;
    while ((n = read(pipefd[0], data + len, cap - len - 1)) > 0) {
        len += (size_t)n;
        if (len + 1 >= MAX_OUTPUT_BYTES) break;
        if (len + 1024 >= cap) {
            cap *= 2;
            if (cap > MAX_OUTPUT_BYTES) cap = MAX_OUTPUT_BYTES;
            char *grown = realloc(data, cap);
            if (!grown) break;
            data = grown;
        }
    }
    close(pipefd[0]);
    data[len] = '\0';

    int status = 0;
    waitpid(pid, &status, 0);
    unlink(tmpl);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long ms = (t1.tv_sec - t0.tv_sec) * 1000 +
              (t1.tv_nsec - t0.tv_nsec) / 1000000;

    lines_split(&app->output, data);
    free(data);

    if (WIFEXITED(status)) {
        int code = WEXITSTATUS(status);
        if (code == 0 || code == 1) {
            snprintf(app->status, sizeof(app->status),
                     "运行 %s · 退出码 %d · %ld ms · %d 行输出", e->name, code,
                     ms, app->output.count);
        } else {
            snprintf(app->status, sizeof(app->status),
                     "运行失败 · 退出码 %d · 检查解释器路径", code);
        }
    } else if (WIFSIGNALED(status)) {
        if (WTERMSIG(status) == SIGALRM) {
            snprintf(app->status, sizeof(app->status),
                     "运行超过 %d 秒，已停止", RUN_TIMEOUT_SECONDS);
        } else {
            snprintf(app->status, sizeof(app->status), "解释器被信号 %d 终止",
                     WTERMSIG(status));
        }
    }
}

/* ------------------------------------------------------------------ */
/* 绘制                                                                */
/* ------------------------------------------------------------------ */

static const char *HELP_LINES[] = {
    "命令",
    "  运行              执行当前示例",
    "  下一个 / 上一个    切换示例",
    "  示例 N            跳到第 N 个示例",
    "  翻页 / 翻页 上     上下滚动源码",
    "  清空              清空输出",
    "  重新载入          重新读取示例目录",
    "  帮助              显示或关闭这页说明",
    "  退出              离开浏览器（Ctrl-C 也可以）",
    "",
    "语言速览",
    "  说 \"你好，沙丘。\"",
    "  设 总数 为 0",
    "  重复 5 次 作为 i",
    "      设 总数 为 总数 加 i",
    "  如果 总数 大于 10",
    "      说 \"很多\"",
    "  否则",
    "      说 \"不多\"",
    "",
    "  定义 问候 接收 名字",
    "      给出 \"你好，\" 加 名字",
    "",
    "缩进每层四个空格。运算符是中文词：加、减、乘、除以、取余、",
    "大于、小于、至少、至多、是、不是、且、或、非。",
};

static void draw_title(App *app, bool color, bool plain) {
    char left[64];
    char right[64];
    snprintf(left, sizeof(left), " 沙丘语言浏览器 · DUNE 1.0");
    snprintf(right, sizeof(right), "示例 %d/%d ",
             app->count ? app->current + 1 : 0, app->count);
    int rw = text_width(right);
    int lw = app->width - rw;
    if (lw < 0) lw = 0;
    if (color && !plain) {
        fputs(COLOR_REVERSE, stdout);
        fputs(COLOR_BOLD, stdout);
    }
    print_cell(left, lw, "", color, plain, true);
    print_cell(right, rw, "", color, plain, false);
    if (color && !plain) fputs(COLOR_RESET, stdout);
    if (color && !plain) fputs("\x1b[K", stdout);
    putchar('\n');
}

static void draw_columns(int left_w, int mid_w, int right_w,
                         const char *a, const char *b, const char *c,
                         bool color, bool plain) {
    print_cell(a, left_w, COLOR_BOLD, color, plain, true);
    fputs(" │ ", stdout);
    print_cell(b, mid_w, COLOR_BOLD, color, plain, true);
    fputs(" │ ", stdout);
    print_cell(c, right_w, COLOR_BOLD, color, plain, false);
    if (color && !plain) fputs("\x1b[K", stdout);
    putchar('\n');
}

static void draw_body(App *app, int left_w, int mid_w, int right_w,
                      bool color, bool plain) {
    int rows = body_rows(app);

    if (app->show_help) {
        int nhelp = (int)(sizeof(HELP_LINES) / sizeof(HELP_LINES[0]));
        for (int i = 0; i < rows; i++) {
            if (i < nhelp) {
                print_cell(HELP_LINES[i], app->width, "", color, plain, false);
            } else {
                print_cell("", app->width, "", color, plain, false);
            }
            if (color && !plain) fputs("\x1b[K", stdout);
            putchar('\n');
        }
        return;
    }

    for (int row = 0; row < rows; row++) {
        /* 左列：示例目录 */
        if (row < app->count) {
            char item[256];
            snprintf(item, sizeof(item), "%02d %s", row + 1,
                     display_name(app->examples[row].name));
            if (row == app->current)
                print_cell(item, left_w, COLOR_REVERSE, color, plain, true);
            else
                print_cell(item, left_w, "", color, plain, true);
        } else {
            print_cell("", left_w, "", color, plain, true);
        }

        fputs(" │ ", stdout);

        /* 中列：源码 */
        Example *e = app->count ? &app->examples[app->current] : NULL;
        int sidx = app->source_scroll + row;
        if (e && sidx < e->source.count) {
            char line[4096];
            snprintf(line, sizeof(line), "%4d %s", sidx + 1,
                     e->source.items[sidx]);
            print_cell(line, mid_w, "", color, plain, true);
        } else if (e && e->source.count == 0) {
            print_cell("（空文件）", mid_w, COLOR_DIM, color, plain, true);
        } else {
            print_cell("", mid_w, "", color, plain, true);
        }

        fputs(" │ ", stdout);

        /* 右列：输出 */
        int out_count = app->output.count;
        int show = rows < out_count ? rows : out_count;
        int offset = out_count - show;
        int oidx = offset + row;
        if (row < show && app->output.items[oidx]) {
            const char *line = app->output.items[oidx];
            const char *style = "";
            if (strncmp(line, "Dune 错误", strlen("Dune 错误")) == 0)
                style = COLOR_ERROR;
            print_cell(line, right_w, style, color, plain, false);
        } else if (out_count == 0 && row == 0) {
            print_cell("（尚未运行）", right_w, COLOR_DIM, color, plain, false);
        } else {
            print_cell("", right_w, "", color, plain, false);
        }
        if (color && !plain) fputs("\x1b[K", stdout);
        putchar('\n');
    }
}

static void draw(App *app, bool color, bool plain) {
    int w = app->width;
    if (!plain) fputs("\x1b[H", stdout);

    draw_title(app, color, plain);

    if (color && !plain) fputs(COLOR_DIM, stdout);
    for (int i = 0; i < w; i++) fputs("─", stdout);
    if (color && !plain) fputs(COLOR_RESET, stdout);
    if (color && !plain) fputs("\x1b[K", stdout);
    putchar('\n');

    int left_w = 22;
    int right_w = 32;
    if (w < 96) {
        left_w = 22;
        right_w = 28;
    }
    if (w < 88) {
        left_w = 18;
        right_w = 24;
    }
    if (w < 78) {
        left_w = 16;
        right_w = 20;
    }
    int mid_w = w - 7 - left_w - right_w;
    if (mid_w < 8) {
        mid_w = 8;
        left_w = 10;
        right_w = 12;
    }

    if (app->show_help) {
        print_cell(" 帮助 · 命令与语言速览", w, COLOR_BOLD, color, plain, true);
        if (color && !plain) fputs("\x1b[K", stdout);
        putchar('\n');
    } else {
        draw_columns(left_w, mid_w, right_w, "示例", "源码", "输出", color,
                     plain);
    }

    draw_body(app, left_w, mid_w, right_w, color, plain);

    if (color && !plain) fputs(COLOR_DIM, stdout);
    for (int i = 0; i < w; i++) fputs("─", stdout);
    if (color && !plain) fputs(COLOR_RESET, stdout);
    if (color && !plain) fputs("\x1b[K", stdout);
    putchar('\n');

    print_cell(app->status, w, COLOR_DIM, color, plain, true);
    if (color && !plain) fputs("\x1b[K", stdout);
    putchar('\n');

    if (plain) {
        print_cell("命令 › （输入 运行 / 下一个 / 帮助 / 退出）", w, "", color,
                   plain, false);
        putchar('\n');
    } else {
        print_cell("命令 › ", w, COLOR_ACCENT, color, plain, false);
        fflush(stdout);
    }
}

/* ------------------------------------------------------------------ */
/* 交互                                                                */
/* ------------------------------------------------------------------ */

static void show_help(App *app, bool color, bool plain) {
    app->show_help = !app->show_help;
    if (app->show_help)
        snprintf(app->status, sizeof(app->status),
                 "帮助 · 再输入 帮助 返回工作台");
    else
        set_default_status(app);
    draw(app, color, plain);
}

static void switch_example(App *app, int next, bool color, bool plain) {
    if (app->count == 0) return;
    app->current = (app->current + next + app->count) % app->count;
    app->source_scroll = 0;
    lines_free(&app->output);
    set_default_status(app);
    draw(app, color, plain);
}

static void jump_example(App *app, int number, bool color, bool plain) {
    if (number < 1 || number > app->count) {
        snprintf(app->status, sizeof(app->status), "没有第 %d 个示例", number);
        draw(app, color, plain);
        return;
    }
    app->current = number - 1;
    app->source_scroll = 0;
    lines_free(&app->output);
    set_default_status(app);
    draw(app, color, plain);
}

static void scroll_source(App *app, int delta, bool color, bool plain) {
    if (app->count == 0) return;
    int total = app->examples[app->current].source.count;
    int rows = body_rows(app);
    int max_scroll = total > rows ? total - rows : 0;
    app->source_scroll += delta * rows;
    if (app->source_scroll > max_scroll) app->source_scroll = max_scroll;
    if (app->source_scroll < 0) app->source_scroll = 0;
    set_default_status(app);
    draw(app, color, plain);
}

static void clear_output(App *app, bool color, bool plain) {
    lines_free(&app->output);
    snprintf(app->status, sizeof(app->status), "输出已清空");
    draw(app, color, plain);
}

static void detect_terminal_size(App *app, bool width_set, bool height_set) {
    int columns = 0;
    int rows = 0;
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0) {
        columns = ws.ws_col;
        rows = ws.ws_row;
    }
    if (columns <= 0) {
        const char *value = getenv("COLUMNS");
        if (value && *value) columns = atoi(value);
    }
    if (rows <= 0) {
        const char *value = getenv("LINES");
        if (value && *value) rows = atoi(value);
    }
    if (!width_set && columns > 0) app->width = columns;
    if (!height_set && rows > 0) app->height = rows - 1;
}

static void finish(App *app) {
    free_app(app);
}

int main(int argc, char **argv) {
    App app;
    memset(&app, 0, sizeof(app));
    app.width = 100;
    app.height = 30;
    app.interpreter = "../解释器/dune";
    const char *interp_arg = NULL;
    const char *examples_dir = NULL;
    bool dump = false;
    bool no_color = false;
    bool width_set = false;
    bool height_set = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dump") == 0) {
            dump = true;
        } else if (strcmp(argv[i], "--no-color") == 0) {
            no_color = true;
        } else if (strcmp(argv[i], "--width") == 0 && i + 1 < argc) {
            app.width = atoi(argv[++i]);
            width_set = true;
        } else if (strcmp(argv[i], "--height") == 0 && i + 1 < argc) {
            app.height = atoi(argv[++i]);
            height_set = true;
        } else if (strcmp(argv[i], "--examples") == 0 && i + 1 < argc) {
            examples_dir = argv[++i];
        } else if (strcmp(argv[i], "--interpreter") == 0 && i + 1 < argc) {
            interp_arg = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0 ||
                   strcmp(argv[i], "-h") == 0) {
            puts("沙丘语言浏览器 —— 纯 C 终端界面");
            puts("");
            puts("用法：dune-browse [选项]");
            puts("");
            puts("  --examples <目录>     示例目录，默认自动查找 示例/");
            puts("  --interpreter <文件>  解释器路径，默认 ../解释器/dune");
            puts("  --width <列>          终端宽度，默认使用窗口宽度");
            puts("  --height <行>         终端高度，默认使用窗口高度减一");
            puts("  --dump                输出一帧纯文本后退出");
            puts("  --no-color            不使用 ANSI 颜色");
            return 0;
        } else {
            fprintf(stderr, "未知选项：%s\n", argv[i]);
            return 2;
        }
    }

    bool tty = isatty(STDOUT_FILENO) && isatty(STDIN_FILENO);
    if (tty) detect_terminal_size(&app, width_set, height_set);

    if (app.width < 60) app.width = 60;
    if (app.width > 200) app.width = 200;
    if (app.height < 18) app.height = 18;
    if (app.height > 60) app.height = 60;

    const char *env_interp = getenv("DUNE_INTERPRETER");
    if (!interp_arg && env_interp && *env_interp) interp_arg = env_interp;
    app.interpreter = resolve_interpreter(interp_arg);

    if (!examples_dir) {
        static const char *candidates[] = {
            "示例", "examples", "../示例", "../examples", "../../示例",
        };
        for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]);
             i++) {
            if (is_directory(candidates[i])) {
                examples_dir = candidates[i];
                break;
            }
        }
    }
    load_examples(&app, examples_dir ? examples_dir : "示例");
    if (app.count == 0) {
        snprintf(app.status, sizeof(app.status),
                 "没有找到 .dune 示例；请检查 --examples 目录");
    } else {
        set_default_status(&app);
    }

    bool color = tty && !no_color && !dump;
    bool screen_plain = dump || !tty;

    if (dump) {
        draw(&app, false, true);
        finish(&app);
        return 0;
    }

    if (tty) {
        fputs("\x1b[?1049h\x1b[?25l\x1b[2J", stdout);
    }
    draw(&app, color, screen_plain);

    char line[1024];
    for (;;) {
        if (!fgets(line, sizeof(line), stdin)) break;
        size_t n = strlen(line);
        if (n > 0 && line[n - 1] == '\n') line[--n] = '\0';
        if (n > 0 && line[n - 1] == '\r') line[--n] = '\0';
        while (n > 0 && (line[n - 1] == ' ' || line[n - 1] == '\t'))
            line[--n] = '\0';
        char *start = line;
        while (*start == ' ' || *start == '\t') start++;

        if (*start == '\0') {
            draw(&app, color, screen_plain);
            continue;
        }

        char *save = NULL;
        char *cmd = strtok_r(start, " \t", &save);
        char *arg = strtok_r(NULL, " \t", &save);
        if (!cmd) {
            draw(&app, color, screen_plain);
            continue;
        }
        if (*cmd == ':') cmd++;

        if (strcmp(cmd, "退出") == 0 || strcmp(cmd, "quit") == 0 ||
            strcmp(cmd, "q") == 0 || strcmp(cmd, "exit") == 0) {
            break;
        }
        if (strcmp(cmd, "运行") == 0 || strcmp(cmd, "run") == 0 ||
            strcmp(cmd, "r") == 0) {
            run_current(&app);
            draw(&app, color, screen_plain);
            continue;
        }
        if (strcmp(cmd, "下一个") == 0 || strcmp(cmd, "下") == 0 ||
            strcmp(cmd, "next") == 0 || strcmp(cmd, "n") == 0) {
            switch_example(&app, 1, color, screen_plain);
            continue;
        }
        if (strcmp(cmd, "上一个") == 0 || strcmp(cmd, "上") == 0 ||
            strcmp(cmd, "prev") == 0 || strcmp(cmd, "p") == 0) {
            switch_example(&app, -1, color, screen_plain);
            continue;
        }
        if (strcmp(cmd, "示例") == 0) {
            if (!arg) {
                snprintf(app.status, sizeof(app.status), "用法：示例 N");
                draw(&app, color, screen_plain);
            } else {
                jump_example(&app, atoi(arg), color, screen_plain);
            }
            continue;
        }
        if (strcmp(cmd, "翻页") == 0) {
            int delta = 1;
            if (arg && (strcmp(arg, "上") == 0 || strcmp(arg, "up") == 0))
                delta = -1;
            scroll_source(&app, delta, color, screen_plain);
            continue;
        }
        if (strcmp(cmd, "清空") == 0 || strcmp(cmd, "clear") == 0) {
            clear_output(&app, color, screen_plain);
            continue;
        }
        if (strcmp(cmd, "帮助") == 0 || strcmp(cmd, "help") == 0 ||
            strcmp(cmd, "h") == 0 || strcmp(cmd, "?") == 0) {
            show_help(&app, color, screen_plain);
            continue;
        }
        if (strcmp(cmd, "重新载入") == 0 || strcmp(cmd, "reload") == 0) {
            char keep[256];
            snprintf(keep, sizeof(keep), "%s", current_name(&app));
            load_examples(&app, examples_dir ? examples_dir : "示例");
            for (int i = 0; i < app.count; i++) {
                if (strcmp(app.examples[i].name, keep) == 0) {
                    app.current = i;
                    break;
                }
            }
            lines_free(&app.output);
            snprintf(app.status, sizeof(app.status), "已重新载入 %d 个示例",
                     app.count);
            draw(&app, color, screen_plain);
            continue;
        }

        snprintf(app.status, sizeof(app.status), "未知命令“%s”", cmd);
        draw(&app, color, screen_plain);
    }

    if (tty) fputs("\x1b[?25h\x1b[?1049l", stdout);
    finish(&app);
    return 0;
}
