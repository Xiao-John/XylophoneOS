<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# f4336084 MU5 Notes 文件选择与无覆盖另存为

2026-12-27 至 28 日，在 #699 后的常驻桌面中接通 Notes 侧栏 Browse… 和 Save as…。
这是 [MU5 文件选择](../plans/mobius_desktop_upgrade.md) 的首个 Qt Widgets 消费者。
[两次冷启动、盘上内容、资源和界面](../reports/mobius_file_picker_1227/README.md)。

## 交互与权限

- Ctrl+Shift+O 浏览文件，Ctrl+Shift+S 将当前内容另存为新文件。上下键选行，
  回车进入文件夹或打开笔记，Up 返回上一级，Refresh 重读，Esc 与 Cancel
  返回原文档。选择另一个文档仍经过原有未保存确认。直接路径的 Ctrl+O 和
  保存的 Ctrl+S 继续可用。
- `file_picker.hpp` 在当前窗口内部切换面板。使用 Qt 的列表、输入框和按钮。
  Widgets 6.8.3 的 `filedialog` 仍关闭。仅常驻应用构建启用此控件。
  文件操作通过 Notes 自己的 Files 会话，继承实际访问权限。
- `picker_files.hpp` 以 Mobius Files 的 Developer 工作目录为浏览根，先打开目录句柄，
  每页取至多 16 项，并通过 stat 获取对象身份。单目录上限 256 项，路径最多
  255 UTF-8 字节，笔记上限 1 MiB。目录未就绪、枚举错误和条目超限分别显示原因。
  文件选择只保存父目录和文件名、服务期 inode。选中后重查目录，并在同一个
  只读 pin 上核对文件身份、大小与完整字节，最后复查路径。显示期间仍可有并发写者。
- 另存为只接受新名字。按排他创建、写入、同步、同 inode 的只读 pin 回读、
  Files op45 无覆盖改名、最终同步和新路径同 inode 回读的顺序发布。
  已有名字、短写与预发布失败保留编辑内容。临时文件清理前核对身份。
  发布回复不明或最终确认失败时保留缓冲，禁止按原操作重试。Ctrl+S 继续使用
  原单文件事务，另核对选择来源身份与原内容。成功替换后重新绑定已核实的新 inode。
- 调用前后的路径核对无法实现并发 CAS。提交前进程中断时可能留下同目录下的
  NTxxxxxx.TMP 文件。本次未扩展文件服务协议，未覆盖任意断电恢复。

## 构建与复验

