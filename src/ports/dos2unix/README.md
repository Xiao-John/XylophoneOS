# dos2unix 7.5.8

## 状态

`thirdparty.dos2unix` 提供 `dos2unix` 和 `unix2dos`，可统计行尾并在 DOS、Unix、经典 Mac 三种换行方式之间转换。包的 SHA-256、验证状态和证据入口见 [port.json](port.json)。

## 构建

`XOS_SOURCE_ARCHIVE` 指向[上游源码归档](https://waterlander.net/dos2unix/files/dos2unix-7.5.8.tar.gz)，
SHA-256 及来源见[源码锁](source_lock.json)。将 `XOS_SDK` 指向匹配
[本地 glibc profile](../_local/profile.json) 的 SDK 根目录，然后在仓库根目录运行以下命令。

```sh
export XOS_OUT="$PWD/build/local_ports/dos2unix"
python3 src/ports/dos2unix/build.py
```

构建使用发布包的两个命令入口及公共源码，版本信息取自 `version.mk`。
[本地补丁](patches/0001_content_only.patch) 让新文件模式直接独占创建目标，并沿用上游的失败清理。
包内附 BSD 两条款许可 `COPYING.txt` 和两条命令共用的手册。

## 安装与验证

`XOS_IMAGE` 指向空白 FAT 工作盘或使用同一 profile 的盘，`XOS_INSTALLED` 指向新盘。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.dos2unix-7.5.8.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

在 xsh 中运行以下示例，dash 从 `/usr/bin/` 开始输入。

```text
exec-file /usr/bin/dos2unix -idu /usr/share/dos2unix/dos.txt
exec-file /usr/bin/dos2unix -n /usr/share/dos2unix/dos.txt /plain.txt
exec-file /usr/bin/unix2dos -n /plain.txt /back.txt
```

第一条给出 DOS 行尾 2 个、Unix 行尾 0 个。后两条把两行文字改成 LF，再还原为 CRLF，
成功均退出 0。用 `-c mac -O 文件名` 可直接查看以 CR 分行的文本。
[验收用例](guest_cases.py) 逐字节核对往返结果，并检查拒绝覆盖、缺失目标和跳过二进制后的清理。

## 已知限制

- 当前 SDK 的 `chmod`、`fchown` 和 `utime` 是占位实现。采用 `-n 输入 新路径` 或 `-O 输入`，
  原地转换、写入已有目标、`-k` 和 `-n` 缺少对应目标的操作退出 1。
- 本配置处理 ASCII、UTF-8 等字节文本，关闭 UTF-16 转码和消息本地化。
  上游默认跳过二进制文件，搭配 `--error-binary` 可令跳过时退出 1。
