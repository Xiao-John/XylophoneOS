# TinyScheme 1.42

## 状态

`thirdparty.tinyscheme` 安装命令行解释器 `/usr/bin/tinyscheme`、上游
`/usr/share/tinyscheme/init.scm` 和一个带参数的[阶乘示例](factorial.scm)。
[端口登记](port.json)记录包摘要、验证状态和证据入口。

## 构建

[来源锁](source_lock.json)固定 TinyScheme 1.42 的 SVN r120 快照。
本地归档由 [Debian 维护者保存的上游提交](https://github.com/barak/tinyscheme/tree/64c9ea481dba4537d0a53e3eec211af4f48247ed)
生成。逐项核对了 15 个 Git blob、目录树、提交和归档内容。52,688 字节的
归档与 [Debian 源包清单](https://packages.debian.org/source/trixie/tinyscheme)
中 `.orig.tar.xz` 的 MD5 一致。配方用锁中的 SHA-256 验证归档。

将 `XOS_SDK` 指向配套静态 glibc SDK 的构建根目录，在仓库根离线运行。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/tinyscheme_1.42.svn.2020.06.04.orig.tar.xz"
export XOS_OUT="$PWD/build/local_ports/tinyscheme"
python3 src/ports/tinyscheme/build.py
pkg="$XOS_OUT/thirdparty.tinyscheme-1.42.svn.2020.06.04.xpk"
profile=src/ports/_local/profile.json
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
```

如需从 Git 复核归档，将 `TINYSCHEME_GIT` 指向含该提交的本地仓库。
本次使用 Git 2.54.0 和 XZ Utils 5.8.4。

```sh
git -C "$TINYSCHEME_GIT" -c tar.umask=0002 archive --format=tar \
  --prefix=tinyscheme-1.42.svn.2020.06.04/ 64c9ea481dba4537d0a53e3eec211af4f48247ed \
  | xz --threads=1 -6 -c | shasum -a 256
```

解释器和初始化脚本遵循上游 `COPYING` 的 BSD-3-Clause 许可，示例按 Apache-2.0
提供。[命令行补丁](patches/0001_script_status.patch)检查 `-1` 与 `-c` 的操作数，
遇到文件或解释错误便停止，报告失败的读写，把解释器的负退出码映射为 1。

## 安装与验证

用同一 profile 的工作盘离线安装，`XOS_IMAGE` 和 `XOS_NEXT_IMAGE` 分别指定
停机的输入盘和新输出盘。

```sh
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" \
  --image "$XOS_IMAGE" --output-image "$XOS_NEXT_IMAGE"
```

启动新盘后，在 xsh 用 `exec-file` 调用。dash 可直接输入从 `/usr/bin/` 开始的部分。

```text
exec-file /usr/bin/tinyscheme -1 /usr/share/tinyscheme/factorial.scm 6
exec-file /usr/bin/tinyscheme -1 /usr/share/tinyscheme/factorial.scm 10
exec-file /usr/bin/tinyscheme -1 /usr/share/tinyscheme/factorial.scm 21
exec-file /usr/bin/tinyscheme -1 /missing.scm
exec-file /usr/bin/tinyscheme -1
```

`-1` 把脚本之后的参数放进 `*args*` 列表。示例读取第一个参数，逐层递归到
0，再逐层乘回来。前两次分别应打印 `factorial(6) = 720` 和
`factorial(10) = 3628800`，均返回 0。后三次依次报告
`expected an integer from 0 to 20`、`Could not open file /missing.scm` 和
`Missing argument after -1`，对应退出码 1、1 和 2。

宿主普通构建和 ASan/UBSan 构建均验证了 0 到 20 的阶乘、缺省参数、
`-c` 列表映射、参数顺序和异常分支。

## 已知限制

采用 `STANDALONE=1` 和 `USE_DL=0`，关闭动态扩展。示例默认计算 6 的阶乘，
取值上限 20 使结果落在该目标的有符号长整数范围内。
