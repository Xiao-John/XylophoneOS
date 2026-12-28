<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 51db0e8f · MWH 单连接双顶层窗口

2026-12-28。自编的 Ubuntu glibc/libxcb 客户端在同一条 X11 连接上创建两扇重叠窗口，
分别移动、修改标题、重绘和关闭。点击露出的部分切换焦点与层级，关闭前景窗口后
剩余窗口继续响应键盘。见[逐帧结果](../reports/mwh_x11_pair_1228/README.md)。

## 实现

- [私有协议](../../src/user/mwh/x11_protocol.hpp)维护两个 XID 槽，各自保存几何、
  背景、位重力、事件掩码及按钮状态。QueryTree 返回根的直接子窗口和从下到上的顺序。
  窗口与 GC 共用 XID 空间。第三扇窗口返回 Alloc。请求显式调整两窗层级时返回 Match，
  原生激活决定实际层级。修改前校验完整请求，失败时保留原几何。
- [原生桥](../../src/user/mwh/x11_bridge.cpp)在已委托的同一 Interactium 会话中
  使用两个独立对象，每个对象有自己的帧号、脏区和 800 × 600 像素缓冲。
  与上一版 xwud 实测相比，MWH ELF 的 BSS 从 5,481,696 增至 7,401,728 字节。
  取消映射释放对应原生对象，重新映射按背景色初绘。销毁一窗只删除它的属性。
  原生合成器保留被遮挡的像素。
- 启用已有 input_state 能力。GetInputFocus 返回实际聚焦的私有窗口，没有时返回根。
  观察到焦点变化即按各自订阅产生 FocusOut 和 FocusIn。每轮从各映射窗口至多取一条
  待处理输入，按原始目标投递。同轮的两条按序号排列。按对象采样可能合并两次采样间的
  瞬时焦点变化，跨对象队列没有全局原子快照。每次采样前为最多八条指针记录、
  两条焦点记录和两条生命周期记录预留空间。
- [宿主测试](../../tests/mwh_x11_protocol.cpp)普通及 ASan/UBSan 各十组。
  双窗新增覆盖第三窗和重复 XID 拒绝、映射失败、标题隔离、矩形与 ZPixmap 目标、
  层级和几何、按下后焦点转移的释放目标、队列接近上限时的双路输入、销毁与 XID 复用。

## 对照方法

[Linux 客户](../../tests/fixtures/mwh/x11_pair.c)只用 Ubuntu 头文件与库。为两个
窗口分别设置 WM_NAME、GC、颜色和字形。每阶段查询根的 QueryTree、输入焦点、
各窗口几何和标题。检查焦点切换及按钮按下和释放的窗口、根与局部坐标、按键和状态。
窗口销毁后 GetGeometry 和 GetProperty 必须分别返回 Drawable 和 Window 错误。
程序仅在内容改变或收到 Expose 时重绘，并在绘制后通过根窗口属性同步阶段。

[XOS 运行器](../../tests/mwh_x11_pair.py)通过 QMP 发送按键和真实相对鼠标输入。
每次等待客体进入 poll，发送输入，核对唤醒和客户端阶段，再读扫描输出。
[Ubuntu 对照驱动](../../tests/fixtures/mwh/x11_pair_control.c)在独立 Xvfb 客体中
接管映射，在点击露出的区域时提升并聚焦目标，前景窗口销毁后激活剩余窗口。
它通过 XTEST 投递鼠标和键盘输入，在每阶段独立查询层级、几何、标题和焦点，
通过根窗口 GetImage 读取合成结果。两端运行同一客户 ELF、解释器和动态库。

宿主另外用 Pillow 绘制完整的 800 × 288 可见带区。每帧核对 691,200 字节 RGB，
覆盖两扇窗口、重叠区域、已移走或关闭的窗口位置和周围桌面。鼠标在采样前
移到 (400, 300)。关闭两窗的末帧同时检查带区恢复为桌面背景。

## 复现

按 [XCB 准备](09eb68b1_mwh_x11_linux_xcb_guest.md) 和
[Ubuntu 对照准备](4d2611d1_mwh_x11_linux_reference.md) 准备 glibc、头文件、
XCB、内核、BusyBox 和 Xvfb。首次可以给末条命令加 `--fetch` 补齐 Xvfb 锁定包。
`PYTHON` 解释器需有 Pillow，输出目录使用新路径。宿主为 macOS arm64、
Python 3.12.15、Pillow 13.0.0、Apple Clang 21.0.0、LLVM Clang 23.1.8、x86_64-elf GCC 16.2.0、
QEMU 11.1.2 TCG。

```sh
export XOS_QMP_TRANSPORT=pipe
python3 -B tests/mwh_x11_protocol_host.py
ASAN_OPTIONS=detect_leaks=0 python3 -B tests/mwh_x11_protocol_host.py --sanitize
python3 -B scripts/build.py --quiet-demos-on-launch
for cpu in 1 4
do
  "$PYTHON" -B tests/mwh_x11_pair.py --system build --inputs "$OUT/ubuntu" \
    --thread-inputs "$OUT/headers" --x11-inputs "$OUT/xcb" --cpus "$cpu" \
    --kernel "$OUT/boot/vmlinuz" --busybox "$OUT/boot/busybox" \
    --packages "$OUT/packages" --output "$OUT/pair-$cpu"
done
```

## 实测与边界

以 `3626a9161fb6e49203271f7d2171bc8a27a6e3e7` 为基线，叠加本次两份 X11 运行时文件、
构建助手和六份测试代码，在独立目录冻结编译。系统 `40720aa79cd73c21`
在 1、4 vCPU 各跑一次 XOS 和 Ubuntu/Xvfb。两个客户窗口均逐次核过属性、
几何与输入，先关闭 B，再独立操作和关闭 A，双方客户和驱动退出码均为零。
每档各记录一次 socket 和一次 connect，八帧，合计十六组带区 RGB 与 Xvfb 及模型一致。

