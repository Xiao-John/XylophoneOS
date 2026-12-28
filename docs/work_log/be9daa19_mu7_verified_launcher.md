<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# be9daa19 · MU7 普通启动器复用校验过的映像

## 背景与实现

[先前的连续读取优化](ea573233_loader_stream_and_files_sweep.md) 已把摘要读取块对齐到
Files 单次响应的 3,798 字节上限。随后 [Pumpkin 组合](1ee86089_pumpkin_mu2_resident_qt_desktop.md)
在宿主并发负载下出现过从点击到 Demo 双窗显示 437.768 秒的样本。为分离工作盘读取、
散列与页映射，在常驻桌面控制器中加入分段计时，观察到桌面、Demo 与 Notes 都没有使用
已有的内存快照。三个映像在完整 SHA-256 扫描后又从同一 pin 读取元数据、PT_LOAD 和 TLS。

原因是 `sys_process_stats` 的全局统计只允许 supervisor 调用。普通控制器即使能创建
直接子进程，查询也会返回 `process_error_denied`，原装载器于是总按容量未知处理。
`src/user/loader/load.cpp` 现用 `sys_thread_stats` 取物理空闲页和自身用户页数，
再用 `query_process_budget(pid(), …)` 取最新继承域的实际占用和上限。仅在下列条件
同时满足时建立快照。

- 统计返回的版本、尺寸、保留位、调用者与代次有效。
- 快照与自身现有映射之和不超过进程上限。物理空闲页扣掉快照后仍大于一个完整子进程
  的用户页上限。已启用的最新继承域也须至少留出同样的子进程额度。
- 原有 VM 保留和分批提交成功。失败时先解除已取得的区间，解除失败直接停止启动。

容量不足或统计不可用时，从原 pin 继续执行完整摘要检查和逐段装载。
成功建立快照时，完整摘要核对通过后直接读取快照内容。两条路径均持有 pin 至装载结束，
映射权限、BSS 清零、文件关闭失败回滚及启动顺序沿用原约定。容量采样不预留资源。
并发消耗和其他祖先域仍在实际 VM 与子任务映射时逐一执行内核准入检查。

## 窄预算复现

仅改用线程统计的中间版允许普通控制器缓存映像，但缓存和目标页数都计入相同进程树域。
`tests/fixtures/file_semantics/verified_launcher.cpp` 用现有创建权在未启动的子任务上
设置一个更小的预算，再由该任务调用真实 SDK 启动 hello。128 KiB 加 3 字节的带尾部映像
需要 33 页，目标的两个 LOAD、32 页栈和 4 页启动数据共需要 38 个用户页。
可用 48 页能分别容下两者。中间版单核会在创建目标后、正式发布前返回 -5。
串口出现 `[task] event=reclaimed pid=15 pages=21`、`VERIFIED_LAUNCH_ERROR -5`
和外层退出码 13。该试验以单独冻结的新版夹具及脚本验证已冻结的中间版 SDK 与系统，
分别核对两个源码根。宿主模拟同一边界时也触发未能启动子进程的断言。

## 测试方法

`tests/loader_verified_guest.py` 从受测系统的 hello ELF 末尾扩展文件，末字节位于所有
LOAD 之外。良好版、仅末字节被改写的等长副本和窄域良好版使用同一回执。夹具用 GNU ld
的 `--wrap` 计数并原样转发真实 `file::client::read_at`。要求每一块摘要读取偏移连续、
总字节完整、请求次数等于按响应上限向上取整的结果。充足预算下无第二轮读取，
修改版必须拒绝，窄预算下必须实际回到 pin 读取映射数据并成功执行。每项都核对启动器
自身页数、系统空闲页、任务、完成项、Files 资源及 pin 计数。xsh 用 `exec-driver`
显式提供创建权，夹具另核实默认全局统计查询确实被拒绝。

