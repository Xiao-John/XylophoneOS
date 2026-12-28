<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# a9e604ba · Mobius MU6 简体中文输入与 Qt 字体回退

2026-12-28。范围为常驻桌面上的 Xylophone Notes 和 Qt Demo。按 MU6 将输入与设置分开验证，
用独立的应用冻结树配合 MU5 系统。详见[实测记录](../reports/mobius_input_1228/README.md)。

## 使用

在支持输入的正文或单行框内按 Ctrl+Space 切换拉丁与拼音。每个应用进程初始为拉丁模式。
输入小写拼音，单引号可以分隔音节。以 `nihao` 为例，空格选中第一个候选「你好」。
按 2 先选「你」，再按 1 完成「好」，文档收到一次「你好」。数字 1 至 5 选当前页内
的候选，也可用鼠标点击。上下键移动选择，左右键、PageUp/PageDown 或减号和等号翻页。
退格缩短拼写，回车提交当前字面文本，Esc 取消本次组合。空闲时 Esc 仍交给应用。

组合上限 32 键，最多展示 100 条候选，每页 5 条。已选文字在预编辑时保留，提交时才替换。
候选条是光标附近的子控件，放不下时移到光标上方并限制在所属窗口内。候选条不抢焦点。
密码、敏感内容、禁用预测、只读和禁用的输入框跳过拼音。当前字典只读，无用户自学习。
这里覆盖 Qt 文本控件，驱动滚轮、其他键盘布局和系统级输入法服务属于独立任务。

## 构建与验收

`src/ports/qt6/input_method` 使用 Qt Virtual Keyboard 6.8.3 中 AOSP PinyinIME 的
10 个运行时 C++ 单元、15 份头和原始二进制词库。来源、许可和补丁摘要在
[source_lock.json](../../src/ports/qt6/input_method/source_lock.json) 与
[组件登记](../../licenses/components.json)。两项补丁将读取限定到 qrc 资源，并在搜索表
满时只统计实际写入的候选。Qt 的平台输入上下文把预编辑与提交送入标准
`QInputMethodEvent`，应用和 Qt 资源同时携带 AOSP 与 OFL 告知。

字体源为 Noto Sans SC 2.004-H2。FontTools 4.62.1 取 400 字重、移除提示、保留原作者和
授权字段，将静态子集重命名为 Mobius Han。PinyinIME 词库有 65,101 条词目，读取单字表与
所有词目得到 16,462 个不同码位。合入 GB 2312 的 7,445 个双字节字符、ASCII 和标点后，
最终有 17,266 个码位。实测生成清单两次逐字节一致，SHA-256 为
`c3d0fecc0e8cb50ffe24bceb67c692e345a12e5995f509226c04d0fed9ae04bc`。
词库 1,068,442 字节，与 AOSP 提交 `49aebad1c1cfbbcaa9288ffed5161e79e57c3679` 的
`res/raw/dict_pinyin.dat` 逐字节一致。静态字体 5,789,496 字节。

宿主 macOS arm64、Python 3.12.15、AppleClang 21、CMake 4.4.4、Qt 6.12.0。
ARCHIVE 和 FONT 分别取锁内 engine.source 和 font.source 的下载原件。以下变量为绝对路径，
INPUTS、HOST、CHECKED、B、X 和 RUN 选用各自的新目录。PY 是含目标版本 PySide6 和 Pillow
的宿主解释器。SDK、PROFILE 与 KIT 使用同一 glibc SDK、profile 与 Widgets 套件。
PALETTE_1 和 PALETTE_2 是本轮沿用的两份目录批准包。

```sh
python3 -m venv "$VENV"
"$VENV/bin/python" -m pip install fonttools==4.62.1
"$VENV/bin/python" -B src/ports/qt6/input_method/prepare_inputs.py \
  --engine-archive "$ARCHIVE" --font "$FONT" --output "$INPUTS"
python3 -B tests/mobius_input_host.py --pinyin-inputs "$INPUTS" --output "$HOST"
python3 -B tests/mobius_input_host.py --pinyin-inputs "$INPUTS" --output "$CHECKED" --sanitize
```

