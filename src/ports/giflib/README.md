# GIFLIB 5.2.2

## 状态

`thirdparty.giflib` 提供三个文件工具。可以先用文本画出图标，再导出像素或查看调色板。

| 命令 | 用途 |
| --- | --- |
| `gifbuild` | 把文本和字符网格编成 GIF，或用 `-d` 转回文本 |
| `giftext` | 查看尺寸、图像记录和全局或局部调色板 |
| `gif2rgb` | 把 GIF 转成逐像素 RGB 数据，或按指定尺寸将原始 RGB 转成 GIF |

命令安装在 `/usr/bin`，上游手册放在 `/usr/share/man/man1`。
MIT 许可与署名随包放在 `/usr/share/licenses/thirdparty.giflib/`。
包摘要及验证情况见 [port.json](port.json)。

## 构建

[源锁](source_lock.json) 记录南京大学 Buildroot 镜像的 tar 包和 `COPYING`
摘要，两者与 [Buildroot 2025.02](https://github.com/buildroot/buildroot/blob/2025.02/package/giflib/giflib.hash)
相同。将 `cache` 设为源码缓存目录，`XOS_SDK` 指向与[本地 profile](../_local/profile.json)
匹配、含 `manifest.json` 和 `sysroot/` 的 glibc SDK 目录。下列命令在仓库根运行。

```sh
export XOS_SOURCE_ARCHIVE="$cache/giflib-5.2.2.tar.gz"
export XOS_OUT="$PWD/build/ports/giflib"
python3 src/ports/giflib/build.py
xpk="$XOS_OUT/thirdparty.giflib-5.2.2.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify --profile "$profile" "$xpk"
```

三个程序按上游 Makefile 的库和工具源码清单共用编译对象。静态链接后可各自执行。

## 安装与验证

使用同一 profile 的工作盘和新输出路径。

```sh
python3 scripts/xypm.py install "$xpk" --offline --profile "$profile" \
  --image "$input_image" --output-image "$output_image"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$output_image"
```

把以下文本存为客体的 `/icon.txt`，最后一行保留换行符。

```text
screen width 2
screen height 2
screen colors 4
screen background 0
screen map
  rgb 255 0 0 is R
  rgb 0 255 0 is G
  rgb 0 0 255 is B
  rgb 255 255 255 is W
end
image # 1
image bits 2 by 2
RG
BW
```

在 dash 执行下列命令，或在 xsh 为每行加 `exec-file ` 前缀。

```sh
/usr/bin/gifbuild -o /icon.gif /icon.txt
/usr/bin/giftext -c /icon.gif
/usr/bin/gifbuild -d /icon.gif
/usr/bin/gif2rgb -1 -o /icon.rgb /icon.gif
```

四步均应返回 0。`giftext` 应报告宽、高各为 2，颜色表依次为红、绿、蓝、白。
`gifbuild -d` 将字母替换为颜色编号，显示两行 `01` 和 `23`。
`icon.rgb` 应有 12 字节，十六进制内容为 `ff000000ff000000ffffffff`。
重复第一步应保留原图并返回 1。将仅含 `text` 和换行符的文件作为 GIF 输入，
三个命令的读取模式均应返回 1 并报告 `Failed to read from given file`。

## 已知限制

- [命令行补丁](patches/0001_file_output.patch) 为 `gifbuild` 文本输入模式增加
  `-o`，调用库自带的文件接口，省略选项时仍向标准输出写二进制 GIF。
  上游手册仅描述原生参数。`gif2rgb` 的 `-o` 用于导出 RGB，
  搭配 `-1` 写到一个文件，省略 `-1` 则按颜色分三个文件。
- 具名输出要求新路径。文件创建或写入失败时返回错误，失败时可能留下部分输出。
  文本示例和回读检查覆盖单帧索引色图像，RGB 输出不含透明通道或动画时序。