`tests/loader_file_reader.cpp` 增加普通进程、无域、物理和树预算边界、统计缺失、
错误版本、记录长度、保留位、身份、使用量越界、VM 保留与提交失败、解除失败重试。
每项仍校验实际映射内容、权限、零填充和释放。按
[连续读取记录](ea573233_loader_stream_and_files_sweep.md) 的 Clang ASan/UBSan 命令运行
loader_file_reader 和 loader_boot_reader，另用 `tests/application_budget_host.py`
运行授权、预算、终端与桌面准备顺序、拒绝清理。三组通过。Mach-O 使用同组弱符号链接选项。

工具为 Python 3.12.15、Apple Clang 21.0.0、x86_64-elf GCC 16.2.0、NASM 3.02、
QEMU 11.1.2。客体使用 pc-i440fx-10.0、TCG、qemu64,+rdrand、512 MiB、ATA。
普通 SDK、目标 glibc 组件与 Qt 6.8.3 Widgets 套件分别绑定各自构建。

### 普通启动器复验命令

工作空间使用常驻 C 组合的独立源码及输入。首次仅复制源清单时，构建先后发现缺少
newlib 静态库和 COPYING.NEWLIB。补齐同一快照的配套输入并核对两份静态库。
原版系统包含 3,204 个源输入。中间版和预算修正版各含 3,206 项。两者相对原版的
源差集均仅为装载器、`loader_file_reader.cpp` 及上述两份新版客体夹具和脚本。

```sh
export XOS_QMP_TRANSPORT=pipe
CLANG=clang python3 -B scripts/build.py --quiet-demos-on-launch
for cpu in 1 4
do
  python3 -B tests/loader_verified_guest.py --system build --cpus "$cpu" --output "$OUT/small_$cpu"
  python3 -B tests/loader_verified_guest.py --system build --cpus "$cpu" --output "$OUT/large_$cpu" --large
done
```

另将交付版 `load.cpp` 对已验证的 AArch64 原生 SDK 头和配套参数做一次交叉编译。
使用已合流演练快照的 `aarch64_cxx.verify(sdk)`，再以 Clang 23.1.8 的
`clang++` 加该模块 `TARGET` 和 `CXX_FLAGS`、`-I"$SDK/include" -c src/user/loader/load.cpp`。
SDK 清单 SHA-256 为 `6eb96ca7317d847993d33c8e9bc81cf788ef8838f221a6b08ace1985f2964746`，
目标文件为 `e69cf08a709e33a3415d45e1a7483f7776e033193efee407dbc94786a980e6ae`。
这项检查仅覆盖目标编译。客体定位读计数夹具使用 x86-64 GNU ld 符号约定。

### 普通启动器实测

交付实现与核心夹具见 `aa7b6a4b`。四组在独立冻结的 `9754b02551e38b28` 系统和
同版 SDK 上运行。[原生结果](../reports/mu7_verified_1227/verified_loader.json)与
[串口摘录](../reports/mu7_verified_1227/verified_serial.txt)保留实际输入和各场景读数。
表中的摘要次数是每个文件各自读取的次数，后续次数按原件、改末字节、窄域原件排列。

| vCPU | 映像字节 | 每份摘要读取 | 摘要后的读取 | 每项退出后空闲页 / 任务 / 完成项 |
|---:|---:|---:|---:|---:|
| 1 | 131,075 | 35 | 0 / 0 / 4 | 129436 / 2 / 0 |
| 4 | 131,075 | 35 | 0 / 0 / 4 | 129435 / 2 / 0 |
| 1 | 16,777,219 | 4,418 | 0 / 0 / 4 | 129436 / 2 / 0 |
| 4 | 16,777,219 | 4,418 | 0 / 0 / 4 | 129435 / 2 / 0 |

大档快照为 4,097 页，实际跨两批 VM 提交。四组中原件各执行一次 hello，改末字节
的等长副本均被拒绝。窄域分别仅余 48 和 4,097 页，每次确认四次后续读取并执行
hello。Files 的会话、句柄、描述、对象使用数逐项回到 1/0/0/0，pin 和关闭中计数
回到零。每档单核、四核的启动器、两份 ELF 和工作盘摘要均相同。

