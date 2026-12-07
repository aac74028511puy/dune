#!/usr/bin/env bash
# 构建沙丘语言浏览器。
set -euo pipefail

cd "$(dirname "$0")"

CC="${CC:-cc}"
CFLAGS=(-std=c11 -O2 -Wall -Wextra -Werror)

if [ "$(uname -s)" = "Darwin" ]; then
    "$CC" "${CFLAGS[@]}" -arch arm64 -arch x86_64 源码/dune-browse.c \
        -o dune-browse
else
    "$CC" "${CFLAGS[@]}" 源码/dune-browse.c -o dune-browse
fi

echo "已生成 $(pwd)/dune-browse"
