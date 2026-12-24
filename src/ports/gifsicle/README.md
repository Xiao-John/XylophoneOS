# Gifsicle 1.99

## 状态

`thirdparty.gifsicle` 提供两个文件工具。用 `gifsicle` 拼接、缩放和优化 GIF，
再用 `gifdiff` 比较优化前后的画面与时序。命令安装到 `/usr/bin`，各自的手册
放到 `/usr/share/man/man1`。采用上游提供的 GPL-2.0-only 许可，
许可和署名随包放在 `/usr/share/licenses/thirdparty.gifsicle/`。
包摘要及验证情况见 [port.json](port.json)。

## 构建

[源锁](source_lock.json) 记录 LCDF 发布归档、`COPYING` 和 `README.md` 的摘要。
将 `cache` 设为归档目录，`XOS_SDK` 指向与[本地 profile](../_local/profile.json)
匹配且含 `manifest.json` 和 `sysroot/` 的 glibc SDK 目录。下列命令在仓库根运行。

```sh
export XOS_SOURCE_ARCHIVE="$cache/gifsicle-1.99.tar.gz"
export XOS_OUT="$PWD/build/ports/gifsicle"
python3 src/ports/gifsicle/build.py
xpk="$XOS_OUT/thirdparty.gifsicle-1.99.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify --profile "$profile" "$xpk"
```

配方根据目标编译器和 SDK 填写上游 `config.h.in`，按 `src/Makefile.am` 的
源码清单构建，两个命令复用参数解析和文件读取对象，各自静态链接。

## 安装与验证

使用匹配的工作盘和新输出路径。

```sh
python3 scripts/xypm.py install "$xpk" --offline --profile "$profile" \
  --image "$input_image" --output-image "$output_image"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$output_image"
```

准备两张同尺寸的单帧 GIF，分别存为 `/gs1.gif` 和 `/gs2.gif`，在客体 dash
执行以下命令。使用 xsh 时在每行前加 `exec-file `。

```sh
/usr/bin/gifsicle --delay=12 --loopcount=2 -o /gsloop.gif /gs1.gif /gs2.gif
/usr/bin/gifsicle --info /gsloop.gif
/usr/bin/gifsicle --optimize=2 -o /gsopt.gif /gsloop.gif
/usr/bin/gifdiff /gsloop.gif /gsopt.gif
/usr/bin/gifsicle --resize-method=sample --resize 4x4 -o /gs4.gif /gs1.gif
```

五步均应返回 0。`--info` 报告两帧、循环计数 2 和每帧 0.12 秒。
`gifdiff` 对相同画面静默返回 0，对像素差异返回 1，对错误文件格式返回 2。
[回读测试](guest_cases.py) 使用两张 2×2 小图，其中第二张交换第一行的红绿两色。
优化后第二帧仅保留 2×1 的变化区域。测试还检查放大图、动画控制块和错误输出。

## 已知限制

- 此配置采用单线程和标量计算，提供静态文件命令。X11 查看器 `gifview` 需图形环境。
- [命令行补丁](patches/0001_file_cli.patch) 关闭调用外部程序的
  `--transform-colormap`，其临时文件逻辑需要 SDK 缺少的 `umask` 和 `remove`。
  本地调色可用 `--change-color`、`--gray` 或 `--use-colormap`。
- `-o` 沿用上游覆盖语义，建议指定新路径。写入或关闭出错时报告失败，
  目标路径可能留有部分内容。
