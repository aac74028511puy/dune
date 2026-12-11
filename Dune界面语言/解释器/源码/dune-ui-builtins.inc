/*
 * Dune 界面语言内建函数（由 dune.c 在 DUNE_WITH_UI 下包含）
 *
 * 这一层只做参数检查与类型转换，真正的绘制在 dune-ui.c / dune-render.c。
 * 每个函数都同时提供英文规范名与中文别名，例如 rect / 矩形。
 */

typedef struct {
    const char *name;
    const char *alias;
    int min_args;
    int max_args;
} UiBuiltinDef;

static const UiBuiltinDef kUiBuiltins[] = {
    {"open_window", "开窗", 3, 3},
    {"close_window", "关窗", 0, 0},
    {"begin_frame", "开帧", 0, 0},
    {"end_frame", "结束帧", 0, 0},
    {"set_title", "设标题", 1, 1},
    {"navigate", "跳转", 1, 1},
    {"open_url", "打开链接", 1, 1},
    {"frame_width", "画面宽", 0, 0},
    {"frame_height", "画面高", 0, 0},
    {"mouse_x", "鼠标X", 0, 0},
    {"mouse_y", "鼠标Y", 0, 0},
    {"mouse_down", "按下", 0, 0},
    {"mouse_pressed", "刚按下", 0, 0},
    {"mouse_released", "刚松开", 0, 0},
    {"wheel", "滚轮", 0, 0},
    {"key", "按键", 0, 0},
    {"mod_shift", "Shift键", 0, 0},
    {"mod_ctrl", "Ctrl键", 0, 0},
    {"mod_alt", "Alt键", 0, 0},
    {"mod_cmd", "Cmd键", 0, 0},
    {"frame_count", "帧号", 0, 0},
    {"frame_time", "帧时", 0, 0},
    {"now", "时间", 0, 0},
    {"wait", "等待", 1, 1},
    {"hover", "悬停", 4, 4},
    {"clicked", "点击", 4, 4},
    {"pressed_inside", "按中", 4, 4},
    {"clear", "清屏", 1, 4},
    {"rect", "矩形", 5, 6},
    {"round_rect", "圆角", 6, 7},
    {"stroke_rect", "描边", 7, 8},
    {"circle", "圆", 4, 5},
    {"ring", "圆环", 5, 6},
    {"line", "线", 6, 7},
    {"arc", "弧", 7, 8},
    {"gradient", "渐变", 6, 8},
    {"gradient_round", "圆角渐变", 7, 9},
    {"shadow", "阴影", 6, 8},
    {"polygon", "多边形", 2, 3},
    {"polyline", "折线", 3, 4},
    {"clip", "裁剪", 4, 4},
    {"unclip", "取消裁剪", 0, 0},
    {"text", "文字", 5, 7},
    {"text_width", "文字宽", 2, 3},
    {"text_height", "文字高", 1, 1},
    {"paragraph", "段落", 7, 9},
    {"paragraph_height", "段落高", 4, 5},
    {"image", "图片", 5, 6},
    {"image_size", "图片尺寸", 1, 1},
    {"icon", "图标", 5, 6},
    {"icon_known", "有图标", 1, 1},
    {"rgb", "色", 3, 3},
    {"mix", "混色", 3, 3},
    {"lighten", "提亮", 2, 2},
    {"darken", "压暗", 2, 2},
    {"log", "记录", 1, 1},
};

static bool ui_builtin_nullary(const char *name) {
    for (size_t i = 0; i < sizeof(kUiBuiltins) / sizeof(kUiBuiltins[0]); i++) {
        if (strcmp(kUiBuiltins[i].name, name) == 0)
            return kUiBuiltins[i].max_args == 0;
    }
    return false;
}

static void ui_need_args(Interp *ip, const char *name, int nargs, int lo,
                         int hi, int line) {
    if (nargs < lo || nargs > hi) {
        if (lo == hi)
            fail_at(&ip->err, line, "“%s”需要 %d 个参数，却收到 %d 个", name,
                    lo, nargs);
        fail_at(&ip->err, line, "“%s”需要 %d 到 %d 个参数，却收到 %d 个", name,
                lo, hi, nargs);
    }
}

