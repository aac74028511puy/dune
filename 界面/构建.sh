#!/usr/bin/env bash
# 构建 Dune 界面语言的无头运行器。
set -euo pipefail

cd "$(dirname "$0")"
CC="${CC:-clang}"
CFLAGS=(-std=c11 -O2 -Wall -Wextra -Werror -Wno-unused-function)
SRC=(
    源码/dune-ui-main.c
    源码/dune-headless.c
    源码/dune-ui.c
    源码/dune-render.c
    源码/dune-font.c
    源码/dune-image.c
    源码/dune-image-io.m
    ../解释器/源码/dune.c
)
if [ "$(uname -s)" = "Darwin" ]; then
    ARCHS=(-arch arm64 -arch x86_64)
else
    ARCHS=()
fi
if [ "$(uname -s)" = "Darwin" ]; then
    "$CC" "${CFLAGS[@]}" "${ARCHS[@]}" -fobjc-arc -DDUNE_EMBED -DDUNE_WITH_UI \
        -I源码 "${SRC[@]}" -framework Foundation -framework ImageIO \
        -framework CoreGraphics -lm -o dune-ui
else
    "$CC" "${CFLAGS[@]}" "${ARCHS[@]}" -DDUNE_EMBED -DDUNE_WITH_UI \
        -I源码 源码/dune-ui-main.c 源码/dune-headless.c 源码/dune-ui.c \
        源码/dune-render.c 源码/dune-font.c 源码/dune-image.c \
        ../解释器/源码/dune.c -lm -o dune-ui
fi
echo "已生成 $(pwd)/dune-ui"