四核大档首次运行在第三个场景等待时按暂停指令中断。原始回执标为 `failed`，
两个已返回场景及中断串口均保留。次日用同样输入重新从头跑三项，表中取完整重跑。
中间版窄域失败和暂停时的中断单列，不计入四组完整运行。

宿主重跑时直接调用 `tests/application_budget_host.py` 在 Mach-O 链接阶段缺少
8 个弱引用。把Mach-O 的 `-Wl,-U,_符号` 选项写入调用 `c++` 的 `CXX` 包装器后重跑，
应用预算、文件装载器和启动映像三套宿主检查均通过。AArch64 再次编译所得目标文件
与首次逐字节一致。

### 逐项观察窗口释放

复用 `tests/fixtures/mobius_multiwindow.cpp`，从 `9754b02551e38b28` 的同一普通
SDK 构建原生探针。`tests/mobius_mu7_window_resources_guest.py` 在启动前后核对
全部系统输入、产物、SDK 树和探针源码及 ELF。工作盘使用 FAT32，启动前导出
`/win.elf` 核对摘要。先启动 Display 和 Interactium，记录空载基线。每轮只运行
一个新客户端，创建五个窗口以达到单会话 drawable 预留边界，或绘制一个普通窗口。
每种窗口数各做四次复制和四次共享，交替使用。逐个客户端核实就绪和 PID，再由
xsh 请求 `kill`、`wait`，采集空闲页、任务、完成项和 IPC、合成器的各池读数。
关停两项图形服务后与无图形基线比较。

```sh
export XOS_QMP_TRANSPORT=pipe
python3 -B scripts/build_mobius_multiwindow_probe.py --sdk "$SYSTEM/sdk" --output "$OUT/probe"
python3 -B tests/mobius_mu7_window_resources_guest.py --system "$SYSTEM" \
  --system-source "$SOURCE" --fixture "$OUT/probe" --cpus 1 --output "$OUT/windows"
```

`SOURCE` 是构建该 `SYSTEM` 的冻结源码目录，使用当前目录时省略该选项。
原生探针只验证归属、资源占用和回收。Qt 首窗与按键另由常驻套件实测。

[首次观测](../reports/mu7_verified_1227/background_observation.json)使用了错误预期。
PID 12 创建五窗后由 xsh 终止。首次观察时空闲页、任务、完成项已回到 123187/4/2，
窗口、drawable、会话、IPC 授权与映射均归零。合成器却显示 `grants=1 attached=0`。
约 30 秒内共 70 次采样，该项占用始终相同，脚本因此失败。

[后台入口](../../src/user/programs/supervisor.cpp)把控制权交回 xsh，等到下一次
应用准入才由 [desktop_controller::prune](../../src/user/include/xos/interactium_control.hpp)
回收已退出进程的授权行。当前连接断开时，[admission_table::release](../../src/user/interactium/admission.hpp)
只解除票据绑定。此处 `grants` 统计合成器的准入表行，`ipc-info` 的同名字段统计
IPC 数据授权。修正测具后对每轮分别检查两者，要求后续每次准入仍只有一条表项，
后台结束后解绑，完成所有后台轮次后再运行一次前台 `shared-lifecycle`。
前台正常返回后由 xsh 显式撤销该行，此时连同图形服务一起核对完整空载基线。

[正式重跑](../reports/mu7_verified_1227/window_resources.json)完成了 16 个独立后台进程。
五窗场景检查单会话可用的 drawable 余量，单窗场景提交首帧。表中占用是空载时和
活动时两次 `stats` 的空闲页数差值，包含客户端进程、页表、共享数据等全部变化。

