# bf 1.1.1

## 状态

`thirdparty.brainfuck` 安装 Chen QingYu 的 Brainfuck 解释器 `/usr/bin/bf`。
支持脚本文件、注释模式和显示当前内存单元。包内提供两份上游样例以及
[本地循环示例](xos.bf)。[端口登记](port.json)记录包摘要、验证阶段和证据入口。

## 构建

[来源锁](source_lock.json)固定[上游 v1.1.1](https://github.com/chen-qingyu/bf/tree/v1.1.1)
归档、归档记录的提交号与 SHA-256。解释器和上游示例使用 MIT 许可，
本地示例 `xos.bf` 按 Apache-2.0 提供。原始 `bf.c` 使用 CRLF，
[补丁](patches/0001_portable_io.patch)保留该行尾格式。

将 `XOS_SDK` 指向配套静态 glibc SDK 构建根目录，`XOS_SOURCES` 指向归档目录。

```sh
export XOS_SOURCE_ARCHIVE="$XOS_SOURCES/bf-1.1.1.tar.gz"
export XOS_OUT="$PWD/build/local_ports/packages/brainfuck"
python3 src/ports/brainfuck/build.py
pkg="$XOS_OUT/thirdparty.brainfuck-1.1.1.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
```

补丁用 C 标准库的 `fopen` 代替上游的 `fopen_s`，检查文件长度、短读和缺少的
文件参数。内存单元按无符号字节循环，扩容与调试窗口检查边界。注释模式下，
匹配循环括号时忽略注释，并处理文末没有换行的注释。

## 安装与验证

`XOS_IMAGE` 指向停机的同 profile 输入盘，`XOS_NEXT_IMAGE` 指定新输出盘。

```sh
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_NEXT_IMAGE"
```

启动新盘，在 xsh 输入以下命令。在 dash 可省去 `exec-file`。

```text
exec-file /usr/bin/bf /usr/share/brainfuck/hello.bf
exec-file /usr/bin/bf /usr/share/brainfuck/xos.bf
exec-file /usr/bin/bf -cd /usr/share/brainfuck/test.bf
exec-file /usr/bin/bf /missing.bf
```

前两条分别打印 `Hello World!` 和 `XOS`。第三条同时开启注释和调试，
应看到前三格的十六进制值 `01 02 03` 和指针标记 `^^`。三条都返回 0。
最后一条因输入文件缺失返回 1，诊断含 `Can't open file`。
[测试用例](guest_cases.py)另准备一个缺少右括号的程序，检查报错位置及退出码。
宿主普通版和 ASan/UBSan 版均通过六条命令测试及十一项额外的边界和输入测试。

## 已知限制

源程序使用可定位的普通文件。指针从最左端开始，只向右扩展内存。
本目录的 `.bf` 文件使用 `bf` 运行，Befunge-93 的同后缀文件使用 `bef`。
