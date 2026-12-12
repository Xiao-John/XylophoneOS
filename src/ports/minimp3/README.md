# minimp3 文件解码器

## 状态

`thirdparty.minimp3` 提供 `/usr/bin/minimp3`。它可以检测 MP3，将文件解码为
16 位 WAV 或裸 PCM，也能把解码结果与参考 PCM 比较。程序只读写文件。
包摘要及验证情况见 [port.json](port.json)。

使用 [上游 601b520ca4cb](https://github.com/lieff/minimp3/tree/601b520ca4cb72937a11bfb8e257d27d0205d895)
的命令行程序 `minimp3_test.c`，版本号取该提交的 UTC 日期。CC0 1.0 原文随包安装到
`/usr/share/licenses/thirdparty.minimp3/LICENSE`。

## 构建

[源锁](source_lock.json) 记录上游提交、四个文件的路径、字节数和 SHA-256，
以及本地 USTAR 归档的摘要。归档仅含 `LICENSE`、`minimp3.h`、
`minimp3_ex.h` 和 `minimp3_test.c`。首次取源时从仓库根运行以下命令。

```sh
cache="$PWD/.cache/xos_seed/local_ports"
python3 src/ports/minimp3/pack_source.py "$cache" --download
```

已有该提交的文件时，可将 `--download` 换成 `--source "$source_dir"` 离线重建。
[归档工具](pack_source.py) 按源锁顺序校验并写入固定元数据的普通文件，
校验完整归档摘要后才保存。

将 `XOS_SDK` 指向含有 `manifest.json` 和 `sysroot/`、符合
[本地 profile](../_local/profile.json) 的 glibc SDK 构建目录。构建只使用本地文件。

```sh
export XOS_SOURCE_ARCHIVE="$cache/minimp3-601b520ca4cb.tar"
export XOS_OUT="$PWD/build/ports/minimp3"
python3 src/ports/minimp3/build.py
xpk="$XOS_OUT/thirdparty.minimp3-20261211.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify --profile "$profile" "$xpk"
```

使用上游标量解码路径，关闭浮点乘加收缩。命令行的 [文件输出补丁](patches/0001_file_output.patch)
将 `-` 作为跳过参考比较的明确标记，拒绝无音频样本的输入，解码成功后才创建新输出。
WAV 头使用已知样本总数一次写入，并检查写入和关闭结果。

## 安装与验证

从同一 profile 的工作盘安装到新输出路径。

```sh
python3 scripts/xypm.py install "$xpk" --offline --profile "$profile" \
  --image "$input_image" --output-image "$output_image"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$output_image"
```

测试可使用自己生成的 440 Hz 单声道纯音。在宿主临时目录运行以下命令，
将所得 `tone.mp3` 放到客体的 `/tone.mp3`。

```sh
python3 - <<'PY'
from pathlib import Path
import math
import struct

samples = [round(12000 * math.sin(2 * math.pi * 440 * n / 8000)) for n in range(1600)]
Path("tone.raw").write_bytes(struct.pack("<1600h", *samples))
PY
lame --silent --noreplaygain -t -r -s 8 --bitwidth 16 --signed --little-endian \
  -m m -b 16 tone.raw tone.mp3
```

在 dash 运行以下命令，xsh 为每行加 `exec-file ` 前缀。

```sh
/usr/bin/minimp3 -m 9 /tone.mp3
/usr/bin/minimp3 /tone.mp3 - /tone.wav
/usr/bin/minimp3 /tone.mp3 - /ref.pcm
/usr/bin/minimp3 /tone.mp3 /ref.pcm
```

四步应返回 0。第一步报告 `mp3/mpa file detected`。用上述方式生成的
720 字节 MP3 应解码出 `rate=8000 samples=2880`。WAV 为 5804 字节，
含 44 字节文件头和 5760 字节小端 PCM，后者与 `/ref.pcm` 一致。
最后的比较应输出 `max_diff=0`。取样本序号 1200 到 2599 的区间，
从非正数到正数的过零点应有约 77 个，对应 440 Hz。

重复第二步应返回 1，保留已有输出。将内容为 `text` 的文件保存为
`/bad.mp3`，执行 `/usr/bin/minimp3 /bad.mp3 - /invalid.wav` 应报告
`no audio samples` 并返回 1，不生成新文件。

## 已知限制

- 第一项输入后依次为参考 PCM 和输出路径。通常使用 `-` 跳过参考比较。
  扩展名为 `.wav` 的输出会带 WAV 头，其他扩展名生成裸 PCM。
- 默认解码模式会将输入和结果读入内存，适合短音频。输出上限由上游
  有符号 32 位 WAV 长度字段和客体可用堆共同约束。
- `-m 9` 是上游快速格式探测。命令还保留上游开发测试参数，
  本端口验证范围包括格式探测、默认文件解码及参考 PCM 比较。
