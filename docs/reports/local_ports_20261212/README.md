# 本地第三方用户态移植验收

[20 个端口和命令](../../../src/ports/_local/README.md) 共 31 个可执行文件，262 个包成员，XPK 合计 28,047,360 字节。
[构建回执](build_receipts.json) 记录每个包的来源、配方、补丁、工具和产物摘要。回执中的状态记录构建时点。
交叉编译后通过 xypm 格式、静态 ELF、逐文件摘要、SDK 绑定及内外回执校验。
[独立重建记录](rebuild.json) 仅列统一复建流程结束前完成字节比较的 5 项。

客体为既有系统 6b494fa976ac5b28，BIOS，QEMU 11.1.2 TCG，单 vCPU、512 MiB 内存、离线 ATA 工作盘。
采用 xos-x86_64-glibc-four-ports-v1 和随测试盘装入的现有 dash。镜像、profile、工具及 XPK 摘要见各组输入。
guest_command 是客体文件系统中的绝对命令，宿主通过串口驱动测试。串口 JSON 逐行保留原始换行，按键取数组后用空串连接即可还原。启动演示任务的 pid 5 故障早于命令测试。

| 组别 | 范围与结果 | 证据 |
| --- | --- | --- |
| core | 8 包。客体 xypm 逐个安装，核对 96 个文件，xsh 和 dash 各 32 条命令。分阶段冷启动，卸载后重启，均查无包，受管文件为零，用户输出保留。5 阶段的资源计数各自恢复。 | [输入、命令和文件](core.json) · [串口](core_serial.json) |
| workshop | 8 包。两次离线 xypm 装盘后在客体执行，JPEG 在两次运行中都有使用。两次合计 xsh 61 条、dash 62 条，含 SQLite 回滚及宿主重开、JPEG 旋转和字符画、二进制往返、文本与校验工具、数独和 Befunge。 | [命令和输出文件](workshop.json) · [串口](workshop_serial.json) |
| packed | minimp3、Pikchr、TinyScheme、MiniZip 共 4 包，已构建及校验，客体未运行。 | [回执](build_receipts.json) |

workshop 另行启动的原生安装复测在第 7 个包执行期间按用户要求停止。6 笔已完成，后续冷启动和卸载未验收。
该组 guest_verified 只依据离线装盘后同包的两种 Shell 实测。测试脚本见 [guest.py](../../../src/ports/_local/guest.py)
和 [cases.py](../../../src/ports/_local/cases.py)。未运行全部 20 包同盘验收。jp2a 的 10 项宿主彩色参考样例有细微差异，
未改上游同环境下也可复现，详见 [jp2a 说明](../../../src/ports/jp2a/README.md)。
