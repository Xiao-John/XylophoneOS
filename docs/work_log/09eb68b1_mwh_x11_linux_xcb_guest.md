# 09eb68b1 MWH X11 Linux XCB 客体

2026-12-27。基线 `ad6aca116ad0` 加本轮 [MWH 显示传输](ca370150_mwh_x11_transport.md)、
用户态协议桥和下列客户端文件。单核、四核 XOS 各完成两次启动及两项权限检查。
同一个 Linux ELF 在独立 Ubuntu 内核与 Xvfb 下完成两次对照。
两种入口和两档 CPU 的红绿窗口 RGB 均与 Linux 对照逐字节相同。

## 输入及重放

- [XCB 输入锁](../../tests/fixtures/mwh/x11_inputs.json)固定 Ubuntu 22.04 amd64
  在 2026-12-09 快照中的六个包，选取两个头文件和五个共享库。原版 libxcb 1.14
  与 Xau、Xdmcp、libbsd、libmd 按 SONAME 写入临时用户根，字节与上游普通文件相同。
  [组件登记](../../licenses/components.json)记录这组资格输入以及五份原包版权页。
- [准备器](../../scripts/prepare_mwh_x11_inputs.py)复核包、所选成员、版权页、
  [运行库锁](../../tests/fixtures/mwh/dynamic_inputs.json)和
  [头文件与 CRT 锁](../../tests/fixtures/mwh/thread_inputs.json)。
  宿主独立改变 libxcb、替换头文件、增加额外头文件、改变 Scrt1.o 和替换 libc
  共五项均被拒绝。仓库材料检查 `python3 -B scripts/license_audit.py --repository-only`
  在整合提交前通过，新增源码由整合组暂存后再核。
- [Linux 客户](../../tests/fixtures/mwh/x11_probe.c)通过 glibc 和 XCB 创建 320×200
  窗口，校验 X11 版本、根屏、Expose、输入焦点和键盘所属窗口。
  [客体入口](../../tests/mwh_x11_guest.py)从系统 SDK 重建 MWH 和独立 Linux ELF，
  写入一次性 512 MiB FAT32 盘，用 QMP 发 A、Q 并读取扫描输出。每轮输出
  `report.json`、`x11_serial.log`、两份构建回执和每个入口的三张 PNG。

以新目录作为 `OUT`，`SYSTEM` 指向与当前源码对应的系统构建。实测宿主为
macOS arm64，Python 3.12.15、x86_64-elf GCC/G++ 16.2.0、QEMU 11.1.2 TCG。
系统由 `python3 -B scripts/build.py --quiet-demos-on-launch` 构建。

```sh
python3 -B scripts/prepare_mwh_inputs.py --output "$OUT/ubuntu"
python3 -B scripts/prepare_mwh_thread_inputs.py --output "$OUT/headers"
python3 -B scripts/prepare_mwh_x11_inputs.py --output "$OUT/xcb"
for cpu in 1 4; do
  python3 -B tests/mwh_x11_guest.py --system "$SYSTEM" --inputs "$OUT/ubuntu" \
    --thread-inputs "$OUT/headers" --x11-inputs "$OUT/xcb" \
    --cpus "$cpu" --output "$OUT/guest-$cpu"
done
```

## XOS 结果

两档都在 `interactium-start` 后从 xsh 操作。独立的 `exec-driver /bin/mwh --x11 /bin/x11_probe`
没有桌面委托，返回 125。普通 `exec-driver /bin/mwh /bin/x11_probe --disabled`
确认 DISPLAY 缺失、socket 返回 ENOSYS，正常退出。

`interactium-session /bin/mwh --x11 /bin/x11_probe --path` 先确认 X1 被拒绝，
再连接 X0 并交给 `xcb_connect_to_fd`。去掉 `--path` 时，原版 `xcb_connect(NULL)`
直接解析 `DISPLAY=:0`。每次真实出现五次 writev、六次 recvmsg 和十一次 poll，
A 和 Q 各在 poll 停驻后唤醒。第一次 Expose 画红色卡片，A 变绿并填满进度条，
Q 销毁窗口。两轮逐一核对桌面六池回零，逐一核对进程资源恢复到服务基线，
停服后回到启动前值。

| vCPU | 初始 / 最终空闲页、任务和完成记录 | 服务运行时基线 | 原始串口 SHA-256 |
| --- | --- | --- | --- |
| 1 | 129442 / 2 / 0 | 123194 / 4 / 2 | `ec25898269da852ae68ddb25f65ddb73960a0cbeaa792d381907bf8b79981eb4` |
| 4 | 129441 / 2 / 0 | 123193 / 4 / 2 | `fa6e1d147621e60e2f53ede2ed77f04f186f76676a374e0c90cd856b74f9de81` |