| 窗口 | 配置 | 轮次 | 活动占用页 | IPC 授权 / 映射 | IPC 后备页 / 映射页 | 首次退出采样已回收进程和 IPC |
|---:|---|---:|---:|---:|---:|---:|
| 5 | 复制 | 4 | 75 | 0 / 0 | 0 / 0 | 4 |
| 5 | 共享 | 4 | 97 | 1 / 2 | 16 / 32 | 2 |
| 1 | 复制 | 4 | 75 | 0 / 0 | 0 / 0 | 4 |
| 1 | 共享 | 4 | 97 | 1 / 2 | 16 / 32 | 4 |

共享五窗的第 3、4 轮（PID 17、19）复现了首个 `stats` 少 19 页的数值，
均为 123168/4/2。随后首次 `ipc-info` 查询中，PID 17 这一轮已全空，PID 19
这一轮仍有一个 IPC 授权、一个映射、16 个后备页和 16 个映射页。再执行
`interactium-resources` 时两轮均无窗口、会话、已绑定授权或 drawable。
第二次采样开始时距首次分别为宿主墙钟 0.398、0.427 秒，空闲页已回到 123187，
所有 IPC 占用归零。各项按顺序采样，间距只说明重新观察到基线的时间，
无法分摊每一页的来源。旧 Qt 样本缺少同类后续读数，单列原失败结果。

16 轮均只留下一个已解绑的合成器授权行，后续每轮只出现一个已绑定的行。
前台 PID 28 通过 24 次共享缓冲申请与释放、保留映射撤销和主动退出，回到
123187/4/2，合成器与 IPC 所有池都为空。停服后恢复 129436/2/0。

## 常驻桌面实测

### 桌面测量方法

[常驻 C 组合](63776da2_mobius_mu2_resident_dock_and_application_windows.md) 的原包、四份 ELF
和 FAT32 盘组成固定对照。由 `ninja -t commands mobius_session.elf` 提取该控制器的
编译和链接命令，只替换 `load.cpp` 对应目标文件。20 个具名链接输入中其余 19 个摘要
完全相同。用原源码重链，得到与原安装盘控制器逐字节相同的 ELF。分别构造无插桩版
和带 `MU7_STAGE` 的诊断版，仅在测试工作盘副本的独立路径安装测量控制器。三份被
控制器校验的产品 ELF 均取自盘上的已安装包。此测量对照范围是控制器和加载路径。

插桩仅记录 `sys_clock_monotonic`。每次启动在文件打开后、快照准备后、每次
摘要 `file_read` 前后、摘要结束、PT_LOAD 映射前后、解除快照前后与启动完成后
采样。每条串口行校验分段之和、摘要读取次数、总字节和直方图计数。客体单调时钟
以纳秒记录，精度受调度节拍限制，`hash_other` 含读取之外的摘要代码和计量开销。
墙钟由宿主 `time.monotonic()` 另记。主机同时承担其他编译及客体验收，曾观察到
一分钟负载超过 100。以下单样本可验证是否走快照、分段实际读数和资源恢复，不能
据此估计稳定加速倍数。

新增 `tests/mobius_mu7_startup_guest.py` 每轮复制原始盘，检查 XPK、盘内安装记录、
全部在册文件、Widgets 套件、接收方 ELF 与回执，关机后再次核对。图形输入经 QMP
鼠标和键盘进入客体。先等待真实桌面画面，再由 Dock 启动 Qt Demo 和 Notes，通过
QEMU 扫描输出检查两个 Demo 标题与 Notes 标题。默认模式向 Notes 发送方向键，关闭
后检查双窗仍在，再次启动 Notes，要求新 PID 接收首次按键。注销后等待控制器回收
子进程。分别在图形服务存活和关闭时核对空闲页、任务、完成项与 IPC 池；图形服务
存活时还检查会话、授权、窗口、drawable 和输入队列。若首次观察不符，保存各次值，
在 30 秒内重采，直至所有计数与相应基线一致。三条观察命令分别执行，时间戳不应
解释为同一瞬间的原子快照。

