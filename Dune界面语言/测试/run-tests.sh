#!/usr/bin/env bash
# Dune 界面语言 / 渲染器 / 浏览器回归测试。无网络、无 GUI 依赖。
set -uo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
DUNE="$ROOT/Dune语言/解释器/dune"
UI="$ROOT/Dune界面语言/解释器/dune-ui"
BROWSE="$ROOT/Dune界面语言/浏览器/dune-browse-headless"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT
PASS=0
FAIL=0

ok() { PASS=$((PASS + 1)); printf '  ok   %s\n' "$1"; }
bad() { FAIL=$((FAIL + 1)); printf '  FAIL %s\n' "$1"; }
need() { if [ -x "$1" ]; then return 0; fi; echo "缺少可执行文件：$1（请先运行构建脚本）"; exit 2; }

need "$DUNE"
need "$UI"
need "$BROWSE"

echo "== 多国语言关键字 =="
for name in en es ja fr de ru load hex expr english-ui; do
    "$DUNE" run "$HERE/语言/$name.dune" > "$TMP/$name.out" 2> "$TMP/$name.err"
    code=$?
    if [ $code -ne 0 ]; then
        bad "$name（退出码 $code）"
        sed 's/^/       /' "$TMP/$name.err"
        continue
    fi
    if diff -u "$HERE/语言/$name.expected" "$TMP/$name.out" > "$TMP/$name.diff"; then
        ok "$name"
    else
        bad "$name"
        sed 's/^/       /' "$TMP/$name.diff"
    fi
done

echo "== 解释器 1.1 校对 =="

REPL_OUT="$(printf ':语言 English\ndefine twice takes n\n    give n multiplied by 2\n\nsay twice takes 21\n:退出\n' | "$DUNE" repl 2>&1)"
if printf '%s' "$REPL_OUT" | grep -q '42'; then
    ok "REPL 语言包跨行保持"
else
    bad "REPL 语言包跨行保持"
    printf '%s\n' "$REPL_OUT" | sed 's/^/       /'
fi

"$DUNE" eval '说 0x20000000000001' >/dev/null 2>"$TMP/hex.err"
HEX_CODE=$?
if [ "$HEX_CODE" -ne 0 ] && grep -q '十六进制字面量过大' "$TMP/hex.err"; then
    ok "十六进制 2^53 上限"
else
    bad "十六进制 2^53 上限"
fi

"$DUNE" eval '说 (幂 接收 10, 400) 大于 1' >/dev/null 2>"$TMP/inf.err"
INF_CODE=$?
if [ "$INF_CODE" -ne 0 ] && grep -q '无法比较非有限数字' "$TMP/inf.err"; then
    ok "非有限数比较"
else
    bad "非有限数比较"
fi

"$DUNE" eval '说 随机 接收 减 1' >/dev/null 2>"$TMP/rand.err"
RAND_CODE=$?
if [ "$RAND_CODE" -ne 0 ] && grep -q '非负的有限上界' "$TMP/rand.err"; then
    ok "随机上界校验"
else
    bad "随机上界校验"
fi

mkdir -p "$TMP/载入/子目录"
cat > "$TMP/载入/主.dune" <<'DUNE'
载入 "子目录/工具.dune"
说 双倍 接收 21
DUNE
cat > "$TMP/载入/子目录/工具.dune" <<'DUNE'
载入 "辅助.dune"
定义 双倍 接收 x
    给出 辅助 接收 x 乘 2
DUNE
cat > "$TMP/载入/子目录/辅助.dune" <<'DUNE'
定义 辅助 接收 x
    给出 x
DUNE
if "$DUNE" run "$TMP/载入/主.dune" 2>"$TMP/load.err" | grep -q '^42$'; then
    ok "嵌套载入相对路径"
else
    bad "嵌套载入相对路径"
    sed 's/^/       /' "$TMP/load.err"
fi

APP="$ROOT/Dune语言/解释器/Dune 解释器.app"
if [ -x "$APP/Contents/MacOS/dune-interpreter" ] \
   && [ -f "$APP/Contents/Info.plist" ] \
   && ! find "$APP" -type f \( -name '*.sh' -o -name '*.py' -o -name '*.js' \
        -o -name '*.command' -o -name '*.scpt' \) | grep -q .; then
    ok "双击 App 包（无启动脚本）"
