# PNGcheck 4.0.1

## 状态

`thirdparty.pngcheck` 提供 `/usr/bin/pngcheck`，用于查看 PNG 属性、
检查数据块的 CRC，并解压图像数据以验证压缩流。上游手册安装到
`/usr/share/man/man1/pngcheck.1`。包摘要和验证范围见 [port.json](port.json)。

使用 [PNGcheck 4.0.1](https://github.com/pnggroup/pngcheck/tree/v4.0.1)
和 [zlib 1.3.2](https://github.com/madler/zlib/tree/da607da739fa6047df13e66a2af6b8bec7c2a498)。
两份许可均放在包内的 `/usr/share/licenses/thirdparty.pngcheck/` 下。

## 构建

按 [PNGcheck 源锁](source_lock.json) 和 [MiniZip 源锁](../minizip/source_lock.json)
准备两个归档。可按 [MiniZip 说明](../minizip/README.md#构建) 获取 zlib 源码子集。
`cache` 指向本地归档目录，`XOS_SDK` 指向与[本地 profile](../_local/profile.json)
匹配、含 `manifest.json` 和 `sysroot/` 的 glibc SDK 目录。从仓库根离线构建。

```sh
export XOS_SOURCE_ARCHIVE="$cache/pngcheck-4.0.1.tar.gz"
export XOS_ZLIB_ARCHIVE="$cache/zlib-1.3.2-minizip.tar"
export XOS_OUT="$PWD/build/ports/pngcheck"
python3 src/ports/pngcheck/build.py
xpk="$XOS_OUT/thirdparty.pngcheck-4.0.1.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify --profile "$profile" "$xpk"
```

默认在 PNGcheck 归档所在目录查找 `zlib-1.3.2-minizip.tar`。配方校验
MiniZip 源锁和两份归档，静态链接 zlib 解压及校验单元，运行时无需安装
MiniZip。编译时显式包含 SDK 的 `unistd.h` 声明 `isatty`，原版源码的
包含条件依赖编译器预定义的 `unix` 宏。

## 安装与验证

使用同一 profile 的工作盘和新输出路径。

```sh
python3 scripts/xypm.py install "$xpk" --offline --profile "$profile" \
  --image "$input_image" --output-image "$output_image"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$output_image"
```

把 [QOI 示例](../qoi/README.md#安装与验证) 中的 77 字节 PNG 保存为
`/pixel.png`。以下命令直接在 dash 中运行，xsh 为每行加 `exec-file ` 前缀。

```sh
/usr/bin/pngcheck /pixel.png
/usr/bin/pngcheck -vv /pixel.png
```

两步应返回 0。首条输出包含 `2x2, 32-bit RGB+alpha`。详细模式列出
`IHDR`、`IDAT` 和 `IEND`，两个像素行的过滤器均为 0。
[客体用例](guest_cases.py) 还构造了三份坏输入。

| 输入 | 预期诊断 | 退出码 |
| --- | --- | --- |
| `crc.png` | `CRC error in chunk IDAT` | 2 |
| `stream.png` | `zlib: inflate error = -3` | 2 |
| `short.png` | `cannot read PNG or MNG signature` | 2 |

其中 `stream.png` 修改了 zlib 流的最后一个字节，再重算整个 IDAT 块的
CRC，以验证解压路径能单独检出错误。

## 已知限制

验证范围为独立 PNG 文件及其结构、压缩流和错误诊断。上游另有 MNG、JNG
和从其他文件中提取图像的选项，这些用法仍待客体验证。