```sh
python3 -B tests/mobius_mu7_startup_guest.py --system "$SYSTEM" --build "$WIDGETS_BUILD" \
  --profile "$PROFILE" --packages "$PACKAGES" --installed-disk "$DISK" \
  --probe-controller "$CONTROL" --cpus "$CPU" --rounds 1 --load-timeout 1500 --output "$OUT/desktop"
```

移除 `--probe-controller` 使用安装盘原控制器。默认连续五次独立启动，每轮可另传
`--single-launch` 省略第二次 Notes。桌面墙钟从发送会话命令到首个匹配桌面画面，
应用墙钟从开始移动鼠标选择 Dock 项到首个匹配应用标题画面。首次按键另记到
`EDITOR_KEY` 对应事件。不同屏幕阶段的时间不能相互替换。

### 从计量到实际会话

最初用旧系统 `cb82d125ababd8df` 的 C 盘副本，将独立控制器放在
`/profile.elf`。下表给出每份 ELF 在控制器内部的单次计量，单位为客体秒。
映射列只计 PT_LOAD，不含启动页、栈和 TLS。单核中间版只有线程统计，尚未增加
树预算检查。两版每个相应 ELF 的大小、摘要和首次读取次数均相同。

| 启动器 | 核数 | 桌面 总计 / 映射 | Demo 总计 / 映射 | Notes 总计 / 映射 | 使用快照 |
|---|---:|---:|---:|---:|---|
| 原版 | 1 | 84.99 / 37.07 | 98.73 / 32.09 | 132.00 / 58.57 | 均未使用 |
| 仅线程统计 | 1 | 38.96 / 2.09 | 39.36 / 1.41 | 47.57 / 1.43 | 均使用 |
| 原版 | 4 | 134.86 / 53.06 | 164.03 / 77.65 | 233.52 / 92.95 | 均未使用 |

原始分段记录和失败样本见[早期桌面排查](../reports/mu7_verified_1227/reference_desktop.json)。
四核中间版首轮在 `[interactium-start] pid=` 和 PID 之间插入调度迁移行，导致旧脚本
取不到 PID。修正解析后再次启动，PID 12 创建后出现 `#GP`，错误码 `0x1000`，
RIP `0x14fbc1` 位于 x86-64 的 `iretq`。控制器没有输出完整分段。另一次单核
中间版无插桩运行在 `e080ce3f6cec5f3a` 上，注销后首次空闲页数为 123168，
比图形基线 123187 少 19 页，任务和完成项均仍为 4 和 2。旧脚本当场终止，
缺少当时的 IPC、合成器和后续回收记录。这三组保留失败状态。

修正版使用 `/probe.elf`。单核同一 C 盘与同一 `cb82d125ababd8df` 系统，
开启全流程重开检查。扫描输出确认桌面与双窗，打开并关闭 Notes 后 Demo 两窗仍存，
重开后新窗口接收方向键。PID 14、15、16 分别是 Demo、首个 Notes、重开的 Notes。
五阶段均有对应实际扫描输出。初次 Notes 退出时，旧版标题栏的四向拖动光标仍在
原关闭位置。桌面、Demo、首次 Notes 和重开 Notes 的宿主墙钟依次为 160.547、
147.085、358.099 和 315.875 秒。注销后首次观察恢复 123187/4/2，停服后首次
观察恢复 129436/2/0。IPC 各池、授权与映射、窗口和 drawable 均归零。

### 交付版控制器的测试边界

[修正版常驻桌面](../reports/mu7_verified_1227/desktop.json)在两份系统上各启动
一次新客体，各用同一安装盘的新副本。系统均用原版装载器启动 `/probe.elf`，
独立控制器再用 `aa7b6a4b` 的装载器校验并启动桌面、Demo 和 Notes。
安装盘内在册文件数为 157，新放入的 `/probe.elf` 单列。
该控制器没有计时插桩。两种客体在同一轮内部各包含首次和再次打开 Notes。
重开沿用原 Demo 和桌面进程，重新创建 Notes 进程。

