<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# cfe95e09 · Mobius MU3 installed application catalog and external XPK

2026-12-27。实现见 `378ae731`，[声明与授权](../contracts/mobius_installed_apps.md)
和[客体证据](../reports/mobius_installed_apps_1227/README.md)。

## 用户入口和实现

用常驻桌面打开 Dock 最左边的应用浏览器。已安装应用按 ID 展示，点击就绪的条目
可以启动和管理窗口。应用关闭时移除临时 Dock 图标。未批准的包只显示 ID 和授权状态。

`glibc/installed_apps.py` 检查同一 profile 下的 XPK 和包内 JSON，将指定发布的
声明、参数和文件摘要写入构建产物。`session_catalog.cpp` 复用 xypm 原生解析器，
`session_catalog_files.cpp` 用 Files 持有已打开的对象。应用浏览器每次打开时检查
已提交的包数据库和索引。启动时控制器独立再读，并把同一只读 pin 上核验的 ELF
交给原装载过程。沿用 MU1 请求 ID、生命周期与三应用上限。固定参数以数组传入。
测试的最后一个参数为字面量 `$HOME; *`，由实际外部程序逐项比较。

## 构建和验证

macOS arm64，Python 3.12，交叉 GCC 16.2.0，Qt Widgets 和 PySide6 6.8.3，
QEMU 11.1.2 TCG、1 vCPU、512 MiB、VGA 800×600、ATA 工作盘。
用[MU2 的变量与打包命令](63776da2_mobius_mu2_resident_dock_and_application_windows.md#mu2-复建和实测)。
EXT、B、X 和每次 OUT 使用新路径。外部项目由夹具复制到仓库外独立编译。

```sh
export XOS_QMP_TRANSPORT=pipe
python3 -B tests/mobius_catalog_host.py -v
python3 -B tests/mobius_build_receipt_host.py -v
python3 -B scripts/build.py --quiet-demos-on-launch
python3 -B tests/mobius_mu3_external.py --sdk "$SDK" --profile "$PROFILE" \
  --widgets-kit "$KIT" --widgets-kit-sha256 "$KIT_SHA" --output "$EXT"
python3 -B src/ports/aurora_desktop/glibc/build.py --sdk-build "$SDK" --sdk-profile "$PROFILE" \
  --widgets-kit "$KIT" --widgets-kit-sha256 "$KIT_SHA" --shell-python "$PY" \
  --resident-shell --catalog-package "$EXT/palette_1.xpk" --catalog-package "$EXT/palette_2.xpk" \
  --jobs 3 --output "$B"
# Follow the MU2 packaging and disk commands with this B.
"$PY" -B tests/mobius_mu3_guest.py --system build --build "$B" --profile "$PROFILE" \
  --packages "$X" --external "$EXT" --installed-disk "$X/disk/installed.img" --output "$OUT"
```

再分别加 `--fault image`、`--fault descriptor` 和 `--fault icon`，各用一张新盘。
6 组普通及 ASan/UBSan 宿主用例覆盖同名、两个版本、未批准、文件变化、图标回退、
错误 profile、恢复中、并发更新、索引与归属、编码和参数边界。5 组可搬移回执用例
及 3 个桌面宿主程序通过。链接器报告 SDK 中 usleep 和 raise 的既有限制。

系统 `f790d941e2366007` 的 3,213 项源输入和四份产品回执各 386 项输入已逐一复核。
与上述提交相比，唯一不同的产品或系统源为 `src/user/loader/load.cpp`，
使用 MU7 的第一版普通启动器单遍读取，摘要见 `runs.json` 的 bindings。
它在快照前使用 sys_thread_stats 检查物理及本进程余量。后续窄预算修订需要另行验收。

正常路径三次启动，安装、升级和卸载分别核对 209、209、157 个文件。r1 和 r2
各自启动为 PID 14，选择颜色分别从 #0f766e 变为 #1c6484、从 #4c43a3 变为 #813b82。
同大小 ELF 改一个字节时启动失败 -1，未创建应用。声明改一个字节时出现不可用诊断，
点击无启动。图标改一个字节时回退到字母图标，仍可切色。六次注销时全部六类图形资源
归零，恢复到 123187 空闲页、4 任务、2 完成项。停止服务后均回到 129436、2、0。
首轮目录截图曾捕获绘制中间态，增加底行图标检查后重跑。部分返回桌面的帧仍处于
Dock 动画或模糊淡出阶段，退出和回收以进程、服务数据判定。

四份原始运行报告的 SHA-256 顺序为正常、映像、声明、图标。

```text
4d54f41a65747266c641754a1c9dc05ff77ee7e2a5a8eaed240b069f7cc78bb8
5ac202d15170b136f0f3d8f30605285a686859fbdf4e97f03274681863db6d1d
d9bff49ecb2612245a8f79385dd3a5b287e2c89d88dfb4261424e2ccda339c92
d1439941f080172e1eea4a56fd52fab823b042b9b2c97a2fa99735f86457c917
```

此轮在宿主离线事务中维护工作盘，应用运行与输入全部在 XOS 客体进行。
下一步在组合候选中复跑，分别核对更新后的控制器、外部包以及独立登录入口。
