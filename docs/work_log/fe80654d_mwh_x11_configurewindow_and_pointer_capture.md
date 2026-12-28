<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# fe80654d · MWH X11 窗口移动、调整大小与输入

2026-12-27 至 28。基于 `378ae731f609ee2d0563a654621d61b9ec51d332`，在独立冻结目录叠加
本组 7 个 X11 实现和测试文件构建。沿用原生 Interactium configure 和输入消息。
[窗口扫描输出与串口](../reports/mwh_x11_configure_1227/README.md)

## 协议与调用

- [X11 桥](../../src/user/mwh/x11_protocol.hpp)解析核心请求 12，先校验完整长度、
  XID、掩码和几何，再调用[原生窗口](../../src/user/mwh/x11_bridge.cpp)。
  [ConfigureWindow](https://xorg.freedesktop.org/archive/X11R7.7/doc/xproto/x11protocol.html#requests:ConfigureWindow)
  仅移动时保留像素，大小改变时采用默认位重力 Forget。原生窗口保留交集，
  桥因此重画整个新背景。完成后按掩码投递 ConfigureNotify 和 Expose。
  协议错误保持原几何，原生失败关闭连接。完整边界见
  [私有 X11 连接](../contracts/mwh_dynamic_profile.md#私有-x11-连接)。
- 原桥使用当前修饰状态，按下 Ctrl 时该位已经置位。X11 的
  [键鼠事件](https://xorg.freedesktop.org/archive/X11R7.7/doc/xproto/x11protocol.html#events:KeyPress)
  需要事件发生前的状态。桥记录前一采样值，对切换中的修饰位填入旧状态。
  增加 Lock 和 14 个 E0 键，键码取自锁定 Ubuntu `xkb-data` 的 evdev 表。
  指针按 Motion、ButtonMotion 和前三个按钮各自的移动掩码筛选。
- [普通 Linux 客户](../../tests/fixtures/mwh/x11_probe.c)在 P 键上传彩色图像后，
  M 键先发带位置与零宽度的非法变更，核对 Value、请求序号及未变几何。
  接着移动窗口，按下鼠标左键并拖出窗口后释放时放大，D 键重绘，S 键缩小重绘。
  改变后的 GetGeometry、ConfigureNotify 参数与请求序号逐一核对。位置改变不请求重绘。
  还检查越界移动和释放时的根坐标 (411, 350)、窗口坐标 (-16, 304)、
  按钮状态和所属窗口。Ctrl、Shift、Left 按下再反序释放，状态值依次为
  0、4、5、5、5、4。Q 键松开才退出。
- [XOS 端](../../tests/mwh_x11_guest.py)用 QMP 注入 PS/2 输入，每帧对照
  800 × 288 的完整上方带区，覆盖窗口、新旧位置和露出的桌面，指针停在带区外。
  [独立 Ubuntu 对照](../../tests/mwh_x11_linux_control.py)使用同一 Linux ELF，
  [XTEST 驱动](../../tests/fixtures/mwh/x11_control.c)映射和赋焦后放弃父窗口的
  重定向，核对每帧几何，通过 GetImage 取得完整窗口 RGB。控制器独立重读
  XOS 的扫描输出，核对窗口位置、大小、原始 RGB 及两端事件顺序。

## 验证与复现

macOS arm64、Python 3.12.15、Pillow 13.0.0、Apple Clang 21.0.0、
x86_64-elf GCC/G++ 16.2.0、QEMU 11.1.2 TCG。XOS 512 MiB，Ubuntu
5.15.0-25-generic 384 MiB、Xvfb 21.1.3、glibc 2.35、libxcb 1.14。
[Linux 输入准备](09eb68b1_mwh_x11_linux_xcb_guest.md)与
[独立对照包](4d2611d1_mwh_x11_linux_reference.md)中的锁保持不变。
`OUT` 指向已按上述步骤准备的输入目录，输出子目录需尚未创建。

```sh
export XOS_QMP_TRANSPORT=pipe
python3 -B tests/mwh_x11_protocol_host.py
ASAN_OPTIONS=detect_leaks=0 python3 -B tests/mwh_x11_protocol_host.py --sanitize
python3 -B scripts/build.py --quiet-demos-on-launch
for cpu in 1 4
do
  python3 -B tests/mwh_x11_guest.py --system build --inputs "$OUT/ubuntu" \
    --thread-inputs "$OUT/headers" --x11-inputs "$OUT/xcb" --cpus "$cpu" \
    --output "$OUT/guest-$cpu"
  python3 -B tests/mwh_x11_linux_control.py --guest "$OUT/guest-$cpu" \
    --inputs "$OUT/ubuntu" --thread-inputs "$OUT/headers" --x11-inputs "$OUT/xcb" \
    --kernel "$OUT/boot/vmlinuz" --busybox "$OUT/boot/busybox" \
    --packages "$OUT/packages" --output "$OUT/control-$cpu"
done
```

[生产解析器宿主测试](../../tests/mwh_x11_protocol.cpp)普通、ASan/UBSan 各六组通过。
新增检查包括未映射窗口、负坐标、无实际变化、事件掩码、零和过大尺寸、
兄弟关系、越界堆叠模式、几何变更和重绘时断连、双 Shift、右 Ctrl、Lock、
重同步与按键过滤。额外临时宿主夹具对全部 65,536 个有符号横坐标依次移动并
逐次查询，跨两次线路序号回绕，窗口像素和首次提交计数保持。

首次 Linux 探索中，Xvfb 响应 XTEST 首次按键还产生两条 MappingNotify，
客户端将第一条当成意外事件，显式路径返回 25。客户按键码处理输入且不缓存
键盘布局，改为接收并记录此类通知。新 ELF 在两种地址上均通过。对 Linux
单核预跑和正式串口副本各修改 3 项几何、7 项事件、退出码、地址和 7 项像素摘要，
19 项错误均被对照检查拒绝。

首轮 XOS 单核正式跑完后，缺少桌面委托的拒绝行紧跟在监督器分次输出的
加载前缀后。Linux 对照预检只匹配行首，拒绝了这份串口。现在仅在完整的
`MWH_X11_LAUNCHER_DENIED -1` 前允许精确的进程加载前缀，其他 X11 事件
仍逐行匹配。在 XOS 结果副本分别改变四项几何、四个右下角像素和三项输入标志，
连同对应的 PNG 或串口文件摘要一起修改，11 组均被独立复核拒绝。

## 客体结果

系统 `66eef3db2570d93d` 在 1 和 4 vCPU 各跑一次 XOS 和一次独立 Ubuntu。
每档 XOS 都核对缺少委托返回 125、关闭显示时连接不可用、显式路径以及
`DISPLAY=:0` 自动选择抽象套接字。后两项分别经过 poll 等待和唤醒，
四次窗口运行均有 writev、recvmsg、getsockname 和 getpeername。
两种地址每次都检查 7 帧及关闭后 1 帧，共 32 次完整带区比对。Ubuntu
逐窗核对 7 帧，28 组整窗 RGB 与 XOS 一致。两端客户全部退出 0。
XOS 记录的未实现系统调用仅 334（rseq），此版 glibc 使用回退路径。

每个用例都回到桌面基线，委托、关联、会话、窗口、绘图资源和待发送输入
六项均为零。关闭桌面和显示服务后恢复启动基线。下表为可用页、任务和完成
记录。此组覆盖单客户单窗口。后续通过发行版自带的 Xlib 图片程序检查大量
分片上传和应用自身的输入、退出逻辑。

| vCPU | 服务启动前及退出后 | 每个用例完成后 |
|---|---|---|
| 1 | `[129436, 2, 0]` | `[123187, 4, 2]` |
| 4 | `[129435, 2, 0]` | `[123186, 4, 2]` |

## 原件标识

以下记录原始字节的 SHA-256。公开串口文本按 LF 规范化换行，去行末空白与
首尾空行，补一个终止换行。公开 PNG 是原件。公开目录各文件按
[根清单](../reports/mwh_x11_configure_1227/manifest.json)核对。

| 输入或结果 | SHA-256 |
|---|---|
| 系统源码 | `66eef3db2570d93d1bfb3e576662be16bcc075c23c67aa19e67e7db9356eff80` |
| 系统清单 | `7a33df8ee25d8f367aa0b37757bc2436b3bd1d480496bdf22ea2d61a5c0a9fa8` |
| ISO | `2d486eece926105fd3c2e6453765b8e1e707bf8407a4c85b6af84bd1d8eb4c0d` |
| SDK 清单 | `5d47f161d132e9b866af699edda219d042e17384a23483f49ef017fe1877f0a8` |
| MWH ELF | `bb288bddfa66b3ac118e07602ae0fa34575a5ca52f0117c6de462311ffde5ad7` |
| Linux 客户 ELF | `d76c674fd4e5ad264b4ab83985d86d0fbf9b4463709df5ba25ebcadb4bdb25c8` |
| Ubuntu 内核 | `f429529f3a54a26a737f8ff8d4087702e88218fe906da91fdc80c76a225ae31b` |
| Linux 对照 ELF | `2d0bc45365b191072f3e945a5be39125c33e7d472b47bd86a49a183767a6f234` |
| Linux initramfs | `329208e9d820d4814bd59006ead98244377a983681f972e51e4b0f5ae6481465` |
| red 窗口区域 RGB | `a140db09c3fd782acb82b8222c5547bfacd2a59dd5b82cb0d40fb2cacd07c725` |
| green 窗口区域 RGB | `cc0a49bec15f1893cf0b5162cee77a3345396ccb56af8f3a43f6b6313dc3b62a` |
| image 窗口区域 RGB | `edfecd593174c62495edda61a86f120279ce2a6d8057612e3029c34e8e89b05f` |
| moved 窗口区域 RGB | `edfecd593174c62495edda61a86f120279ce2a6d8057612e3029c34e8e89b05f` |
| cleared 窗口区域 RGB | `84bfa39e59ef5d72ee1d125bc3bb960925d0d84a85d44f1d4ad861e86456f5a0` |
| wide 窗口区域 RGB | `a03909e39063b03e74c56f1149fedd63241ab5e8877d5f6ec9558c04d7cb4cb7` |
| compact 窗口区域 RGB | `ae2943f916e18ebbb77a5a2a04155e2430f29dcadf6d7d5e73cb36e1a9e24416` |
| closed 窗口区域 RGB | `fee4f269c589a53fdd670ea7ab14687c7443f6c69e4a2d7ef318ff44091c883b` |
| XOS 1 核串口 | `0acb678310be36d8807e677b7f66d829f66dfae112c4b3de38727478513faef7` |
| XOS 1 核报告 | `de23622180e5516e9c272cd4996323997439b46e8fd988b5775ebc12aab64b09` |
| Ubuntu 1 核串口 | `d0b8a082482b23cf46534ba7f931a926056e59c8cc9de44ae04cb407ff0e1e3b` |
| Ubuntu 1 核报告 | `129d687083038a27f8eb73288a45479a28eadbf797170f8756d1be2000914f5d` |
| XOS 4 核串口 | `76a9568f4f3ab8bee4e07d1bba0a0754182af5a2fd6984c860b6309b1c08cb55` |
| XOS 4 核报告 | `e553a6f9ad2bdb4e965cd3a83b4b47dc0fcb6fc12e2b34fec632043891d1a71e` |
| Ubuntu 4 核串口 | `91807ccf016beec053689a8894520bb809e07cb73bdaa2f5384c37aff17ad651` |
| Ubuntu 4 核报告 | `0b8360cc5fde3f5fbc649d32ccfa055e283cca5dcffe4746949d02b9d760013d` |
