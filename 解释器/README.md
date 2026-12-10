# Dune 解释器（C11）

`源码/dune.c` 是 Dune 1.1 的核心实现：词法、缩进、多语言关键字、解析、求值、
闭包、内建函数与嵌入 API。命令行程序 `dune` 和可双击的 `Dune 解释器.app`
使用同一份核心代码。

## 构建

```sh
./构建.sh                    # 命令行解释器 dune
./打包/build_app.sh          # macOS 可双击应用
```

`构建.sh` 调用 `cc -std=c11 -O2 -Wall -Wextra -Werror`。macOS 上同时编译 arm64 与
x86_64；其它 POSIX 系统按本机架构编译。

手动编译：

```sh
cc -std=c11 -O2 -Wall -Wextra -Werror 源码/dune.c -lm -o dune
```

## 运行

```sh
./dune                          # 交互式解释器；非终端 stdin 时整段执行
./dune repl                     # 强制交互式解释器
./dune run ../示例/01-问候.dune
./dune eval '说 2 加 3 乘 4'
printf '说 6 乘 7\n' | ./dune
```

macOS 上双击：

```sh
open "Dune 解释器.app"
```

## 可双击的 App

`Dune 解释器.app` 是一个独立窗口程序，不需要终端，也不会启动 shell、Python、
JavaScript 或 AppleScript：

- `回车` 执行当前输入；`Shift+回车` 换行；`⌘+回车` 立即执行；
- 块以空行或 `:end` 结束，提示符会从 `dune ›` 变成 `...  ›`；
- `:帮助`、`:运行 <文件>`、`:清空`、`:语言 <名称>`、`:退出`；
- `⌘O` 运行文件，`⌘K` 清空，`⌘Q` 退出；
- 变量、函数、语言包在窗口会话内保留；
- 应用包内只有可执行文件、`Info.plist` 和图标，没有宿主脚本。

窗口与输入输出层在 `源码/dune-app.c`；它通过 C 调用 Objective-C 运行时创建
`NSWindow`、`NSTextView`、`NSButton` 和菜单。语言本身仍然完全在 `dune.c`。

## 1.1 新特性

- **七种关键字包**：中文、English、Español、Français、Deutsch、日本語、Русский；
  文件开头写 `语言 English` 或 `language English`。
- **会话语言状态**：REPL / App 里 `语言 English` 或 `:语言 English` 切换后，
  后续输入都使用该包；块头判断也认识 `if`、`define` 等表面词。
- **表达式语句**：`结束帧`、`关窗` 这类零参数调用可以单独成行。
- **`载入`**：在当前环境执行另一个源文件，按 `realpath` 去重；相对路径以**被载入
  文件**所在目录为准，被载入文件默认继承当前语言包。
- **十六进制字面量**：`0xRRGGBB`，超过 2^53 报错。
- **数学内建**：正弦、余弦、正切、反正切、幂、向下/向上取整、随机。
- **界面内建**：在 `-DDUNE_WITH_UI` 下编译并链接界面运行时时，提供 `开窗`、
  `开帧`、`矩形`、`文字` 等函数。
- **嵌入 API**：`dune_embed_source` / `dune_embed_file`，供 `dune-ui` 与浏览器使用。

多语言细节见 [07-多语言关键字](../文档/07-多语言关键字.md)。

## 文件

| 文件 | 作用 |
|---|---|
| `源码/dune.c` | 语言核心与命令行入口 |
| `源码/dune-app.c` | 可双击 App 的窗口 / 输入 / 输出层 |
| `源码/dune-langpacks.h` | 七种语言包的纯数据表 |
| `源码/dune-ui-builtins.inc` | 界面内建绑定（仅 `DUNE_WITH_UI`） |
| `打包/build_app.sh` | 编译并组装 `Dune 解释器.app` |
| `打包/icon.dui` | 用 Dune UI 画出的应用图标源文件 |

## 交互式解释器

提示符是 `dune › `。单行语句回车执行；以 `定义`、`如果`、`重复`、`遍历`、`当`
（或当前语言包里的对应词）开头的行进入续行模式，提示符变成 `...  › `，用空行或
`:end` 结束。变量、函数和语言包在会话内保留。

| 命令 | 作用 |
|---|---|
| `:帮助` | 显示命令和输入规则 |
| `:运行 <文件>` | 运行一个 `.dune` 文件 |
| `:语言 <名称>` | 切换关键字包 |
| `:清空` | 清空当前会话 |
| `:退出` / `:q` | 离开；Ctrl-D 也可以 |

`语言 English` 这类文件指令也可以直接输入，效果与 `:语言 English` 相同。

## 退出码

| 码 | 含义 |
|---|---|
| 0 | 成功 |
| 1 | 语言错误或运行时错误 |
| 2 | 用法问题、文件读不出来 |

## 嵌入

```c
#include "dune-embed.h"

char *err = NULL;
int code = dune_embed_file("页面.dui", "页面所在目录", &err);
if (code != 0) { /* err 是 malloc 的字符串 */ }
free(err);
```

嵌入 API 会执行源码、把 `说` 的输出写到 stdout，并把语言错误格式化成
`第 N 行：…`。界面宿主需要在调用前初始化 `dune-ui`。

核心解释器本身不包含 HTTP 服务、网页渲染或图形界面；这些在 `界面/` 与
`浏览器/` 中实现。
