#!/usr/bin/env bash
# 生成可双击的 「Dune 浏览器.app」。
set -euo pipefail

cd "$(dirname "$0")"
ROOT="$(cd ../.. && pwd)"
APP="Dune 浏览器.app"

echo "[1/4] 构建浏览器二进制"
(cd "$ROOT/浏览器" && ./构建.sh >/dev/null)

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
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources/界面"
cp "$ROOT/浏览器/dune-browse" "$APP/Contents/MacOS/dune-browse"
cp Info.plist "$APP/Contents/Info.plist"
cp AppIcon.icns "$APP/Contents/Resources/AppIcon.icns"
cp -R "$ROOT/界面/示例" "$APP/Contents/Resources/界面/示例"
cp -R "$ROOT/界面/库" "$APP/Contents/Resources/界面/库"

# 本地临时签名；没有开发者证书也能双击运行。
if command -v codesign >/dev/null 2>&1; then
    codesign --force --deep --sign - "$APP" >/dev/null 2>&1 || true
fi

echo "已生成：$(pwd)/$APP"
du -sh "$APP"
