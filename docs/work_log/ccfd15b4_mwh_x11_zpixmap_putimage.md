<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# ccfd15b4 · MWH X11 ZPixmap PutImage

2026-12-27。基于 `b151c41da4681893f9b02d8730e22493e3c27b32`，
将本组七个实现和测试文件叠加到独立快照构建。单核、四核 XOS 和对应的
独立 Ubuntu/Xvfb 均通过，范围为 `passed_subset`。
[扫描输出与串口](../reports/mwh_x11_zpixmap_1227/README.md)保留原始 PNG 和串口派生文本。

## 实现及边界

[私有 X11 连接](../contracts/mwh_dynamic_profile.md#私有-x11-连接)
采用 [X11 核心协议 PutImage](https://xorg.freedesktop.org/archive/X11R7.7/doc/xproto/x11protocol.html#requests:PutImage)
的 ZPixmap 格式。`src/user/mwh/x11_protocol.hpp` 依据原图宽高核对请求总长度，
再将有符号坐标裁到窗口，按未截短的行距定位可见像素。每个像素的高字节为填充，
复制进 Interactium 时将 alpha 置为 255。`x11_bridge.cpp` 沿用已有脏矩形、
分块上传、提交和五秒截止时间，不新增 ABI。未映射窗口及完全在外的区域不会提交。

`tests/mwh_x11_protocol.cpp` 的 ASan/UBSan 四组通过。覆盖 16 KiB 整帧和
同一批次的后续请求、逐字节分片、错误格式、depth、padding、失效 GC 和 drawable、
长短不符及大尺寸乘法、负坐标和右下裁剪、提交中断断开、背压和重连。

`tests/fixtures/mwh/x11_probe.c` 在 Ubuntu glibc 与 libxcb 上调用
`xcb_put_image_checked`，先检查握手公布的像素格式。P 键按顺序上传
65 × 61、41 × 35、37 × 28、21 × 9、35 × 23 五个不同的像素矩阵。
前两个部分重叠，第三个越过右下角，第四个完全不可见，最后一个从 (-7, -5)
开始。各通道随坐标和区域变化，高字节也变化。客户端核对每次提交的协议错误。

`tests/mwh_x11_guest.py` 从 QEMU 扫描输出取 320 × 200 窗口，按独立计算的
完整 RGB 结果逐字节验证。构造预期字形时首次离线检查发现底行宽度不符，
修正后红、绿、关闭三张参考图均与前次留存扫描输出吻合，再冻结构建。
`tests/fixtures/mwh/x11_control.c` 及 `tests/mwh_x11_linux_control.py`
在另一个内核运行同一份客户 ELF，使用 XTEST 键盘输入，GetImage 读取每帧。
每档 CPU 两个入口各三帧，共 12 对 192,000 字节 RGB，SHA-256 均相同。
另核对四张 XOS 关闭帧。GetImage 仅由 Linux 对照读取。

## 实测

| vCPU | 初始和最终（空闲页/任务/完成项） | 图形服务基线 | 路径与 DISPLAY |
|---|---|---|---|
| 1 | 129436/2/0 | 123187/4/2 | 红、绿、上传、关闭通过 |
| 4 | 129435/2/0 | 123186/4/2 | 红、绿、上传、关闭通过 |

显式路径与 DISPLAY 两个入口均各执行 22 次 writev、12 次 recvmsg 和 34 次 poll。
每个窗口退出后，进程计数恢复为服务基线，授权、附着、会话、窗口、绘图对象和
待发输入六池归零。无桌面授权的启动失败并返回 125，禁用 X11 的探针返回 0。
四次连接均仅报告 rseq（334）未实现。范围限单个窗口、默认 GC 复制、深度 24、
每像素 32 位。其余格式、多窗口、完整 Linux 桌面程序和长稳未运行。
后续可增加逐行分片的大图消费者，核对持续重绘时的队列背压和输入延迟。

对本次新增报告单独执行 `tests/report_manifest_check.py` 的 `check_reports`，
9 个叶文件均通过。全库扫描另报 12 个历史目录共 19 项错误，已核对这些目录与
基线提交一致。`tests/check_public_evidence_paths.py` 扫描本批 19 个文件结果为
`PUBLIC_READY`，三处待复核的临时路径均为 X11 接口路径或 Linux 客体内的工作目录。

## 输入和重放

macOS arm64、Python 3.12.15、Apple Clang 21.0.0、x86_64-elf GCC 16.2.0、
QEMU 11.1.2 TCG。XOS 使用 512 MiB，Linux 参考系统使用 384 MiB、
Ubuntu 5.15.0-25-generic、Xvfb 21.1.3、Ubuntu glibc 2.35 与 libxcb 1.14。
[原版客户输入](09eb68b1_mwh_x11_linux_xcb_guest.md)和
[Linux 对照工具锁](../../tests/mwh_linux_control_inputs.py)确定运行库和对照包。
下列变量指向已校验的运行库、头文件、XCB、Ubuntu 内核、BusyBox、包缓存及空输出目录。
Linux 对照解释器需要 Pillow。

```sh
export XOS_QMP_TRANSPORT=pipe
ASAN_OPTIONS=detect_leaks=0 python3 -B tests/mwh_x11_protocol_host.py --sanitize
python3 -B scripts/build.py --quiet-demos-on-launch
for cpu in 1 4
do
  python3 -B tests/mwh_x11_guest.py --system build --inputs "$UBUNTU" \
    --thread-inputs "$HEADERS" --x11-inputs "$XCB" --cpus "$cpu" --output "$OUT/guest_$cpu"
  "$PYTHON" -B tests/mwh_x11_linux_control.py --guest "$OUT/guest_$cpu" --inputs "$UBUNTU" \
    --thread-inputs "$HEADERS" --x11-inputs "$XCB" --kernel "$KERNEL" --busybox "$BUSYBOX" \
    --packages "$PACKAGES" --output "$OUT/linux_$cpu"
done
```

## 原件标识

以下为本次运行的原始文件标识。公开串口只统一换行、去除行尾空白和补终止换行。
公开目录由独立平铺根清单核验。

| 输入或结果 | SHA-256 |
|---|---|
| 系统源码 | `6331ac101067034f7a2fa41ff2e75efa2e813aa3744291683ac977a92304d5a3` |
| 系统清单 | `eb43e7fc646e5e366bcc87128fe4a9e0b125de12db78888de5f756141b5d1653` |
| ISO | `d87b553555bec73e695778983cfb2d98a466a23a2ae34ab1abbadb88c53148d5` |
| SDK 清单 | `ac708d4a5a86c7ec5aeee10a58bb9527a8cc1ba2c294f58466f63ed9a4c7ee33` |
| MWH ELF | `21666e018441d63e5daaab721cec550fcaa967f12ce58c0b6986d4f495372dc2` |
| 同一 Linux 客户 ELF | `1f2ba8e09eb0fb8287d3e679f9d8b07444dc0a5ef980a25deebdba85e58fd26d` |
| Ubuntu 内核 | `f429529f3a54a26a737f8ff8d4087702e88218fe906da91fdc80c76a225ae31b` |
| Linux 对照 ELF | `2c1b56807d0569879f38d497406daf2bc7622464f6e7635390a439d45e5cc09f` |
| Linux initramfs | `002bf80b19dd683599870db4f1ebe4c455802b9b8c3ba52f4a57c6ed315c1f7d` |
| red 窗口 RGB | `a140db09c3fd782acb82b8222c5547bfacd2a59dd5b82cb0d40fb2cacd07c725` |
| green 窗口 RGB | `cc0a49bec15f1893cf0b5162cee77a3345396ccb56af8f3a43f6b6313dc3b62a` |
| image 窗口 RGB | `edfecd593174c62495edda61a86f120279ce2a6d8057612e3029c34e8e89b05f` |
| closed 窗口 RGB | `fee4f269c589a53fdd670ea7ab14687c7443f6c69e4a2d7ef318ff44091c883b` |
| XOS 1 核串口 | `cffea62c44a3940eb6f3c4cae382237a467645e06b8c0e7c6a77ee2aa91dc5dd` |
| XOS 1 核报告 | `e1e8e6f330fe3594b2aa9115c0ed6c74faad926817ed6db84243a43dcaa6b3b9` |
| Ubuntu 1 核串口 | `868a97c3051bdaf12f8ffb69e55364de56f18fc20623c88241726a3721225ebd` |
| Ubuntu 1 核报告 | `d6e657f616dce1d025706cff07c5d80a99bc06975cce3bd119ec78318ed13103` |
| XOS 4 核串口 | `f06cda37f8438be9d326ab14e31fc7c8f668005f2b64b1b8f1fdb217fd6d72a9` |
| XOS 4 核报告 | `998f8b113c64b88df06200066d69c8adcb5acf819f14eb67dafd71173927d897` |
| Ubuntu 4 核串口 | `d61635a8dff510e4e830fb205e5d4866d63e8a6eaadbcc186b6a70f7e1114618` |
| Ubuntu 4 核报告 | `5981d9e8573b5b66bd5950b26257c8e9d21de48b9671b4d6d52b1df7115646b0` |
