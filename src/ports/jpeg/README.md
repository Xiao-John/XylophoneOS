# IJG JPEG 10

## 状态

`thirdparty.jpeg` 提供三个可独立执行的静态程序。

| 命令 | 用途 |
| --- | --- |
| `/usr/bin/cjpeg` | 从 PPM、PGM、BMP 等格式编码 JPEG |
| `/usr/bin/djpeg` | 解码 JPEG，可指定 PPM 等输出格式 |
| `/usr/bin/jpegtran` | 直接变换 JPEG 系数，支持旋转、翻转和转为渐进式编码 |

This software is based in part on the work of the Independent JPEG Group.

采用 [IJG release 10](https://www.ijg.org/) 原始源码。包内保留
`/usr/share/licenses/thirdparty.jpeg/README` 和 `notice.txt`，后者包含
PPM、GIF 和调色板源文件中的 PBMPLUS 声明。上游命令说明在
`/usr/share/jpeg/usage.txt`。包摘要、当前验证状态和证据路径见 [port.json](port.json)。

## 构建

从仓库根运行。预先将 `XOS_SDK` 设为与 [profile](../_local/profile.json)
匹配的 glibc SDK 构建目录，其中包含 `manifest.json` 和 `sysroot/`。
把 [源锁](source_lock.json) 指定的归档放入本地缓存后执行离线配方。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/jpegsrc.v10.tar.gz"
export XOS_OUT="$PWD/build/ports/jpeg"
python3 src/ports/jpeg/build.py
xpk="$XOS_OUT/thirdparty.jpeg-10.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify --profile "$profile" "$xpk"
```

配方将上游 ANSI 配置 `jconfig.txt` 原样复制到解包目录的 `jconfig.h`，
选择 `jmemnobs.c` 内存管理器。三个命令共用一次编译的库对象，构建回执
写入 `$XOS_OUT/build_receipt.json`。

## 安装与验证

使用同一 profile 的工作盘和新的输出路径。

```sh
python3 scripts/xypm.py install "$xpk" --offline --profile "$profile" \
  --image "$input_image" --output-image "$output_image"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$output_image"
```

用 32 × 16 的二进制 PPM 作为 `/photo.ppm`，左半红、右半蓝，每色各占
16 列。可在宿主使用下列 Python 表达式构造输入字节。

```python
b"P6\n32 16\n255\n" + (bytes([200, 40, 30]) * 16 + bytes([20, 60, 220]) * 16) * 16
```

在 dash 执行下列命令，或在 xsh 为每行加 `exec-file ` 前缀。

```sh
/usr/bin/cjpeg -quality 95 -outfile /photo.jpg /photo.ppm
/usr/bin/djpeg -ppm -outfile /round.ppm /photo.jpg
/usr/bin/jpegtran -rotate 90 -outfile /turn.jpg /photo.jpg
/usr/bin/djpeg -ppm -outfile /turn.ppm /turn.jpg
```

四步应返回 0。`round.ppm` 保持 32 × 16，顺时针旋转后的 `turn.ppm`
为 16 × 32，上半红、下半蓝。两张图尺寸和色块中心颜色可单独回读。
若将普通文本 `text` 作为 `/bad.jpg`，执行
`/usr/bin/djpeg -outfile /err.ppm /bad.jpg` 应报告 `Not a JPEG file` 并退出 1。

## 已知限制

- IJG 主站下载握手超时。本次从南京大学 Buildroot 镜像获取，归档和
  `README` 的 SHA-256 与 [Buildroot 哈希表](https://github.com/buildroot/buildroot/blob/master/package/libjpeg/libjpeg.hash)
  一致，归档也与 [Homebrew 配方](https://github.com/Homebrew/homebrew-core/blob/HEAD/Formula/j/jpeg.rb) 一致。
- 处理时使用进程内存，大图可受可用堆约束。JPEG 编码有损，比较颜色需留量化误差。
  旋转非整块尺寸的图像时，边缘处理规则见上游 `usage.txt`。
- 命令直接写入指定输出，输入格式错误时可能留下空输出。上游手册还介绍
  `rdjpgcom` 和 `wrjpgcom`，本包只包含上表三个命令。