宿主为 macOS arm64、Python 3.12.15、Apple Clang 21 和 Qt 6.12.0。客体为
x86_64 PC BIOS，QEMU 11.1.2 TCG，pc-i440fx-10.0，qemu64,+rdrand，1 vCPU，
512 MiB，VGA 800×600，ATA FAT32 工作盘。交叉 GCC 16.2.0，glibc 2.44，
Qt Widgets 6.8.3。沿用 [MU2 变量与三包安装命令](63776da2_mobius_mu2_resident_dock_and_application_windows.md#mu2-复建和实测)及
[MU3 的两份 Palette 包](cfe95e09_mobius_mu3_installed_application_catalog_and_ext.md#构建和验证)。
`B`、`X`、`OUT` 各用独立新目录。常驻应用的构建脚本将编辑器所有头文件记入产品输入。
宿主测试入口是 `tests/mobius_mu5_files_host.py`，夹具位于
`tests/fixtures/mobius_picker/`。客体测试由 `tests/mobius_mu5_files_guest.py`
驱动真实扫描输出、串口与保存后的磁盘比对。

```sh
export XOS_QMP_TRANSPORT=pipe
python3 -B tests/mobius_mu5_files_host.py --output "$OUT/normal" --jobs 1
python3 -B tests/mobius_mu5_files_host.py --output "$OUT/sanitized" --sanitize --jobs 1
python3 -B scripts/build.py --quiet-demos-on-launch
python3 -B src/ports/aurora_desktop/glibc/build.py --sdk-build "$SDK" --sdk-profile "$PROFILE" \
  --widgets-kit "$KIT" --widgets-kit-sha256 "$KIT_SHA" --shell-python "$PY" \
  --resident-shell --session-clipboard --catalog-package "$EXT/palette_1.xpk" \
  --catalog-package "$EXT/palette_2.xpk" --jobs 2 --output "$B"
mkdir "$X"
python3 -B scripts/package_desktop_products.py mobius "$B/mobius.elf" --sdk "$SDK" \
  --profile "$PROFILE" --session "$B/mobius_session.elf" --output "$X/mobius.xpk"
for name in notes qt_demo; do
    python3 -B scripts/package_desktop_products.py "$name" "$B/$name.elf" --sdk "$SDK" \
      --profile "$PROFILE" --output "$X/$name.xpk"
done
python3 -B tests/mobius_mu1_product_disk.py --profile "$PROFILE" --kit-manifest "$KIT/manifest.json" \
  --build "$B" --mobius "$X/mobius.xpk" --notes "$X/notes.xpk" --demo "$X/qt_demo.xpk" --output "$X/disk"
"$PY" -B tests/mobius_mu5_files_guest.py --system build --build "$B" --profile "$PROFILE" \
  --packages "$X" --installed-disk "$X/disk/installed.img" --output "$OUT/guest" \
  --load-timeout 1500 --cpus 1
```

宿主普通版与 ASan/UBSan 版各通过 13 组。两者均使用同一组 118 个输入，每个
Ninja 依赖表中的 57 个项目输入均在快照内。114 个文件来自组合树，另 4 个为
独立的运行脚本和宿主夹具。生产编辑器、Files 服务、原生 SDK 和 FatFs 运行在
16 MiB 私有内存盘及 Qt offscreen 上，替换内核 IPC 与客体平台插件。
ASan 禁用泄漏探测，夹具另核对句柄、打开描述及对象回收。宿主字体由 Qt 回退。

- 首次启动缺少工作目录时给出原因。创建目录后 Refresh 显示空目录，再刷新出现文件。
  鼠标、键盘、返回上级、取消和 640×434 最小窗口均通过。
- 覆盖非法路径、UTF-8 长度、分页、超限、身份变化、读取及关闭失败。
  写入验证覆盖空文件、1 MiB、超限、别名冲突和竞争创建，注入 FatFs 满盘的零字节写入、
  暂存同步失败、发布回复丢失和最终同步回复丢失。
- 未保存确认时暂存同步失败，两份原文件和缓冲保留。相同字节但不同 inode 时
  Ctrl+S 拒绝覆盖。另存为结果未知后，继续按保存和另存为均未重发。

## 组合候选与客体

系统来源 `ee6a216738edaae910a850d2e6552b122bfe9ed0efc7f6d941273e8bfa923bb3`。
组合树 `748dd8eef54438b97531695194e17e794b2b9cdc` 是本次构建使用的临时 Git 树对象。

逐项复核 3,294 个系统输入、四份产品回执各 389 个输入、四个 ELF 与三份 XPK。
安装过程逐次核对 53、105、157 个文件。测试开始和每次启动结束都核验 157 项安装清单。
SDK、profile、Widgets 套件、安装盘、Notes ELF 和 XPK 及来源摘要见
[运行记录](../reports/mobius_file_picker_1227/runs.json)。绑定以冻结源码和产品回执为准。

12 月 27 日第一次尝试在等待 Dock 时因团队暂停中断。28 日从新盘副本重新完整执行。

1. 从 Xsh 启动常驻桌面，点击 Dock 的 Notes。进入 `00 Notes`，返回上一级并取消。
   再进入，打开含 NUL 的 `invalid.txt` 被拒绝。打开带 BOM 和 CRLF 的 `input.txt`，
   输入 `x`。选取 `other.txt` 后取消未保存确认，内容仍在。打开另存为并按 Esc。
   再打开，回车触发 `input.txt` 已存在的提示，改名为 `result.txt`，保存新副本。
   输入 `y`、`z`，每次输入后按 Ctrl+S。原件 24 字节，副本从 25 增至 26、27 字节。
2. 正常关闭 Notes、注销、停止图形服务并同步。保留同一张工作盘，关闭虚拟机并重新开机。
   再次启动 Notes，打开目录中的第四个文件 `result.txt`，界面显示两行
   `xyzCafé λ` 与 `Second line`。两轮关机后都从盘上独立导出四个文件逐字节比对，
   三份原文件保持原样，副本保留 UTF-8 BOM 与 CRLF。
3. 两次 Notes 进程均以退出码 0 结束。注销后 grants、attached、sessions、windows、
   drawables、pending_inputs 六项均为零。每轮图形服务启动后与注销后，空闲页、
   任务和完成项均为 `[122665, 4, 2]`。停服务后恢复启动前的 `[129428, 2, 0]`。
   首轮 5 帧和冷启 3 帧均核看实际画面，报告保留其中 4 帧。

## 源记录与复验范围

以下 SHA-256 对应原始记录。公开材料为派生版，转换方法见报告说明。

- 客体记录 `d8fcfb9c8b6c6b0125b883a23357cfd40289e03442ab10b2c85884a7a6fa7847`
- 编辑串口 `331488949482d22360a883fc673ecb94cbabfbc1d547a1536fbe3aa91325eb67`
- 冷启串口 `67a59b8b4ffba44747fff7c7822ef8c4dc8c1090acf10953aff0ed704efb06d9`

另取相同 118 项宿主输入，在私有副本中使用 `git merge-file` 叠加
`b2b578c5..4307d37e`（#700）相交的 `block_backend.hpp`、`files.cpp` 和
`file_semantics.cpp`。后者已经提供 `target_elf_machine`。移除 `picker_host.cpp`
内的同名定义后，用上述两个单任务宿主命令再次各通过 13 组。四个变动输入和两份
回执摘要见 `pr700_host_compatibility`。该适配仅验证宿主夹具，客体记录对应上面的
`ee6a216738edaae9`。

本次只测 Xsh 下的常驻 Notes，未运行其他应用的文件选择、图形登录、四核客体或
整盘断电恢复。后续调整主题、文字或合入新平台后，应重新打包并在对应系统上执行
上面的两轮客体验收，分别核对最小窗口和错误反馈。
