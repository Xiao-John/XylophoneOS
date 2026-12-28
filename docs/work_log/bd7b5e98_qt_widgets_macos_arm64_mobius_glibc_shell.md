<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# bd7b5e98 · Qt Widgets macOS arm64 与 Mobius glibc Shell

2026-12-27，基线 `ad6aca11` 合入 #699 后，使用同批 glibc 文件会话修复与
QPA 连接失败处理。宿主为 macOS arm64，生成物为 XOS x86-64 静态 ELF。
使用 Apple Clang 21.0.0、macOS SDK 27.3、CMake 4.4.4、Ninja 1.13.2、
GNU patch 2.8.1、GCC 16.2.0。目标前缀和生成器位于区分大小写的 APFS 卷。

## 构建

构建命令见 [macOS 宿主和 Widgets 接收方](../../src/ports/qt6/quick/unified_sdk.md#macos-arm64-上重建-widgets)。
从已锁定的 QtBase 6.8.3 原档构建静态宿主工具。Command Line Tools 环境使用
Qt 提供的 Xcode 版本警告选项。Apple Clang 编译 Bootstrap 时因缺少
`__yield` 声明失败，应用既有 0010 ACLE 补丁后完成所需的 456 个 Ninja 步骤。
`stage_macos_widgets_host.py` 只取四个 CMake 包与其 14 项工具，改写构建目录
的绝对位置。两个不同路径的宿主前缀和 `--check-inputs` 回执逐字节相同。
错误的宿主摘要在创建目标目录前被拒绝。

旧版 `prepare_gui_source.py` 在调用 `prepare_source.py` 后再次应用 0011，
导致锁定的 GUI 源码准备在 `qmalloc.cpp.rej` 处退出。移除重复步骤后，
独立解压并逐项应用 11 个 QtBase 补丁及两份 glibc 配方补丁，21,976 份文件
与生产构建完全相同。`build_target.py`、`quick_kit.py` 和 `widgets_kit.py`
复核宿主可执行位、机器类型、三个生成器的版本与摘要、SDK 和目标回执。
目标图完成 866/866 步，启用 Widgets，关闭 QFileDialog。打包校验七个静态
归档、目标安装树和原始宿主前缀后，将套件搬到独立目录。

`src/ports/aurora_desktop/glibc/build.py` 的 `--build-shell` 可与
`--build-mu1-apps` 共用该套件。新增 Shell CMake 子目录单独生成 MOC、RCC
及 QPA。使用 PySide6 Essentials 6.8.3 在构建目录私有副本执行原资源生成器，
核对 SVG、壁纸、JSON、63 个位图和 66 个资源别名。两次资源树摘要均为
`db48ad46f4d45d1a16037362733aa5f2075801306d6f591f4bba04f53208120a`。
生成时检查输入，链接前后复核原始文件和生成物。常驻控制器固定实际构建的
Mobius、Notes 和 Qt 示例映像。独立 Shell 使用 `/MOBIUS_DESKTOP.ELF` 入口。

首次搬移后四个 MU1 程序相同，独立 Shell 的差异仅来自 `qrc_shell.cpp` 中
66 处资源文件时间。Shell 单独使用 Qt RCC v1 与 zlib，消除生成时钟输入。
通过 Qt 6.8.3 的 QResource 和 QFile 打开压缩包后逐项核对 66/66，
共 11,060,464 字节，独立二进制资源包大小为 1,990,252 字节。
中间一轮检测到两个 MWH 共享头变动，接收方按预期拒绝该组回执。共享头稳定后
在两个新路径分别重建，第二个目录与套件路径都包含空格。最终两轮均为 72/72，
五个 ELF 在两个目录间逐字节相同。检查的是同一套件下的应用重链。

## 输入与输出

| 项目 | SHA-256 |
| --- | --- |
| QtBase 6.8.3 原档 | `56001b905601bb9023d399f3ba780d7fa940f3e4861e496a7c490331f49e0b80` |
| 生成器前缀 | `81b989fd0c4f403ad739f6cd2c5ae8954281690ee1017c2afc05c6ba0f8de4db` |
| 目标准备树 | `9bfa97aa35d344fbbf8d2525d5438c47965f6ae8857e21460bd53eab23a4458c` |
| SDK manifest | `9bd27efae657fa4bbc38fff4602f26f82e53f664c09a5363d6084f50efcc64b1` |
| `xos-x86_64-glibc-desktop-cxx-1227` profile | `48a1366917b9f7d931d65ed6579921abb5495c253d7857bb6817866e87bc9d4c` |
| `target_receipt.json` | `879aa7379e1f9621d7c33693b86a5d9b345c31310feb61bcabe2230df461b682` |
| Widgets kit manifest | `525c183dcc0d4d08f2ebe4919cbf396941b3a6d7946fb0597bec73a0eec70e6e` |
| `mobius.elf` | `8c0ba14da1ed92972fb7ec7cc0914a4e2e0bb5ee9fcf206066bacdd94ab2399c` |
| `mobius_session.elf` | `26ba741fe942cb552eb3709c6d57492ae1c165e19cf0a28a2ef38f7eea152ddf` |
| `notes.elf` | `77641ca4f41d9eb17c5dbef460cc78f402bcb7e8a7239f0a420ea61f8bc95492` |
| `qt_demo.elf` | `71f46e71598bef97146ca5c735308a9e2bbeab3a0550e4cee8572772e5274651` |
| `mobius_shell.elf` | `8d6615d112a7a845d9167f73aa6c644b32505012f312e85d76e51328e69a4c12` |

## 检查与交接

```sh
python3 -B tests/qt6_widgets_host.py --qtbase "$QTBASE_ARCHIVE" --prepared-source "$WIDGETS_BUILD/qtbase_source"
python3 -B tests/mobius_shell_assets_host.py --shell-python "$SHELL_PYTHON"
python3 -B tests/mobius_widgets_binding_host.py
python3 -B tests/mobius_build_receipt_host.py
```

宿主选择与回执四项、资源重放及四项异常输入、既有 Widgets 绑定一项和
Mobius 打包回执四项均通过。Linux x86-64 路径在本机仅检查了 ELF 头选择规则。
接收方完成 72/72 步。打包器逐个复核五个映像，每个回执核对 366 项输入，
同时逐个比对静态 ELF 程序头和控制器的三项固定摘要。五份 ELF 共 131,286,456 字节。
按 PT_LOAD 起始页内偏移和内存大小向上取整，常驻桌面、会话、Notes、示例和
独立 Shell 分别为 6,071、220、5,745、5,703、6,012 页，均在装载器的 65,500 页
单映像预算内。该数值只描述静态加载段。链接器仍报告 glibc 的
`chmod`、`fchmod`、`flock`、`kill`、`raise`、`sleep`、`symlink`、
`truncate` 与 `usleep` 占位项。应用实际触达范围由客体记录界定。

下一步用同一套回执安装 MU1 三个 XPK，通过 Qt 客体验证 Notes 保存和会话回收。
独立 Shell 工作盘使用 `tests/mobius_desktop_guest.py` 与
`tests/mobius_files_guest.py` 检查文件和设置交互。客体结果由系统整合记录单列。