系统在冻结树 `748dd8eef54438b97531695194e17e794b2b9cdc` 构建，使用
`python3 -B scripts/build.py --quiet-demos-on-launch`，SYSTEM 指向它的构建输出。
这与 [MU5 文件选择器实测](f4336084_mobius_mu5_notes_file_picker.md) 共用一套系统。
应用冻结树 `e84e1fece3f7b8a60f2671eafff4ae0d9d2deb1c` 在该树上替换 16 份文件。
已逐项核对，这些文件均与提交 `9b5194ce` 中的对应内容一致，涉及
`src/ports/aurora_desktop/glibc/{build.py,mu1_app/CMakeLists.txt}`、
`src/ports/qt6/{qpa/qxos.cpp,editor/main.cpp,editor/file_picker.hpp}`
和 `src/ports/qt6/input_method/`。两份冻结标识都是临时 Git 树对象。
目标为 x86-64、GCC 16.2.0、Qt Widgets 6.8.3。下列应用构建在 APP_SOURCE 中运行，
验收驱动从当前测试树启动。

```sh
set -e
export XOS_QMP_TRANSPORT=pipe
(
  cd "$APP_SOURCE" || exit 1
  python3 -B src/ports/aurora_desktop/glibc/build.py --sdk-build "$SDK" --sdk-profile "$PROFILE" \
    --widgets-kit "$KIT" --widgets-kit-sha256 "$KIT_SHA" --shell-python "$PY" \
    --resident-shell --session-clipboard --pinyin-inputs "$INPUTS" \
    --catalog-package "$PALETTE_1" --catalog-package "$PALETTE_2" --jobs 2 --output "$B"
  mkdir "$X"
  python3 -B scripts/package_desktop_products.py mobius "$B/mobius.elf" --sdk "$SDK" \
    --profile "$PROFILE" --session "$B/mobius_session.elf" --output "$X/mobius.xpk"
  for name in notes qt_demo; do
    python3 -B scripts/package_desktop_products.py "$name" "$B/$name.elf" --sdk "$SDK" \
      --profile "$PROFILE" --output "$X/$name.xpk"
  done
  python3 -B tests/mobius_mu1_product_disk.py --profile "$PROFILE" --kit-manifest "$KIT/manifest.json" \
    --build "$B" --mobius "$X/mobius.xpk" --notes "$X/notes.xpk" --demo "$X/qt_demo.xpk" --output "$X/disk"
)
"$PY" -B tests/mobius_input_guest.py --system "$SYSTEM" --build "$B" --profile "$PROFILE" \
  --product-source "$APP_SOURCE" --packages "$X" --installed-disk "$X/disk/installed.img" \
  --output "$RUN" --load-timeout 1500
```

## 实测过程

离屏 Qt 普通构建和 ASan/UBSan 构建各得到 47 条通过记录及 11 项预期拒绝。直接检查所有
17,266 个字形编号、中文样例光栅和 Qt 从 OS/2 表识别的简中标记。宿主将待测字体列入
Han 回退顺序，检查真实混排产生的一个主字体字形和五个 Han 回退字形。客体使用 XOS
FreeType 数据库自行选择回退字体。输入检查还包含取消后选择保留、一次撤销、未完成拼写与
已选前缀、翻页和鼠标选词、拼写长度限制、焦点销毁和窗口缩小后的候选位置。ASan 关闭泄漏检测。
一次较早的宿主检查发现 `.gitattributes` 在构建期间变更。固定后重跑，正式结果均核对了
输入清单与源码前后的一致性。

第一批应用树 `9457881a2d3466275090d4fa9b4a7c6f080f25ff` 通过 Ctrl+Space、整句及翻页
选词，首次保存、重开为 15 字节。但屏幕中的正文和路径显示缺字方框，干净文档预编辑时
误报修改，切至另一个进程还把未完成的 `shijie` 提交了。候选条直接选用 Mobius Han，
此前只检查候选和直接字形，遗漏了默认字体的回退路径。首版 16,704 码位子集缺少 FontTools
判断简中支持所用的 U+3105，Qt FreeType 读不到 OS/2 简中位。补齐 GB 2312 并核对位 18，
同时在 QPA 交还顶层焦点前重置尚未提交的组合，在 Notes 过滤干净文档的预编辑通知。
新正文判断独立检查五个字符区域的笔画、不同掩码数和路径后缀位置，首版截图回放被拒绝。

