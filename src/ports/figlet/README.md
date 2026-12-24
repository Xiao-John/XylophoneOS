# FIGlet 2.2.5

## 状态

`thirdparty.figlet` 把一行文字排成终端横幅。默认字体是 Standard，可用
`-f slant` 切换成斜体，或用 `-f digital` 给每个字符加框。举例运行
`/usr/bin/figlet -f digital XOS` 可得到三行文本。

```text
+-+-+-+
|X|O|S|
+-+-+-+
```

安装内容包括 `/usr/bin/figlet` 和 `/usr/share/figlet/` 下三份原始字体。
[端口登记](port.json)记录包摘要、验证状态和证据入口。

## 构建

[来源锁](source_lock.json)固定了 [FIGlet 上游标签](https://github.com/cmatsuoka/figlet/tree/2.2.5)
的 GitHub 归档及本地核对的 SHA-256。准备好归档和与
`src/ports/_local/profile.json` 匹配的静态 glibc SDK 后，在仓库根运行。
`XOS_SDK` 指向包含 `manifest.json` 和 `sysroot/` 的目录。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/figlet-2.2.5.tar.gz"
export XOS_OUT="$PWD/build/local_ports/figlet"
python3 src/ports/figlet/build.py
pkg="$XOS_OUT/thirdparty.figlet-2.2.5.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
```

配方以 GNU C11 直接编译上游 C 文件，用 `-include unistd.h` 引入
`getopt` 声明，指定默认字体目录及字体名。上游源文件和字体按原样使用。
`figlet.c` 开头的 BSD-3-Clause 声明覆盖随附字体，字体文件中保留作者和
修改条款。包内 `usr/share/licenses/thirdparty.figlet/` 包含 `LICENSE`、
解压组件的 HPND 型原始许可、作者声明及 SDK 许可文本。

## 安装与验证

用同一 profile 的工作盘离线安装，`XOS_IMAGE` 和 `XOS_NEXT_IMAGE` 分别指定
停机的输入盘和新输出盘。

```sh
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_NEXT_IMAGE"
```

启动新盘后，在 xsh 用 `exec-file` 调用。dash 可直接输入从 `/usr/bin/` 开始的部分。

```text
exec-file /usr/bin/figlet XOS
exec-file /usr/bin/figlet -f digital XOS
exec-file /usr/bin/figlet -f slant -w 40 Hello
exec-file /usr/bin/figlet -f nonexistent XOS
```

前三条分别输出默认、方框和斜体横幅。最后一条预期报告
`Unable to open font file` 并返回 1。

## 已知限制

- 本包使用 FLF 字体。可选的 TOIlet TLF 读取器在 `utf8.c:20` 引入
  `arpa/inet.h`，此 SDK 缺少该头文件，因此关闭上游 `TLF_FONTS` 开关。
- 默认行宽 80，使用 `-w` 指定宽度。自动探测宽度所用的 `-t` 在此配置下禁用。
- 大型压缩字体的临时文件接口有链接期提示，随包字体均为未压缩 FLF。
  字符覆盖由所选字体决定。
