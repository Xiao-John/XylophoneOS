<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# 从 macOS 向 XOS 程序传入标准输入

2026-12-27，Apple Silicon，macOS 27.3（26C62），Swift 6.4.4，
Apple Virtualization.framework，单核，512 MiB。AArch64 客体构建为
`70945694ec042836`。[实机回执](report.json)记录 36 组检查和 17 条标准输入命令，
[独立包回执](package.json)记录另外 8 组检查。命令明细包含在实机组内。

## 复现

运行 `make smoke_xew` 重建并验收。也可以解压整份独立包，在包内执行以下命令。

```sh
tmp=$(mktemp -d)
export XEW_INSTANCE="$tmp/instance"
./xew start
printf '苹果电脑上的 XOS\n' | ./xew exec -i cat
printf 'XOS\000Everywhere\n' > "$tmp/in.bin"
./xew exec -i cat < "$tmp/in.bin" > "$tmp/out.bin"
cmp "$tmp/in.bin" "$tmp/out.bin"
./xew stop
./xew last-exit
```

常驻命令和按次启动均支持 `-i`。宿主先读到 EOF，最多接收 61440 字节，
再把数据与参数一起交给客体。默认 exec 仍提供 EOF。
[用法](../../../tools/xew_macos/README.md#通过标准输入传入数据) ·
[参数与长度规则](../../contracts/apple_virtualization.md#16-命令标准输入)

## 三条管道

[验收脚本](../../../tests/xew_stdin_checks.py)在真实客体中运行
[cat](../../../tools/xew_macos/examples/cat.cpp) 和
[独立应用探针](../../../tests/fixtures/xew/command_probe.cpp)。

| 场景 | 实测结果 |
|---|---|
| 按次启动 | 60 KiB 原样读回。传空输入立即得到 EOF。省略 `-i` 时宿主即使有输入，客体仍得到 EOF |
| 边界 | 1、4095、4096、4097、61440 字节逐一比对通过，全 0xff 的长输入也一致 |
| 参数和输入合计 | 18 个长参数与程序名、模式、两项长度字段共 4631 字节，另加 60905 字节正好填满一帧。再多一个字节返回 2，实例目录仍不存在 |
| 三路背压 | 程序先向 stdout 和 stderr 各写 32752 字节，再以每次至多 197 字节读取 61440 字节。两路输出分别比对一致，得到退出码 23 |
| 提前关闭 | 程序直接关闭 stdin，照常交付 8193 字节 stdout、13 字节 stderr 和退出码 37 |
| 输出超限 | 65505 字节输出得到 125，下一条命令仍在同一代 VM 执行 |
| 客体校验 | 四个格式错误的请求均得到 result 1，保留当前代次。存在恢复标记时拒绝执行，编辑器未交还时返回 busy |
| 运行超时 | spin 保持输入管道为满，达到 30 秒期限后 [宿主记录](stdin_timeout_serial.log) 返回 125 和 sync=unconfirmed。重新启动可运行 hello |

独立包在源码树外用自带 SDK 重编译 `cat.cpp`，生成物与包内 ELF 逐字节相同。
[常驻终端](relocated_attach_serial.log)离开后用同一代命令通道传送 60 KiB。
导入新编译的 ELF，移动安装目录、冷启动后再次比较输出。ZIP 内 104 个文件，
压缩后 1,004,470 字节。工作盘逻辑大小 512 MiB，首次实占 2 MiB。

## 上一版实例的升级和回退

[单独复核](upgrade.json)使用[常驻终端版](../xew_console/README.md)独立包先写入
61440 字节。新宿主配旧客体时，按次和常驻模式都返回 unsupported_profile，
按次实例同步停机，常驻实例继续执行 hello 并可[接入旧 Xsh](previous_attach_serial.log)。

换回新宿主和新客体后，先读回旧文件，再显式导入 `xew_guest/user_cat.elf`。
同一代内将 0 到 255 的完整字节序列重复 240 次，每轮循环移位一次，执行 72 次
`exec -i cat`。每次逐字节比对并查询代次。[运行前](filter_before_serial.log)和
[运行后](filter_after_serial.log)均为 121131 个空闲页、4 个任务、0 个完成结果。
同步停机、冷启动再执行成功。用旧版包重新打开实例，hello 与原始文件读回均正确。
机器标识、工作盘和 EFI 变量文件的 inode 保持一致。

本目录的 JSON 是核对原始回执后提取的结果。终端和超时日志保持原字节，
日志摘要统一列在平铺根清单中。命令的输入与输出摘要对应未另存的二进制数据。
升级回退使用两份本地 ZIP 单独执行，未计入前述 36 组与 8 组。
