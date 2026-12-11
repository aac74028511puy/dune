# Dune 浏览器

`dune-browse` 是 macOS 窗口浏览器，`dune-browse-headless` 是无头版本。两者共用同一个浏览器外壳和同一套软件光栅器，页面都是本地 `.dui` 文件。

浏览器不解析 HTML/CSS/JavaScript，不创建 WebView，不请求网络。窗口里的品牌、按钮、页面列表、内容区和状态栏全部由矩形、圆角、文字和图标画出来。

## 构建

```sh
./构建.sh              # dune-browse / dune-browse-headless
./打包/build_app.sh    # 可双击的 Dune 浏览器.app
```

依赖 C11 编译器、POSIX、`libm`；窗口版额外使用系统 Cocoa、CoreGraphics 和 ImageIO。

## 运行

```sh
./dune-browse
./dune-browse --page 01-计数器.dui
./dune-browse --root ../示例 --page 05-沙丘.dui
./dune-browse --scale 2
```

窗口默认 1360×860 逻辑像素。顶栏有后退、前进、重载、地址胶囊、语言按钮和侧栏按钮；左侧是页面列表，底部是状态栏。

快捷键：

| 按键 | 作用 |
|---|---|
| `Cmd+←` | 后退 |
| `Cmd+→` | 前进 |
| `Cmd+R` | 重载 |
| `Cmd+B` | 收起/展开侧栏 |
| `Cmd+Q` | 退出 |

选项：

| 选项 | 作用 |
|---|---|
| `--page 文件` | 起始页面，相对页面目录 |
| `--root 目录` | 页面目录，默认自动查找 `示例` |
| `--size 宽x高` | 窗口逻辑尺寸 |
| `--scale N` | 像素倍率，默认 1；Retina 窗口自动 2 |
| `--font 文件` | 指定 TrueType 字体 |
| `--list` | 列出页面 |
| `--headless` | 强制无头 |
| `--no-sidebar` | 启动时不显示左侧页面列表 |
| `--immersive` | 隐藏侧栏与状态栏，页面铺满内容区 |
| `--manifest 文件` | 指定页面清单 |

## 无头版

```sh
./dune-browse-headless --headless --page 00-首页.dui --frames 10 \
    --events "2:click=457,490" --shot /tmp/计数器.png
```

| 选项 | 作用 |
|---|---|
| `--frames N` | 最多渲染 N 帧，默认 120 |
| `--shot 文件.png` | 最后一帧写 PNG |
| `--shot-frame N` | 指定截图帧 |
| `--frame-dir 目录` | 逐帧写 PNG |
| `--events 脚本` | 注入输入 |
| `--font 文件` | 指定字体 |

事件格式：`帧:动作=参数;...`，帧号从 1 开始。

| 动作 | 参数 | 说明 |
|---|---|---|
| `move` | `x,y` | 移动鼠标 |
| `down` / `up` | `x,y` | 按下 / 松开 |
| `click` | `x,y` | 同一帧按下并松开 |
| `wheel` | 数值 | 滚轮 |
| `key` | 名称 | `space`、`left`、`a`、`cmd+r` 等 |
| `resize` | `宽x高` | 调整窗口 |
| `quit` | — | 退出 |

设置 `DUNE_BROWSER_DEBUG=1` 可以看到页面加载、根目录和跳转日志。

## 页面目录

浏览器依次尝试 `--root`、`DUNE_UI_ROOT`、当前目录的 `示例` / `../示例`、仓库布局的 `Dune界面语言/示例`，以及可执行文件旁边的 `Resources/示例`。从仓库根目录、`Dune界面语言` 目录或 App 内部启动都能找到页面。

找不到时用 `--root` 指定：

```sh
./dune-browse --root ../示例 --page 00-首页.dui
```

## 应用包

```sh
./打包/build_app.sh
```

生成的 `打包/Dune 浏览器.app` 内含可执行文件、`Info.plist`、图标、`示例/` 和 `库/`。可以拖到“应用程序”目录，从任意位置双击运行。

## 测试

```sh
../测试/run-tests.sh
```

覆盖无头截图、卡片跳转、后退、滑杆拖动、图表悬停、语言切换，并扫描源码中是否出现网页标签或 JS DOM 调用。

完整说明见 [浏览器文档](../文档/05-浏览器.md)。
