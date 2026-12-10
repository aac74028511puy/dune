#!/usr/bin/env bash
# 构建可双击的「Dune 解释器.app」。
#
# 应用包内只有一个 Mach-O 可执行文件、Info.plist 和图标；没有 nib、
# 没有 AppleScript / shell / Python / JavaScript 宿主脚本。
set -euo pipefail

cd "$(dirname "$0")"
ROOT="$(cd ../.. && pwd)"
APP="$ROOT/解释器/Dune 解释器.app"
SRC="$ROOT/解释器/源码"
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

echo "[2/4] 渲染应用图标"
if [ ! -x "$ROOT/界面/dune-ui" ]; then
    (cd "$ROOT/界面" && ./构建.sh >/dev/null)
fi
"$ROOT/界面/dune-ui" icon.dui --size 1024x1024 --frames 1 \
    --shot icon.png --quiet

echo "[3/4] 生成 iconset"
rm -rf AppIcon.iconset
mkdir -p AppIcon.iconset
for spec in "16 icon_16x16.png" "32 icon_16x16@2x.png" \
            "32 icon_32x32.png" "64 icon_32x32@2x.png" \
            "128 icon_128x128.png" "256 icon_128x128@2x.png" \
            "256 icon_256x256.png" "512 icon_256x256@2x.png" \
            "512 icon_512x512.png" "1024 icon_512x512@2x.png"; do
    set -- $spec
    sips -z "$1" "$1" icon.png --out "AppIcon.iconset/$2" >/dev/null
done
iconutil -c icns AppIcon.iconset -o AppIcon.icns

echo "[4/4] 组装 .app"
cp Info.plist "$APP/Contents/Info.plist"
cp AppIcon.icns "$APP/Contents/Resources/AppIcon.icns"

# 本地临时签名；没有开发者证书也能双击运行。
if command -v codesign >/dev/null 2>&1; then
    codesign --force --deep --sign - "$APP" >/dev/null 2>&1 || true
fi

echo "已生成：$APP"
du -sh "$APP"
