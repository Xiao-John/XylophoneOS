# sbase 0.1 UU 和 Base64 文件转换

## 状态

`thirdparty.sbase-armor` 提供 `/usr/bin/uuencode` 和 `/usr/bin/uudecode`。
可将二进制文件编码为可打印的 ASCII 附件，再还原为原始字节。
包的 SHA-256、验证状态和证据入口见 [port.json](port.json)。

## 构建

与 [sbase 文本工具](../sbase_text/README.md) 共用
[上游 0.1 归档](https://dl.suckless.org/sbase/sbase-0.1.tar.gz)。
`XOS_SOURCE_ARCHIVE` 指向该文件，SHA-256 见[源码锁](source_lock.json)。
`XOS_SDK` 指向匹配[本地 glibc profile](../_local/profile.json) 的 SDK 根目录。
从仓库根目录运行以下命令。

```sh
export XOS_OUT="$PWD/build/local_ports/sbase_armor"
python3 src/ports/sbase_armor/build.py
```

配方直接编译两个程序与上游的 `libutil` 源码。
[命令行和手册补丁](patches/0001_explicit_output.patch) 为编码器添加 `-o`，
让解码器默认使用标准输出，并检查短 UU 数据行、Base64 填充和结尾。
包内保留上游 MIT 许可、`arg.h` 声明和两份命令手册。

## 安装与验证

`XOS_IMAGE` 指向空白 FAT 工作盘或已使用相同 profile 的盘，`XOS_INSTALLED` 指向新盘。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.sbase-armor-0.1.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

下列 xsh 示例使用包内的 10 字节样本。dash 从每行的 `/usr/bin/` 开始输入。
`demo.bin` 是写入编码头的名称，`-o` 指定实际要新建的输出文件。

```text
exec-file /usr/bin/uuencode -m /usr/share/sbase_armor/sample.bin demo.bin
exec-file /usr/bin/uuencode -m -o /demo.b64 /usr/share/sbase_armor/sample.bin demo.bin
exec-file /usr/bin/uudecode -o /from_b64.bin /demo.b64
exec-file /usr/bin/uuencode -o /demo.uu /usr/share/sbase_armor/sample.bin demo.bin
exec-file /usr/bin/uudecode -o /from_uu.bin /demo.uu
```

第一条打印以 `begin-base64` 开头的附件，数据行为 `AP9YT1OABRcNCg==`，
结束行为 `====`。后四条命令成功时退出 0，两个解码文件均与样本逐字节一致，
SHA-256 为 `79bcbab098b6995d858cfe7ff3ef260ab2ff9cb94b5f25108723eddc5263662d`。
在同一个工作盘再次执行第三条命令会报告 `fopen /from_b64.bin:`，退出 1，保留已有文件。

[客体用例](guest_cases.py) 还用包含全部 256 种字节值的记录检查两种格式。
测试分别比对编码体、各自的解码文件，并检查编码头指定的路径始终不存在。
若 Base64 附件结尾只有三个等号，解码器会报告 `invalid uudecode footer` 并退出 1。

## 已知限制

- 两个命令默认写标准输出，`-o -` 也表示标准输出。指定文件路径时只新建文件。
  读取失败或格式错误发生在创建之后时，输出文件可能只含部分数据。
- `uuencode -m` 使用带文件头和结束行的 Base64 附件格式。`uudecode` 按文件头识别格式，
  也接受 `-m` 参数。输入须包含完整的文件头和结束行。
- 编码头中的路径和权限仅供记录。当前 SDK 的 `chmod` 限制见
  [PL-0020](../../../docs/ports_ledger.md)，解码文件沿用工作盘的新建文件权限。
