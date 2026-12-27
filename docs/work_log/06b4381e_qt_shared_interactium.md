# 06b4381e Qt 共享上传与 Mobius 桌面交互

2026-12-27，#699 后续。宿主 macOS arm64、Python 3.12.15、Pillow 13.0.0、
Qt 6.8.3、x86_64-elf GCC 16.2.0、QEMU 11.1.2 TCG，单核 512 MiB，800×600。
[交互检查](../reports/mobius_qpa_1227/checks.json)、
[逐次测量](../reports/mobius_qpa_1227/graphics.json)和
[画面索引](../reports/mobius_qpa_1227/manifest.json)来自下述不同构建。

## 行为

QPA 改用原生 Interactium 客户端，在具名连接上核对内核报告的两端 PID，
由同一互斥量串行输入与绘制。每次事务共用绝对期限。一次交换可传 64 KiB
像素，按脏区逐行紧排并保留源图像跨度。未协商共享或服务明确报告容量不足且
连接仍有效时保留 4000 字节复制路径。连接失效后结束该会话。

设置页首次显示无父对象的状态标签会抢占桌面的首个窗口，造成额外 surface。
现在先加入布局再按内容显示，宿主测试观察整个构造期间的顶层 Show 事件。
拖放接收端先确认应答容量，再领取一次性投递；旧实现实测在小缓冲区之后
再次轮询拿不到同一投递。新测试验证领取、完成、重复拒绝与断连。

桌面客体按实际帧等待界面变化，独立设置装载时限。应用列表先出现毛玻璃背景，
再显示输入框和图标，现按搜索框完整宽度判定就绪，输入 example 后检查 E 图标
进入首格。[列表](../reports/mobius_qpa_1227/applications.png)、
[搜索](../reports/mobius_qpa_1227/search.png)、
[设置](../reports/mobius_qpa_1227/settings.png)、
[独立 Notes 接收文件](../reports/mobius_qpa_1227/drop_into_notes.png)、
[重启回读](../reports/mobius_qpa_1227/reboot.png)。

## 构建和验证

[构建步骤](bd7b5e98_qt_widgets_macos_arm64_mobius_glibc_shell.md)采用
[目录布局修订后的 Widgets 套件](b7c07467_mobius_work_disk_file_enumeration.md)，
同时启用 --build-mu1-apps 和 --build-shell。五个 ELF 各核对 366 项输入。
后续装载器实验改动 load.cpp 时由同轮冻结快照复核原字节。

| 输入 | SHA-256 |
| --- | --- |
| Widgets 清单 | `3297816e09fa0147d3e40be86d7861803d2bfd5c7bb48e4dd326a2185f9a5343` |
| glibc profile | `48a1366917b9f7d931d65ed6579921abb5495c253d7857bb6817866e87bc9d4c` |
| 独立 Shell | `34b2785e9b1960c07297a5824375f658fa6a8f02e5728815fe620d23fde6c48a` |
| Notes | `9649751540fbdd576c4fb4e5285bebb4cf447ff9e3cca8986adc3ba04ad297db` |
| 测量用 FAT32 盘 | `cfb7912be6e55e724e64a72c3c5fb06fa95d53028674ace3a1b5328ef5c2e21f` |
| 文件与 Notes 组合 ISO，e7419ed2ec229186 | `85c68ec95dfe6527bf91e9a10f316139767922c0adbb0b1926f2f7c1f9eb11c1` |
| 集成 ISO，69fb58379d5cd0b8 | `e6af6968a0664782ed0feb1241d7b170b10e75d6552be219ba8d8c71d4a86130` |
| 复制对照 ISO，56c798e1054c65a1 | `1e2d4e723ed2314dc2a0480dbf94f55d2a8451da9a6d2d4af7d6a48ff01a2708` |

先以 scripts/build.py --quiet-demos-on-launch 产生系统。以下程序均以仓库根为
当前目录，客体使用独立工作盘，将同一 Shell 导入 /MOBIUS_DESKTOP.ELF。
文件默认和菜单测试使用 --seed-documents 建盘。对比最初独立导入的盘，空白和带文档两个版本都逐字节一致。

```sh
python3 -B tests/interactium_admission_host.py --output build/admission
python3 -B scripts/build_mobius_multiwindow_probe.py --sdk build/sdk --output build/fixture
python3 -B tests/mobius_multiwindow_guest.py --system build --fixture build/fixture --output build/multi
python3 -B tests/mobius_shell_disk.py --shell "$MU1/mobius_shell.elf" --output "$DISK"
python3 -B tests/mobius_desktop_guest.py --iso "$ISO" --disk "$DISK" --output "$OUT/desktop" --load-timeout 540
python3 -B tests/mobius_graphics_perf.py --iso "$ISO" --disk "$DISK" --output "$OUT/graphics" --upload "$MODE" --load-timeout 540
```

- 宿主 7 组普通及 7 组 ASan/UBSan 运行、7 个严格语法检查通过。Darwin 的 SDKSettings.json 单独绑定，xsh 使用 POSIX 声明，避免引入宿主同名 syscall。此前的未绑定路径、符号转换与声明冲突均已修正。Qt offscreen 两个入口通过。
- 原生多窗口 19 项通过，含具名对端、24 轮共享授权释放与一次保留映射撤销。启动和结束均为 129441 页、2 个任务、0 个完成槽。报告摘要 `0ce5b3726a633b06c2db33f243478e4748d6cef604d0b775f243451c58dfaaf1`。
- 文件客体分别执行默认、--desktop-caption-only、--context-menu-only、--setting-launch-only，工作盘客体首次执行后用同一盘 --verify-only 冷启。交互含菜单、重命名、文件关联、独立进程双向拖放和持久化。
- 按 [Notes 的三档命令](0e33dc5d_qt_notes_interaction.md)运行新版共享上传 ELF，interactive 八项、no-vga 一项、lifecycle 四项通过。共享与复制两个系统均通过同一 Shell 的 12 项桌面检查。

## 同盘测量

两份系统快照各 3189 个源输入，仅 interactium_service.cpp 不同。复制对照只在本地
将共享特性判断的最终合取项设为 false，保留实际 hello 与文件、输入、显示路径。
同一盘以 QEMU snapshot 启动，每次检查串口协商值。顺序为共享、复制、复制、共享、
共享、复制。指针按生产光标蒙版的实心区及外轮廓判定，兼容亮暗背景和旧光标。
每次 5 个空闲、45 个菜单期间的移动样本，宿主墙钟含 QMP 和截屏。
首轮未单列采样窗口结束时间。窗口内未观察到菜单变化时仍单独等待完整搜索框。

| 三次运行的中位数 | 共享 | 复制 |
| --- | ---: | ---: |
| 点击至应用列表可见 | 3427.18 ms | 12243.54 ms |
| 运行命令至桌面可见 | 74.957 s | 73.676 s |
| 菜单期间指针延时的单轮中位数 | 54.39 ms | 40.92 ms |

同机另有编译任务。仅应用列表显示在三轮均较快，冷启动和指针延迟需要单独优化。
本记录中的 #699 Shell 仍由独立入口启动。MU1 常驻控制器的应用生命周期另验。
