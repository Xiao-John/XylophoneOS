<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 1ee86089 · Pumpkin 登录常驻 Qt 桌面

[精简回执](../reports/pumpkin_resident_1227/result.json)记录三项检查与 11 次等待。
保留[点击计数器](../reports/pumpkin_resident_1227/increment.png)、
[取消关闭](../reports/pumpkin_resident_1227/cancelled.png)与
[Notes 退出后的两窗](../reports/pumpkin_resident_1227/demo_survived.png)三张原始画面。
取消后旧提示文字仍显示在底栏，按钮已经收起。

## 2026-12-27 的范围与方法

`tests/pumpkin_mu2_qt_guest.py` 在带 Pumpkin 的专用 x86-64 开发镜像上，
对实际安装的常驻 Mobius、Notes 和 Qt Demo 执行一次账户注册、图形登录、
应用操作、注销和重启后再认证。沿用 Pumpkin 操作者、代际存储和 MU1 离线
验盘逻辑。产品工作盘只读，夹具先检查包数据库、依赖、文件清单、构建回执及
四个 ELF，再将 512 MiB 公共区复制到新建私有工作盘，回读摘要并检查分区边界。
临时账户和工作盘随本轮销毁。输出只含产品画面、工件标识、检查结论和等待时间。

系统沿用常驻桌面 C 候选 `cb82d125ababd8df` 的全部 3,204 个源文件，两份清单的
`sources` 逐项相同。启用 Pumpkin 专项配置后 build ID 为 `0ceed7110eee3a80`。
系统清单绑定 3,155,152 字节的 `mobius-session.elf`。四份本地构建回执都要求
`-DXOS_RESIDENT_SHELL=ON` 和对应 ELF 摘要。测试前后复核系统绑定、原盘、
profile、三份 XPK、四份 ELF 及回执、夹具和直接复用的测试文件。

使用 macOS arm64、Python 3.12.15、Pillow 13.0.0、NASM 3.02、
x86_64-elf GCC 16.2.0 和 QEMU 11.1.2。客体为 pc-i440fx-10.0、TCG、
qemu64,+rdrand、单核、512 MiB、ATA、标准 VGA。下例中 `SRC` 表示按
普通系统清单恢复的源目录，`APP` 为候选安装盘与 XPK 所在目录，`ELF` 为
四份 ELF 和回执所在目录，`OUT` 是尚未创建的独立输出目录。

```sh
(
  cd "$SRC" &&
  python3 -B scripts/build.py --pumpkin-anchored-probe --pumpkin-native-login \
    --pumpkin-user-login --pumpkin-mu1-session-elf "$ELF/mobius_session.elf" \
    --output-dir build/pumpkin
)
export XOS_QMP_TRANSPORT=pipe
python3 -B tests/pumpkin_mu2_qt_guest.py --system "$SRC/build/pumpkin" \
  --build "$ELF" --disk "$APP/disk/installed.img" --profile "$KIT/profile.json" \
  --mobius "$APP/mobius.xpk" --notes "$APP/notes.xpk" --demo "$APP/qt_demo.xpk" \
  --output "$OUT"
```

桌面输入经 QMP 模拟鼠标和按键。每个状态要求两次连续的 800×600 扫屏均满足
该状态的条件，保存第二帧 PNG。Dock 以图标颜色和文字区域亮点判定，应用以标题
圆点、标题字形和内部控件识别。计数器以中心数字的像素差确认变化，关闭 Notes
和 Quick Note 后再次逐字节核对数字区域。Notes 以首行亮点检查输入，以三组按钮
的亮点检测未保存提示。各步等待时间包含采样间隔和宿主调度。

## 结果和边界

本轮通过。新账户登记后代际为 2。图形登录进入带 Welcome.txt 的常驻 Dock，
点 Qt Demo 后观察两个独立窗口。点 Increment，数字由 0 变为 1。随后从 Dock
启动 Notes，点击编辑区并键入 `ab`。点标题栏关闭后同时出现保存、丢弃和取消。
选择取消，正文仍为 `ab`，三个按钮收起。再次关闭并丢弃，Demo 两窗重新可见。
先关 Quick Note，再关 Counter，回到带 Dock 的桌面。点空白处后用 Ctrl+Q 注销。
同一临时安装再启动一次，执行 `login` 认证通过。注销和再认证后均核对完整代际标记
与初次登记结果相同。

`src/user/pumpkin/native_login.cpp` 的正常返回要求控制器干净退出、持有者确认登出
并完成回收。`tests/fixtures/pumpkin/durable_probe_supervisor.cpp` 在成功返回前还要求
监督器两次读取的空闲页、任务数和完成项分别相等。私有协议返回通过标记，未导出
这三项的具体数值。独立重算 11 张 PNG 的摘要和图像尺寸，核对计数器由 1 至最后
一个窗口关闭前的三张可读帧中数字区域完全相同。编辑、提示、取消和二次提示四帧
的首行比空白文档多出 110 个共同亮点。人工核图可读到 `ab` 和 2 characters。

