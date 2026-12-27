<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW · XOS Everywhere

在 Apple Silicon Mac 上解压整个目录，在终端进入本目录。运行时需要 macOS 的
Virtualization.framework。包内的 `xew` 使用本地 ad hoc 签名，首次运行自动创建实例。

## 直接运行 XOS 程序

```sh
./xew start
./xew query
./xew exec hello
./xew exec demo "来自 macOS" ""
echo $?
./xew stop
./xew last-exit
```

`hello` 输出 `hello from file`，`demo` 返回 42。常驻时可以用 `./xew status`、
`./xew pause` 和 `./xew resume`。一次处理一条命令。单独执行 `./xew exec hello`
也可按次启动并自动同步停机。

## 进入 Xsh

停止常驻服务后运行 `./xew`。在 `xsh>` 下输入以下命令。

```text
demo quiet
ps
exec demo hello world
sync
```

看到 `[files] sync=ok` 后按 Ctrl-] 强制停止，退出码为 130。
宿主将交互强停记为未确认同步。交互模式独占实例。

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
`XOS*.TMP` 留给文件服务。执行时 stdin 为 EOF，两路输出合计最多 65504 字节，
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
