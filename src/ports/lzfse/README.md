# LZFSE 1.0

## 状态

`thirdparty.lzfse` 提供 Apple 的 `/usr/bin/lzfse`，可压缩文件、还原原文和查看
输入输出大小。BSD-3-Clause 许可和署名随包放在
`/usr/share/licenses/thirdparty.lzfse/`。包摘要及验证情况见 [port.json](port.json)。

## 构建

[源锁](source_lock.json) 固定 [lzfse-1.0](https://github.com/lzfse/lzfse/releases/tag/lzfse-1.0)
标签归档、提交和 `LICENSE` 的摘要。
把归档存到 `$cache`，将 `XOS_SDK` 指向与[本地 profile](../_local/profile.json)
匹配且含 `manifest.json` 和 `sysroot/` 的 glibc SDK 目录。在仓库根执行以下命令。

```sh
export XOS_SOURCE_ARCHIVE="$cache/lzfse-1.0.tar.gz"
export XOS_OUT="$PWD/build/ports/lzfse"
python3 src/ports/lzfse/build.py
xpk="$XOS_OUT/thirdparty.lzfse-1.0.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify --profile "$profile" "$xpk"
```

## 安装与验证

使用匹配的工作盘和新输出路径。

```sh
python3 scripts/xypm.py install "$xpk" --offline --profile "$profile" \
  --image "$input_image" --output-image "$output_image"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$output_image"
```

在客体上准备一个名为 `/lf.dat` 的文件，在 dash 执行下列命令。
使用 xsh 时在每行前加 `exec-file `。

```sh
/usr/bin/lzfse -encode -v -i /lf.dat -o /lf.fse
/usr/bin/lzfse -decode -v -i /lf.fse -o /lf.out
```

两步均应返回 0。第一步的输入长度应与第二步的输出长度相同。
[回读测试](guest_cases.py) 使用 8,922 字节的二进制样例，检查压缩流的 SHA-256
和解压后的每个字节，也会验证空文件往返。重复第一步应保留原文件并返回 1。
用纯文本作为第二步输入时，应返回 1 并报告 `Invalid or truncated LZFSE stream`。

## 已知限制

- 上游工具将输入和输出整体放入内存，适用于可在内存中处理的文件。
  省略 `-i` 或 `-o` 时分别读取标准输入或写入标准输出。
- [命令行补丁](patches/0001_file_io.patch) 通过随包解码器的结束标记区分空流和
  解码错误，允许空文件往返，计时长度或耗时为零时省略速度。
  LZFSE 流本身没有文件校验和，解码成功不足以确认内容与原文件相同。
- `-o` 要求新文件名。写入失败可能保留部分内容。
