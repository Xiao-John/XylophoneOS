<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW · XOS Everywhere

在 Apple Silicon Mac 的终端里运行 AArch64 XOS。后端为 Apple Virtualization.framework，
使用 UEFI、Virtio 控制台和独立工作盘。

## macOS 安装包

从 [XOS 1.0.0](https://github.com/Xiao-John/XylophoneOS/releases/tag/v1.0.0)
取得 `XEW-1.0.0-arm64.pkg`，用 macOS 安装器安装。需要 macOS 13 或以上。
已有常驻实例时先运行 `xew stop`。使用 `xew --version` 确认内置的客体和构建号，
用 `xew` 进入 Xsh。安装版的入口在 `/usr/local/bin/xew`，下文的 `./xew` 可写作 `xew`。
系统文件在 `/usr/local/libexec/xew`，工作盘和变量存储按用户独立保存。

本地执行 `make package_xew_pkg` 得到安装器。构建后可使用
`python3 tests/xew_installer_smoke.py build/XEW-1.0.0-arm64.pkg` 解包到临时位置，
启动内置客体，检查命令执行、停机与冷读回。

## CPU 和内存

默认按宿主活动逻辑处理器数和物理内存的四分之一启动，内存向下取整到 64 MiB。
可用 `XEW_CPUS` 选择 1 至 16 核，`XEW_MEMORY_MIB` 选择 512 至 49152 MiB
之间的 64 MiB 整数倍。实际配置受 VZ 上限约束，内存还受宿主物理容量限制。
设置在启动时生效。无需为每条命令重设。

常驻实例空闲 5 秒后自动暂停，`status` 显示 `asleep`，下一条命令自动唤醒。
暂停前通过 Virtio balloon 借出空闲页，默认保留 512 MiB，唤醒时恢复工作容量和原代次。手动 `pause` 后用 `resume` 恢复。
接入或断开后仍有 Xsh 会话时保持运行。可用 `XEW_IDLE_SECONDS` 设置
1 至 86400 秒，设为 0 关闭自动暂停。如需自动释放整个实例，用
`XEW_IDLE_ACTION=stop XEW_IDLE_SECONDS=60 ./xew start`，空闲一分钟后同步停机。
下次 `exec` 从同一工作盘冷启动。需要继续常驻时，重新运行 `start`。

```sh
XEW_CPUS=8 XEW_MEMORY_MIB=4096 ./xew start
./xew exec hello
./xew stop
XEW_CPUS=1 XEW_MEMORY_MIB=512 ./xew run
```

### 在线调节内存

```sh
XEW_MEMORY_MIB=4096 XEW_IDLE_MEMORY_MIB=768 ./xew start
./xew memory
./xew memory 2048
./xew exec hello
./xew memory 4096
./xew stop
```

`memory` 查询最近确认的容量和借出页数，保持休眠状态。指定 MiB 时调整工作容量，
以 1 MiB 为单位，范围从 512 到启动上限。常驻实例空闲时以当前工作容量和
`XEW_IDLE_MEMORY_MIB` 中的较小值为目标。设为 0 可以仅暂停 CPU。
当空闲内存碎片较多时，实际容量可能高于目标，手动调节会返回 1 并显示实际值。
有活动命令或 Xsh 会话时不能调整。旧系统镜像缺少配套设备标记时显示 `balloon=off`。
`loan_pages` 以 4 KiB 页为单位。XOS 优先借出用户进程用过且现已全空的段。
macOS 可以先将这些页标为干净，继续保留驻留映射，按需回收。

### macOS 内存压力

默认 `XEW_MEMORY_PRESSURE=auto`。收到警告时，常驻实例连续空闲一秒后
尝试缩至 512 MiB 并暂停。严重压力下，空闲实例同步工作盘后停机，
释放该代虚拟机。下一条普通命令可以从原工作盘冷启动，重新常驻用 `./xew start`。
命令执行中、Xsh 会话仍在或手动暂停时暂缓处理。压力恢复正常会取消待执行的
压力动作，已休眠的实例在下一次工作请求时恢复工作容量。
`./xew memory` 的 `pressure` 为最近收到的级别，1 正常、2 警告、4 严重。

若希望严重压力下也保留代次，使用 `XEW_MEMORY_PRESSURE=balloon ./xew start`。
`off` 关闭压力监听。定时空闲策略独立设置，`XEW_IDLE_SECONDS=0` 仅关闭计时，
显式配置定时停机时仍按原定时处理普通警告。

XOS 可以并行调度多个进程，也可以把同一进程的多个就绪线程分配到不同核心。
常驻 `exec` 仍按请求顺序执行，在 Xsh 中可用 `spawn-file` 并发启动多个程序。
使用早期单核客体时请显式选择 1 核和 512 MiB。

## 使用独立包

取得 `xew_apple_silicon.zip` 后，解压整个目录并在终端进入 `xew_apple_silicon`。
直接运行只需要 Apple Silicon Mac 和 macOS 自带的 Virtualization.framework。
本地包使用 ad hoc 签名，尚未经过 Developer ID 签名和公证。

```sh
shasum -a 256 -c SHA256SUMS
./xew start
./xew exec hello
printf 'XOS Everywhere\n' | ./xew exec -i cat
./xew stop
./xew last-exit
```

`hello` 应输出 `hello from file`，停止记录应包含 `reason=agent_stop sync=confirmed`。
常驻时可用 `./xew attach` [接入同一台 VM](#接入常驻-xsh)。下文命令中的 `build/xew` 在包中对应 `./xew`，
`build/xew_guest` 对应 `./xew_guest`。包内 [使用说明](package_readme.md) 还包含编译示例。

可以整体移动解压目录。`xew` 按可执行文件位置查找相邻的 `xew_guest/`，
默认实例和工作盘保存在当前用户的 Application Support 目录。
首次启动会校验初始数据并创建 512 MiB 的稀疏工作盘。替换程序包后会继续使用已有实例。
在解压目录执行 `export PATH="$PWD:$PATH"`，之后本终端可从其他目录直接运行
`xew exec hello`。文件导入、导出中的相对路径以调用时的当前目录为准。

## 从源码构建

在仓库根目录准备 Python 3.11+、Swift 6、macOS SDK、codesign 和
[交叉工具链](../../docs/toolchain.md#xew-apple-silicon)。Swift 包的最低目标为 macOS 13，
实测系统为 macOS 27.3。运行以下命令。

```sh
make run_xew
```

首次构建会签名本地宿主程序，然后创建默认实例。已有常驻实例时会接入它的控制台。
新启动的独占实例出现 `xsh>` 后，试试这些命令。

```text
demo quiet
ps
exec demo hello world
exec-file hello.elf
ls
sync
```

`demo` 返回 42，`hello.elf` 输出 `hello from file`。独占模式下等待 `[files] sync=ok`，
再按 **Ctrl-]** 强制停止 VM，退出码为 130。SIGTERM 停止返回 143。
宿主把这两种情况都记作 `forced_stop sync=unconfirmed`。Xsh 的同步结果单独见客体输出。
Ctrl-C、Escape 和普通输入交给客体。宿主退出时恢复终端设置。

以后直接运行 `build/xew`，只重新构建时使用 `make xew`。
`make package_xew` 生成 `build/xew_apple_silicon.zip`。
`make smoke_xew` 使用临时实例执行固件、队列、交互、独立 SDK、命令与持久化验收，
并在源码树外解压、验签、编译新程序和重启读回。两批回执分别写入
`build/xew_guest/checks_*/` 和 `build/xew_guest/package_checks_*/`。

用 `python3 tests/xew_adaptive.py --output build/xew_adaptive_checks` 在独立临时实例中
验证同进程并行、内存映射、退出、空闲和自动停机。目标机可用 `--max-cpus` 和
`--memory` 指定额外测试的核数和内存 MiB，默认 16 核、4096 MiB。

## 在 macOS 终端直接运行 XOS 程序

先运行 `make xew`。新实例的工作盘在 `/xew` 下预装了 `hello`、`demo` 和 `cat`。
这些命令在 macOS 终端中运行。

```sh
build/xew ping
build/xew query
build/xew exec hello
build/xew exec demo "来自 macOS" ""
echo $?
```

`ping` 输出 `pong`。最后一条程序显示原样收到的两个参数，并返回 42。
默认按次启动，复用实例的磁盘和 EFI 变量。独立实例可以同时运行。
`build/xew run` 单独占用实例，恢复维护和直接连接管道时可使用这个入口。

### 通过标准输入传入数据

在 macOS 里用 `-i` 把管道或文件送给 XOS 程序。既可按次启动，也可复用常驻 VM。
示例 [cat.cpp](examples/cat.cpp) 是一个只读标准输入的普通 XOS 程序。沿用旧实例时，
可以执行 `build/xew import build/xew_guest/user_cat.elf cat` 补装。

```sh
printf '来自 macOS\n' | build/xew exec -i cat
tmp=$(mktemp -d)
printf 'XOS\000Everywhere\n' > "$tmp/in.bin"
build/xew exec -i cat < "$tmp/in.bin" > "$tmp/out.bin"
cmp "$tmp/in.bin" "$tmp/out.bin"
```

宿主先读到 EOF，再提交一次命令。输入允许任意字节，至多 61440 字节。
参数区为 4 字节 argc 加每个 UTF-8 参数和结尾的 NUL，程序名计入其中。
输入、参数区和 4 字节长度之和最多 65536 字节。超限时 CLI 返回 2 并报告这组参数的输入上限。
若程序提前关闭 stdin，XEW 仍收集它的输出和实际退出码。程序名为 `-i` 或 `--`
时用 `exec -- <名称>` 或 `exec -i -- <名称>`。实时交互见[常驻 Xsh](#接入常驻-xsh)。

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
执行命令的客户端在收到结果前断开时服务也会停止该 VM。终端可以单独断开和重连。

使用 `XEW_TRACE=1 build/xew serve` 可在前台运行命令服务并观察串口和 VM 事件，
在另一个终端执行命令和 `stop`。客户端加 `XEW_TRACE=1` 会显示实例和请求序号。
没有常驻服务时，`XEW_TRACE=1 build/xew exec hello` 在 stderr 显示完整启动过程。

### 接入常驻 Xsh

在 macOS 终端执行以下命令。

```sh
build/xew start
build/xew attach
```

进入 `xsh>` 后，可以用 `ps` 查看四个服务，用 `exec demo hello world` 运行程序。
按 **Ctrl-]** 只断开终端，退出码为 0。再次执行 `build/xew attach` 或直接执行
`build/xew`，会接回同一代 Xsh。输入到一半的命令、历史记录和编辑器缓冲都保留。
下面的例子在 Xsh 里新建文件。

```text
edit /xew/note.txt
来自 XOS 的一行
:wq
```

看到 `xsh>` 后按 Ctrl-]，回到 macOS 导出文件并同步停机。

```sh
tmp=$(mktemp -d)
build/xew export note.txt "$tmp/note.txt"
cat "$tmp/note.txt"
build/xew stop
```

`status` 显示 `activity=console` 时有一个终端接入，`activity=detached` 表示终端已离开，
客体仍保留交互现场。此时执行程序、交换文件或停机前，XEW 会请 Xsh 交还控制权。
编辑器或前台程序仍在运行、有后台子进程或尚未 `wait` 时，这些操作返回 `busy`。
重新接入即可继续操作。前台程序可用 Escape 取消，后台子进程用 `wait <pid>` 回收。
宿主强停会让已接入终端返回 125。独占交互模式的 Ctrl-] 行为见上文。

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
  默认标准输入为 EOF，`-i` 接入[有限输入](#通过标准输入传入数据)。
  标准输出和错误分开缓存，程序结束时写回，合计最多 65504 字节。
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
[常驻会话与用时](../../docs/reports/xew_resident/README.md) ·
[独立包与稀疏盘](../../docs/reports/xew_package/README.md) ·
[常驻终端接入](../../docs/reports/xew_console/README.md) ·
[标准输入与三路管道](../../docs/reports/xew_stdin/README.md) ·
[命令与终端延迟](../../docs/reports/xew_latency/README.md)
