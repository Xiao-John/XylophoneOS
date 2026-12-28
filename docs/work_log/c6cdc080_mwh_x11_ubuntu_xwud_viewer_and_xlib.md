<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# c6cdc080 · MWH Ubuntu xwud 图片查看器与 Xlib

2026-12-28。使用 Ubuntu 22.04 amd64 发行包中的 `/usr/bin/xwud` 1.0.5 和
`libX11.so.6`，向 MWH 私有显示提交桌面图片。程序自己读取 XWD、解析参数、
上传图像、等待鼠标或键盘输入并退出。
[客体结果](../reports/mwh_x11_xwud_1228/README.md)

## 输入与来源

- [客户输入锁](../../tests/fixtures/mwh/x11_xwud_inputs.json)绑定 `x11-apps`、
  `libx11-6`、既有 glibc/XCB 与 Xvfb 输入锁、桌面 PNG 和裁剪区域。
  用 Ubuntu Archive Automatic Signing Key (2018) 及 gpgv 复验 Jammy InRelease，
  签名指纹 `F6ECB3762474EDA9D21B7022871920D1991BC93C`。按其中 SHA-256
  分别核过 main 的 amd64 Packages.xz 和 Sources.xz，再核两个二进制包及
  x11-apps 源归档、libx11 dsc。原始 xwud/COPYING 与 libx11-6 版权文件
  见 [xwud](../../licenses/mwh_x11_xwud_copying.txt) 和
  [libX11](../../licenses/mwh_x11_libx11_copyright.txt)。
- 取[本项目的桌面扫描输出](../reports/mobius_resident_1227/desktop.png)
  的矩形 (200, 180, 320, 200)，生成 256,112 字节的 XWD 7。100 字节头为
  大端，12 字节标题，图像为小端 24 位 TrueColor、每像素 32 位。
  客户收到同一文件，默认在 (40, 42) 打开 320 × 200，使用
  `-scale -geometry 400x250+352+24` 在 (352, 24) 放大到 400 × 250。
- [验证程序](../../tests/mwh_x11_xwud.py)在宿主直接从源 PNG 的 RGB 数据建立
  参考图。放大按横纵坐标 `(4*i+1)//5` 取样。XOS 端读取 QEMU 扫描输出，
  比对覆盖整个窗口的 800 × 288 带区，并核对关闭后的桌面。
  [Linux 参考驱动](../../tests/fixtures/mwh/x11_xwud_control.c)在独立
  Ubuntu 客体用 XTEST 发送输入，通过 GetGeometry、WM_NAME 和 GetImage
  取真实客户窗口位置、尺寸、标题和全部 RGB。两端共享相同的应用、输入、
  解释器和动态库字节。

## 私有 X11 实现

- [原子与属性](../../src/user/mwh/x11_properties.hpp)保存核心原子、连接内的
  动态原子、根窗口与单个子窗口的属性。Xlib 可以读取资源配置，声明
  WM_PROTOCOLS 和 WM_DELETE_WINDOW，并设置 WM_NAME、尺寸提示与类名。
  取消映射保留属性，销毁释放子窗口属性，断连重置全部私有状态。
- [协议桥](../../src/user/mwh/x11_protocol.hpp)在消费请求前按操作预留回复空间，
  可容纳 2,016 字节的完整按键映射、1,056 字节的最大属性响应。
  [键盘表](../../src/user/mwh/x11_keyboard.hpp)为核心协议提供双列键符及
  Shift、Lock、Control、Mod1 修饰键，支持 XLookupString 识别 Q 键。
- 支持默认色图、GC 背景色和 NorthWest 位重力。重新设置尺寸时
  [原生桥](../../src/user/mwh/x11_bridge.cpp)和 Interactium 都保留左上交集，
  只在新露出的区域绘制背景并发送 Expose。默认 Forget 仍在尺寸变化后重置全窗。

## 宿主验证

[生产协议单测](../../tests/mwh_x11_protocol.cpp)普通及 ASan/UBSan 各九组。
本次增加计数字节名称、属性类型匹配、追加/前插、分页删除、容量、撤销与
重开、长回复背压、核心键符和修饰键、位重力缩放与分段 Expose。
额外以独立数组模型和固定随机数种子走 800 次几何操作和 4,000 次属性循环，
逐像素或逐字节比较。另对输入锁的版本、来源、交叉摘要、两个软件包、
成员、版权和截图等字段各做单项变更，18 例均被拒绝。

## 复现

按 [XCB 准备](09eb68b1_mwh_x11_linux_xcb_guest.md) 和
[Ubuntu 对照准备](4d2611d1_mwh_x11_linux_reference.md) 准备运行库、头文件、
XCB、内核、BusyBox 和 Xvfb。将 x11-apps 锁定包放入相同缓存，或首次给末条
命令加 `--fetch` 下载缺少的锁定包。`PYTHON` 解释器需有 Pillow。输出目录
使用新路径。macOS arm64、Python 3.12.15、Pillow 13.0.0、Apple Clang 21.0.0、
x86_64-elf GCC 16.2.0、QEMU 11.1.2 TCG。

```sh
export XOS_QMP_TRANSPORT=pipe
python3 -B tests/mwh_x11_protocol_host.py
ASAN_OPTIONS=detect_leaks=0 python3 -B tests/mwh_x11_protocol_host.py --sanitize
python3 -B scripts/build.py --quiet-demos-on-launch
for cpu in 1 4
do
  "$PYTHON" -B tests/mwh_x11_xwud.py --system build --inputs "$OUT/ubuntu" \
    --thread-inputs "$OUT/headers" --x11-inputs "$OUT/xcb" --cpus "$cpu" \
    --kernel "$OUT/boot/vmlinuz" --busybox "$OUT/boot/busybox" \
    --packages "$OUT/packages" --output "$OUT/xwud-$cpu"
done
```

