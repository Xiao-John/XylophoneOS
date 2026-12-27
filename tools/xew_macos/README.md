<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW · XOS Everywhere

在 Apple Silicon Mac 的终端里运行 AArch64 XOS。后端为 Apple Virtualization.framework，
使用 1 个虚拟 CPU、512 MiB 内存、UEFI、Virtio 控制台和独立工作盘。

## 第一次启动

在仓库根目录准备 Python 3.11+、Swift 6、macOS SDK、codesign 和
[交叉工具链](../../docs/toolchain.md#xew-apple-silicon)。Swift 包的最低目标为 macOS 13，
实测系统为 macOS 27.3。运行以下命令。

```sh
make run_xew
```

首次构建会签名本地宿主程序，然后创建默认实例。见到 `xsh>` 后试试这些命令。

```text
demo quiet
ps
exec demo hello world
exec-file hello.elf
ls
sync
```

`demo` 返回 42，`hello.elf` 输出 `hello from file`。等待 `[files] sync=ok`，
再按 **Ctrl-]** 强制停止 VM，退出码为 130。SIGTERM 停止返回 143。
宿主把这两种情况都记作 `forced_stop sync=unconfirmed`。Xsh 的同步结果单独见客体输出。
Ctrl-C、Escape 和普通输入交给客体。宿主退出时恢复终端设置。

以后直接运行 `build/xew`，只重新构建时使用 `make xew`。
`make smoke_xew` 使用一次性实例执行固件、队列、交互、独立 SDK、命令与持久化验收，
日志写入 `build/xew_guest/checks_*/`。

## 在 macOS 终端直接运行 XOS 程序

先运行 `make xew`。新实例的工作盘在 `/xew` 下预装了两个普通 XOS 文件程序。
这些命令在 macOS 终端中运行。

```sh
build/xew ping
build/xew query
build/xew exec hello
build/xew exec demo "来自 macOS" ""
echo $?
```

`ping` 输出 `pong`。最后一条程序显示原样收到的两个参数，并返回 42。
默认按次启动，复用实例的磁盘和 EFI 变量。交互 Xsh 和命令服务各自独占实例。
用完交互会话后再对同一实例执行 macOS 命令。独立实例可以同时运行。

### 让多条命令复用同一台 VM

```sh
build/xew start
build/xew status
build/xew exec hello
build/xew exec demo "second command"
build/xew pause
build/xew resume
build/xew stop
build/xew last-exit
```

`start` 等待 XOS 答复 ping 才返回。之后的 `ping`、`query`、`exec`、`import` 和
`export` 自动复用这一代 VM。一次处理一条命令，并发请求返回 `busy`。
`status` 给出当前状态、generation、宿主 PID 和忙闲状态。脚本可将 generation
作为 `XEW_GENERATION` 传入下一条命令，过期编号会被拒绝。

`stop` 等待 Files 同步后再停止 VM。暂停时执行 `stop` 会先恢复。
`stop --force` 可以打断运行中的命令，此时同步状态为 `unconfirmed`。
客户端在执行中断开时服务也会停止该 VM。切换回交互模式前先执行 `build/xew stop`。

使用 `XEW_TRACE=1 build/xew serve` 可在前台运行命令服务并观察串口和 VM 事件，
在另一个终端执行命令和 `stop`。客户端加 `XEW_TRACE=1` 会显示实例和请求序号。
没有常驻服务时，`XEW_TRACE=1 build/xew exec hello` 在 stderr 显示完整启动过程。

### 编译、传入、执行、取回

```sh
tmp=$(mktemp -d)
python3 build/xew_guest/sdk/xos_cxx.py tests/fixtures/xew/command_probe.cpp -o "$tmp/probe.elf"
build/xew import "$tmp/probe.elf" probe
build/xew exec probe normal
build/xew export proof.txt "$tmp/proof.txt"
cat "$tmp/proof.txt"
```

可见 `XEW_CHILD_PASS` 和 `written by XOS`。以后进入 Xsh 也可以用
`cat /xew/proof.txt` 读回。已有实例保留自己的工作盘。若其中缺少上述示例程序，
可执行 `build/xew import build/xew_guest/user_demo.elf demo` 和
`build/xew import build/xew_guest/user_hello.elf hello`。

- `import <本地文件> <名称>` 通过客体 Files 替换或创建 `/xew/<名称>`，完成同步再返回。
  `export <名称> <本地新文件>` 只发布到新路径。两方向均允许空文件，最大 60 KiB。
- 名称使用 1–96 个 ASCII 字母、数字、点、下划线或短横线，首尾不能为点。
  FAT 名称大小写等价，`XOS*.TMP` 为恢复保留名。导入和执行仅按文件名查找。
  程序运行时持有自己的普通 Files 会话。
- `exec` 直接传入 UTF-8 参数。程序名计入最多 64 项，每项至多 255 字节。
  标准输入为 EOF，标准输出和错误分开缓存，程序结束时写回，合计最多 65504 字节。
  正常退出返回低八位，超出 0–255 时另报原始值。客体进程异常返回 126，
  装载失败返回 127，输出超限、恢复要求、30 秒运行超时和协议错误返回 125。
- 程序结束后等待 Files 同步，按次启动的 VM 还会在交付结果前同步停机。
  超时或信号强停记录 `sync=unconfirmed`。发现 xypm 事务标记时，先在交互模式完成恢复。

## 实例

默认目录为 `~/Library/Application Support/XEW/default`，其下保存 `machine.id`、
`efi.store` 和稀疏的 512 MiB FAT32 `work.img`。实例独立于可重建的
`build/xew_guest`。新实例目录必须尚不存在。现有目录缺少文件时会报错。
可用环境变量指定其他实例和系统目录。

```sh
XEW_INSTANCE="$HOME/xew-lab" build/xew
XEW_INSTANCE="$HOME/xew-lab" build/xew validate
XEW_SYSTEM="$PWD/build/xew_guest" build/xew
```

`last-exit` 读取最近一次受管 VM 的 `last_exit.json`。运行中返回 `busy`。
`vm_status` 是宿主 VM 生命周期的结果，程序自己的返回值由 `exec` 直接交给 shell。
若宿主进程意外消失，记录为 `incomplete`、`sync=unconfirmed`、`vm_status=unknown`。
显式四路径启动只使用传入的四个文件。

`validate` 检查现有文件和 VZ 配置。同一机器标识同时只能运行一个实例。
交互模式 stdout 传递客体字节，stderr 输出宿主事件。管道输入保留控制字节，
通过进程信号停止。独立路径模式仍可手动配置。

```text
xew init <efi_variables> <machine_id>
xew validate <efi_esp> <efi_variables> <machine_id> <work_disk>
xew run <efi_esp> <efi_variables> <machine_id> <work_disk>
```

`init` 只创建机器标识与 EFI 变量。工作盘可用
`python3 scripts/make_work_disk.py work_disk_xew.img --size-mib 512` 创建。
使用 `build/xew_guest/xos-uefi-esp.img` 作为只读 ESP。运行时工作盘由 VZ 持有。
调试单独的 Swift 宿主可运行 `sh scripts/build_xew_macos.sh`，脚本将签名后路径写到 stdout。

[接口契约](../../docs/contracts/apple_virtualization.md) ·
[控制台与持久化](../../docs/reports/xew_apple_vz/README.md) ·
[命令实测](../../docs/reports/xew_agent/README.md) ·
[常驻会话与用时](../../docs/reports/xew_resident/README.md)