自动连接的库探测 `getpeername`（52）、`getsockname`（51）返回 ENOSYS 后仍可建立
本地连接。显式路径未触发这两项。两种入口初始化 glibc 时 `rseq`（334）返回
ENOSYS。以上是本次快照的实际返回。范围限于单窗口、有限 X11 核心绘制与键盘，
完整桌面应用、输入法、多窗口及长压力留给后续独立验收。

## Linux 对照

另起独立 Linux x86-64 虚拟机，Ubuntu 5.15.0-25-generic、Xvfb
`2:21.1.3-2ubuntu2`、libxcb-xtest `1.14-3ubuntu3`。仅 Linux 侧的
[对照驱动](../../tests/fixtures/mwh/x11_control.c)监视 MapRequest、映射并分配焦点，
通过 XTEST 发送按键，通过 XCB GetImage 读出 RGB。对照使用独占显示 0 和空闲
X1 路径。首轮对照中 X1 不存在，Linux 返回 ENOENT，显式路径用例提前退出，
自动入口通过。最终对照由驱动在 X1 绑定一个未监听的本地套接字，取得与 MWH
相同的 ECONNREFUSED 错误。两种入口均输出 `LINUX_XCB_CONTROL_PASS` 并返回 0。

在装有 Xvfb、XCB 和 XTEST 开发包的隔离 Linux x86-64 环境执行以下命令。
`OUT` 为上述输入和客体输出的绝对根目录。实测使用私有 initramfs，将同一
解释器和库按标准 Linux 路径放置，以下显式指定它们以便在普通 Linux 路径复现。

```sh
cc -std=c11 -Wall -Wextra -Werror tests/fixtures/mwh/x11_control.c \
  -lxcb -lxcb-xtest -o "$OUT/x11_control"
export DISPLAY=:0
Xvfb :0 -ac -noreset -nolisten tcp -fp built-ins -screen 0 800x600x24 -extension GLX +extension XTEST &
server=$!
trap 'kill "$server"' EXIT
sleep 2
runtime="$OUT/ubuntu/rootfs"
install -m 755 "$runtime/lib64/ld-linux-x86-64.so.2" "$OUT/ld-linux-x86-64.so.2"
libs="$OUT/xcb/rootfs/lib/x86_64-linux-gnu:$runtime/lib/x86_64-linux-gnu"
for mode in path display; do
  mkdir "$OUT/linux-$mode"
  (
    set -e
    cd "$OUT/linux-$mode"
    set --
    if [ "$mode" = path ]; then set -- --path; fi
    timeout 30 "$OUT/x11_control" "$OUT/ld-linux-x86-64.so.2" \
      --library-path "$libs" "$OUT/guest-1/linux/x11_probe.elf" "$@"
    sha256sum red.rgb green.rgb
  )
done
```

窗口包含 5,328 个浅色字形像素。红色填充 36,528 像素，绿色填充 38,448 像素。
Linux 两轮 GetImage 与 XOS 四轮对应帧的 RGB 摘要如下。关闭状态仅核 XOS，
确认 64,000 像素回到桌面底色。

| 内容 | SHA-256 |
| --- | --- |
| 系统源快照 | `f0af94c98b99b6752b92d6de1667b0a3912f69e5693e790879f9dcd6a1b87a1d` |
| 系统 ISO | `0efea8ba78a79e7c47936e178ead7df78b8d5bc39fb1ac2758c53ec396bbb366` |
| 系统 SDK 清单 | `baeb317e3b63c95c852e7428879b6fdbf4ecf3474762670b2e1f656af00bccb1` |
| MWH 原生 ELF | `9443e98bb8817d84cfc805985e0e1f5f867183ac868cc4fa6a148aefedfe432f` |
| 两系统同用的 Linux ELF | `cc0d8b417744c161e68a8bf279bff8ecdbb58bab8e6488bc953f2ad70661a7f0` |
| Linux 对照串口 | `c245516e07b079aa4bbd55060028fc4936e857b24ac9d7b3df9f9eecc0bfa676` |
| 红色窗口 RGB | `a140db09c3fd782acb82b8222c5547bfacd2a59dd5b82cb0d40fb2cacd07c725` |
| 绿色窗口 RGB | `cc0a49bec15f1893cf0b5162cee77a3345396ccb56af8f3a43f6b6313dc3b62a` |
| 关闭后窗口区域 RGB | `fee4f269c589a53fdd670ea7ab14687c7443f6c69e4a2d7ef318ff44091c883b` |

对照驱动为随后加入的独立 Linux 测试源，未进入本次 XOS 镜像。
下一轮可在支持查询本地套接字身份后复跑同一入口，继续核验真实 XCB 回退路径和像素。
