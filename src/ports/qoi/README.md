# qoiconv

## 状态

`thirdparty.qoi` 提供 `/usr/bin/qoiconv`，在 PNG 与 QOI 间转换图像，支持
8 位 RGB 和 RGBA 像素。版本号取 [QOI 源码](https://github.com/phoboslab/qoi/tree/ffb2d2cb74a1de60819b21b939f7209aa53e91c1)
提交的 UTC 日期。PNG 读写采用 [stb](https://github.com/nothings/stb/tree/21866938dc8288aec83f31bb02e655a0d3847cd7)
的 `stb_image.h` 和 `stb_image_write.h`，选用 MIT 条款。两份许可和署名装在
`/usr/share/licenses/thirdparty.qoi/`。包摘要及客体验证情况见 [port.json](port.json)。

## 构建

[源锁](source_lock.json) 固定 QOI、stb 的提交和 6 个文件的 URL、长度及摘要。
首次准备归档时，从仓库根运行以下命令，`cache` 指向本地源缓存目录。

```sh
python3 src/ports/qoi/pack_source.py "$cache" --download
```

已有源文件时，用 `--source "$source_dir"` 替换 `--download`。其中
`source_dir` 含 QOI 的 `LICENSE`、`qoi.h`、`qoiconv.c`，
子目录 `stb/` 含上述两个头文件和 stb 的 `LICENSE`。归档工具检查各文件后，
按固定顺序生成 USTAR 并校验整个文件。

将 `XOS_SDK` 指向匹配[本地 profile](../_local/profile.json) 的 glibc SDK
构建目录，其中应有 `manifest.json` 与 `sysroot/`。进行离线构建和校验。

```sh
export XOS_SOURCE_ARCHIVE="$cache/qoi-ffb2d2cb-stb-21866938.tar"
export XOS_OUT="$PWD/build/ports/qoi"
python3 src/ports/qoi/build.py
xpk="$XOS_OUT/thirdparty.qoi-20260927.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify --profile "$profile" "$xpk"
```

## 安装与验证

使用同一 profile 的工作盘和新输出路径。

```sh
python3 scripts/xypm.py install "$xpk" --offline --profile "$profile" \
  --image "$input_image" --output-image "$output_image"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$output_image"
```

下面是 2 × 2 的自制 RGBA 测试样本，四个像素依次为红、半透明绿、透明蓝和白。
将十六进制字节还原为客体文件 `/tiles.png`。

```text
89504e470d0a1a0a0000000d494844520000000200000002080600000072b60d24
0000001449444154789c63f8cfc0f01f081b18c0341000003fd708798f138a8a
0000000049454e44ae426082
```

在 dash 逐行执行，或在 xsh 为每行加 `exec-file ` 前缀。

```sh
/usr/bin/qoiconv /tiles.png /tiles.qoi
/usr/bin/qoiconv /tiles.qoi /round.png
/usr/bin/qoiconv /round.png /again.qoi
```

三个命令均应返回 0。两份 QOI 应逐字节相同，都是 38 字节，内容如下。

```text
716f6966000000020000000204005aff00ff0080ff0000ff00ffffffffff0000000000000001
```

重复第一步会保留已有输出并返回 1。用普通文本作输入时，`.png` 应报告
`Couldn't read header`，`.qoi` 应报告 `Couldn't load/decode`，均返回 1。

## 已知限制

- 使用小写文件扩展名。[文件补丁](patches/0001_file_io.patch) 检查短文件名，
  在读取失败时初始化图片描述，独占创建输出并检查写入和关闭错误。
- 解码和编码期间整张图像驻留内存。转换以 8 位通道进行，PNG 的附加元数据和
  原始压缩字节不会保留。上游解码器可能容忍部分损坏的图片，完整性检查可用
  [pngcheck](../pngcheck/README.md)。
