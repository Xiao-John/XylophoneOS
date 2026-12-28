<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 7d003008 MU8 整套更新、跨版本偏好和文档回退

2026-12-28。接续 [MU6 拼音](a9e604ba_mobius_mu6_input.md)、
[MU6 配色与设置](35decc51_mobius_persistent_appearance_and_live_qt_session.md)。
新增 [跨版本测试](../../tests/mobius_mu8_profile_rollback.py)，
[扫描输出、串口与两轮报告](../reports/mobius_mu8_profile_1228/README.md)。

## 选择和使用步骤

本轮针对同一个 x86-64 glibc profile 的桌面、会话、Notes 和 Qt Demo。
桌面与会话共用一个包，会话的映像摘要锁定了另三个 ELF。两批私有候选的
三个包都用版本 0.1.0、修订号 0。操作时按构建回执、包摘要和 Qt Widgets
套件清单选择整套输入。这里验证指定构建之间的更换，自动选择发行版本仍待验证。

1. 退出桌面，完成同步，关闭使用工作盘的系统。保留旧版的四份 ELF 与回执、
   三个原包、profile 和 Qt 套件清单。将当前盘作为只读来源。
2. 用新构建和完整三包导出新的候选盘。下例中各路径为绝对路径。
   每次选择全新的输出目录。导出器先在私有盘依次更新三个包，再从盘内
   校验归属、收据、四个 ELF 和控制器摘要。检查成功才发布整个候选。
3. 使用新盘启动，在设置页从 Midnight 切换到 Daybreak。旧版偏好在用户实际
   更改时写成 v2。待保存成功后退出、同步、关机。
4. 回退时再跑同一个升级操作，输入刚才用过的新盘，选回原构建和原三包。
   这样能带回升级后写入的用户数据。旧桌面读取高版本偏好时采用默认外观，
   在设置页提示只读。卸载整套时，选择当前盘中相符的包，执行 remove。

```sh
export_desktop_set() {
  action=$1
  source_image=$2
  binaries=$3
  packages=$4
  output=$5
  "$PY" -B tests/mobius_mu1_product_disk.py --profile "$PROFILE" \
    --kit-manifest "$KIT_MANIFEST" --build "$binaries" \
    --mobius "$packages/mobius.xpk" --notes "$packages/notes.xpk" \
    --demo "$packages/qt_demo.xpk" --action "$action" \
    --source-disk "$source_image" --output "$output"
}
export_desktop_set upgrade "$CURRENT" "$NEW_BUILD" "$NEW_PKGS" "$UPDATED"
# 使用 UPDATED/installed.img，保存设置，退出并关机。
export_desktop_set upgrade "$UPDATED/installed.img" "$OLD_BUILD" "$OLD_PKGS" "$RESTORED"
# 使用 RESTORED/installed.img，核对旧桌面的只读提示，退出并关机。
export_desktop_set remove "$RESTORED/installed.img" "$OLD_BUILD" "$OLD_PKGS" "$REMOVED"
```

## 本轮输入和复验

复用已构建的两批产品。原批次对应冻结树
`e84e1fece3f7b8a60f2671eafff4ae0d9d2deb1c`，每份应用回执 429 项输入。
升级批次对应 `0c5bf128936fadc8020e622a87d7b23337d3427f`，每份回执 431 项输入。
分别核对八份回执的所有输入、四对 ELF、两份 Palette 目录包摘要、SDK、
Widgets 6.8.3 和两组三包。用 Git 树对象核对其中的源码。两次启动共用
升级批次的系统 `49ce5c56e65f86c4`，核过 3,305 项来源和安装 ISO。
对应快照可按 `tests/mobius_desktop_snapshot.py` 的 `pinyin` 和 `appearance`
阶段提取。产品构建步骤分别见所引两份 MU6 记录。

以下是实际运行的两项测试。`PY` 为 Python 3.12.15，含 Pillow 13.0.0。
`SYSTEM` 指向安装 ISO 和系统清单所在目录。`OLD_PKGS/disk/installed.img`
为原始干净安装盘。两项均在新目录中执行，脚本退出时释放临时盘。

