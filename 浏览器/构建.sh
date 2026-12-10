#!/usr/bin/env bash
# 构建 Dune 自绘浏览器（GUI + 无头）。
set -euo pipefail

cd "$(dirname "$0")"
ROOT="$(cd .. && pwd)"
CC="${CC:-clang}"
CFLAGS=(-std=c11 -O2 -Wall -Wextra -Werror -Wno-unused-function)
UI=(-DDUNE_EMBED -DDUNE_WITH_UI -I"$ROOT/界面/源码")
SRC=(
    "$ROOT/界面/源码/dune-ui.c"
    "$ROOT/界面/源码/dune-render.c"
    "$ROOT/界面/源码/dune-font.c"
    "$ROOT/界面/源码/dune-image.c"
    "$ROOT/界面/源码/dune-image-io.m"
    "$ROOT/解释器/源码/dune.c"
)
BROWSER=(
    源码/dune-browser-main.c
    源码/dune-browser.c
    源码/dune-browser-headless.c
)

if [ "$(uname -s)" = "Darwin" ]; then
    ARCHS=(-arch arm64 -arch x86_64)
else
    ARCHS=()
fi

# 1) 无头版：不依赖图形框架，可在 CI / 远程终端里出 PNG。
"$CC" "${CFLAGS[@]}" "${ARCHS[@]}" "${UI[@]}" \
    "${BROWSER[@]}" "${SRC[@]}"     -framework Foundation -framework ImageIO -framework CoreGraphics \
    -lm -o dune-browse-headless

# 2) macOS 窗口版：同一个浏览器外壳，换成 Cocoa 呈现位图。
if [ "$(uname -s)" = "Darwin" ]; then
    "$CC" "${CFLAGS[@]}" "${ARCHS[@]}" "${UI[@]}" -DDUNE_COCOA \
        -fobjc-arc -Wno-deprecated-declarations \
        源码/dune-browser-cocoa.m "${BROWSER[@]}" "${SRC[@]}" \
        -framework Cocoa -framework ImageIO -framework CoreGraphics -lm \
        -o dune-browse
else
    echo "非 macOS：跳过 Cocoa 窗口版，保留 dune-browse-headless。" >&2
    cp dune-browse-headless dune-browse
fi

echo "已生成："
echo "  $(pwd)/dune-browse            macOS 自绘窗口浏览器"
echo "  $(pwd)/dune-browse-headless   无头渲染器（--shot 出 PNG）"

