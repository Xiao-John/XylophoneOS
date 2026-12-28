<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW · XOS Everywhere

在 Apple Silicon Mac 上解压整个目录，在终端进入本目录。运行时需要 macOS 的
Virtualization.framework。包内的 `xew` 使用本地 ad hoc 签名，首次运行自动创建实例。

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

## 直接运行 XOS 程序

```sh
./xew start
./xew query
./xew exec hello
printf '来自 macOS 的输入\n' | ./xew exec -i cat
./xew exec demo "来自 macOS" ""
echo $?
./xew stop
./xew last-exit
```

`hello` 输出 `hello from file`，`demo` 返回 42。常驻时可以用 `./xew status`、
`./xew pause` 和 `./xew resume`。一次处理一条命令。单独执行 `./xew exec hello`
也可按次启动并自动同步停机。

## 把管道接到 XOS 程序

新工作盘里的 `cat` 是用包内 SDK 构建的标准输入示例，原样复制字节。
如果沿用旧实例，可用 `./xew import xew_guest/user_cat.elf cat` 安装它。
以下示例把含零字节的数据交给客体，再由 macOS 比较两份文件。

```sh
tmp=$(mktemp -d)
printf 'XOS\000Everywhere\n' > "$tmp/in.bin"
./xew exec -i cat < "$tmp/in.bin" > "$tmp/out.bin"
cmp "$tmp/in.bin" "$tmp/out.bin"
```

`exec -i` 先从宿主读取到 EOF，再运行程序。输入最多 60 KiB，参数区和输入合计
须装入一帧。省略 `-i` 时程序直接读到 EOF。程序名若为 `-i` 或 `--`，请在名称前写 `--`。
在终端实时交互可使用 `./xew attach`。

## 进入 Xsh

运行 `./xew start` 后，用 `./xew attach` 或直接用 `./xew` 接入同一台 VM。
在 `xsh>` 下试试以下命令。

```text
ps
exec demo hello world
ls /xew
sync
```

按 Ctrl-] 回到 macOS，VM 会保留当前输入、命令历史和编辑器。可以再次接入，
也可在 Xsh 回到提示符后断开并执行 `./xew exec hello`。完成后用 `./xew stop`
同步停机。一次只接入一个终端。若看到 `busy`，请重新接入，完成当前命令或保存
并退出编辑器，用 `wait <pid>` 回收后台子进程，再按 Ctrl-]。

没有常驻 VM 时，直接运行 `./xew` 会启动独占交互会话，`./xew run` 也使用这种模式。
此时先运行 `sync`，看到 `[files] sync=ok` 后按 Ctrl-] 强制停止，退出码为 130。
宿主将独占交互强停记为未确认同步。

## 交换文件

```sh
tmp=$(mktemp -d)
printf 'hello from the Mac\n' > "$tmp/in.txt"
./xew import "$tmp/in.txt" note.txt
./xew export note.txt "$tmp/out.txt"
cmp "$tmp/in.txt" "$tmp/out.txt"
```

导入会替换客体 `/xew` 下指定的文件。导出目标必须是新文件。文件最大 60 KiB，
名称限 1–96 个 ASCII 字母、数字、短横线、下划线和点，首尾不能为点，
`XOS*.TMP` 留给文件服务。执行时标准输出和错误合计最多 65504 字节，
程序运行期限 30 秒。

## 编译示例

仅编译需要 Python 3.11+、支持 AArch64 的 Clang 和 LLD。

```sh
tmp=$(mktemp -d)
python3 xew_guest/sdk/xos_cxx.py examples/command_probe.cpp -o "$tmp/probe.elf"
./xew import "$tmp/probe.elf" probe
./xew exec probe normal
./xew export proof.txt "$tmp/proof.txt"
cat "$tmp/proof.txt"
```

默认实例在 `~/Library/Application Support/XEW/default`，可在第一次运行前
用 `export XEW_INSTANCE="$HOME/xew-lab"` 指向一个新的目录。已有实例沿用原工作盘。
补装示例可用 `./xew import xew_guest/user_hello.elf hello` 和
`./xew import xew_guest/user_demo.elf demo`。包内 `SHA256SUMS` 可用
`shasum -a 256 -c SHA256SUMS` 检查。许可与归属见 `LICENSE`、`NOTICE` 和 `licenses/`。
