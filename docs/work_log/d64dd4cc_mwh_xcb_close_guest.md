<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# d64dd4cc · MWH XCB 关闭请求在 XOS 客体内的取消与确认

2026-12-28。接续[协议与构建](db52e1e2_mwh_x11_private_clientmessage_and_wm_delete_wind.md)。
[运行结果](../reports/mwh_x11_close_1228/runs.json)记录系统、SDK、原生程序、
Linux 动态链接器、库和测试源的实际身份。

## 场景

原生启动器通常只给 broker 发放应用凭据。本次使用
[测试启动器](../../tests/fixtures/mwh/x11_close_shell.cpp)，把原有入口与创建子进程的调用
用 GNU ld 的 --wrap 连接，在已正常授权 broker 后，沿用同一控制器按 desktop 角色
启动独立的桌面子进程。它通过正常客户端协议创建背景对象，仅凭 broker 的 PID 和映像代次
查询该应用的窗口。用于处理 Linux 系统调用的 /bin/mwh 是上次静态链接的原版 ELF，
SHA-256 为 `1a915528966ccd689d96577168c650e5b68e8de2f5c5959963e36c774e58f765`。
本次用受控桌面发出管理请求，Mobius 的 Dock 菜单操作仍需单独验收。

[Linux 客户程序](../../tests/fixtures/mwh/x11_close.c)使用 Ubuntu glibc 和 libxcb，
登记 WM_PROTOCOLS 与 WM_DELETE_WINDOW，创建位于 (64, 40) 的 280 × 160 蓝色窗口。
[运行器](../../tests/mwh_x11_close_guest.py)在 poll 阻塞时经 QMP 发送 C 键。
客体程序核对按键释放事件和目标 XID，再通过窗口位置向桌面指示本轮开始。
桌面两次用 op26 对同一对象请求关闭。每次客户端均核对合成位、窗口、消息类型、
32 位格式、协议原子、非零时间及三个保留字。

首次请求被取消，窗口移至 (88, 40)，再次等待真实按键。单核和四核各检查
[首帧](../reports/mwh_x11_close_1228/ready.png)与
[取消后画面](../reports/mwh_x11_close_1228/cancelled.png)的窗口区域各校验全部
44,800 个像素。第二次请求由客户端主动执行 checked DestroyWindow。
Linux 程序、桌面子进程和测试启动器均退出 0。记录保留 glibc 对未支持的
rseq（334）的探测。应用结束后六项桌面资源计数均恢复为零，关闭图形服务后
空闲页、任务和完成项回到启动前基线。

| 原始串口 | 启动前与最终空闲页、任务、完成项 | 图形服务基线与结束应用后 |
|---|---|---|
| [单核](../reports/mwh_x11_close_1228/serial_1.log.gz) | 129432、2、0 | 122669、4、2 |
| [四核](../reports/mwh_x11_close_1228/serial_4.log.gz) | 129431、2、0 | 122668、4、2 |

两档使用逐项相同的三个 ELF 与七份运行库。保留单核截图，四核采用相同逐像素判据。
串口保留两次阻塞与唤醒、取消与确认标志、退出和回收。两档均直接在 XOS 运行，
对应桌面请求依赖 Interactium 的管理权限，未做 Ubuntu Xvfb 的窗口管理器对照。

## 复建

用上次的冻结系统 `62da1bacf467cc82`。其 3,319 个源码输入与 `daf7c3f9` 相比
仅三项不同，均来自 `b3a8f85d`。先构建系统，再加入三份测试文件。
SRC 为空目录，OUT、PYTHON 取[双窗测试](51db0e8f_mwh_x11_two_top_level_windows.md)
已校验的 Ubuntu 目录和含 Pillow 的解释器。工具为 GCC 16.2.0、QEMU 11.1.2。
以下命令从包含本记录的仓库根执行。

```sh
git archive daf7c3f9 Makefile VERSION LICENSE NOTICE src scripts tests config licenses \
  docs/contracts docs/e04_loader_sdk.md | tar -x -C "$SRC"
git archive b3a8f85d src/user/mwh/x11_bridge.cpp src/user/mwh/x11_protocol.hpp \
  tests/mwh_x11_protocol.cpp | tar -x -C "$SRC"
export XOS_QMP_TRANSPORT=pipe PYTHONDONTWRITEBYTECODE=1
(cd "$SRC" && python3 -B scripts/build.py --quiet-demos-on-launch)
cp tests/mwh_x11_close_guest.py "$SRC/tests/"
cp tests/fixtures/mwh/x11_close.c tests/fixtures/mwh/x11_close_shell.cpp "$SRC/tests/fixtures/mwh/"
cd "$SRC" || exit 1
for cpu in 1 4; do
  "$PYTHON" -B tests/mwh_x11_close_guest.py --system build --cpus "$cpu" \
    --inputs "$OUT/ubuntu" --thread-inputs "$OUT/headers" --x11-inputs "$OUT/xcb" \
    --output "$OUT/close-$cpu"
done
```