- 单核为 C 系统 `cb82d125ababd8df`。首次与重开 Notes 的首个右方向键从
  客体输入事件时间戳到编辑器事件处理分别为 410 和 180 毫秒。注销准备前收到
  33 条 QPA 提交日志，共 44 个更新矩形，后续还有 5 条日志。
- 四核使用 `1baeaddd` 对应的独立调度栈系统 `4f7270741907c74d`。其 3,216 个
  源输入相对原 C 系统共 42 项差异，内核部分只有 `exceptions.cpp` 和
  `interrupts.asm` 两项，另有桌面、MWH 和测具更新。桌面 ELF 和独立控制器
  使用相同的 C 组合文件。上述系统差异和同时运行的构建会影响墙钟结果。

`tests/mobius_mu7_startup_guest.py` 脚本记录的 `desktop_started` 在收到会话启动消息时采样，
`desktop_ready` 在取得两个 Dock 入口位置后采样，`desktop_scanout` 在宿主
首次读到匹配画面后采样。应用的 `selected`、`started`、`ready`、`scanout`
及 Notes 的 `input` 分别代表开始操作 Dock、收到启动结果、取得窗口几何、
读取到目标标题栏、收到按键处理日志。方向键到达编辑器的时间不等同于屏幕变化时间。
QPA 上报的行跨度及矩形数不能恢复更新区域的精确面积或提交字节数。

### 每份系统各一次新启动

墙钟单位为秒。桌面首屏从发送会话命令开始计时，应用时间从选择 Dock 项开始。
每行只有一次完整客体启动。首个 Notes 的按键和再次打开 Notes 的按键单独记录。

| vCPU | 桌面首屏 | Demo 双窗 | 首个 Notes | 重开 Notes | 首开选中至按键 | 重开选中至按键 |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 160.547 | 147.085 | 358.099 | 315.875 | 359.377 | 316.329 |
| 4 | 87.652 | 98.964 | 124.106 | 143.208 | 124.220 | 143.502 |

四核客体上报 `online=4`，Demo 和两次 Notes 的 PID 依次为 14、15、16。
编辑器两次首键的事件处理时延分别为 40 和 20 毫秒。注销准备前收到
38 条 QPA 记录，共 53 个更新矩形，
后续还有 3 条记录。注销后第 1 次
采样恢复到 123186/4/2。停服后第 1 次采样恢复到 129435/2/0。
两次恢复时 IPC 池均为空，注销后的合成器会话、准入、窗口、drawable 和待处理输入都归零。

本次四核运行另在宿主读取 `os.getloadavg()[0]`，覆盖工作盘检查前后和各项阶段日志。
宿主有 10 个逻辑处理器，采到的一分钟平均负载范围为
40.434 至 62.653。宿主负载和冷启动时间分开记录，长短差异不作因果推断。

## 交接

本次交付覆盖普通用户态静态 ELF 启动器、两套装载器测具和两套测量程序，
沿用现有 ABI。原生装载、窗口资源与 Qt 常驻桌面分别用各自的系统和回执核验。
AArch64 仅验证装载器的目标编译。物理机、拷贝配置与共享配置之间的完整 Qt
首屏对照、静置 60 秒与拖动重绘的 CPU/FD 峰值、可见输入延迟尚需专门测量。

下一步将同一版装载器编入安装盘内的完整控制器，使用同一组系统、套件、安装盘
与资源配置至少独立冷启动五次。每次保留同一会话的 Notes 重开对照，按首屏、
应用启动、重开和按键分别报告样本、中位数及最大值。用上文桌面命令去掉
`--probe-controller`，将 `--rounds` 设为 5，或分别指定五个新输出目录后核对
各次输入并汇总。本次两台单次诊断客体单列。

## 原始回执标识

