#!/usr/bin/env bash
# 构建可双击的「Dune 解释器.app」。
#
# 应用包里只有 Mach-O 可执行文件、Info.plist 和图标。窗口由 C 调用
# Objective-C 运行时创建，没有 nib、WebView、AppleScript 或启动脚本。
set -euo pipefail

cd "$(dirname "$0")"
ROOT="$(cd ../.. && pwd)"
REPO="$(cd "$ROOT/.." && pwd)"
APP="$ROOT/解释器/Dune 解释器.app"
SRC="$ROOT/解释器/源码"
UI="$REPO/Dune界面语言/解释器"
CC="${CC:-cc}"

if [ "$(uname -s)" != "Darwin" ]; then
    echo "「Dune 解释器.app」只能在 macOS 上构建。" >&2
    exit 1
fi

echo "[1/4] 编译交互式解释器（C11 + AppKit 窗口层）"
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
ARCHS=(-arch arm64 -arch x86_64)
CFLAGS=(-std=c11 -O2 -Wall -Wextra -Werror -Wno-unused-function
        -Wno-unused-variable -I"$SRC")
"$CC" "${CFLAGS[@]}" "${ARCHS[@]}" "$SRC/dune-app.c" \
    -framework Cocoa -lm -o "$APP/Contents/MacOS/dune-interpreter"

if [ -x "$UI/dune-ui" ]; then
    echo "[2/4] 渲染应用图标"
    ICON_WORK="$(mktemp -d)"
    trap 'rm -rf "$ICON_WORK"' EXIT
    "$UI/dune-ui" icon.dui --size 1024x1024 --frames 1 \
        --shot "$ICON_WORK/icon.png" --quiet

    echo "[3/4] 生成 iconset"
    mkdir -p "$ICON_WORK/AppIcon.iconset"
    for spec in "16 icon_16x16.png" "32 icon_16x16@2x.png" \
                "32 icon_32x32.png" "64 icon_32x32@2x.png" \
                "128 icon_128x128.png" "256 icon_128x128@2x.png" \
                "256 icon_256x256.png" "512 icon_256x256@2x.png" \
                "512 icon_512x512.png" "1024 icon_512x512@2x.png"; do
        set -- $spec
        sips -z "$1" "$1" "$ICON_WORK/icon.png" \
            --out "$ICON_WORK/AppIcon.iconset/$2" >/dev/null
    done
    iconutil -c icns "$ICON_WORK/AppIcon.iconset" -o AppIcon.icns
else
    echo "[2/4] 未找到 dune-ui，使用现有 AppIcon.icns"
    echo "[3/4] 跳过图标生成"
    if [ ! -f AppIcon.icns ]; then
        echo "缺少 AppIcon.icns，且无法调用 dune-ui 重新渲染。" >&2
        exit 1
    fi
fi

echo "[4/4] 组装 .app"
cp Info.plist "$APP/Contents/Info.plist"
cp AppIcon.icns "$APP/Contents/Resources/AppIcon.icns"

# 本地临时签名；没有开发者证书也能双击运行。
if command -v codesign >/dev/null 2>&1; then
    codesign --force --deep --sign - "$APP" >/dev/null 2>&1 || true
fi

echo "已生成：$APP"
du -sh "$APP"
