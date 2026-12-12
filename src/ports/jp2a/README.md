# jp2a 1.0.9

## 状态

`thirdparty.jp2a` 提供 `/usr/bin/jp2a`，可把本地 JPEG 转成终端字符画。
例如用 `jp2a --width=60 --border /photo.jpg` 预览照片，或用
`--output=/art.txt` 保存结果。IJG 10 解码器已经静态链接，程序可以单独安装。

This software is based in part on the work of the Independent JPEG Group.

包内的 `/usr/share/licenses/thirdparty.jp2a/` 包含上游 GPL v2 原文
`COPYING`、IJG 的 `jpeg/README` 和署名 `notice.txt`。包摘要及验证情况见
[port.json](port.json)。

## 构建

设置 `XOS_SDK` 指向与[本地 profile](../_local/profile.json) 匹配且含
`manifest.json` 和 `sysroot/` 的 glibc SDK 构建目录。按 [jp2a 源锁](source_lock.json)
和 [IJG 源锁](../jpeg/source_lock.json) 准备两份归档，从仓库根执行离线构建。

```sh
cache="$PWD/.cache/xos_seed/local_ports"
export XOS_SOURCE_ARCHIVE="$cache/jp2a_1.0.9.orig.tar.gz"
export XOS_JPEG_ARCHIVE="$cache/jpegsrc.v10.tar.gz"
export XOS_OUT="$PWD/build/ports/jp2a"
python3 src/ports/jp2a/build.py
xpk="$XOS_OUT/thirdparty.jp2a-1.0.9.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify --profile "$profile" "$xpk"
```

[上游 v1.0.9](https://github.com/Talinx/jp2a/tree/v1.0.9) 的标签归档与
[Debian 源包清单](https://mirrors.sjtug.sjtu.edu.cn/ubuntu/pool/universe/j/jp2a/jp2a_1.0.9-1.dsc)
记录的同名原始源码摘要一致。配方校验 IJG 源锁、两份归档和许可摘要，
选取 `makefile.ansi` 中的通用及解码单元。构建回执的 `input` 和
`jpeg_input` 分别记录这两份输入。

[局部补丁](patches/0001_ascii_output.patch) 校验 `--chars=` 后的实际字符长度，
让横边框跟随输出文件，切换图片时重置扫描行，并支持单行 JPEG 的缩放。

## 安装与验证

用相同 profile 的工作盘和新输出路径安装。

```sh
python3 scripts/xypm.py install "$xpk" --offline --profile "$profile" \
  --image "$input_image" --output-image "$output_image"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$output_image"
```

使用 [JPEG 示例](../jpeg/README.md#安装与验证) 中的 `/photo.jpg`，它由
32 × 16 的红蓝两色 PPM 以质量 95 编码得到。在 dash 运行以下命令，
或在 xsh 为每行加上 `exec-file ` 前缀。

```sh
/usr/bin/jp2a --size=16x4 --chars=0123456789 /photo.jpg
/usr/bin/jp2a --size=16x4 --chars=0123456789 --flipx --border --output=/art.txt /photo.jpg
```

两个命令均应返回 0。第一条在终端输出四行 `3333333322222222`，第二条将
水平翻转并加框的字符画写入 `/art.txt`。

```text
+----------------+
|2222222233333333|
|2222222233333333|
|2222222233333333|
|2222222233333333|
+----------------+
```

对内容为 `text` 的文件执行 `/usr/bin/jp2a --size=16x4 /bad.jpg` 应返回 1
并包含 `Not a JPEG file`。尺寸为 `--size=0x4` 时应返回 1 并包含
`Invalid width or height specified`。

## 已知限制

- 本版本接受 JPEG 文件或标准输入。选用上游关闭 curl 和终端尺寸检测的配置，
  默认宽 78 列，可用 `--width` 或 `--size` 显式设置。上游手册
  `/usr/share/man/man1/jp2a.1` 也介绍了需要这两项可选依赖的参数。
- 宿主使用 IJG 10 运行上游 51 个本地测试，41 个与参考输出逐字节一致。
  另 10 个 HTML 或 24 位色样本各有 1 至 3 个颜色数字不同。
  相同环境下未加补丁的 1.0.9 对这 10 项给出完全相同的结果。
