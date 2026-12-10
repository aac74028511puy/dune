# Dune 自绘浏览器

`浏览器/` 下有两个可执行程序：

| 程序 | 用途 |
|---|---|
| `dune-browse` | macOS 原生窗口，自绘浏览器外壳，运行 `.dui` 页面 |
| `dune-browse-headless` | 无头版本：注入事件、写 PNG，适合测试与 CI |

两者都不嵌入网页引擎，不解析 HTML / CSS / JavaScript，不发起网络请求。

---

## 构建

```sh
./构建.sh          # 三个可执行程序
./打包/build_app.sh  # 可双击的 Dune 浏览器.app
```

`打包/build_app.sh` 会重新构建窗口版、用 `界面/dune-ui` 渲染 1024×1024 图标、
生成 `.icns`，并把 `界面/示例` 与 `界面/库` 一起放进 `Contents/Resources`。
生成的 `浏览器/打包/Dune 浏览器.app` 可以拖到“应用程序”目录，双击运行；
它不需要外部页面目录。

- macOS：生成 arm64 + x86_64 通用二进制；`dune-browse` 链接 Cocoa；
- 其它平台：生成无头版本，`dune-browse` 为无头二进制的副本。

依赖：C11 编译器、POSIX、`libm`；窗口版额外需要系统 Cocoa。

---

## 窗口版

```sh
./dune-browse
./dune-browse --page 01-计数器.dui
./dune-browse --root 界面/示例 --page 05-沙丘.dui
./dune-browse --scale 2
```

窗口默认 1360×860 逻辑像素。顶栏有：

- 后退 / 前进 / 重载；
- 地址胶囊（显示当前页面）；
- 语言按钮：中文 → English → 日本語，切换浏览器外壳文案；
- 侧栏按钮：显示或收起页面列表。

快捷键：

| 按键 | 作用 |
|---|---|
| `Cmd+←` | 后退 |
| `Cmd+→` | 前进 |
| `Cmd+R` | 重载 |
| `Cmd+B` | 收起/展开侧栏 |
| `Cmd+Q` | 退出 |

页面键盘事件（空格、方向键、字母）会传给 `.dui` 程序。

选项：

| 选项 | 作用 |
|---|---|
| `--page 文件` | 起始页面，相对页面目录 |
| `--root 目录` | 页面目录，默认自动查找 `界面/示例` |
| `--size 宽x高` | 窗口逻辑尺寸 |
| `--scale N` | 像素倍率，默认 1；2 更锐利但更慢 |
| `--font 文件` | 指定 TrueType 字体 |
| `--list` | 列出页面 |
| `--headless` | 强制无头 |
| `--no-sidebar` | 启动时不显示左侧页面列表 |
| `--immersive` | 沉浸式：隐藏侧栏与状态栏，页面铺满内容区（博物馆应用使用） |

---

## 无头版

```sh
./dune-browse-headless --headless --page 00-首页.dui --frames 10 \
    --events "2:click=457,490" --shot /tmp/counter.png
```

| 选项 | 作用 |
|---|---|
| `--frames N` | 最多渲染 N 帧，默认 120 |
| `--shot 文件.png` | 最后一帧写 PNG；也可用 `--shot-frame` 指定 |
| `--shot-frame N` | 指定截图帧 |
| `--frame-dir 目录` | 逐帧写 PNG |
| `--events 脚本` | 注入输入 |
| `--font 文件` | 指定字体 |

事件格式：`帧:动作=参数;...`，帧号从 1 开始。动作：

| 动作 | 参数 | 说明 |
|---|---|---|
| `move` | `x,y` | 移动鼠标 |
| `down` / `up` | `x,y` | 按下 / 松开 |
| `click` | `x,y` | 同一帧按下并松开 |
| `wheel` | 数值 | 滚轮 |
| `key` | 名称 | `space`、`left`、`a`、`cmd+r` 等 |
| `resize` | `宽x高` | 调整窗口 |
| `quit` | — | 退出 |

例如：

```sh
# 调色板：拖 R 滑杆
./dune-browse-headless --headless --page 02-调色板.dui --frames 10 \
  --events "2:move=709,368;3:down=709,368;4:move=600,368;6:up=600,368" \
  --shot /tmp/palette.png

# 数据图：悬停 2023
./dune-browse-headless --headless --page 03-数据图.dui --frames 5 \
  --events "2:move=1052,530" --shot /tmp/chart.png
```

无头版本会加载真实页面、执行真实事件路由、用同一套光栅器合成，所以截图与窗口版
一致（窗口版可能是 2 倍像素）。

---

## 工作原理

1. 浏览器读取 `.dui`，以页面目录为基准目录；
2. 页面通过 `开窗` 申请画布；
3. 页面进入 `当 ... 开帧 ... 结束帧` 循环；
4. 浏览器把页面画布按其 fit 缩放合成到窗口画布；
5. 顶栏、侧栏、状态栏与页面共用 `dune-render.c`；
6. 窗口后端只做位图呈现与系统事件，不做网页解析。

页面切换会丢弃页面内存状态，只保留文件路径历史。

---

## 验证

```sh
../界面/测试/run-tests.sh
```

会覆盖无头截图、卡片跳转、后退、滑杆拖动、图表悬停、浏览器语言切换，并扫描源码
中是否存在 HTML 标签或 JS DOM API。
