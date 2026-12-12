<!-- SPDX-License-Identifier: Apache-2.0 -->
# 0a6bbb5d · Mobius MU1 Preview 4 双入口产品验收

本批延续 [PR #642](https://github.com/Xiao-John/XylophoneOS/pull/642) 的
[常驻控制器预览](f0abd09a_mobius_mu1_runtime_implementation.md)，从 `52f516b6`
开始。目标是在 xsh 和已认证的 Pumpkin 会话运行同一份 XPK 安装盘上的 Mobius、
Notes 与独立 Aurora 示例。

## 2026-12-12 收尾

16:59 JST 按要求停止。与 Preview 4 glibc 匹配的 Qt Widgets 套件、三个 XPK 和
同盘双入口共存已验证。五次冷启动及 30 分钟组合交互通过。20 次连续启停未完成。
[验收记录](../reports/mobius_mu1_product_20261212/qualification.json)从本地报告摘取
结果并保留各原件的 SHA-256，区分中断、失败与已通过项。

产品输入对应 `2dee581a`，最后一轮压力驱动对应 `fc635d65`。
远端随后合入的 [迟到快照修复](858f8346_mobius_late_running_snapshot.md)
（`834b0a9f`）改变了会话客户端。以上产品结论仅适用于记录内的构建输入。
新客户端与合入主线变更后的产品组合尚未复验。

## 2026-12-11 暂停点（历史）

23:11 JST 按请求暂停。Preview 4 原装交叉工具和 Qt 6.8.3 宿主生成器已核验；
目标 Ninja 图完成 **579/866** 步。QtCore、内置 PCRE2、zlib、FreeType 和
HarfBuzz 已生成，最后完成的对象是 QtGui 的 `qfont.cpp.o`。
[构建检查点](../reports/mobius_mu1_preview4_20261211/checkpoint.json)记录了已完成的静态归档，
[原始输入清单](../reports/mobius_mu1_preview4_20261211/widgets_build_inputs.json)绑定
SDK、编译器、生成器和源代码。完整 Widgets 套件和最终构建回执尚未产出。

四个正式产品 ELF、三个 XPK、共同安装盘均待构建。xsh 与 Pumpkin 中的真实 Qt 双应用、
20 次 Notes 启停、30 分钟组合运行和 5 次冷启动尚未执行。下面的原生回收、故障和
认证测试已有独立回执。此次暂停保留目标构建目录；后续从相同输入完成套件构建，
再按[产品说明](../../src/ports/aurora_desktop/README.md#start-the-mu1-resident-desktop-preview)
依次打包、制盘和运行双入口测试。

## 构建与准入

目标为 Preview 4 glibc profile `xos-x86_64-glibc-host-6f5426d986aa`。
Widgets 的 Core、Gui、Widgets、静态依赖、生成器及目标回执需要共同绑定到该
profile，再由同一接收构建产生桌面、会话控制器、Notes 与演示应用。三个包分别为
`xos.mobius`、`xos.notes`、`friends.qt_demo`。专用 FAT32 公共卷为 512 MiB；
离线安装后逐一复核包数据库、包内回执和实际 ELF。Pumpkin 的钱包、凭证及私有
存储尾区独立创建。编译、打包和制盘命令见[产品说明](../../src/ports/aurora_desktop/README.md#start-the-mu1-resident-desktop-preview)。

桌面的 Apps 页通过受认证的 list_running 请求获取当前进程，Notes 在此产品入口
使用控制器固定的 --windowed 参数。单独运行编辑器仍可进入原全屏模式。启动请求
在文件映射之后、授予准入前后均核对期限及桌面连接。

## 原生夹具和宿主回归

在 TCG、1 vCPU、512 MiB、普通系统 `9844bd656887db44` 下，对 32 MiB 的原生
ELF 大小探针执行真实 Files pin、SHA-256 核验及装载。原五秒启动期限内未收到
启动成功；启动期限调整到 300 秒后，从已握手到收到成功回执实测为 55.801 秒。
此探针仅用一个带填充的原生 ELF 测量装载耗时。握手、查询及运行快照保持五秒期限。

带窗口启动参数和运行快照客户端的普通/ASan+UBSan 宿主检查各通过模型 202 项、
客户端 42 项。原生 xsh 三应用夹具在同次开机完成 20 轮回收；构建回执测试通过
4 项。正式 Qt 组合的时序和回收由独立产品测试记录。

原生组件回归还覆盖了异常退出。三轮由 Notes 夹具产生真实 faulted 终态，桌面按原请求
读回退出类别，其余两个已存在的窗口在异常之后分别完成新的 configure 往返。
重复注销暴露出桌面销毁通道与内核发布退出记录之间的竞态；修正后控制器在断连时
立即停止接收新请求，最多等待半秒读取真实终态。包含此修正和关闭 stdio 继承的
20 轮原生 xsh 回归通过。


| 原生客体或宿主测试 | 通过范围 | 原始报告 SHA-256 |
|---|---|---|
| 普通/ASan+UBSan 客户端和模型 | 各 42 / 202 项 | `5e974bdf0779b397e1bc9c4a1f0dc8aef53e54d08a2a0c019c07a05f3d5f3e3e` |
| xsh 常规夹具 | 真控制器，每轮恢复 121289 个空闲页、4 个任务、2 个完成记录；停止图形服务后恢复 129411 / 2 / 0 | `68742df8b3488419c1715218493343fb0c9249423201917eb9c2d38d9efe6973` |
| xsh 故障夹具 | 三轮应用故障和其余窗口响应 | `74ca53e5c3cc9c8212996560c0747b31efe4da5c7025178fc72ceb8f9577dccd` |
| Pumpkin 原生夹具 | 构建 `52d2d88ab738297b`。注册、认证后三应用、注销和再次登录、拒绝同大小异内容控制器、管理员撤销和后续拒登 | `9046ec7956be3fb38c7933c525301f5155b909af25385c0e3bb2e00f4976fb29` |
| Pumpkin 普通登录回归 | 构建 `6c052551731ce91c`，原有登录与撤销用例 18/18 | `9f47c052651571f2e572eb3f4aac32046be8e578881d35d73edd45e35ba611fd` |

Pumpkin 管理员另在 32 MiB 原生文件正在装载时撤销当前账户的授权。第八次轮询发起撤销，
距启动 13.70 秒；在同机编译 Qt 的负载下，再经过 145.26 秒确认控制器退出、
资源恢复，原账户之后被拒绝。该实测覆盖 360 秒回收期限在慢速装载中的用途。
原始报告 SHA-256 为 `3c9081dbf0ec737f9059879ecdae982fce9caceaffbc17e5ba4181263316c135`。

普通 Preview 4 镜像在同次开机通过两个异常回收用例。
[客体测试](../../tests/mobius_mu1_lifetime_guest.py)绑定启动 ISO、发布清单中的合成器
ELF，以及用于构建原生测试夹具的 SDK。控制器和合成器分别复用正式前台取消与父进程控制。

| 中断对象 | 活跃时的操作和终态 | 恢复 |
|---|---|---|
| 控制器 | 原生桌面及三个子应用均已就绪，串口 Escape 取消控制器 PID 12，内核报告 killed/−27 | 六项 Interactium 计数归零，页/任务/完成记录恢复到 121289 / 4 / 2；在同次启动中重新运行完整会话 |
| 合成器 | 测试父进程见到 4 个有效准入、会话和窗口后取消合成器 PID 25。控制器 PID 26 报告 `MU1_SESSION_LOST` 并回收四个子进程，以 2 退出 | 显示服务基线恢复到 129355 / 3 / 1；重新启动合成器及会话，停止全部服务后回到 129411 / 2 / 0 |

原始报告 SHA-256 为 `9feb6aaa3a6bc21f9fea314e3f71d5294856e0c4e2e7053a0317cafd9fcd8819`；
串口 SHA-256 为 `d2a2216a8f16189abdc7be1dd22fc8d8e024181b9531d577e6b2389ae7580b28`。


## 2026-12-12 续建与安装

从 `3d70629d` 继续。主机重启后重开原构建卷，比对 `inputs.json` 与前次检查点
一致。以相同的 QtBase 6.8.3 归档、Linux x86-64 宿主工具和 Preview 4 SDK
执行 `build_target.py --component widgets --resume --jobs 6`，剩余 287 步全部完成。
QtBase 实际配置为 Widgets=ON、FileDialog=OFF。导出的套件在新目录解包后，
用 `verify_kit` 重新核对完整前缀、生成器和目标构建回执。宿主为 Apple Silicon
上的 Linux 虚机，发行工具以 Rosetta 运行，目标是 x86-64 XOS。

| 输入或产物 | SHA-256 |
|---|---|
| Preview 4 Linux x86-64 SDK 归档 | `4ebe249a792b424e44cd55a165d2066c308e2a896640e1e4317b6ab3caa211ee` |
| SDK manifest | `1b6ea8f7beaa3c6bc15f1333d94e52fb32bd52f725d2aef770bcffeda4aad97c` |
| SDK 树 | `9086efe1a0e32eef57d86f00c2d3fdf4773652bd7bd96cdee04afae0e3daa44e` |
| profile | `e0c8f6e0f5b0962d23368d86f1d5e0f695953a6547180b485e126caaa7eae8a1` |
| Qt 目标构建回执 | `7ef433477ead4908b347257e53886978a3630568788986b7215ee68220446981` |
| Widgets 套件 manifest | `484b104cbc5cf89a6f67c6a3276eb6bdae7c1848c11b7550ebdf28135809916a` |
| 本地 Widgets 套件 tar.zst | `16200847dd0eec99ac4fea110f888c7b43abdeb5341723ebfed4dfabcfcb1c54` |

以 `--build-mu1-apps --jobs 4` 接收并链接四个 ELF。三份图形程序的 SHA-256 和大小
由链接后的控制器固定。用 `package_desktop_products.py` 分别打出 revision 0 的三个
私有候选包后，运行 `mobius_mu1_product_disk.py`，回读安装盘上的包数据库、145 个
文件、可搬移构建配方和目标 ELF。程序及套件重建命令见[产品说明](../../src/ports/aurora_desktop/README.md#start-the-mu1-resident-desktop-preview)。

链接器报告此版 glibc 的 chmod、fchmod、flock、kill、raise、sleep、symlink、
truncate 和 usleep 为失败存根，get_nprocs 固定返回 1。下列产品场景依实际观察登记，
这些接口的完整 POSIX 语义仍待补齐。

## 真实 Qt 组合发现的两个问题

1. 首次启动的 Notes 已画出窗口，却没有收到键盘焦点。第一个 Escape 令常驻桌面
   退出，控制器回收两个子应用。QPA 在 Qt 首次显示前调整尺寸时发送了隐藏配置，
   释放了刚创建窗口获得的激活。修正 `d623561a` 让隐藏期的调整保留在 Qt 本地，
   显示时再提交最终几何。复测在没有鼠标点击的情况下收到了 Right。
2. 第二轮中，未键入文字的空白文档收到 Escape 后触发 `EDITOR_UNSAVED_GUARD`。
   Qt 把根框架边距调整记入撤销历史。修正 `a9665e73` 在初始化空文档的边距后
   清理这项历史并设置干净基线，时间点在读取用户文件前。短测增加了一次真实编辑
   和放弃更改，独立检查此路径的提示。

三个候选分别制盘。下表仅列最终候选。把上一轮的 Notes 包或上一轮控制器分别
交给验盘程序，均被拒绝。两次检查前后最终安装盘摘要一致。

| 最终候选 | SHA-256 |
|---|---|
| `xos.mobius` | `4b149e8acd9d6663635eadff6896a3592dec6fff582f3c4c390c9b441384aed0` |
| `xos.notes` | `149919a38c499ede01a0c48e24ed63549cfb36a300a4db89b9c7fa557dcaa40e` |
| `friends.qt_demo` | `dc860481922c3ad953959cf3c875635128e8b8f231c9c876e28dcd38fda203dd` |
| 控制器 ELF | `e66cca71bc69e5427c36f2812701b4953a75a1f0b7cb09655d3f2142b7e95d02` |
| FAT32 安装盘，512 MiB | `b34ad2b0a96c951170ccb2112418fdcd2fd8ac5b70141ceed10daf445bf885fe` |
| xsh 发行 ISO，构建 `8464fd99d41745ca` | `30f5e9a26be75f75124c07f914ceebd11b1da2c580559f58bbace31ff8282d95` |
| Pumpkin 认证 ISO，构建 `21dfc6dae1b2e2be` | `bac80a1716fad0f3b6047aac1c8d7dfde2d485351bc9d8b30e970d699111d9d0` |

逐项对照 Git 提交 `2dee581a761519dac0da301055fe896e2ef306c6` 的文件内容，核对
Widgets 生产配方 28 项、四份接收回执各 128 项仓库输入、Pumpkin 系统清单 2,777 项。
xsh 使用已发行的 Preview 4 镜像。Pumpkin 使用上表的专用登录镜像，构建时固定同一个
控制器的大小和摘要。两套系统单独登记，使用相同的公共 FAT32 内容。

## Preview 4 xsh 产品会话

QEMU 11.1.2，`pc-i440fx-10.0`，TCG，`qemu64,+rdrand`、1 vCPU、512 MiB、
ATA 工作盘和 800×600 VGA。每次使用安装盘的独立副本。按产品说明运行短测时
增加 `--check-unsaved`。Apps 页启动独立 Qt Demo 的两个窗口，返回 Home 后启动
窗口化 Notes。串口和八幅 QMP 画面共同确认以下过程。

- 桌面 PID 13 只发出一次 `DESKTOP_READY`。Qt Demo 为 PID 14，Notes 首次为 15。
  首次方向键到达编辑区，输入一个字符后按 Escape，见到未保存提示并实际点击
  Discard。Notes 以 0 退出，桌面收到通知。Apps 页只列出 PID 14 的 Qt Demo。
- 从 Apps 重开 Notes 得到 PID 16。运行快照将同代的 Qt Demo 与新的 Notes 同时
  列出，画面显示 `Running apps: Qt Demo, Notes`。两个编辑窗口均在无鼠标聚焦的
  情况下收到首个方向键。注销时控制器确认回收两个存活的应用。
- 按空闲页、任务、完成记录顺序，注销后恢复到图形服务基线 121289 / 4 / 2。
  停止图形服务后恢复到启动前的 129411 / 2 / 0。

### 五次冷启动

每次重新启动 QEMU 和一份独立工作盘，在进入 xsh 并拉起图形服务后开始计时。
以发送 `interactium-session` 命令前的宿主单调时钟为零点。多个 TCG 客体在同一
宿主并行运行。首帧取 QPA 提交日志，首次操作取 Ctrl+L 后进入 Apps 的回调；
显示设备完成扫描的时点未测。

| 相对时间（秒） | 第 1 次 | 第 2 次 | 第 3 次 | 第 4 次 | 第 5 次 | 中位数 | 最大值 |
|---|---:|---:|---:|---:|---:|---:|---:|
| 首帧 | 82.712 | 89.116 | 72.176 | 61.698 | 62.582 | 72.176 | 89.116 |
| 桌面就绪 | 85.366 | 92.108 | 74.316 | 63.727 | 64.887 | 74.316 | 92.108 |
| 首次操作 | 85.490 | 92.227 | 74.462 | 63.830 | 65.027 | 74.462 | 92.227 |

## Pumpkin 认证产品会话

在新的安装和独立临时账户上运行 [Pumpkin 产品测试](../../tests/pumpkin_mu1_qt_guest.py)。
核对镜像内控制器、完整 XPK 安装记录、公共盘字节与 xsh 首轮参考画面后，执行
开户、认证和图形操作。标准会话的八个场景与管理员撤销会话的六个场景均通过。

普通页面抽样检查相对上个参考页面发生变化的颜色点，匹配比例至少 92%。
运行列表则核对 (64, 268) 开始的 672×18 RGB 区域全部像素。
关闭空白 Notes 后只剩 Qt Demo，重开后两项同时可见；认证入口通过注销、
资源恢复与同账户再次登录。第二次在双应用存活时请求管理员撤销，收到回收完成
结果，授权代际前进一次，后续登录被拒。Pumpkin 以图形输出与登录协议确认，
PID 和具体按键的回执取自 xsh。

| 双入口证据 | SHA-256 |
|---|---|
| xsh 短测报告 | `e033d4bda424105ad3e962474e157eb4e9fb088daf580ebbc8baec411943be7f` |
| xsh 首轮参考回执 | `3f7e8c0c861db4032cf5166df33638551a4913fd5b28e5e83ea79fc6065d9cb8` |
| Pumpkin 两个场景的报告 | `4b67ee35f30eab693a97c3591c3d798f9d3cd835a2f4b2282873055f8035dffb` |
| `Running apps: Qt Demo` | `ebc03836a732633c62eb3fbc017079d1d4b6c4b2f95f289e239bbf0d61169a43` |
| `Running apps: Qt Demo, Notes` | `58829ebc9a60adae6ed6ade56ad3861164c0e5684da28cc0a7f0caae249a1f6d` |

## xsh 组合长测和反复启停

`--hold-seconds 1800` 完成 **1800.026 秒**双应用交互。首次关闭 Notes 后，记录从
第二次 Notes 就绪并收到首键后开始。持续阶段另有 60 次 Right 按键回执，最大间隔
30.204 秒。结束时 Apps 同时列出原 Qt Demo PID 14 和 Notes PID 16，两者的映像代际
均为 1。全程无焦点失败、新增文字或未保存提示。退出及停止服务后均恢复基线。
原始报告 SHA-256 为 `71440634993cb98ad6136cb69ff044ccc6b3389ea55b5ea54d30b5e61739a45d`。

首次 `--app-cycles 20` 在 16 轮完整启停后失败。第 16 次关闭触发 Apps 页自动
刷新，测试将这份已返回的列表误计为随后点击 Apps 所请求的快照。第 17 次点击
Notes 时，界面提示仍有未完成请求。串口 8791–8792 行记录旧快照，8820 行选择
Apps，8866 行提示忙，8870–8871 行返回新列表；控制器未接受新的启动。
原始串口 SHA-256 为 `c2c915befeae1afbbdaa70add5df0d3daeeb17216c2987e3eb8ec89afe4743ca`。

`b50c5c4e` 只改 xsh 测试。先等退出引发的自动刷新，再以本次 Apps 页选择事件
为起点查找快照，遇到忙提示立即报错。短测、冷启动和长测仍登记原始驱动
`2dee581a`，短测和长测的串口也已逐段复核，均在新快照之后才重开 Notes。

第二次尝试中，Notes 正常退出两次，第二次的自动列表和主动查询都已收到。
同页同文字的查询没有带来额外一帧，脚本因等待重复绘制超时。
`44841d27` 改为检查实际显示像素。第三次尝试在首次返回 Home 时达到通用
12 秒等待上限，输入记录指向 Home 且无丢失，先前一次全宽帧耗时 6.23 秒。
`fc635d65` 将页面事件的等待上限显式设为 60 秒，并排除初始或上一状态的
列表像素。每轮继续核对本次的应用 PID、代际、退出类别及实际呈现的单应用列表。
每次尝试均使用相同 XPK、镜像和安装盘的全新副本。

最后一次使用 `fc635d65` 的驱动完成 **8/20** 轮。PID 15–22 的 Notes 均正常退出，
Qt Demo 全程为 PID 14、代际 1，八次退出后的列表区域均与短测一致。等待第 9 次
就绪时手动中断，原始报告写入 `FAILED`，派生记录标为 `STOPPED_BY_REQUEST`。
本轮没有测得最终注销和停服后的资源数。此前独立尝试最多完成 16 轮，各次不累计。

## Notes 独立回归与已知缺口

用同一个 Notes ELF 在 Preview 4 发行 ISO 上另跑
[`qt6_widgets_acceptance.py`](../../tests/qt6_widgets_acceptance.py)。从 Linux 接收目录
搬移输入时，派生回执仅转换路径并保留原回执摘要，141 项输入的内容摘要逐一相符。
原始 XPK、控制器与双入口回执仍引用原始构建回执。

```sh
for scenario in interactive lifecycle no-vga; do
  XOS_QMP_TRANSPORT=pipe python3 -B tests/qt6_widgets_acceptance.py \
    --case "$scenario" --image "$SYSTEM/xos-install.iso" \
    --payload "$LOCAL_RECEIVER/notes.elf" --output "$G05_OUTPUT/$scenario"
done
```

- `interactive` 的新建空白文档、Ctrl+Z、Escape 和资源恢复通过。随后打开
  `/note.txt`，多行输入和选区替换后 Ctrl+S 报 `Cannot stage save (-7)`，
  整套交互测试失败。后续文件读回和换行样例未运行。
- [Files 服务](../../src/user/services/files.cpp#L2330)在操作 9、10、11 成功后
  分别返回总长度、累计写入量、提交字节数。Preview 4 的
  [glibc 回执校验](../../src/ports/glibc/sysdeps/xos/xos_file_session.c#L134)
  对这三个操作走 `value == 0` 分支。使用 `XOS_GLIBC_FILE_TEST` 和生产
  `__xos_file_session_call_until`，逐个新会话模拟合法成功回复，零计数通过，
  非零计数触发 EIO，通道进入失败状态。
  [原生错误映射](../../src/ports/glibc/sysdeps/xos/xos_file_runtime.c#L1613)
  将其返回为 −7。后续需单独修正三种回复的长度约束，并用新 SDK 重建、重跑
  实际保存和读回；当前候选只对已测的会话操作给出结论。
- `no-vga` 观测到 `Interactium connect/hello failed (-2)`，随后
  [QPA](../../src/ports/qt6/qpa/qxos.cpp#L497) 进入 `qFatal`。用该 ELF 的
  `x86_64-elf-addr2line` 和 `x86_64-elf-objdump` 定位到 glibc
  `abort+0x60` 的 `hlt`（`0x40ef433a`）。任务被回收并返回 xsh，实际终态为
  `faulted vector=13`，与测试要求的 `exited` 不符。
- `lifecycle` 四项通过。三次创建和正常关闭后均精确恢复资源；主动终止编辑器后
  回收输入、窗口及内存；显示服务退出后编辑器按约定返回 72，串口仍可操作；
  重启显示服务后新编辑器可以再次运行并正常退出。
