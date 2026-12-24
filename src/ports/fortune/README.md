# BSD Fortune 2.17

## 状态

`thirdparty.fortune` 安装 `/usr/bin/fortune` 和 `/usr/bin/strfile`。
直接运行 `fortune` 随机抽一句，也可以搜索文字或给自己的短句集建索引。
[端口登记](port.json)记录包摘要、验证阶段和证据入口。

## 构建

[来源锁](source_lock.json)与其他 BSD 工具共用
[Debian 保存的 BSD Games 2.17 原始归档](https://deb.debian.org/debian/pool/main/b/bsdgames/)。
包内保留 `COPYING`、参与构建的源文件的 BSD-3-Clause 声明、`fortune.6` 和 `strfile.8`。
默认的[八条短文](fortune_cards.txt)为本端口自写，按 Apache-2.0 分发。

将 `XOS_SDK` 指向配套静态 glibc SDK 构建根目录，`XOS_SOURCES` 指向归档目录，
从仓库根离线运行。

```sh
export XOS_SOURCE_ARCHIVE="$XOS_SOURCES/bsdgames_2.17.orig.tar.gz"
export XOS_OUT="$PWD/build/local_ports/packages/fortune"
python3 src/ports/fortune/build.py
pkg="$XOS_OUT/thirdparty.fortune-2.17.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
```

[补丁](patches/0001_fortune_index.patch)使用编译器字节交换指令解码 BSD 索引，
普通用户安装采用 `NO_SETGID`。按长度抽取会先检查库中是否有合适的短文。
模式搜索处理最后一条记录，命中返回 0，未命中或文件错误返回 1，表达式无效返回 2。
`strfile` 检查输出路径，排序和洗牌前初始化条目计数。
构建配方用 Python 生成 `/usr/share/fortune/fortunes.dat`，使用与 `strfile` 相同的大端索引格式。

## 安装与验证

`XOS_IMAGE` 指向已停机的同 profile 输入盘，`XOS_NEXT_IMAGE` 指定新输出盘。

```sh
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_NEXT_IMAGE"
```

启动新盘，在 xsh 输入以下命令。dash 可省去 `exec-file`。

```text
exec-file /usr/bin/fortune
exec-file /usr/bin/fortune -l
exec-file /usr/bin/fortune -i -m BOOKSHELF
exec-file /usr/bin/fortune -m unmatchedword
exec-file /usr/bin/strfile /fortune_missing
```

前三条分别抽取一条短文、显示纸船故事、找到关于楼梯和鞋子的短句，返回 0。
后两条分别查无结果、缺少输入文件，返回 1。

自建短句集可在可写目录准备纯文本 `fortune_demo`，每两条之间放一个单独占行的 `%`。
换行使用 LF。假设文件位于 `/data`，运行下面两条命令。

```text
exec-file /usr/bin/strfile /data/fortune_demo
exec-file /usr/bin/fortune /data/fortune_demo
```

第一条在同目录生成 `fortune_demo.dat`，第二条从该短句集抽取一条。
[客体用例](guest_cases.py)包含两条短句的输入，检查建库、末条检索、长句缺失和完整的索引字节。

## 已知限制

SDK 的 `sleep` 只有占位实现，`fortune -w` 将提示不可用并返回 1。
默认语料为 ASCII 文本，长句指超过 160 字节的条目。更新文本后须重新运行 `strfile`。
