#!/usr/bin/env bash
# 构建 Dune 自绘浏览器：窗口版 dune-browse 与无头版 dune-browse-headless。
set -euo pipefail

cd "$(dirname "$0")"
ROOT="$(cd .. && pwd)"
CC="${CC:-clang}"
CFLAGS=(-std=c11 -O2 -Wall -Wextra -Werror -Wno-unused-function)
UI=(-DDUNE_EMBED -DDUNE_WITH_UI -I"$ROOT/解释器/源码")
SRC=(
    "$ROOT/解释器/源码/dune-ui.c"
    "$ROOT/解释器/源码/dune-render.c"
    "$ROOT/解释器/源码/dune-font.c"
    "$ROOT/解释器/源码/dune-image.c"
    "$ROOT/解释器/源码/dune.c"
)
BROWSER=(
    源码/dune-browser-main.c
    源码/dune-browser.c
    源码/dune-browser-headless.c
)

if [ "$(uname -s)" = "Darwin" ]; then
    ARCHS=(-arch arm64 -arch x86_64)
    MAC_SRC=("${SRC[@]}" "$ROOT/解释器/源码/dune-image-io.m")
    MAC_FLAGS=(-fobjc-arc -framework Foundation -framework ImageIO
               -framework CoreGraphics)

    # 1) 无头版：不创建窗口，但保留系统图片解码。
    "$CC" "${CFLAGS[@]}" "${ARCHS[@]}" "${UI[@]}" "${MAC_FLAGS[@]}" \
        "${BROWSER[@]}" "${MAC_SRC[@]}" -lm -o dune-browse-headless

    # 2) 窗口版：同一个浏览器外壳，换成 Cocoa 呈现位图。
    "$CC" "${CFLAGS[@]}" "${ARCHS[@]}" "${UI[@]}" -DDUNE_COCOA \
        -Wno-deprecated-declarations "${MAC_FLAGS[@]}" \
        源码/dune-browser-cocoa.m "${BROWSER[@]}" "${MAC_SRC[@]}" \
        -framework Cocoa -lm -o dune-browse
else
    ARCHS=()
    # 非 macOS：只编译纯 C 部分，不做系统图片解码。
    "$CC" "${CFLAGS[@]}" "${ARCHS[@]}" "${UI[@]}" \
        "${BROWSER[@]}" "${SRC[@]}" -lm -o dune-browse-headless
    cp dune-browse-headless dune-browse
fi

echo "已生成："
echo "  $(pwd)/dune-browse            macOS 自绘窗口浏览器"
echo "  $(pwd)/dune-browse-headless   无头渲染器（--shot 出 PNG）"
