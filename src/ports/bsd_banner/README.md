# BSD Banner 2.17

## 状态

`thirdparty.bsd-banner` 安装 `/usr/bin/banner`。它沿打印纸走纸方向逐个输出大号点阵字母。
在终端可用 `-w` 缩小宽度。将输出逆时针转动 90 度可以横向阅读。
[端口登记](port.json)记录包摘要、验证阶段和证据入口。

## 构建

[来源锁](source_lock.json)与其他 BSD 工具共用
[Debian 保存的 BSD Games 2.17 原始归档](https://deb.debian.org/debian/pool/main/b/bsdgames/)。
包内保留完整 `COPYING`、源文件的 BSD-3-Clause 声明和上游手册 `banner.6`。

将 `XOS_SDK` 指向配套静态 glibc SDK 构建根目录，`XOS_SOURCES` 指向归档目录，
从仓库根离线运行。

```sh
export XOS_SOURCE_ARCHIVE="$XOS_SOURCES/bsdgames_2.17.orig.tar.gz"
export XOS_OUT="$PWD/build/local_ports/packages/bsd_banner"
python3 src/ports/bsd_banner/build.py
pkg="$XOS_OUT/thirdparty.bsd-banner-2.17.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
```

[补丁](patches/0001_banner_limits.patch)检查宽度、消息长度、调试表末尾与输出错误，
保留标准输入末尾没有换行的字符。普通用户安装采用 `NO_SETGID`，省去 SDK 中
仅有桩实现的 `getgid` 和 `setregid`。

## 安装与验证

`XOS_IMAGE` 指向已停机的同 profile 输入盘，`XOS_NEXT_IMAGE` 指定新输出盘。

```sh
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_NEXT_IMAGE"
```

启动新盘，在 xsh 输入以下命令。dash 可省去 `exec-file`。

```text
exec-file /usr/bin/banner -w 16 XOS
exec-file /usr/bin/banner -w 28 O
exec-file /usr/bin/banner -w 0 XOS
exec-file /usr/bin/banner -w 16 _
```

前两条用井号画出文字和空心字母 O，返回 0。后两条分别报告宽度越界、字形缺失，
返回 1。宿主普通版和 ASan/UBSan 版分别在 1、16、28、64、80 和 132 列下
逐字节比对上游版本，84 个支持的字符输出一致。

## 已知限制

上游字形表覆盖英文字母、数字、空格和部分 ASCII 标点。宽度范围为 1 到 132，
默认 132，消息上限为 1023 字节。很窄的列宽会丢失笔画。