## 实测与边界

以 `fe4aed4e291863858a83492537832808642bdd29` 为基线，叠加本次四份 X11 运行时文件、
三份现有测试的修改及两份 xwud 测试文件，在独立目录冻结并编译。
系统 `ef170738e936c6a2` 在 1、4 vCPU 各跑一次 XOS 和 Ubuntu/Xvfb。
每档先验证缺少桌面委托返回 125、未启用显示时原版应用报无法打开显示并返回 1、
错误 XWD 版本返回 1。两端均对错误头报告版本不符。随后在每档各打开两次
正确图片，原尺寸点击退出，放大窗口用 Q 键退出，均返回 0。四组 XOS 窗口
RGB 与参考模型和 Xvfb 整帧一致。两种尺寸每次都检查关窗后带区恢复。
MWH 记录的未实现系统调用仅为 334（rseq），glibc 采用回退路径。

另在独立临时目录用相同顺序重建工作盘。初始镜像摘要与两档正式跑一致。
通过离线 FAT 导出逐字节复核 MWH、xwud、八个运行库与解释器文件及两份 XWD，
共 12 项。导出后再读镜像，摘要保持。

| vCPU | 服务启动前与退出后 | 每用例完成后 | 原尺寸 writev / poll | 放大 writev / poll |
|---|---|---|---|---|
| 1 | `[129432, 2, 0]` | `[122669, 4, 2]` | 143 / 153 | 211 / 222 |
| 4 | `[129431, 2, 0]` | `[122668, 4, 2]` | 143 / 153 | 211 / 222 |

资源三元组依次为可用页、任务数和完成记录。每个用例完成后还逐项核对委托、
关联、会话、窗口、绘图资源及待发送输入均为零。原 XCB 两种地址的
[移动、缩放与指针捕获](fe80654d_mwh_x11_configurewindow_and_pointer_capture.md)
在同一正式系统和 MWH ELF 上重跑，另 28 组整窗 RGB 与 Xvfb 对照一致。

对正式单核结果副本修改窗口位置、窗内及窗外像素、回收和传输字段，
15 例均被 XOS 复核拒绝。对参考串口的版本、CPU、错误头诊断、应用和库的摘要、
几何、标题、输入方式、退出和图像摘要作单项改变，18 例均被拒绝。
本阶段覆盖单个无边框窗口中的 24 位 TrueColor 图像。多客户、窗口管理器、
完整 X11 扩展和目标即时通信客户端仍待独立验收。

## 原件标识

公开 PNG 保留原件。串口派生文本将换行统一为 LF，去掉行尾空白和首尾空行，
补一个终止换行。公开文件见[平铺清单](../reports/mwh_x11_xwud_1228/manifest.json)。

| 输入或原始结果 | SHA-256 |
|---|---|
| 系统源码 | `ef170738e936c6a2b4f6fdf82f81ddac2dd9383daabf284bfe257b5ddab48c5d` |
| 系统清单 | `de1369cfc9f312d13602f8490ec21af29900fdb655de96a66b7bccf2a32cf70a` |
| ISO | `a9516787181f09e830ffee5efd5fa3388d47cf265f99cfd6463a2f71d2be399f` |
| SDK 清单 | `a05d275e771be19d186a3df46d38b42ca4d9b536a6e85aaabdd1f5eb0a28d76c` |
| MWH ELF | `f1ac7bdd759b124edf8ba09bb4cbbc8966328af7b3835f0e3ab30e01e6fe6b63` |
| XOS 工作盘初始内容 | `c3e1f1fe7db50ad7bbec51392d1e4a79d85ba5997086a698512478b4de7b56a0` |
| Ubuntu xwud | `ee59cd25a1cf2ab24d8106a16ea220d3d7543f4a05e04f7ec35ec03bcbc1b12b` |
| Ubuntu libX11.so.6 | `accc7d288d57529f11372de222fb2f24794bfc51b1af44e0aaf3f0d4a4e2ee52` |
| 输入 XWD | `f299078552f5507bcb49f7e03296c5bd385262ae09f6dfaf98e22a2c6308be5d` |
| Ubuntu 内核 | `f429529f3a54a26a737f8ff8d4087702e88218fe906da91fdc80c76a225ae31b` |
| Linux 对照 ELF | `479dcb0d890dbc44bd75a61f8a9465e50c39d455378d3c2e7e0c312fdf3f2e37` |
| Linux initramfs | `f86822b2bfa1c564ba920f7221cf7c63819890a96e85bf9a82cbdc4bb4ea4b83` |
| 320 × 200 窗口 RGB | `24885706c5151d5bc439c09499af944d79f13ca8e8b21d0c2dcedaa677331137` |
| 400 × 250 窗口 RGB | `50192cf8e205f26fb6ae8cf1943c2f584d5305ce671dbe95ecd9449db35cc407` |
| XOS 1 核串口 | `88eae26cb8c6dbaf8d7876b16d843279873a18b039c5898033633d76cf3bed67` |
| Ubuntu 1 核串口 | `959049b64de834a04ea9c2d360ffc44741cc7c86a3fcbde41ced24d7d12090e2` |
| 双方 1 核报告 | `c35e2af09564fa55640a91d6c6c72b4c11ef222bd07a3fa302a4183fe83c5442` |
| XOS 4 核串口 | `b9bfcd6c995e7997d7f7750566caea27106467d2cbb7aef5b92c133227696877` |
| Ubuntu 4 核串口 | `990b986ef752c9285fba92746d58b5e54a2a25600a7d576a5669c7627a88de50` |
| 双方 4 核报告 | `54ba88c6a4ce27458df6a772a7f56f2be940a7d782543baa0666606c90d60ad5` |