## 客体复测

系统来源 `ee6a216738edaae910a850d2e6552b122bfe9ed0efc7f6d941273e8bfa923bb3`。
重新读取 3,294 个系统输入，四份应用构建回执各 429 项输入，每份均有 246 项来自应用树。
QEMU 11.1.2、pc-i440fx-10.0、TCG、qemu64,+rdrand、1 vCPU、512 MiB 内存、
标准 VGA 800×600、ATA FAT32 工作盘。通过 QMP 发送对应的鼠标与键盘事件。

1. Notes PID 14 从常驻 Dock 打开。光标处 `nihao` 有 62 个候选，取消后文档仍干净。
   `nihaoshijie` 首选为「你好世界」。再输入 `ni`，PageDown 后按 2 选「妮」。
   编辑路径框得到 `/中文.txt`，保存并重开时是 15 字节。正文五个字符的内部亮点计数为
   103、108、132、146、127，五份不同字形掩码，文件路径和标签均能读到「中文」。
2. 在 Notes 输入 `shijie` 暂不确认，启动另一个进程。串口记录 reset 交付零字符，
   Notes 保持五字。Qt Demo PID 15 的 Quick note 中再按 Ctrl+Space，输入
   `shijie`。候选条从 430 像素缩至窗口宽度 360 像素，点击首选「世界」。
   将结果复制到会话剪贴板，关闭 Counter 和 Quick note，回到 Notes 行末粘贴六字节。
3. 文件服务保存并读回 21 字节。正常关闭 Notes、注销、停服务、同步后，另从工作盘导出
   `/中文.txt`，确认与「你好世界妮世界」的 UTF-8 字节序列相同。对照实测前后，
   三份 XPK、四个 ELF、控制器固定摘要和 157 个安装文件都通过核对。
4. 实际检查 11 帧并在报告中保留 3 帧。注销后 grants、attached、sessions、windows、
   drawables、pending_inputs 六项均为零。按空闲页、任务、完成项的顺序，
   注销后回到 `[122665, 4, 2]`，停止图形服务后回到 `[129428, 2, 0]`。

已修改文档在继续预编辑时仍可能打印原字数的 `EDITOR_CHANGE`，此行不能计作一次提交。
本轮在默认配色中使用 xsh 启动。下一步单独验证设置切换后的字形、对比度和组合取消。

## 原件校验值

| 原件 | SHA-256 |
|---|---|
| 宿主普通 report.json | `1f255d83ba8217f0d6b40632a4ab59c080fc7e32dbbcf88c75ff3043b99c126f` |
| 宿主 ASan/UBSan report.json | `f955f4b21786a7ab7abe9ed69cca0969a88933cbdcb80ef60c91560d11b264fa` |
| 首轮客体 report.json | `c9defe8ad505c32d62b704980dfc3aca1b6e170d6d5b4c04733a41691e4b9d8a` |
| 首轮客体串口 | `8aa47fd2b9afae383adc656a98bcb812f2d76988e43e07375292fea8521bca65` |
| 首轮缺字画面 | `248dcf42e4a8c93259d305a4acaf58a969a6046ec891c2233c38812bb2a96f07` |
| 复测客体 report.json | `f81b818f792a78b76eaca741fb12caf55da9f15afbaf4f60216471becd3e42a3` |
| 复测客体串口 | `3809a2c9e2a8697f3a0f2eab4762a19302bfce028c4d73bbefeebc744e4b2956` |
| 复测文件 UTF-8 | `6d9cfdad88aafeda402196454c87f94a1e0a7870a09ebb7304366f59520a99fc` |

## 2026-12-28 · Daybreak 中英文混排复测