static uint32_t ui_named_color(const char *name, bool *found) {
    static const struct {
        const char *name;
        uint32_t rgb;
    } kColors[] = {
        {"ink", 0x0E0F13},     {"night", 0x111218},  {"ash", 0x1A1C24},
        {"slate", 0x2A2D39},   {"line", 0x2E3140},   {"muted", 0x6F7484},
        {"silver", 0x9AA0AE},  {"cream", 0xF2EDE2},  {"sand", 0xE8C37A},
        {"gold", 0xD9A441},    {"amber", 0xE8B54A},  {"white", 0xFFFFFF},
        {"black", 0x000000},   {"red", 0xE4572E},    {"orange", 0xF2A65A},
        {"green", 0x5FB49C},   {"blue", 0x5B8DEF},   {"purple", 0xA78BFA},
        {"pink", 0xE879A6},    {"danger", 0xE4572E}, {"success", 0x5FB49C},
        {"warning", 0xE8B54A},
    };
    *found = false;
    for (size_t i = 0; i < sizeof(kColors) / sizeof(kColors[0]); i++) {
        if (cstr_equal_ci(kColors[i].name, name)) {
            *found = true;
            return kColors[i].rgb;
        }
    }
    return 0;
}

static uint32_t ui_color_value(Interp *ip, const char *name, Value v,
                               int line) {
    if (v.type == V_NUM) {
        double n = v.u.number;
        if (!isfinite(n)) fail_at(&ip->err, line, "“%s”的颜色不是有限数字", name);
        long long iv = (long long)n;
        return (uint32_t)(iv & 0xFFFFFF);
    }
    if (v.type == V_LIST) {
        if (v.u.list->len < 3)
            fail_at(&ip->err, line, "“%s”的颜色列表需要三个 0..255 数字", name);
        int rgb[3];
        for (int i = 0; i < 3; i++) {
            Value c = v.u.list->items[i];
            if (c.type != V_NUM)
                fail_at(&ip->err, line, "“%s”的颜色分量必须是数字", name);
            int x = (int)lround(c.u.number);
            if (x < 0) x = 0;
            if (x > 255) x = 255;
            rgb[i] = x;
        }
        return DC_RGB(rgb[0], rgb[1], rgb[2]);
    }
    if (v.type == V_TEXT) {
        const char *s = v.u.text->data;
        bool found = false;
        uint32_t named = ui_named_color(s, &found);
        if (found) return named;
        if (s[0] == '#') s++;
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
        char *end = NULL;
        unsigned long n = strtoul(s, &end, 16);
        if (!end || *end != '\0' || end == s)
            fail_at(&ip->err, line, "“%s”无法识别颜色“%s”", name,
                    v.u.text->data);
        return (uint32_t)(n & 0xFFFFFF);
    }
    fail_at(&ip->err, line, "“%s”需要颜色（数字、色名或 [r,g,b]），而不是%s",
            name, type_name(v));
}

static double ui_num_arg(Interp *ip, const char *name, Value *args, int nargs,
                         int idx, int line) {
    (void)nargs;
    return expect_number(ip, name, args[idx], line);
}

static long long ui_int_arg(Interp *ip, const char *name, Value *args,
                            int nargs, int idx, int line) {
    (void)nargs;
    return whole_number(ip, name, args[idx], line);
}

static Str *ui_text_arg(Interp *ip, const char *name, Value *args, int nargs,
                        int idx, int line) {
    return expect_text_arg(ip, name, args, nargs, idx, line);
}

static float ui_alpha_opt(Interp *ip, const char *name, Value *args, int nargs,
                          int idx, int line) {
    if (idx >= nargs) return 1.0f;
    double a = expect_number(ip, name, args[idx], line);
    if (a < 0) a = 0;
    if (a > 1) a = 1;
    return (float)a;
}

static bool ui_bool_arg(Interp *ip, const char *name, Value *args, int nargs,
                        int idx, int line) {
    (void)ip;
    (void)name;
    (void)line;
    if (idx >= nargs) return false;
    return value_truthy(args[idx]);
}

static float *ui_points_arg(Interp *ip, const char *name, Value v, int line,
                            int *count) {
    *count = 0;
    if (v.type != V_LIST) return NULL;
    int n = (int)v.u.list->len;
    if (n == 0) return NULL;
    bool flat = true;
    for (int i = 0; i < n; i++) {
        if (v.u.list->items[i].type != V_NUM) {
            flat = false;
            break;
        }
    }
    if (flat) {
        if (n % 2 != 0)
            fail_at(&ip->err, line, "“%s”的坐标数字必须成对出现", name);
        float *pts = (float *)xmalloc((size_t)n * sizeof(float));
        for (int i = 0; i < n; i++)
            pts[i] = (float)v.u.list->items[i].u.number;
        *count = n / 2;
        return pts;
    }
    float *pts = (float *)xmalloc((size_t)n * 2 * sizeof(float));
    for (int i = 0; i < n; i++) {
        Value item = v.u.list->items[i];
        if (item.type != V_LIST || item.u.list->len < 2 ||
            item.u.list->items[0].type != V_NUM ||
            item.u.list->items[1].type != V_NUM) {
            free(pts);
            fail_at(&ip->err, line,
                    "“%s”需要 [[x,y], ...] 或扁平数字列表", name);
        }
        pts[i * 2] = (float)item.u.list->items[0].u.number;
        pts[i * 2 + 1] = (float)item.u.list->items[1].u.number;
    }
    *count = n;
    return pts;
}

