<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 8c01e743 · Mobius MU5 会话通知

2026-12-27。基线 `378ae731` 的常驻 Dock 和应用目录，依赖
[MU1 控制连接](../contracts/mobius_session_control.md)、
[MU2 窗口管理](../contracts/mobius_multiwindow.md#resident-desktop-window-control-mu2)。
范围为 [MU5](../plans/mobius_desktop_upgrade.md) 的应用运行状态通知。
由桌面消费现有控制器回执。文件选择由另一组独立验证。

## 体验和权限

常驻桌面在 Dock 上方列出启动、启动失败、退出或异常停止的应用 ID 和结果。
可点击 × 关闭通知。运行中的通知提供 Show，点击后由控制器查询原启动请求，
核对应用 ID、请求、PID、映像代次和运行状态，再经 Interactium 获取仍存在的窗口，
执行激活或恢复。查询失败、状态改变、过期、用户已关闭或会话失联时取消该动作。
此路径只管理当前窗口，未创建窗口时可稍后重试。启动超时继续按 MU1 的结果未知规则处理。

- `session_notifications.h` 使用桌面内的子控件和固定四项队列。来源仅限
  通过 MU1 校验的控制器记录，每个稳定 ID 保留一项。同一启动只允许从运行变为退出，
  后续启动可替换同一 ID 的旧项。最新在前，满时逐出最旧。角标显示其余条数。
- 生命期从收到通知起按单调时间计算 15 秒，后台项同时计时。
  常驻会话在下一次轮询时撤下过期项，轮询间隔为 100 毫秒，点击时单独检查。更换通知时作废原来的
  鼠标按下状态。只在快照中消失的应用会撤下旧卡片，退出分类取自真实进程回执。
- `resident_session.cpp` 在 GUI 线程上异步查询。桌面退出时清空通知和待验证动作。
  扩展沿用既有握手、控制通道、请求帧和窗口检查，未新增协议号、准入槽或 drawable。
  状态来源限于启动控制器。任意应用消息、跨会话历史和后台动作未接入。
- 选择 `--resident-shell` 的桌面包含通知。之前的包和控制器按原有配对方式回退。
  构建回执由已有 `shell/*.h` 和 `shell/*.cpp` 清单覆盖。

## 宿主与目标编译

```sh
python3 -B tests/mobius_notifications_host.py --with-session
```

macOS arm64，AppleClang 21，Qt 6.12.0，C++17。宿主 Qt offscreen 的普通和
ASan/UBSan 两组各 68 个断言通过，未运行 LeakSanitizer。包括真实控制器状态模型、
查询回执编解码、拒绝错误身份、过期的点击、撤回、重复、更换、满额、保持输入焦点、
时间回退、异常停止和 320×240、640×480、800×600 下的控件几何。宿主使用模拟时间。
宿主严格编译了常驻会话翻译单元。另以目标 Qt 6.8.3 的 include 和 glibc SDK 的
GCC 16.2.0 对同一翻译单元执行 `-Wall -Wextra -Werror -fsyntax-only` 通过。

`--with-session` 另运行常驻桌面、Dock、MU1 客户端和控制器状态模型。宿主替换
时钟、传输、进程构造和 MU2 窗口，不加载正式壁纸资源。延迟查询期间点击关闭后，
迟到回执和随后的运行快照均未恢复旧通知或操作窗口。另一次点击通过原请求 ID、
PID 和代次复验，恢复指定的最小化窗口。模拟一个显示名为 Log out 的包启动失败，
通知仍显示 friends.denied。控制器代次变化时清空未读项，桌面退出码为 1。
相同组合单独串行复跑五次，每轮核对两次查询、一次撤回后拒绝、一次恢复与断连清理。
宿主组合不授予真实 IPC 或渲染资格。
12 月 28 日桌面外观集成 `46b7d58b` 后重跑同一宿主命令，两组各 68 项和会话联调再次通过。

## 产品验收入口

交叉构建采用 [MU3 的两版外部应用声明](cfe95e09_mobius_mu3_installed_application_catalog_and_ext.md#构建和验证)，
在常驻会话构建命令中加入 `--session-clipboard`，并发值为 2。
三份 XPK 与 FAT 工作盘按 [MU2 的产品构建步骤](63776da2_mobius_mu2_resident_dock_and_application_windows.md)
生成。解释器需带 Pillow。系统使用同轮冻结的构建，输出目录须为新目录。

```sh
"$PY" -B tests/mobius_notifications_guest.py --system "$SYSTEM" --build "$B" \
  --profile "$PROFILE" --packages "$X" --installed-disk "$X/disk/installed.img" --output "$OUT" \
  --load-timeout 1500
```

脚本核对两份通知源码与桌面回执，检查已安装包和四个 ELF，通过真实 Dock、
Notes 和 Demo 的窗口、键盘、鼠标、扫描输出及注销前后资源核对运行行为。
以 MU3 旧版本的安装盘和桌面回执运行时，脚本在启动前拒绝不一致的通知源码。

## 2026-12-28 · xsh 启动的常驻桌面

[结果与输入绑定](../reports/mobius_notifications_1227/run.json)、
[关键串口记录](../reports/mobius_notifications_1227/serial.txt)、
[扫描输出](../reports/mobius_notifications_1227/README.md)。
使用离线冻结树 `748dd8eef54438b97531695194e17e794b2b9cdc`，普通系统
`ee6a216738edaae9`。树中包含同期的引导、MU7 装载和图形服务改动。
两份通知源码和 xsh 验收脚本均与提交 `f535d829` 的对应文件逐字节一致。
重新计算 3,294 个系统源输入、四份回执各 389 项输入、三份 XPK、四个 ELF
和 512 MiB 工作盘的摘要。系统与桌面引用的树内源码均与该树对应。
安装盘核对 157 个文件、依赖和控制器固定的三个映像。两个 Palette 版本
仅列在应用批准名单，实测从 Dock 打开 Notes 和 Qt Demo。

macOS arm64，Python 3.12.15、Pillow 13.0.0、QEMU 11.1.2。
客体为 x86-64 BIOS，pc-i440fx-10.0、TCG、qemu64,+rdrand、单核、512 MiB、
ATA 与标准 VGA 800×600。使用 `XOS_QMP_TRANSPORT=pipe`。经 xsh 启动图形服务，
在同一台虚拟机内两次进入常驻桌面。鼠标和键盘通过 QMP 送入，核对九张实际画面。

- Notes 为请求 2、PID 14、映像代次 1。运行通知出现后按右方向键，
  编辑器收到输入。点 Show 触发唯一一次控制器查询，确认同一进程和代次，
  激活窗口对象 2，撤下通知。再次按右方向键，原编辑器继续收键。
  按 Esc 正常退出。退出通知只提供关闭按钮，点击后撤下，未产生控制器查询。
- Demo 为请求 4、PID 15、映像代次 1。运行通知到期时间和实测撤下时间均为
  客体单调时钟 147,950,000,000 ns。两扇窗口仍在。先关 Counter 时没有退出通知，
  再关 Quick note 后收到同一请求的 Closed。两个应用均正常退出，返回码为 0。
- 首次注销清掉一条通知，第二次进入桌面时没有通知和自动启动的应用。
  两次注销后授权、附着、会话、窗口、绘图对象与待处理输入均为零。
  空闲页、任务数、完成项两次均回到 `[122665, 4, 2]`，停图形服务后恢复为
  `[129428, 2, 0]`。退出后再次验盘，已安装的三包内容与运行前一致。

原始 `report.json` 摘要为
`81971f6dc566eb55848a40b4f96a5d7802cc37ec967c4961b7abea65c227cd7e`，
原始串口摘要为
`af20fbf92fc9c47c7553af2f8aa0aa88d6344db764053ce3e05a8daa0f6cc600`。
核对原始九张 PNG 和串口摘要后导出摘要报告。串口仅保留控制器、窗口、
通知、编辑器方向键和资源相关行，按原顺序写入，换行统一为 LF 并删除行尾空白。

## 2026-12-28 · Pumpkin 图形登录

在普通系统的同一冻结源码上构建 Pumpkin 专项系统 `b6d7c39ce4b168ed`。
核对两份系统清单的全部 3,294 项源码和实际文件。专项系统固定同一个
3,240,560 字节的 `mobius-session.elf`。启动时沿用同一套三包、四份 ELF 和公开工作盘。
注册、登录、注销和再次认证沿用 [Pumpkin MU2 操作器](1ee86089_pumpkin_mu2_resident_qt_desktop.md)。
每轮复制并回读公共区，在新建的私有卷上登记账户，结束后删除临时卷。
每个画面均要求两次连续的实际扫描输出通过，保存第二帧。

在冻结源码目录运行第一条命令。后续命令使用本轮新增的验收脚本，
`LOGIN` 为第一条命令的输出目录，`OUT` 使用新路径。

```sh
python3 -B scripts/build.py --pumpkin-anchored-probe --pumpkin-native-login \
  --pumpkin-user-login --pumpkin-mu1-session-elf "$B/mobius_session.elf" \
  --output-dir build/pumpkin
export XOS_QMP_TRANSPORT=pipe
"$PY" -B tests/mobius_notifications_pumpkin.py --system "$LOGIN" --build "$B" \
  --disk "$X/disk/installed.img" --profile "$PROFILE" --mobius "$X/mobius.xpk" \
  --notes "$X/notes.xpk" --demo "$X/qt_demo.xpk" --output "$OUT"
```

`tests/pumpkin_mu2_qt_guest.py` 把窗口操作提取为默认场景，原命令参数与
操作序列不变。与 `644f3683` 核对了帮助文本，并从 Python 语法树提取默认场景
的 23 步按键、鼠标和画面采集，逐项核对顺序、坐标、键名和等待级别。
分别在副本中改写桌面回执的两份通知源码摘要及桌面 ELF 摘要，三组均在
创建输出目录和调用登录操作器前被拒绝。

首轮图形登录后，从 Dock 打开 Notes，未点正文直接输入 `ab`。在原图标上点右键，
选择 Minimize。最小化后桌面只留下运行中的通知和 Dock 标记。点通知的 Show，
编辑器恢复并保留 `ab`，通知区重新露出壁纸。保持鼠标在原来 Show 的位置，
键入 `m`，画面显示 `abm` 和 3 characters。点标题栏关闭，出现保存、丢弃和取消。
丢弃后观察到 xos.notes 的 Closed，保留通知直接注销。

核对首行 71×31 区域，空文档、输入两字母、恢复及继续输入四帧的亮点数分别为
19、110、110 和 189。覆盖前两个字母的 26×31 区域在后三帧逐字节一致，
均有 106 个亮点。两次图形登录的首张桌面画面右缘均可见滚动条。
打开 Notes 后，直到丢弃并返回桌面的画面中，滚动条都已消失。

使用同一临时安装重启并再次图形登录，通知文字区域与初次进入桌面时的壁纸逐字节一致，
未见遗留应用。两次注销均通过启动器回收检查，随后重启再认证通过。
每次注销和最终认证后核对完整账户代际标记与注册后的第 2 代相同。
私有登录协议只返回回收结果。具体空闲页、任务数和完成项读数来自 xsh 入口。

[Pumpkin 回执](../reports/mobius_notifications_1227/pumpkin.json)的
`preliminary` 部分记录首轮十帧通知场景和十一帧三窗场景。
首轮并发 TCG 下两次桌面画面分别等待 94.742 秒和 58.129 秒，
Notes 首窗等待 82.708 秒，点 Show 后等待 3.580 秒。这些等待包含宿主调度和采样间隔。
原始 `report.json` 摘要为
`ffd62689a6a4892dfc9e5c9bcfdc4c7ea1de0f769a15ea807f3defdce859c08f`。
导出前重算了全部 PNG 摘要、系统工件、安装包、映像、回执、脚本和通知源码摘要。

首轮三窗回归在新私有卷上运行原默认场景。沿用上面的参数，把脚本替换为
`tests/pumpkin_mu2_qt_guest.py`，输出指定另一个新目录。点击 Demo 的 Increment，
计数器从 0 变为 1。打开 Notes，输入 `ab`，关闭时选择取消，原文保留且底栏恢复为
Modified — not saved。再次关闭并丢弃，Demo 两窗未退出，保持计数 1。
分别关窗、注销及再次认证均通过。原始回执摘要为
`f07614529cdb6c46e9337e091b73a2cc41dbae3f5f6d8507194297ac4a538ab1`。

核图发现旧判据会过早接受编辑中间画面。首轮三窗的 edited 帧仅有 `a` 和插入点，
首行亮点数 72，已超过原门槛 62。稍后的关闭确认、取消和二次确认都可读到 `ab`。
修订后的两套脚本按字母分区，每个 13×31 区域都要求超过 40 个亮点，并比较后续帧
两字母像素是否完整保留。原中间帧两区分别为 46 和 26，已由修订判据拒绝。
通知场景另核对第三个字母所在区域，确认继续输入已到达屏幕。

第二次通知验收的一次超时保留在 `intermediate_failure`。已核对 `ab`，
最小化后通知仍有 Show。测试发送鼠标点击后，60 秒内未观察到编辑器恢复。
最后画面显示桌面，原按钮位置可见箭头，通知已经消失。私有登录协议未给出
点击和到期的相对顺序。原始回执摘要为
`393f1ea6ef479c49a3ade6189aafc957c6b46b51c461e96f9e83f7b62c05ba25`，
失败画面摘要为 `6ebcd9f38611d9ecb7cc211ccb1eac1d1cf7e8f48a93431f8a66adf2540aed84`。
后续操作让指针从 Notes 图标直接移到 Minimize 和 Show，等待按钮两侧的悬停颜色
均显示后才点击一次。产品和通知时限保持原样。

收严判据后再跑原默认三窗流程，十一帧和再次认证均通过。首次编辑、关闭确认、
取消、二次确认四帧中的 `ab` 区域逐字节一致，首行亮点随光标闪烁分别为
136、110、136 和 110。点 Increment 后、Notes 退出后、只剩 Counter 时，
数字 1 的 34×52 区域也逐字节一致。该轮原始回执摘要为
`42925f9c22a8d41f9548e53d126988ff6f9321a29076b7e742b6c922b1c71f1e`。
在 [Demo 双窗重新露出](../reports/mobius_notifications_1227/pumpkin_demo_survived.png) 的画面中，
Notes 已显示 Closed。圆点 RGB 为 `(178, 197, 238)`，原 Show 左侧区域已变为
卡片背景 `(21, 34, 55)`。卡片通过 QWidget 的异步 update 刷新，判断显示状态
须单独核对画面。MU2_EXIT 只记录控制器退出回执已经处理。

加入悬停检查后的完整通知流程通过十一帧。Show 两侧 `(698, 516)` 和
`(742, 522)` 的 RGB 同时从 `(51, 73, 102)` 变为 `(68, 99, 140)`。
点击后等待 0.704 秒即观察到恢复，保存的两字母区域在恢复并继续输入后仍相同。
首行亮点数为 19、136、110 和 189，画面分别显示空文档、`ab`、`ab` 和 `abm`。
两个图形周期均通过注销和启动器资源复核，再认证通过。本轮两次进入桌面的画面均
未见右侧滚动条。原始回执摘要为
`b8a86e0db3e4b5ac178811d7a1fc0cd36d899aa3917b580447d18eef26e2d325`。

另建私有卷重跑，核对系统、应用、驱动及所有声明输入与上一轮相同。
十一帧、两次图形注销和最后的账户认证再次通过。Show 的两处颜色变化相同，
点击后等待 0.722 秒观察到原文恢复，键入第三个字母成功，重新登录后无旧通知。
该轮原始回执摘要为
`aeda02b60d6a68f63dac56ed1fd6bc004cba2865c868fa26617bf01b4132104a`。
两次成功复验均采用直接移动和悬停检查。早先超时的具体原因仍未确认。
