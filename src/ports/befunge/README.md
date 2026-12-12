# Befunge-93 2.25

## 状态

`thirdparty.befunge` 安装参考解释器 `/usr/bin/bef`，以及两个可直接运行的
`.bf` 小程序。Befunge-93 把指令排在 80 列、25 行的平面内，指令指针从
左上角向右出发，遇到方向指令时转弯。
[端口登记](port.json)记录包摘要、验证状态和证据入口。

## 构建

[来源锁](source_lock.json)固定 [上游 rel_2_25](https://github.com/catseye/Befunge-93/tree/rel_2_25)
的标签归档、提交与 SHA-256。配方只编译 `src/bef.c`，保留完整上游
`LICENSE`，其中 `src` 一节适用 BSD-3-Clause。两个小程序写在
[本地配方](build.py)中，按 Apache-2.0 提供。
将 `XOS_SDK` 指向配套静态 glibc SDK 的构建根目录，在仓库根离线运行。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/befunge-2.25.tar.gz"
export XOS_OUT="$PWD/build/local_ports/befunge"
python3 src/ports/befunge/build.py
pkg="$XOS_OUT/thirdparty.befunge-2.25.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
```

[命令行补丁](patches/0001_cli_checks.patch)检查选项参数、路径长度、读写错误和
栈分配，文件打开失败由上游的成功退出改为向标准错误输出诊断并返回 1。
它还检查调试显示坐标和整数除法、取余边界。配方用 `-fwrapv` 指定
有符号加减乘的溢出行为。

## 安装与验证

用同一 profile 的工作盘离线安装，`XOS_IMAGE` 和 `XOS_NEXT_IMAGE` 分别指定
停机的输入盘和新输出盘。

```sh
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_NEXT_IMAGE"
```

启动新盘后，在 xsh 用 `exec-file` 调用。dash 可直接输入从 `/usr/bin/` 开始的部分。

```text
exec-file /usr/bin/bef -q /usr/share/befunge/hello.bf
exec-file /usr/bin/bef -q /usr/share/befunge/multiply.bf
exec-file /usr/bin/bef -q /missing.bf
```

第一条打印 `XOS!` 和换行。打开 `hello.bf` 就能看清程序的路线。

```text
>"!SOX"v
v  ,,,,<
>91+,@
```

第一行把四个字符压入栈。沿右侧的 `v` 向下，在 `<` 处向左，四个逗号依次
弹栈打印字符。再沿左侧的 `v` 向下，`>` 使程序向右走。最后 `91+` 得到
换行符的编码 10，`,` 打印换行，`@` 结束。

第二条运行 `67*.91+,@`，用 `*` 算出 6 × 7，用 `.` 打印 `42` 和一个空格，
然后换行。两个示例均返回 0。最后一条读取不存在的文件，诊断应含
`couldn't open`，返回 1。

## 已知限制

源码路径含自动补上的 `.bf` 最长为 127 字节。保留上游 `-q` 静默执行、
`-r` 文件输入、`-w` 文件输出和 `-s` 栈日志。关闭上游越界兼容模式 `-o`、
不确定输入模式 `-u` 和实验性 B97 指令 `-=`。在没有终止指令的程序上，
指令指针可沿平面边缘循环执行。
