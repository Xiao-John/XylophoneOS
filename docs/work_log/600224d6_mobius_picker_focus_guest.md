<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 600224d6 MU5 文件选择器在主题桌面中的焦点复验

2026-12-28。接续 [MU5 焦点切换宿主验证](dc7cd136_mobius_notes_picker_focus.md)，
在加入会话外观和拼音支持的常驻桌面上复验文件选择器。
[界面、动作、盘上内容与回收](../reports/mobius_picker_focus_1228/README.md)。

## 输入与复验

- 系统来自冻结树 `0c5bf128936fadc8020e622a87d7b23337d3427f`，来源摘要
  `49ce5c56e65f86c4895df482b3a8f57e9232338e798c8b44b025825a264f7c62`。
  核对全部 3,305 项系统输入、四份产品回执各 431 个输入、SDK、profile、
  Widgets 套件和三个 XPK。安装过程依次核验 53、105、157 个文件。
- 系统树内保留的是首版文件选择器测试。实际运行的 `--picker-focus` 入口
  单独取自 `b3b67f43`，SHA-256 为
  `94e4ce50392619be9f6ac2b3135df453a4ea4668f6c051290773db01fd9a94d0`。
  其余 Python 模块和系统均用冻结树，运行记录分别列出两个脚本摘要。
- 工具与三包打盘命令沿用[首轮步骤](f4336084_mobius_mu5_notes_file_picker.md#构建与复验)。
  构建时增加 `--session-appearance --pinyin-inputs "$PINYIN"`，继续使用两份 Palette 包。
  测试以 x86_64 BIOS、QEMU 11.1.2 TCG、单核、512 MiB、VGA 800×600、
  512 MiB ATA 工作盘的独立副本启动。`SRC` 指向冻结源码目录，`RUNNER` 为本轮
  外置脚本路径，`OUT` 使用全新目录。

```sh
export XOS_QMP_TRANSPORT=pipe
PYTHONPATH="$SRC/tests:$SRC/scripts" "$PY" -B "$RUNNER" --picker-focus \
  --system "$SRC/build" --build "$B" --profile "$PROFILE" --packages "$X" \
  --installed-disk "$X/disk/installed.img" --output "$OUT" --cpus 1 --load-timeout 1500
```

## 客体操作与结果

1. 两次都从 Xsh 启动常驻桌面。设置加载 Midnight，初次发布成功，Notes 通过
   QPA 收到代次 1、配色 0。拼音组件已随产品构建，测试采用默认英文输入，
   未触发 Ctrl+Space。这里核对的是带外观和输入法支持的桌面能完成文件操作。
2. 选中 `invalid.txt` 后右键 Dock 的 Notes，最小化，再从 Dock 恢复。
   对象 2 的管理动作 2、3 均成功。焦点先离开再回到该窗口。选中行由第一行
   移至第二行，中心颜色从 RGB 18/28/49 改为 57/79/127。恢复后直接回车，
   含 NUL 的文件被拒绝。打开原笔记后输入 `x`，切换文档时取消未保存确认，
   再试一次 Esc 取消另存为。
3. 用原名保存，确认提示名字已占用。再次最小化和恢复对象 2。
   文件名框内 RGB 83/110/183 的 933 个选区像素位置全部相同。直接键入
   `result.txt`，全选内容被替换。保存副本后各输入一次 `y` 和 `z`，各按一次
   Ctrl+S。关闭 Notes，注销，停服务，同步。保留工作盘冷启再打开副本。
4. 每轮独立导出并逐字节核对四个文件。原笔记 24 字节，副本从 25、26 到
   27 字节，冷启后两行内容、UTF-8 BOM 和 CRLF 均保留，其余文件无变化。
   两轮分别核图 9、3 帧。每轮退出码 0，注销后六种图形会话资源都清零。
   空闲页、任务和完成项从图形服务运行时的 `[122664,4,2]` 回到
   `[129427,2,0]`。两次都复验安装盘的 157 项产品文件。

## 宿主焦点与配色

`tests/mobius_mu5_files_host.py` 增加 `--session-appearance`。对应夹具仅改
`tests/fixtures/mobius_picker/` 的 `CMakeLists.txt` 和 `picker_cases.hpp`。
Qt 6.12.0 offscreen 测试在第二个顶层窗口持有焦点时设置应用外观属性。
列表选择、名称局部选区和冲突全选这三个阶段，配色依次变化为 Daybreak、
Midnight、Daybreak，原文档未保存标志分别保持 0、1、1。回到 Notes 后核验
文本、光标、选择区和原始错误提示。跨进程配色切换由主题测试独立记录。

```sh
python3 -B tests/mobius_mu5_files_host.py --session-appearance --jobs 1 --output "$OUT/normal"
python3 -B tests/mobius_mu5_files_host.py --session-appearance --jobs 1 --sanitize --output "$OUT/sanitized"
```

宿主普通与 ASan/UBSan 各通过 13 组。每组使用 119 项快照输入，115 项来自
冻结候选，另 4 项为宿主入口和夹具，两次 Ninja 各记录 58 项实际项目依赖。
源文件、宿主回执及检查摘要见公开运行记录。此项使用程序本地的 Qt 属性事件，
客体的主题保持默认。后续合并其他平台改动时，在对应安装盘重跑上述命令。

## 原始记录

公开报告仅保留原始 PNG、派生运行记录与串口节选。以下为原始输入记录的 SHA-256。

- 客体记录 `98ab5a88791eb8f31a4aad7e4543401ec0bcbc3e7190a8d4dd81ea16ddf4fe20`
- 首轮串口 `be03edc865509c6794f2e34906e55bb298ac7a04f0f25fadc63354432abd70f2`
- 冷启串口 `afc3261a9f9d2349853458ce07da414a6cee0b888917e8566f5bbec4d9ff3ae8`