else
    bad "双击 App 包（无启动脚本）"
fi

echo "== 界面页面渲染 =="
for page in "$ROOT"/Dune界面语言/示例/*.dui; do
    base="$(basename "$page")"
    out="$TMP/${base%.dui}.png"
    if "$UI" "$page" --frames 2 --shot "$out" --quiet > "$TMP/ui.log" 2>&1 \
       && [ -s "$out" ]; then
        dims="$(sips -g pixelWidth -g pixelHeight "$out" 2>/dev/null | awk '/pixelWidth/{w=$2}/pixelHeight/{h=$2}END{print w"x"h}')"
        if [ "$dims" = "1280x800" ]; then
            ok "${base}（${dims}）"
        else
            bad "${base}（尺寸 ${dims}）"
        fi
    else
        bad "$base"
        sed 's/^/       /' "$TMP/ui.log"
    fi
done

echo "== 浏览器交互 =="
"$BROWSE" --headless --page 00-首页.dui --frames 3 --shot "$TMP/home.png" \
    > "$TMP/home.log" 2>&1
if [ $? -eq 0 ] && [ -s "$TMP/home.png" ]; then ok "首页截图"; else bad "首页截图"; fi

DUNE_BROWSER_DEBUG=1 "$BROWSE" --headless --page 00-首页.dui --frames 10 \
    --events "2:click=457,490" --shot "$TMP/nav.png" > "$TMP/nav.log" 2>&1
if grep -q 'load 01-计数器.dui' "$TMP/nav.log"; then ok "卡片跳转"; else bad "卡片跳转"; fi

DUNE_BROWSER_DEBUG=1 "$BROWSE" --headless --page 00-首页.dui --frames 16 \
    --events "2:click=457,490;8:click=250,38" --shot "$TMP/back.png" \
    > "$TMP/back.log" 2>&1
if grep -q 'load 00-首页.dui push=0' "$TMP/back.log"; then ok "后退"; else bad "后退"; fi

if "$BROWSE" --headless --page 02-调色板.dui --frames 10 \
    --events "2:move=709,368;3:down=709,368;4:move=600,368;6:up=600,368" \
    --shot "$TMP/drag.png" > "$TMP/drag.log" 2>&1 && [ -s "$TMP/drag.png" ]; then
    ok "滑杆拖动"
else
    bad "滑杆拖动"
fi

if "$BROWSE" --headless --page 03-数据图.dui --frames 5 \
    --events "2:move=1052,530" --shot "$TMP/hover.png" \
    > "$TMP/hover.log" 2>&1 && [ -s "$TMP/hover.png" ]; then
    ok "图表悬停"
else
    bad "图表悬停"
fi

if "$BROWSE" --headless --page 00-首页.dui --frames 6 \
    --events "2:click=1210,37" --shot "$TMP/lang.png" \
    > "$TMP/lang.log" 2>&1 && [ -s "$TMP/lang.png" ]; then
    ok "浏览器语言切换"
else
    bad "浏览器语言切换"
fi

echo "== 反向自证：源码中不出现网页代码 =="
HITS="$TMP/hits.txt"
: > "$HITS"
grep -rInE '<(html|head|body|div|span|script|style|link|section|header|footer|nav|h[1-6])[ >]' \
    --include='*.c' --include='*.h' --include='*.m' --include='*.dune' \
    --include='*.dui' --include='*.inc' "$ROOT/Dune界面语言/解释器/源码" "$ROOT/Dune界面语言/浏览器/源码" \
    "$ROOT/Dune语言/解释器/源码" >> "$HITS" 2>/dev/null || true
grep -rInE 'addEventListener|querySelector|document\.|localStorage|new Function|=>\s*\{' \
    --include='*.c' --include='*.h' --include='*.m' --include='*.dune' \
    --include='*.dui' --include='*.inc' "$ROOT/Dune界面语言/解释器/源码" "$ROOT/Dune界面语言/浏览器/源码" \
    "$ROOT/Dune语言/解释器/源码" >> "$HITS" 2>/dev/null || true
if [ -s "$HITS" ]; then
    bad "发现疑似网页代码"
    sed 's/^/       /' "$HITS"
else
    ok "无 HTML 标签 / JS DOM API"
fi

echo
echo "通过 $PASS 项，失败 $FAIL 项。"
[ "$FAIL" -eq 0 ]
