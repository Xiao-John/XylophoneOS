# 82ba37f2 · MU1 三包换版、回退和会话启动校验

2026-12-27。以 `32e2a178` 为基线，使用已有两套 x86-64 glibc Qt 6.8.3 Widgets
私有候选。macOS arm64、Python 3.12、QEMU 11.1.2 TCG、BIOS、单核 512 MiB。
系统 `e7419ed2ec229186`、ISO、SDK 与 profile 的完整摘要见
[同轮 xypm 记录](0ae0e935_xypm_guest_offline_recovery.md)。

## 变更与核对

`tests/mobius_mu1_product_disk.py` 新增 `--source-disk` 和
`--action install|upgrade|remove`。默认从新盘安装。对已有盘操作时，按
`xos.mobius`、`xos.notes`、`friends.qt_demo` 顺序在私有副本上运行各自的 xypm
事务。核对依赖、恢复标志、受管文件、安装回执、SDK/profile、Widgets kit 和
控制器固定的 ELF 摘要，最后用同一文件系统的排他硬链接一次导出成品盘。
卸载先核对传入的整套产品与盘上安装集，最后逐项检查三包受管文件均已删除，
并校验余下的数据库。回退时使用 `upgrade` 和前一套 XPK、接收端构建及 kit。

`tests/mobius_mu1_xpk_lifecycle.py` 通过真实两套包的安装、换版、回退与卸载。
两套均标作 0.1.0-r0，按[包契约](../plans/packages.md)显式选择不同的包摘要。
三包对应的四份 ELF 均不同。先安装第一套，再在应用目录写入未登记的用户文件
`/usr/share/xos.notes/user.txt`。后续各阶段逐字节核对该文件，受管文件计数依次为
157、157、157、0。回退的包、ELF、控制器固定摘要、kit、受管文件数与最初一致。
同时跑了三种失败场景，均保留源盘且清除私有中间盘。

- 将第一套 Notes 混入第二套，控制器固定摘要与 Notes 不一致。
- 传入错误的 Widgets kit 摘要。
- 完成 Mobius 变更后，在第二包 Notes 的第一次变更处中断离线事务。

`tests/mobius_mu1_upgrade_guest.py` 在第二套的已安装盘副本上，单独将 Notes
替换成第一套包。产品盘检查拒绝混装。专门启动该副本，在 xsh 中拉起 MU1，按
Ctrl+L 并点击 Aurora Notes。控制器报告 `MU1_LAUNCH_FAILED id=xos.notes error=-1`，
桌面显示 `Notes: Permission denied`，应用列表为空，桌面可正常注销。两份 Notes
分别为 31,450,320 和 31,481,728 字节，这一例同时改变长度和摘要。
随后从该次启动用过的盘导出恢复盘，换回第二套 Notes，冷启、点击、核对焦点接收
Right、Esc 正常退出并注销。两次注销后的图形资源全部归零，空闲页、任务和完成槽
均先回到图形服务启动后的 123193 / 4 / 2，停止服务后回到 129441 / 2 / 0。
本组的整套升级由宿主离线执行。后续桌面和控制器有新构建时，应以其实际候选重跑。

## 复跑

`OLD`、`NEW` 为两套 XPK 目录，`BUILD_A`、`BUILD_B` 为 ELF 与接收端回执目录，
`WIDGETS_A`、`WIDGETS_B` 为对应 kit。每轮输出目录使用新路径。
`--installed-disk` 使用第二套已有的完整安装盘，另用默认安装命令复现了相同摘要。

```sh
python3 -B tests/mobius_build_receipt_host.py
python3 -B tests/mobius_mu1_product_disk.py --profile "$KIT/profile.json" \
  --kit-manifest "$WIDGETS_B/manifest.json" --build "$BUILD_B" \
  --mobius "$NEW/mobius.xpk" --notes "$NEW/notes.xpk" --demo "$NEW/qt_demo.xpk" --output "$OUT/install_a"
python3 -B tests/mobius_mu1_xpk_lifecycle.py --profile "$KIT/profile.json" \
  --original-build "$BUILD_A" --original-packages "$OLD" --original-kit-manifest "$WIDGETS_A/manifest.json" \
  --replacement-build "$BUILD_B" --replacement-packages "$NEW" --replacement-kit-manifest "$WIDGETS_B/manifest.json" \
  --output "$OUT/lifecycle_a"
XOS_QMP_TRANSPORT=pipe python3 -B tests/mobius_mu1_upgrade_guest.py \
  --system "$SYSTEM" --profile "$KIT/profile.json" --installed-disk "$NEW/disk/installed.img" \
  --mobius "$NEW/mobius.xpk" --notes "$NEW/notes.xpk" --demo "$NEW/qt_demo.xpk" --build "$BUILD_B" \
  --alternate-notes "$OLD/notes.xpk" --alternate-elf "$BUILD_A/notes.elf" --output "$OUT/guest_final"
```

| 输入或回执 | SHA-256 |
| --- | --- |
| A · Widgets manifest | `525c183dcc0d4d08f2ebe4919cbf396941b3a6d7946fb0597bec73a0eec70e6e` |
| A · Mobius | `726096aa7269762d2a2551255add575379f5a0f450104af2437264da344aabbc` |
| A · Notes | `dc38b2e97ab88295ab02e319e3f23f0918d6f922dfb69de41e33e570a82b480c` |
| A · Qt Demo | `c865cf6f446a197b80060fc4fdc29e963aa01fec20dda25a58f793c8964d8722` |
| B · Widgets manifest | `3297816e09fa0147d3e40be86d7861803d2bfd5c7bb48e4dd326a2185f9a5343` |
| B · Mobius | `111214ef4762b4cb1b00e921ed2d446cb90cc737313e9ec53eac696c04fb5326` |
| B · Notes | `e6638375c5647b5f4396ef0a82d7b8fd9e1ced1203a7491d0162b2a366e0c3e0` |
| B · Qt Demo | `d69228ba7994163305834fe3d261056b60b61c4fd74cd016794d2f6470c55d54` |
| B · 已安装盘 | `cf0261454a7fdfa1403f578d617bb56aa0cf8fb05ae04e3a2208c0b92a5b93ce` |
| lifecycle_a/report.json | `6d52e49747e504737fee169b6be5e13f8a6d72e217b16b124e06b47dc06d0364` |
| guest_final/report.json | `092d1561ba9a6924ad061bf24879e7a17d6363bcfd42d9725b403b8a3c3d7c5f` |
