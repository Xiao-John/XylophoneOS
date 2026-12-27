<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 63776da2 · Mobius MU2 resident Dock and application windows

2026-12-27。#699 后的常驻桌面，配合 MU1 控制器、MU2 的 op25/26 窗口服务和
op27 焦点轮询。[产品及原生回执](../reports/mobius_resident_1227/README.md)分开记录
两批实际产物。窗口接口见[协议](../contracts/mobius_multiwindow.md#resident-desktop-window-control-mu2)。

## 使用

使用下方的 `--resident-shell` 产品，在图形服务就绪的 Xsh 输入
`interactium-session /usr/bin/mobius-session.elf --mu1`。无参数的这个版本控制器也进入
常驻会话。单击 Dock 的 Aurora Notes 或 Qt Demo 启动程序，再次单击前置、恢复或轮换
已有窗口。右键按窗口选择操作。按 Alt+Tab 循环切换普通窗口，拖标题栏移动，拖右下角
缩放，标题栏右端关闭。编辑后选择关闭，Notes 保留保存、丢弃和取消三个选项。
单击桌面再按 Ctrl+Q 注销。系统配置中的 Log out 也走桌面退出路径。

`glibc/build.py`、产品 CMake 和 `session.cpp` 让同一套件构建常驻桌面、控制器和两个
应用。会话的固定摘要覆盖三份待启动映像。单独预览可继续使用 `--build-shell`。
`resident_session.cpp` 通过 MU1 的请求 ID、PID 和镜像代次跟踪每个应用，提交后的
超时先查询原请求。Dock 区别运行与最小化，菜单动作绑定原请求、代次和窗口对象。
错误通过桌面提示显示。应用以自己的 Qt 子控件提供标题栏和缩放柄，不多占 drawable。
`XOS_QPA_WINDOW_CONTROL` 下 QPA 同步焦点并把关闭请求交给 Qt。桌面与应用保留
Interactium 的统一鼠标。原生宿主用例覆盖跨会话拒绝、未协商、短缓冲、空事件、
切焦点后的按下与释放归属。首轮实际联调中，另一个进程取得焦点后 QMenu 会滞留。
新增协商的 op27 在原输入轮询中给出焦点快照，QPA 以 show/hide 代次过滤过期回复，
让失焦的弹出窗口退出。

## MU2 复建和实测

macOS arm64，Python 3.12，交叉 GCC/G++ 16.2.0，目标 Qt Widgets 6.8.3，
PySide6 6.8.3。QEMU 11.1.2 TCG，pc-i440fx-10.0，qemu64,+rdrand，1 vCPU，
512 MiB，标准 VGA 800×600，IDE FAT32 工作盘。以同一轮已锁定的 glibc SDK、
profile、可搬移 Widgets 套件和实际套件清单摘要作为 SDK、PROFILE、KIT、KIT_SHA。
PY 指带对应 PySide6 和 Pillow 的解释器。B、X、OUT 使用空输出路径。

```sh
export XOS_QMP_TRANSPORT=pipe
python3 -B scripts/build.py --quiet-demos-on-launch
python3 -B tests/interactium_admission_host.py --output build/mu2_focus_host
python3 -B tests/interactium_shell_windows_guest.py --system build --output build/mu2_native
python3 -B tests/mobius_shell_assets_host.py --shell-python "$PY"
python3 -B src/ports/aurora_desktop/glibc/build.py --sdk-build "$SDK" --sdk-profile "$PROFILE" \
  --widgets-kit "$KIT" --widgets-kit-sha256 "$KIT_SHA" --shell-python "$PY" \
  --resident-shell --jobs 4 --output "$B"
mkdir "$X"
python3 -B scripts/package_desktop_products.py mobius "$B/mobius.elf" --sdk "$SDK" \
  --profile "$PROFILE" --session "$B/mobius_session.elf" --output "$X/mobius.xpk"
for name in notes qt_demo; do
    python3 -B scripts/package_desktop_products.py "$name" "$B/$name.elf" --sdk "$SDK" \
      --profile "$PROFILE" --output "$X/$name.xpk"
done
python3 -B tests/mobius_mu1_product_disk.py --profile "$PROFILE" --kit-manifest "$KIT/manifest.json" \
  --build "$B" --mobius "$X/mobius.xpk" --notes "$X/notes.xpk" --demo "$X/qt_demo.xpk" --output "$X/disk"
"$PY" -B tests/mobius_mu2_qt_guest.py --system build --build "$B" --profile "$PROFILE" \
  --packages "$X" --installed-disk "$X/disk/installed.img" --output "$OUT"
```

系统来源 `cb82d125ababd8df34941e156ad789dd51f26dfcc43495060c3495cee5810303`，
共 3,204 项输入。四份产品回执记录的每个输入均重新读取核对。三包 XPK、盘上 157
个文件、四个 ELF、构建回执、控制器固定摘要和套件在运行前后核对通过。
原生与 Qt 客体使用同一张 ISO。16 组普通及 ASan/UBSan 测试与 7 项严格编译配置通过。
标题栏测试在 Qt offscreen 及 ASan/UBSan 下通过，覆盖按下后移动到边界、最小尺寸、
捕获丢失、单窗关闭与取消。资源生成两次一致，65 图标、68 别名及四项拒绝通过。

原生客体检查最小化与恢复时实际前景和背景像素。Qt 客体捕获 11 处扫描输出。桌面
103.475 秒显示。Qt Demo PID 14 的 Counter 和 Quick note 两窗分别存在，Notes PID 15
启动后收回 Demo 菜单的焦点。三次 Alt+Tab 返回编辑器，Dock 再前置两个应用。
编辑器由 (114,20) 移至 (60,44)，674×480 缩至 653×455。最小化、恢复、取消关闭后
继续输入、丢弃、关闭 Counter 后保留 Quick note 均通过。会话退出后授权、附着、会话、
窗口、drawable 和待输入各为零。图形服务运行时的资源为 123187 页、4 任务、2 完成项，
停止后回到 129436 页、2 任务、0 完成项。上述页数均为空闲页。

## 独立的 MU1 连续运行

早一批系统 `e7419ed2ec229186` 使用相同套件和 MU1 的原桌面，运行
`tests/mobius_mu1_qt_guest.py --app-cycles 20 --check-unsaved`，传入系统、四个 ELF、
profile、三份 XPK、安装盘和新输出目录。一次启动中连续打开并退出 Notes 20 次，
同一 Demo PID 14 始终存活，最后再次启动 Notes，共 22 次应用启动。首帧 225.770 秒，
桌面 ready 227.847 秒，首次操作 228.722 秒。选择到编辑器就绪的中位墙钟时间为
237.049 秒，Esc 到退出通知的中位数为 0.4655 秒。注销回到 123193/4/2，停止图形
回到原始 129441/2/0。两组墙钟观测均有后台编译负载，不能直接衡量优化幅度。

## 原始记录

| 组 | 本地原件 | SHA-256 |
|---|---|---|
| MU1 | report.json | `49cbf91c0f5e13481e5f3ed5a1e18bfa13e4f4f702b2696353d8886135ebbc36` |
| MU1 | mu1_qt_serial.log | `327fb277486130b7c51a766b985111e6e5f147264e0f741cd889d4344aa805a3` |
| MU2 原生 | report.json | `9a4c7edf21c2885efd9104fb1cf63968f850102f3410ece4f227320776a37ec5` |
| MU2 原生 | mu2_serial.log | `2a1e4a0ff5c12e2d327f5c7303362ce88e592e66e7f12070de05bf9c5815e8dc` |
| MU2 Qt | report.json | `20ba68b4b7d7ab7cc5f6b97b7851a161e27ebd168417d36039dfb5755ae05070` |
| MU2 Qt | mu2_qt_serial.log | `91435371409822f67be55e8fa10add25e89c71b38e4c1dd486719ccfe5fb6d9f` |

本轮证明指定 Dock 菜单、三个应用窗口与 Notes 内联确认的行为。任意 Qt 对话框的
父子关系、应用目录、完整发行和 MU2 自身的 20 轮压力仍需单独验收。Qt 仍报告无法
切换到 UTF-8 locale。后续优先处理冷启动和实际应用发现。