static Value ui_builtin_call(Interp *ip, const char *name, Value *args,
                             int nargs, int line, bool *handled) {
    bool known = false;
    for (size_t i = 0; i < sizeof(kUiBuiltins) / sizeof(kUiBuiltins[0]); i++) {
        if (strcmp(kUiBuiltins[i].name, name) == 0) {
            known = true;
            ui_need_args(ip, name, nargs, kUiBuiltins[i].min_args,
                         kUiBuiltins[i].max_args, line);
            break;
        }
    }
    if (!known) {
        *handled = false;
        return v_nil();
    }
    *handled = true;
    if (!dui_ready()) {
        fail_at(&ip->err, line, "“%s”需要界面运行时（dune-ui 或 dune-browse）",
                name);
    }
    if (strcmp(name, "open_window") == 0) {
        Str *title = ui_text_arg(ip, name, args, nargs, 0, line);
        long long w = ui_int_arg(ip, name, args, nargs, 1, line);
        long long h = ui_int_arg(ip, name, args, nargs, 2, line);
        return v_bool(dui_open_window(title->data, (int)w, (int)h));
    }
    if (strcmp(name, "close_window") == 0) {
        dui_close_window();
        return v_nil();
    }
    if (strcmp(name, "begin_frame") == 0) {
        return v_bool(dui_begin_frame());
    }
    if (strcmp(name, "end_frame") == 0) {
        dui_end_frame();
        return v_nil();
    }
    if (strcmp(name, "set_title") == 0) {
        Str *title = ui_text_arg(ip, name, args, nargs, 0, line);
        dui_set_title(title->data);
        return v_nil();
    }
    if (strcmp(name, "navigate") == 0) {
        Str *path = ui_text_arg(ip, name, args, nargs, 0, line);
        dui_navigate(path->data);
        return v_nil();
    }
    if (strcmp(name, "open_url") == 0) {
        Str *url = ui_text_arg(ip, name, args, nargs, 0, line);
        dui_open_url(url->data);
        return v_nil();
    }
    if (strcmp(name, "frame_width") == 0) return v_num(dui_width());
    if (strcmp(name, "frame_height") == 0) return v_num(dui_height());
    if (strcmp(name, "mouse_x") == 0) return v_num(dui_mouse_x());
    if (strcmp(name, "mouse_y") == 0) return v_num(dui_mouse_y());
    if (strcmp(name, "mouse_down") == 0) return v_bool(dui_mouse_down());
    if (strcmp(name, "mouse_pressed") == 0) return v_bool(dui_mouse_pressed());
    if (strcmp(name, "mouse_released") == 0)
        return v_bool(dui_mouse_released());
    if (strcmp(name, "wheel") == 0) return v_num(dui_wheel());
    if (strcmp(name, "key") == 0) return v_text_cstr(dui_key());
    if (strcmp(name, "mod_shift") == 0) return v_bool(dui_mod_shift());
    if (strcmp(name, "mod_ctrl") == 0) return v_bool(dui_mod_ctrl());
    if (strcmp(name, "mod_alt") == 0) return v_bool(dui_mod_alt());
    if (strcmp(name, "mod_cmd") == 0) return v_bool(dui_mod_cmd());
    if (strcmp(name, "frame_count") == 0) return v_num(dui_frame_count());
    if (strcmp(name, "frame_time") == 0) return v_num(dui_frame_time());
    if (strcmp(name, "now") == 0) return v_num(dui_time());
    if (strcmp(name, "wait") == 0) {
        long long ms = ui_int_arg(ip, name, args, nargs, 0, line);
        dui_wait((int)ms);
        return v_nil();
    }
    if (strcmp(name, "hover") == 0 || strcmp(name, "clicked") == 0 ||
        strcmp(name, "pressed_inside") == 0) {
        float x = (float)ui_num_arg(ip, name, args, nargs, 0, line);
        float y = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float w = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float h = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        if (strcmp(name, "hover") == 0) return v_bool(dui_hover(x, y, w, h));
        if (strcmp(name, "clicked") == 0)
            return v_bool(dui_clicked(x, y, w, h));
        return v_bool(dui_pressed(x, y, w, h));
    }
    if (strcmp(name, "clear") == 0) {
        if (nargs == 3) {
            int r = (int)lround(ui_num_arg(ip, name, args, nargs, 0, line));
            int g = (int)lround(ui_num_arg(ip, name, args, nargs, 1, line));
            int b = (int)lround(ui_num_arg(ip, name, args, nargs, 2, line));
            dui_clear(DC_RGB(r, g, b));
        } else if (nargs == 4) {
            int r = (int)lround(ui_num_arg(ip, name, args, nargs, 0, line));
            int g = (int)lround(ui_num_arg(ip, name, args, nargs, 1, line));
            int b = (int)lround(ui_num_arg(ip, name, args, nargs, 2, line));
            float a = ui_alpha_opt(ip, name, args, nargs, 3, line);
            dui_clear(DC_RGB(r, g, b));
            (void)a;
        } else {
            dui_clear(ui_color_value(ip, name, args[0], line));
        }
        return v_nil();
    }
    if (strcmp(name, "rect") == 0) {
        float x = (float)ui_num_arg(ip, name, args, nargs, 0, line);
        float y = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float w = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float h = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        uint32_t c = ui_color_value(ip, name, args[4], line);
        float a = ui_alpha_opt(ip, name, args, nargs, 5, line);
        dui_rect(x, y, w, h, c, a);
        return v_nil();
    }
    if (strcmp(name, "round_rect") == 0) {
        float x = (float)ui_num_arg(ip, name, args, nargs, 0, line);
        float y = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float w = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float h = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        float r = (float)ui_num_arg(ip, name, args, nargs, 4, line);
        uint32_t c = ui_color_value(ip, name, args[5], line);
        float a = ui_alpha_opt(ip, name, args, nargs, 6, line);
        dui_round_rect(x, y, w, h, r, c, a);
        return v_nil();
    }
    if (strcmp(name, "stroke_rect") == 0) {
        float x = (float)ui_num_arg(ip, name, args, nargs, 0, line);
        float y = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float w = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float h = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        float r = (float)ui_num_arg(ip, name, args, nargs, 4, line);
        float sw = (float)ui_num_arg(ip, name, args, nargs, 5, line);
        uint32_t c = ui_color_value(ip, name, args[6], line);
        float a = ui_alpha_opt(ip, name, args, nargs, 7, line);
        dui_stroke_round_rect(x, y, w, h, r, sw, c, a);
        return v_nil();
    }
    if (strcmp(name, "circle") == 0) {
        float cx = (float)ui_num_arg(ip, name, args, nargs, 0, line);
        float cy = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float r = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        uint32_t c = ui_color_value(ip, name, args[3], line);
        float a = ui_alpha_opt(ip, name, args, nargs, 4, line);
        dui_circle(cx, cy, r, c, a);
        return v_nil();
    }
    if (strcmp(name, "ring") == 0) {
        float cx = (float)ui_num_arg(ip, name, args, nargs, 0, line);
        float cy = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float r = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float w = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        uint32_t c = ui_color_value(ip, name, args[4], line);
        float a = ui_alpha_opt(ip, name, args, nargs, 5, line);
        dui_ring(cx, cy, r, w, c, a);
        return v_nil();
    }
    if (strcmp(name, "line") == 0) {
        float x1 = (float)ui_num_arg(ip, name, args, nargs, 0, line);
        float y1 = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float x2 = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float y2 = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        float w = (float)ui_num_arg(ip, name, args, nargs, 4, line);
        uint32_t c = ui_color_value(ip, name, args[5], line);
        float a = ui_alpha_opt(ip, name, args, nargs, 6, line);
        dui_line(x1, y1, x2, y2, w, c, a);
        return v_nil();
    }
    if (strcmp(name, "arc") == 0) {
        float cx = (float)ui_num_arg(ip, name, args, nargs, 0, line);
        float cy = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float r = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float s = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        float e = (float)ui_num_arg(ip, name, args, nargs, 4, line);
        float w = (float)ui_num_arg(ip, name, args, nargs, 5, line);
        uint32_t c = ui_color_value(ip, name, args[6], line);
        float a = ui_alpha_opt(ip, name, args, nargs, 7, line);
        dui_arc(cx, cy, r, s, e, w, c, a);
        return v_nil();
    }
    if (strcmp(name, "gradient") == 0) {
        float x = (float)ui_num_arg(ip, name, args, nargs, 0, line);
        float y = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float w = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float h = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        uint32_t c1 = ui_color_value(ip, name, args[4], line);
        uint32_t c2 = ui_color_value(ip, name, args[5], line);
        bool vertical = true;
        if (nargs >= 7) vertical = ui_bool_arg(ip, name, args, nargs, 6, line);
        float a = ui_alpha_opt(ip, name, args, nargs, 7, line);
        dui_gradient(x, y, w, h, c1, c2, vertical, a);
        return v_nil();
    }
    if (strcmp(name, "gradient_round") == 0) {
        float x = (float)ui_num_arg(ip, name, args, nargs, 0, line);
        float y = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float w = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float h = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        float r = (float)ui_num_arg(ip, name, args, nargs, 4, line);
        uint32_t c1 = ui_color_value(ip, name, args[5], line);
        uint32_t c2 = ui_color_value(ip, name, args[6], line);
        bool vertical = true;
        if (nargs >= 8) vertical = ui_bool_arg(ip, name, args, nargs, 7, line);
        float a = ui_alpha_opt(ip, name, args, nargs, 8, line);
        dui_gradient_round(x, y, w, h, r, c1, c2, vertical, a);
        return v_nil();
    }
    if (strcmp(name, "shadow") == 0) {
        float x = (float)ui_num_arg(ip, name, args, nargs, 0, line);
        float y = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float w = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float h = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        float r = (float)ui_num_arg(ip, name, args, nargs, 4, line);
        float blur = (float)ui_num_arg(ip, name, args, nargs, 5, line);
        uint32_t c = 0x000000;
        if (nargs >= 7) c = ui_color_value(ip, name, args[6], line);
        float a = nargs >= 8 ? ui_alpha_opt(ip, name, args, nargs, 7, line)
                             : 0.35f;
        dui_shadow(x, y, w, h, r, blur, c, a);
        return v_nil();
    }
    if (strcmp(name, "polygon") == 0 || strcmp(name, "polyline") == 0) {
        int n = 0;
        float *pts = ui_points_arg(ip, name, args[0], line, &n);
        if (!pts || n < 2) {
            free(pts);
            fail_at(&ip->err, line, "“%s”至少需要两个点", name);
        }
        if (strcmp(name, "polygon") == 0) {
            uint32_t c = ui_color_value(ip, name, args[1], line);
            float a = ui_alpha_opt(ip, name, args, nargs, 2, line);
            if (n >= 3) dui_polygon(pts, n, c, a);
        } else {
            float w = (float)ui_num_arg(ip, name, args, nargs, 1, line);
            uint32_t c = ui_color_value(ip, name, args[2], line);
            float a = ui_alpha_opt(ip, name, args, nargs, 3, line);
            dui_polyline(pts, n, w, c, a);
        }
        free(pts);
        return v_nil();
    }
    if (strcmp(name, "clip") == 0) {
        float x = (float)ui_num_arg(ip, name, args, nargs, 0, line);
        float y = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float w = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float h = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        dui_clip(x, y, w, h);
        return v_nil();
    }
    if (strcmp(name, "unclip") == 0) {
        dui_unclip();
        return v_nil();
    }
    if (strcmp(name, "text") == 0) {
        Str *s = ui_text_arg(ip, name, args, nargs, 0, line);
        float x = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float y = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float size = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        uint32_t c = ui_color_value(ip, name, args[4], line);
        float a = ui_alpha_opt(ip, name, args, nargs, 5, line);
        bool bold = nargs >= 7 && value_truthy(args[6]);
        float w = dui_text(s->data, x, y, size, c, a, bold);
        return v_num(w);
    }
    if (strcmp(name, "text_width") == 0) {
        Str *s = ui_text_arg(ip, name, args, nargs, 0, line);
        float size = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        bool bold = nargs >= 3 && value_truthy(args[2]);
        return v_num(dui_text_width(s->data, size, bold));
    }
    if (strcmp(name, "text_height") == 0) {
        float size = (float)ui_num_arg(ip, name, args, nargs, 0, line);
        return v_num(dui_text_height(size));
    }
    if (strcmp(name, "paragraph") == 0) {
        Str *s = ui_text_arg(ip, name, args, nargs, 0, line);
        float x = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float y = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float w = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        float size = (float)ui_num_arg(ip, name, args, nargs, 4, line);
        float lh = (float)ui_num_arg(ip, name, args, nargs, 5, line);
        uint32_t c = ui_color_value(ip, name, args[6], line);
        float a = ui_alpha_opt(ip, name, args, nargs, 7, line);
        bool bold = nargs >= 9 && value_truthy(args[8]);
        float h = dui_paragraph(s->data, x, y, w, size, lh, c, a, bold);
        return v_num(h);
    }
    if (strcmp(name, "paragraph_height") == 0) {
        Str *s = ui_text_arg(ip, name, args, nargs, 0, line);
        float w = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float size = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float lh = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        bool bold = nargs >= 5 && value_truthy(args[4]);
        return v_num(dui_paragraph_height(s->data, w, size, lh, bold));
    }
    if (strcmp(name, "image") == 0) {
        Str *s = ui_text_arg(ip, name, args, nargs, 0, line);
        float x = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float y = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float w = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        float h = (float)ui_num_arg(ip, name, args, nargs, 4, line);
        float a = ui_alpha_opt(ip, name, args, nargs, 5, line);
        dui_image(s->data, x, y, w, h, a);
        return v_nil();
    }
    if (strcmp(name, "image_size") == 0) {
        Str *s = ui_text_arg(ip, name, args, nargs, 0, line);
        int w = 0, h = 0;
        if (!dui_image_size(s->data, &w, &h)) return v_nil();
        List *l = list_new();
        list_push(l, v_num((double)w));
        list_push(l, v_num((double)h));
        return v_list_take(l);
    }
    if (strcmp(name, "icon") == 0) {
        Str *s = ui_text_arg(ip, name, args, nargs, 0, line);
        float x = (float)ui_num_arg(ip, name, args, nargs, 1, line);
        float y = (float)ui_num_arg(ip, name, args, nargs, 2, line);
        float size = (float)ui_num_arg(ip, name, args, nargs, 3, line);
        uint32_t c = ui_color_value(ip, name, args[4], line);
        float a = ui_alpha_opt(ip, name, args, nargs, 5, line);
        dui_icon(s->data, x, y, size, c, a);
        return v_nil();
    }
    if (strcmp(name, "icon_known") == 0) {
        Str *s = ui_text_arg(ip, name, args, nargs, 0, line);
        return v_bool(dui_icon_known(s->data));
    }
    if (strcmp(name, "rgb") == 0) {
        int r = (int)lround(ui_num_arg(ip, name, args, nargs, 0, line));
        int g = (int)lround(ui_num_arg(ip, name, args, nargs, 1, line));
        int b = (int)lround(ui_num_arg(ip, name, args, nargs, 2, line));
        return v_num((double)DC_RGB(r, g, b));
    }
    if (strcmp(name, "mix") == 0) {
        uint32_t a = ui_color_value(ip, name, args[0], line);
        uint32_t b = ui_color_value(ip, name, args[1], line);
        double t = ui_num_arg(ip, name, args, nargs, 2, line);
        return v_num((double)dc_mix(a, b, (float)t));
    }
    if (strcmp(name, "lighten") == 0) {
        uint32_t a = ui_color_value(ip, name, args[0], line);
        double t = ui_num_arg(ip, name, args, nargs, 1, line);
        return v_num((double)dc_lighten(a, (float)t));
    }
    if (strcmp(name, "darken") == 0) {
        uint32_t a = ui_color_value(ip, name, args[0], line);
        double t = ui_num_arg(ip, name, args, nargs, 1, line);
        return v_num((double)dc_darken(a, (float)t));
    }
    if (strcmp(name, "log") == 0) {
        Str *s = value_to_text(args[0]);
        fprintf(stderr, "界面 › %s\n", s->data);
        if (dui_backend() && dui_backend()->log)
            dui_backend()->log(dui_backend(), s->data);
        str_unref(s);
        return v_nil();
    }
    *handled = false;
    return v_nil();
}

static void ui_register_builtins(Env *env) {
    for (size_t i = 0; i < sizeof(kUiBuiltins) / sizeof(kUiBuiltins[0]); i++) {
        env_define(env, kUiBuiltins[i].name,
                   v_builtin(kUiBuiltins[i].name));
        if (strcmp(kUiBuiltins[i].alias, kUiBuiltins[i].name) != 0)
            env_define(env, kUiBuiltins[i].alias,
                       v_builtin(kUiBuiltins[i].name));
    }
}
