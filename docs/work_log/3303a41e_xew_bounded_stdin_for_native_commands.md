<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW bounded stdin for native commands

2026-12-27，`codex/xew_apple_silicon`，起点 `6f612ac4`。
[使用说明](../../tools/xew_macos/README.md#通过标准输入传入数据) ·
[XEW1 契约](../contracts/apple_virtualization.md#16-命令标准输入) ·
[实机、独立包与升级回执](../reports/xew_stdin/README.md)

## 命令与传输

`xew exec -i cat` 可以让 macOS 管道或重定向文件中的字节经过原生 XOS 程序。
按次启动和常驻 VM 共用相同请求。宿主先读到 EOF，允许任意字节。
输入最多 61440 字节，长参数会占用同一个 65536 字节请求的空间。
读取错误返回 1，超长返回 2，两种情况都在创建实例或提交命令前结束。
程序名恰为 `-i` 或 `--` 时使用 `exec -- <name>` 或 `exec -i -- <name>`。

选择独立的 XEW1 请求 8，让请求 3 继续提供直接 EOF。Swift 的
`agent_protocol.swift` 和 EL0 的 `xew_command.hpp` 在两端分别检查参数区，
二进制输入从区末开始。操作号登记见 [ABI 登记](../contracts/abi_registry.md)。
`vm_session.swift` 按 VM 缓存 query 的能力集合，`resident_session.swift` 为 stdin
和 console 共用这一查询。旧客体遇到未知请求会关闭连接，宿主因此先确认能力。
功能拒绝与停机回执分开记录，按次命令可以返回 unsupported_profile 并确认磁盘同步。

`xew_agent.cpp` 沿用恢复标记和 Xsh 交还检查。`xew_execution.cpp` 复用三条
4096 字节管道，每次尝试一次非阻塞输入写入，再排空两路输出、检查 wait 和单调期限。
短写推进已写部分，输入耗尽关闭写端。程序先关读端时仍交付两路输出和退出码。
这样即使程序先写满输出再读入，任一管道的背压也不会阻塞另外两路。
stdout 和 stderr 合计上限 65504 字节，程序期限 30 秒。沿用现有内核 ABI。

`scripts/build_xew.py` 使用导出的 SDK 单独编译 [cat.cpp](../../tools/xew_macos/examples/cat.cpp)，
将 ELF 放在新工作盘的 `/xew/cat`，记录源码和 ELF 摘要。
`scripts/package_xew.py` 将两者放入包内。旧实例可先执行
`./xew import xew_guest/user_cat.elf cat`。实时键盘输入使用 `./xew attach`。

## 构建与实测

```sh
make xew
python3 tests/xew_host.py
python3 build/xew_guest/sdk/xos_cxx.py tests/fixtures/xew/command_probe.cpp -o build/xew_lab/input_probe.elf
make smoke_xew
python3 scripts/license_audit.py --repository-only
python3 tests/report_manifest_check.py
python3 tests/check_public_evidence_paths.py --index --base b2b578c5
git diff --cached --check
```

Apple Silicon，macOS 27.3（26C62），macOS SDK 27.3，Swift 6.4.4，Python 3.12.15。
Apple Virtualization.framework 使用单个 vCPU 和 512 MiB 内存。客体构建
`70945694ec042836`。本地 ad hoc 签名通过严格校验。链接时有两条本机
CommandLineTools 搜索目录警告。独立 ZIP 有 104 个文件、1,004,470 字节，
SHA-256 为 `3b68b9b24e0cb2ee677cb28259840b292bc1bccbe3782fe136b1ab26c3c60e3e`。
[构建身份](../reports/xew_stdin/report.json)包含宿主、SDK、EFI、内核、工作盘和示例摘要。

四组宿主夹具、六项 Apple SDK、36 组 Apple 客体和八组独立包检查通过。
[输入检查](../../tests/xew_stdin_checks.py)的 17 条命令计入客体组。
实测 60905 字节输入与 4631 字节参数及长度字段恰好填满一帧。
探针向 stdout、stderr 各写 32752 字节后以至多 197 字节一批读满 60 KiB，返回 23。
另一例提前关闭 stdin，仍收到 8193 字节 stdout、13 字节 stderr，返回 37。
输出超限后下一条命令继续在原 VM 执行。spin 不读输入，满管道下仍在程序期限后
返回 125，记录为 `channel_failure sync=unconfirmed`，重启后 hello 正常。
独立包在源码树外重编译的 cat 与包内 ELF 字节相同。

在单独的临时实例中还做了以下管道和文件比较，中文参数与空参数用 demo 复核。

```sh
tmp=$(mktemp -d)
export XEW_INSTANCE="$tmp/instance"
build/xew start
printf '来自 macOS\n' | build/xew exec -i cat
printf 'XOS\000Everywhere\n' > "$tmp/input"
build/xew exec -i cat < "$tmp/input" > "$tmp/output"
cmp "$tmp/input" "$tmp/output"
build/xew stop
build/xew last-exit
```

## 升级与回退

另行解压 [6f612ac4 对应的包](../reports/xew_console/README.md)和本轮包。
用旧包在同一临时实例导入 `from_previous`，内容为 0 至 255 的完整字节序列重复 240 次。
令新宿主的 `XEW_SYSTEM` 指向旧包的 `xew_guest`，按次和常驻调用
`exec -i hello` 均返回 1 并提示缺少 stdin。按次实例确认同步，常驻实例继续执行
hello，并在已接入的旧 Xsh 执行 `exec demo previous` 得到 42，随后同步停机。

清除 `XEW_SYSTEM`，先导出原文件并比对。旧盘上 cat 首次执行返回 127，导入包内
ELF 后启动常驻 VM。对每个 i 从 0 到 71，把原序列按 `data[i:] + data[:i]`
送给 `exec -i cat`，逐次检查输出字节、空 stderr 和相同代次。前后两次 Xsh stats
均为 121131 个空闲页、4 个任务、0 个完成结果。同步停机后再冷启动执行 cat。
换回旧包运行 hello 并导出原文件，字节和三个实例文件的 inode 均保持一致。
[升级回执](../reports/xew_stdin/upgrade.json)记录两份 ZIP 摘要及各次测量。

仓库许可审计通过 2683 个受检源码。公开路径增量为 PUBLIC_READY，两个 DOUBTFUL
均为控制服务和测试按 uid 生成的临时 socket 目录。六份 XEW 报告与 AArch64 抢占
报告的清单均通过。全仓仍有 19 条历史清单错误，涉及 12 份报告。
报错列表与上轮一致，逐份核对这些清单的字节与 `b2b578c5` 相同。

本组只重建和运行 Apple 配置。QEMU virt 资格见[上轮记录](1937c3ce_xew_resident_xsh_console_attachment.md)。
PC、其他 macOS 版本、Developer ID 签名与公证未运行。若后续需要程序在输入 EOF
之前就产生输出，先在 XEW1 契约中定义分段传输、流量控制、取消和半关闭，
再用先写后读的同一探针验证双向进度。
