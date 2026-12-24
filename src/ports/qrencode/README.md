# qrencode 4.1.1

## 状态

`thirdparty.qrencode` 在 `/usr/bin/qrencode` 提供离线二维码生成器。
直接运行 `/usr/bin/qrencode XOS` 可在终端看到 ASCII 二维码，用
`-t SVG -o /qr.svg` 可将同一内容保存为矢量图。[端口登记](port.json)
记录包摘要、验证状态和证据入口。

## 构建

[来源锁](source_lock.json)固定了 [libqrencode 上游标签](https://github.com/fukuchi/libqrencode/tree/v4.1.1)
的 GitHub 归档及本地核对的 SHA-256。准备好归档并将 `XOS_SDK` 指向包含
`manifest.json` 和 `sysroot/` 的配套静态 glibc SDK，在仓库根离线执行。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/libqrencode-4.1.1.tar.gz"
export XOS_OUT="$PWD/build/local_ports/qrencode"
python3 src/ports/qrencode/build.py
pkg="$XOS_OUT/thirdparty.qrencode-4.1.1.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
```

配方按上游 CMake 文件的源码清单静态链接 CLI 和编码库，使用单线程、
关闭 PNG 的配置。上游此配置在指定 PNG 文件时会打印诊断后返回 0。
[端口补丁](patches/0001_text_output.patch)将默认输出设为 ASCII，更新短、长帮助，
并在读取输入前拒绝 PNG 与 PNG32。编码和纠错算法沿用上游实现。
包内 `usr/share/licenses/thirdparty.qrencode/` 保留 LGPL-2.1-or-later
原始声明、修改说明、`COPYING` 和 SDK 许可材料。

## 安装与验证

用同一 profile 的工作盘离线安装，`XOS_IMAGE` 和 `XOS_NEXT_IMAGE` 分别指定
停机的输入盘和新输出盘。

```sh
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_NEXT_IMAGE"
```

启动新盘后，在 xsh 用 `exec-file` 调用。dash 可直接输入从 `/usr/bin/` 开始的部分。

```text
exec-file /usr/bin/qrencode XOS
exec-file /usr/bin/qrencode -t SVG --svg-path --rle -o /qr.svg XOS
exec-file /usr/bin/qrencode -t ASCII -l Z XOS
exec-file /usr/bin/qrencode -t PNG -o /qr.png XOS
```

第一条默认保留四模块白边。第二条生成含 `viewBox="0 0 29 29"` 的 SVG，
同输入上游宿主对照为 1,270 字节。后两条预期分别报告无效纠错等级和
PNG 已禁用，均返回 1。

## 已知限制

此构建将 libqrencode 直接链接到命令行程序。图像输出可选 SVG、EPS 或
XPM。扩展名不会自动选择格式，保存矢量图需要指定 `-t SVG`。
ANSI 颜色和 UTF-8 块字符的展示效果取决于终端。
