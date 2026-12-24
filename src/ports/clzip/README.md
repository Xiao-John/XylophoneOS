# Clzip 1.16

## 状态

`thirdparty.clzip` 提供 `/usr/bin/clzip`，可压缩和解压 lzip 文件，列出成员与
压缩率，测试内容和校验和。上游手册安装到 `/usr/share/man/man1/clzip.1`，
GPL-2.0-or-later 许可随包放在 `/usr/share/licenses/thirdparty.clzip/`。
包摘要及验证情况见 [port.json](port.json)。

## 构建

[源锁](source_lock.json) 记录 Savannah 发布归档及 `COPYING` 的 SHA-256。
将 `cache` 设为归档目录，`XOS_SDK` 指向与[本地 profile](../_local/profile.json)
匹配且含 `manifest.json` 和 `sysroot/` 的 glibc SDK 目录。下列命令在仓库根运行。

```sh
export XOS_SOURCE_ARCHIVE="$cache/clzip-1.16.tar.gz"
export XOS_OUT="$PWD/build/ports/clzip"
python3 src/ports/clzip/build.py
xpk="$XOS_OUT/thirdparty.clzip-1.16.xpk"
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

在客体上准备一个名为 `/cz.dat` 的文件，在 dash 执行下列命令。
使用 xsh 时在每行前加 `exec-file `。

```sh
/usr/bin/clzip -0kv -o /cz.lz /cz.dat
/usr/bin/clzip -tv /cz.lz
/usr/bin/clzip -lv /cz.lz
/usr/bin/clzip -dkv -o /cz.out /cz.lz
```

四步均应返回 0，测试显示 `ok`，列表显示字典大小、成员数和文件大小，解压显示
`done`。`-0` 使用快速压缩器，`-k` 保留输入。`-o` 指定输出文件名。
[回读测试](guest_cases.py) 比对 3,440 字节原文及 99 字节的压缩文件，另将
CRC32 的最低位翻转，验证解压返回 2、报告 `CRC mismatch` 并删除失败的输出。
目标已存在时重复第一步应返回 1，并保留已有文件。

## 已知限制

- [命令行补丁](patches/0001_file_io.patch) 在 SDK 缺少属性写入时比较输出和输入的
  权限、属主和属组。若有差异，返回 1 并删除失败的输出。时间戳沿用新文件的值。
  失败清理使用 `unlink`，终止信号触发的清理不可用。
- 沿用原版选项语义。省略 `-k` 和 `-o` 的常规文件压缩或解压会在成功后删除输入，
  `-f` 允许覆盖已有目标。较高压缩等级需要更大的字典和更多可用内存。