```sh
"$PY" -B tests/mobius_mu1_xpk_lifecycle.py --profile "$PROFILE" \
  --original-build "$OLD_BUILD" --original-packages "$OLD_PKGS" \
  --original-kit-manifest "$KIT_MANIFEST" \
  --replacement-build "$NEW_BUILD" --replacement-packages "$NEW_PKGS" \
  --replacement-kit-manifest "$KIT_MANIFEST" --output "$OUT/offline"

export XOS_QMP_TRANSPORT=pipe
"$PY" -B tests/mobius_mu8_profile_rollback.py --profile "$PROFILE" \
  --original-build "$OLD_BUILD" --original-packages "$OLD_PKGS" \
  --replacement-build "$NEW_BUILD" --replacement-packages "$NEW_PKGS" \
  --kit-manifest "$KIT_MANIFEST" --system "$SYSTEM" \
  --installed-disk "$OLD_PKGS/disk/installed.img" --output "$OUT/profile"
```

## 实测结果与边界

- 在空白 512 MiB FAT32 盘上安装三包。逐步核验 53、105、157 个受管文件。
  原盘摘要与产品组提供的原始安装盘一致。留一个无归属文件在 Notes 包目录，
  升级、回退、卸载过程中独立导出核对。回退后完整三包、四个 ELF、控制器
  摘要与套件均匹配原构建。卸载依次剩 104、52、0 个受管文件。
- 分别混入旧 Notes、指定错误套件、在首包完成后中断第二包。三个候选均被拒绝，
  原盘摘要不变，未发布失败候选，没有遗留暂存目录。中断由测试向事务注入失败。
- 独立的用户配置用例复制上面的原始安装盘。通过 QEMU 11.1.2 TCG、BIOS、
  单核、512 MiB、VGA 800×600、ATA 工作盘，两次从 xsh 运行
  `interactium-session /usr/bin/mobius-session.elf --mu1`。新版桌面读入 76 字节
  v1，在设置页更改配色后提交并回读 207 字节 v2。回退三包时使用这块刚写过
  设置的盘。旧版在下一次启动中显示只读，退出时无偏好写入，卸载后仍能
  逐字节读回 v2。两轮均核对 157 个受管文件，实看三张和两张扫描输出。
- 中文名笔记为 44 字节 UTF-8。另一份为 24 字节的 UTF-8 BOM、CRLF 两行文本。
  初始种入、升级后、首次关机后、回退后、再次关机后、卸载后共六次按原名导出，
  内容均逐字节一致。本轮覆盖盘上留存，编辑器操作另见
  [MU5 选择器](600224d6_mobius_picker_focus_guest.md)。串口中可见 Qt 的 C locale
  提示，跨版本文档留存以磁盘回读结果为准。
- 两轮桌面均以 0 退出。注销后六项图形资源清零，停止图形服务并同步后回到
  129,427 空闲页、2 个任务、0 个完成项。两轮共用支持新旧协议的系统。
  本轮没有替换内核或 Qt 库，也未运行 Pumpkin 入口、线上分发和整机断电试验。
  选定发行构建后可用对应包重跑这两项测试，另测发行版本排序与登录入口。

附加核对在临时 FAT32 盘执行。将实际迁移出的设置按原键序还原为 207 字节并
核对摘要。原样通过，等长替换配色、写回旧版、丢失列表偏好、改变中文内容、
移除 BOM 及 CRLF 换为 LF 均被 `check_profile` 拒绝。用现有 45 张桌面截图和
本轮 5 帧回放 `read_only_line`，只命中回退后的设置页。此判据核对固定布局下的
提示栏位置、字迹范围和配色控件，另直接核对了截图中的提示文字。

## 原始报告摘要

- 离线生命周期 `6e9dc77fc1d7ba047570f505dd1f4a23e110ecb682f47dd7013136521d5d8d90`
- 跨版本客体 `72a2cedce29acb303aae6922dab06c28770164463bf488e0a03048d8cabb6029`