专用构建首次使用普通 build 路径被构建器拒绝，改用隔离的 build/pumpkin 成功。
第一次试跑登记后，离线对照发现 NEW DOCUMENT 灰字无法满足白字阈值，
主动中断并改为标题栏圆点、标题字形及工具栏按钮共同判断。下表来自新建私有盘的
完整第二轮。并发 TCG 负载下冷启动等待较长，尤其是 Qt Demo，表中等待仅代表
该样本。本轮未测在线撤销、保存落盘、再次进入图形会话、四核或生产身份配置。
下一步在固定负载下按装载阶段计时，并以相同安装盘复测。

## 交付摘要

| 工件 | SHA-256 |
|---|---|
| Pumpkin 系统清单 | `f3088f21cc18ee0f13c13a1f408598d3ad66a523435f6772f5881e15c777ddda` |
| Pumpkin ISO | `0845ce85fddf14e0d5471048806befb350ce1432fe6cac57539e62a4addb3799` |
| Widgets Kit 清单 | `3297816e09fa0147d3e40be86d7861803d2bfd5c7bb48e4dd326a2185f9a5343` |
| glibc SDK 清单 | `9bd27efae657fa4bbc38fff4602f26f82e53f664c09a5363d6084f50efcc64b1` |
| profile.json | `48a1366917b9f7d931d65ed6579921abb5495c253d7857bb6817866e87bc9d4c` |
| 安装盘 | `66c5849ae00bbd167f41b1d39d6687e43c268a240bae1ea2df902129fc155c0a` |
| 安装盘报告 | `f2d608dcf26fac0160712269eca48acc8281ac06b33806a8a5e5afc37e904b4d` |
| xos.mobius XPK | `6418953d138314321efa6bb5fd51679372c5c7848ff6af2877159aed91c7aa91` |
| xos.notes XPK | `b560e57207de6684193e06f0ae8d107dc381654fbd7038e94b836e5e0151c39c` |
| friends.qt_demo XPK | `415aff80ad5eafd9727c75aa19989d8479ce1782f53751e0432281a63944f592` |
| mobius.elf | `5517ad7f92b2f99997c50b0b5f748421019213183a629210c118d55ca1bbca23` |
| mobius-session.elf | `5873fb611c7e5636c27103bee6b56609a82c988d67cc115c4de5f7f3b41f957c` |
| notes.elf | `69f879f730a8dc8fbe7b90adc3a849ea3c81c80bba0e60fb9ca2fff0b03879db` |
| qt_demo.elf | `6012922f6d1ed689771ba7aa680dc4b7c28c68cfa17eb741ba122b813448887e` |
| pumpkin_mu2_qt_guest.py | `5e5e198fc1f0ac3e1e044742f1d8339526cf917f3badac1d9b302060f0cd5a9e` |
| 本次 report.json | `9ae9aad899bc058848cf8019f20c36672d5e6845401e7541f1594c30ce3ca7a3` |

| 画面 | 等待秒数 | PNG SHA-256 |
|---|---:|---|
| desktop | 213.502 | `47912cca4c67c50faa532e74dfc51e82b18517a5a7d7b4258c75d7bf1d1a9dd7` |
| demo | 437.768 | `e3df34517cbbae56317c55f62f1fac99e3c946ef3b991c7ee90b21c1f92a30e6` |
| increment | 4.084 | `c8c1f4ebfd6be634c363acd30a6f0420d51d524ab236ae06973a74aea9e11665` |
| notes | 249.757 | `e56d6c74ed5f12f75183df8ec37dd1bb4c94438ae3d4c9cf1dc8155bdde58c8b` |
| edited | 4.826 | `8d36b3cc99bb8f0102142d17a73faf95beaa9d374bca5c225451728552aba99e` |
| unsaved | 3.854 | `df585478b2c6277d5704eaa8f53fd65f753fbd8d52b7b8a12db6ebea4fb8dd94` |
| cancelled | 6.048 | `c9c0d536814d7a8e3691afd537b8c6a308cf8bd9b20fe7508903ea45ee9912ce` |
| confirm_again | 5.941 | `5e0f62966dc0e6fa6108e3ad052b273d133fdf1f2c74f180d804a97b10b892bc` |
| demo_survived | 5.467 | `a600443bb9df4b2d8d62474d5787ab95cdb6f7f4ff38af01144fab5f4b296055` |
| counter_only | 3.52 | `bbd2622ffb136e6ce15d133053974c13f10c32af402e83d926becea6c3cc1e26` |
| dock_after_close | 1.177 | `82c4d68105109b951da20b285cdf5d61c8c744dcebe71a6cf36114a1afb8dae0` |