表中各项 SHA-256 来自独立冻结的本机原件。源清单分别由各自快照核验。

| 系统 | 清单 | SDK 清单 | ISO |
|---|---|---|---|
| `cb82d125ababd8df` | `31801eb6a337b3950a4ad499f9fe8bc6ec5706fac48c61433a38ac06a8b44b0b` | `9bf6a173677ece11c63accfc02ceb7900504a192f5834a29320b7ec4e82295a0` | `d5a64f145945f4349183598c30fbae9fd18dc520c2610bac54d603ff5bd1a064` |
| `e080ce3f6cec5f3a` | `fe56d29793edf4dd9d7f52522aa1bace61264f8e52f256dab61f8020b379e224` | `5dac447d68fce2a850553af54c9032d73cb0ac38b7c69099ec3a18a76a129dd5` | `66b20b74517e3a6f904fcd95432ae7bbc5f741cc2c1a61647735b428adabaa00` |
| `9754b02551e38b28` | `ce985bce973b34d17bde8138451f7779d2943bf4654258b3c913123fc6c260dd` | `ea13ee6ca709fcb58ac5741def10d2a3fa9c464b32d5c372f3c4b463f7bb0b52` | `cb29c5d675433a353740026b6b9969319258a0a1dc9ebd2fa25b892261aca418` |
| `4f7270741907c74d` | `a5442fd2ae0d85c3bf01b8e401df394c5b8cf3d4b28c12e234d5ac348a945d4a` | `6aa3d42cf01d4bbe74c220803d2d5fca09e4c97d4984ec667ab6149935227157` | `c94abcd8796d9044c2f8cd5045c7a473e745b8eab42cdb516886e13a273d39ed` |

| 文件 | SHA-256 |
|---|---|
| `src/user/loader/load.cpp` | `c2100b6df8194ce745a10e0f22898fb153ab1af356f5a055a5d6777173a04965` |
| `tests/loader_file_reader.cpp` | `5b67f1cbff67d4396949881211161b278de2ae559221f33defed960a905d63d8` |
| `tests/loader_verified_guest.py` | `8b65efa5d2fe71f6973f9962c585ebd7fa744d13e67dd0cabefe38509c70d289` |
| `tests/fixtures/file_semantics/verified_launcher.cpp` | `31ee463d773e45e2a257d0effc9c3dec29696cac9891f5481d9ba805beb3e902` |
| `tests/mobius_mu7_startup_guest.py` | `7c230a4bd7ce854ef92e86db375b168a284ff0f56748a71ef259607ee7c7950e` |
| `tests/mobius_mu7_window_resources_guest.py` | `ec03de2084aa7c3326c14f8fba23f4c5bff533a800fe0c84fa724bb8f2179c36` |
| 原控制器重链 | `5873fb611c7e5636c27103bee6b56609a82c988d67cc115c4de5f7f3b41f957c` |
| 旧控制器，插桩 | `f81991157fe9a65d60529b2defa080003608d8403692d8549904b95198949617` |
| 中间版，插桩 | `988ba1cc9b2d6d4cd570fd552c53b1f5bf82554828df796f0a40e2490bf71e18` |
| 中间版，原样 | `57463215d1a4cb74216d20d87fe36af9739ded5a100143a80edc9d314f5ca0ec` |
| 交付版，插桩 | `3843998b3d62c70ed7d33e197a4283a3e4e031a4f6e8c148c1518b65672313ee` |
| 交付版，原样 | `d46aa0da427f9ee292f878320ea5c08c291023f111162c07690ec89c8aed4474` |