| vCPU | 服务启动前与退出后 | 两窗关闭且客户退出后 | writev / recvmsg / poll |
|---|---|---|---|
| 1 | `[129432, 2, 0]` | `[122669, 4, 2]` | 64 / 77 / 141 |
| 4 | `[129431, 2, 0]` | `[122668, 4, 2]` | 64 / 77 / 141 |

资源三元组依次为可用页、任务数和完成记录。委托、关联、会话、窗口、绘图资源
及待发送输入均归零。
MWH 的未实现系统调用记录仅有 334（rseq），glibc 使用回退路径。

首轮四核测试在应用启动前遇到一条调度迁移记录插入服务 PID 的等号与数字之间，
导致启动记录匹配失败。[共用 X11 测试助手](../../tests/mwh_x11_guest.py)
现在仅从解析副本去除格式完整的调度迁移行，同时要求两个启动记录唯一、
PID 为正且互异、显示服务引用一致。四份原始串口和 142 个插入位置变体均可解析，
七个残缺、重复或矛盾的记录被拒绝。修正后重新冻结系统并完成两档测试。

用相同输入与导入顺序另建 FAT 工作盘，初始摘要与两档客体一致。通过离线工具
逐个导出 MWH、客户 ELF、解释器和六个动态库共九项，字节均与原始输入一致。
导出后再读镜像，摘要保持。

对正式单核副本逐项改动八个阶段的像素、窗口几何、帧名、校验值和资源记录等，
17 个 XOS 负例均被拒绝。对 Ubuntu 版本、CPU、阶段、焦点、退出状态、程序、
库及八帧 RGB 摘要逐项改动，24 个负例均被拒绝。

本次覆盖单连接、两个直属根的 24 位 TrueColor 窗口。多客户、嵌套窗口、
跨进程选择区和完整窗口管理协议仍待独立验收。

## 原件标识

公开 PNG 保留原件。串口派生文本将换行统一为 LF，去掉行尾空白和首尾空行，
补一个终止换行。公开文件见[平铺清单](../reports/mwh_x11_pair_1228/manifest.json)。

| 输入或原始结果 | SHA-256 |
|---|---|
| 系统源码 | `40720aa79cd73c216bc736d23510c5780aef379ca93026ec5af35e4ed5069072` |
| 系统清单 | `5f77fa5a4da3a85dfc5b0df4f4180e9cb6020036fb7d76bd43609d7cedbb6641` |
| ISO | `d55f930bfc6112197537355039d8549ac886361b337cc93b11916123fc0c0e8b` |
| SDK 清单 | `8051f5d3f8ea82f06e9432bc496b322820b62611351b90db60e3d7478ec601c2` |
| MWH ELF | `3605242c921a0323abb9a3ed3ef7daa040a5539129e8d68fb5aa0be6d7759257` |
| XOS 工作盘初始内容 | `1ee1c35f3fdd0e71fcda1628952d5aa054e27ea5124a956e917e09bafbb38586` |
| XCB 客户源码 | `4b3fb41fe651aef7ae05c2fd7f9e3a9d1cd558e057dc520338c19731575463b1` |
| XCB 客户 ELF | `3c7b4791fe647ab1037a05af80ecf5810acc0be4a8c2376898a44fd953b40f14` |
| Ubuntu libxcb.so.1 | `aabc489094abd96c876d1c989a2da8a8aa6d28f5a676c4a84dd6d0a0c34aec5d` |
| Ubuntu 内核 | `f429529f3a54a26a737f8ff8d4087702e88218fe906da91fdc80c76a225ae31b` |
| Linux 对照源码 | `161b28a614c6264a5e906ba7ce74ecffa6113906bb5180db8d82d5954388214d` |
| Linux 对照 ELF | `7d3d6e6c8f3452cbed6b0a7578d336023b2dca3bb8726ec0724342d5de0e725e` |
| Linux initramfs | `19fe3efc02276753da7de6ca2b7c4eb72bae5f6006d6a890f43b1e8fe5482ceb` |
| XOS 1 核串口 | `2d24d7ba03c10bac40bdcdc0e852bc1bc0439322b5e27143f5371670d14ac735` |
| Ubuntu 1 核串口 | `01f3f2a916ef6028feb08f48b2a3eb0e2b1b7165763da17d2b464feb72fdc3cd` |
| XCB 客户 1 核编译回执 | `95820ebd9b7de05820fdfbe009e9e754766fcd61eafcb30559b4b20992c148f8` |
| MWH 1 核编译回执 | `53f0cc45b1529d14e57578daf9dd2f7874869a389cb0293d9ef86392592773b0` |
| 双方 1 核报告 | `61ccbaa458825e1b1844cd86c9f65e7d20df9950d78a8a17b1c3537bbbd2ba9b` |
| XOS 4 核串口 | `3fbf82cb081b4766b22add1cf9c6dc31f8330f4e01b139e5c3d0039804e279d7` |
| Ubuntu 4 核串口 | `5a30b81c9833ee83cdc5a620c6d92a20056eb5a4606de55ef04ebd2a90090ed5` |
| XCB 客户 4 核编译回执 | `95820ebd9b7de05820fdfbe009e9e754766fcd61eafcb30559b4b20992c148f8` |
| MWH 4 核编译回执 | `53f0cc45b1529d14e57578daf9dd2f7874869a389cb0293d9ef86392592773b0` |
| 双方 4 核报告 | `d30e2f67689e6b50e14b39086703e276935c4e11b38685ba3e24e883fa92101e` |