[实测截图与派生回执](../reports/mobius_input_daybreak_1228/README.md)使用同一份
PinyinIME 输入和 Widgets 套件。系统与应用均来自临时树
`0c5bf128936fadc8020e622a87d7b23337d3427f`，系统来源
`49ce5c56e65f86c4895df482b3a8f57e9232338e798c8b44b025825a264f7c62`。
重算 3,305 项系统输入与四份构建回执各 431 项输入，每份 248 项来自该树。
本轮的输入法、QPA、Notes、Qt Demo、配色订阅和应用 CMake 文件逐字节匹配提交
`46b7d58b` 的对应文件。

在上述应用构建选项中加入 `--session-appearance`，照常打包并建立新工作盘。
SYSTEM、APP_SOURCE、B、X 与 RUN 换成本轮目录。测试用
`mobius_appearance_guest.seed` 在独立盘副本中写入
`{"version":2,"scheme":"Daybreak"}`，并核对桌面只读标志为零、初始发布为 1、
两个进程都收到 Daybreak。此处使用已选定的模式，外观切换另走设置专项。

```sh
"$PY" -B tests/mobius_input_daybreak_guest.py --system "$SYSTEM" --product-source "$APP_SOURCE" \
  --build "$B" --profile "$PROFILE" --packages "$X" --installed-disk "$X/disk/installed.img" \
  --output "$RUN" --load-timeout 900
```

在 Notes 中按 Shift 输入大写字母，用拼音选中文，在拉丁模式输入年份。
`/xos-中文-2026.txt` 第一行是「XOS 你好世界 2026」，保存并重开为 21 字节。
切换进程时丢弃尚未提交的 `shijie`，在 Quick note 输入「Qt 6 」，鼠标选择「中文」。
复制后关闭 Demo 两个窗口，回到 Notes 换行粘贴 11 个字节。再次保存、重开并从工作盘独立
导出，确认两行之间只有一个 LF，共 33 字节。两次重开都检查亮色纸面上拉丁字母、
四个汉字区域与数字后缀的深色笔画，设置文件在操作前后逐字节一致。

首轮混排验证通过，记录 9 帧。外观驱动随后改用 PurePosixPath 表达客体配置路径，
并兼容 Pillow 的像素读取接口。再次核对 3,305 个系统输入及四份应用回执后，
用同一套系统和应用从新的独立工作盘副本重新启动。12 份验收驱动中只有
`mobius_appearance_guest.py` 的摘要不同。公开截图与结果取自第二次运行。

复测再次覆盖 9 帧。两轮的配置与文档字节、157 项安装文件、所有 ELF、XPK、
控制器固定摘要和 SDK 绑定均一致。每次注销后六项图形计数归零，空闲页、任务与
完成项回到 `[122664, 4, 2]`，停服务后回到 `[129427, 2, 0]`。

| 原件 | SHA-256 |
|---|---|
| 当前混排驱动 mobius_input_daybreak_guest.py | `3b0fbd3cedb502837eece2e3039b17382b2488a7e8c6bd955cc5410e15abc172` |
| 当前外观驱动 mobius_appearance_guest.py | `17a18f8b0c31d3ec87d3c553a9b17208ebd76346618caf59bbdb0a6610583aa5` |
| 最新 Daybreak report.json | `a4131e46fd41266ad288c15889a109909e98c8354170597aeeca69dd6af13c37` |
| 最新 Daybreak 串口 | `f534432188ad4d50736e0c83eb888543210b47aa832851ca422d7e7456756118` |
| 两轮文件 UTF-8 | `c549a9935b62d776103a60b5ae28be866e7f5bc1df733b2931dcdd89d801fe7f` |
| 首轮外观驱动 | `887a2c3278806d12e412293e676c5f090af8efa608e6e5ee5aba02cc60275ee6` |
| 首轮 Daybreak report.json | `c52bdb162e43f7f796979cfdb678ccb59f7fd96928bb74adde7f6a06344df19c` |
| 首轮 Daybreak 串口 | `ace15d388568c2cef7a374852a10befdd9c6d5bee23e37db904c9b93bfc84bd0` |