| 原生样本 | 原始 report.json | 原始串口 |
|---|---|---|
| 中间版窄预算原始失败 | `f919084775558b3138aa9b842ba0c3d75dac9d88e2f6f21ef99ef4e3855fda13` | `5e6df7fe6f8f3fdd9d6791327c95113a5c3dce67cb9aff34411f003a7b8db265` |
| 1 核小 | `2a085af4250ff1d7089c0034d5882c2dfca601670f8ff37aceb72585ca9ff4bd` | `15e116c69d62cf4aa8dc8b64c4f564b78e5e7cef5f1bf512ed33a193ecb5a73d` |
| 4 核小 | `c86de539efe14cb64bc328f8510f6ea5c0c78581ed2b17831c8e30749bb07862` | `be45d087f0601a44eb8a3ec7b9c6b96a82d68f390265f6ed6946ac4796538d6d` |
| 1 核大 | `6778046e9d19c99e107e0549493dae263e6078e6f93b548f1cb75d967bb2c67a` | `de5289620d390c97549124d0d885d74d9757adbcf06ac1401d06d99979381395` |
| 4 核大，完整重跑 | `bf5141ed42670f797b51b532aac3066c08ca0f10006e7e45e8b5d311739552af` | `d2ff59915d36a3749eaf304536df27733cb0cb891f1282d45a610ee275cc8898` |
| 4 核大，暂停时中断 | `f8c5b3a62427ca2b1a2cdc11760d7046070d32eee1e4a840985e812c53f865ad` | `571111b20a5430a64603070d5a4398fbe594d295dc5085e634f2f42c278a95b7` |
| 1 核后台首次观察，预期不符 | `232bb37632df0dcfcc1618bdb23b684e1b2d007a59459ed7533770964e9d72de` | `83c9aaa4095ca904f88652dc002455e13d1b8429c470dcfb6bc659c13eaa40e6` |
| 1 核原生窗口回收 | `8067d48ab4c72634b9d203aa73b4a455cef2346c4075d78a697015c1c8c7c06a` | `5ecd36a7c9f9cf05ee6b80333950033a03f15676edba12b9289b25640171743a` |

| 常驻桌面样本 | 原始 report.json | 原始串口 |
|---|---|---|
| 旧 1 核 | `387d3c1c71d1bc8f5677be505074ccf0530958452302d4d0a9bf83fbc073c3e2` | `84dcdefc733acc30e08876ace9f3a9d3ba54126ca0fe0908a43e70e9925b6e9a` |
| 旧 4 核 | `6074e9cecc6bcc74ba48c354fdf70b815de9b71647ccaf2e1c3689ec7c28bf11` | `dda56f5f09e53d1cec69300840e0b8a964b066436e3909fa2e64ec3a8ae4edb9` |
| 中间版 1 核 | `9900a20b21b7d0129e208494d8ddc147bd6257588422f66591ba7c0b135d8511` | `f073c48ddf04020bd27d4052350bf42b84d900d93918850f2b835bbc423c1bc0` |
| 中间版 4 核，解析失败 | `66b1be6528924ab997ae81b95810c2014bcf3d5a5a58b98feec7a0925f86be63` | `54c08760a2e38259483cbd67a3fced558d64d877d95ed6973cdc9a22b500fb92` |
| 中间版 4 核，异常 | `09374725ba2aa3709850b80b723c51d6b56077c81839af0e369ba08b2f1b391a` | `c4ee2c436056c951051c371a8e59fa87849356ff7b5de2e814485e8c51acdef6` |
| 中间版 1 核，首个 stats 差 19 页 | `d8a88b877a86c63b614420578c30183a405c59d0637e85abfad2d9decd4d78fa` | `afc06093f85ec0153894dfeb337f874906ef9e3be9f92ab3dea32e341afc4ca4` |
| 交付版 1 核 1 | `2b927d28c837281fb94cea8abdf534e6765de9c7359e228cc919bfb09de718a3` | `e1ede3935bef10890211518336f270305f88dd3e9b3fa974777d97d770db69cb` |
| 交付版 4 核 1 | `d9b90b7c17d2666f871ef84e48a1b31740845b9e809f2a5a3b29617685c27222` | `a7fde799f5c007e672c5abc0c54d22c223dba02785300220aeb977f2ceb454a2` |
