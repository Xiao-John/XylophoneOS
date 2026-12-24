# 本地用户态移植包

共 43 个 XPK，提供 78 个命令。默认包目录为 build/local_ports/packages。每个端口子目录包含一个包和构建回执。
[首批记录](../../../docs/reports/local_ports_20261212/README.md) 与[后续验证](../../../docs/reports/local_ports_20261213/README.md) 分别保留前两轮的结果。第三轮详见[追加验收](../../../docs/reports/local_ports_20261214/README.md)，第四轮见[六包同盘验收](../../../docs/reports/local_ports_20261222/README.md)。
本地使用与既有安装器相同的 [glibc profile](profile.json)，目标为 xos-x86_64-glibc-four-ports-v1。

| Port | 版本 | /usr/bin 下的命令 | 验证范围 |
| --- | --- | --- | --- |
| [figlet](../figlet/README.md) | 2.2.5 | `figlet` | 客体安装与卸载、双 Shell |
| [qrencode](../qrencode/README.md) | 4.1.1 | `qrencode` | 客体安装与卸载、双 Shell |
| [md4c](../md4c/README.md) | 0.6.0 | `md2html` | 客体安装与卸载、双 Shell |
| [tree](../tree/README.md) | 2.3.2 | `tree` | 客体安装与卸载、双 Shell |
| [bzip2](../bzip2/README.md) | 1.0.8 | `bzip2` | 客体安装与卸载、双 Shell |
| [brotli](../brotli/README.md) | 1.2.1 | `brotli` | 客体安装与卸载、双 Shell |
| [one_true_awk](../one_true_awk/README.md) | 20250116 | `awk` | 客体安装与卸载、双 Shell |
| [duktape](../duktape/README.md) | 2.7.0 | `duk` | 客体安装与卸载、双 Shell |
| [sqlite](../sqlite/README.md) | 3.54.1 | `sqlite3` | 客体安装与卸载、双 Shell |
| [jpeg](../jpeg/README.md) | 10 | `cjpeg`、`djpeg`、`jpegtran` | 客体安装与卸载、双 Shell |
| [jp2a](../jp2a/README.md) | 1.0.9 | `jp2a` | 客体安装与卸载、双 Shell |
| [tinyxxd](../tinyxxd/README.md) | 1.3.17 | `tinyxxd` | 客体安装与卸载、双 Shell |
| [kudoku](../kudoku/README.md) | 20180628 | `kudoku` | 客体安装与卸载、双 Shell |
| [befunge](../befunge/README.md) | 2.25 | `bef` | 客体安装与卸载、双 Shell |
| [sbase_text](../sbase_text/README.md) | 0.1 | `grep`、`sort`、`uniq`、`cut`、`sed`、`rev` | 客体安装与卸载、双 Shell |
| [sbase_check](../sbase_check/README.md) | 0.1 | `cmp`、`comm`、`sha256sum`、`sha512sum` | 客体安装与卸载、双 Shell |
| [minimp3](../minimp3/README.md) | 20261211 | `minimp3` | 客体安装与卸载、双 Shell |
| [pikchr](../pikchr/README.md) | 1.0 | `pikchr` | 客体安装与卸载、双 Shell |
| [tinyscheme](../tinyscheme/README.md) | 1.42.svn.2020.06.04 | `tinyscheme` | 客体安装与卸载、双 Shell |
| [minizip](../minizip/README.md) | 1.3.2 | `minizip`、`miniunz` | 客体安装与卸载、双 Shell |
| [qoi](../qoi/README.md) | 20260927 | `qoiconv` | 客体安装与卸载、双 Shell |
| [sbase_layout](../sbase_layout/README.md) | 0.1 | `fold`、`expand`、`unexpand`、`nl` | 客体安装与卸载、双 Shell |
| [sbase_math](../sbase_math/README.md) | 0.1 | `cal`、`expr`、`seq` | 客体安装与卸载、双 Shell |
| [bsd_numbers](../bsd_numbers/README.md) | 2.17 | `factor`、`primes`、`number` | 客体安装与卸载、双 Shell |
| [sbase_tables](../sbase_tables/README.md) | 0.1 | `paste`、`join`、`tsort` | 客体安装与卸载、双 Shell |
| [sbase_bytes](../sbase_bytes/README.md) | 0.1 | `od`、`strings`、`cksum`、`split` | 客体安装与卸载、双 Shell |
| [bsd_games](../bsd_games/README.md) | 2.17 | `morse`、`ppt`、`bcd`、`pig` | 客体安装与卸载、双 Shell |
| [bsd_puzzles](../bsd_puzzles/README.md) | 2.17 | `pom`、`caesar` | 客体安装与卸载、双 Shell |
| [giflib](../giflib/README.md) | 5.2.2 | `gifbuild`、`giftext`、`gif2rgb` | 客体安装与卸载、双 Shell |
| [sbase_armor](../sbase_armor/README.md) | 0.1 | `uuencode`、`uudecode` | 客体安装与卸载、双 Shell |
| [brainfuck](../brainfuck/README.md) | 1.1.1 | `bf` | 客体安装与卸载、双 Shell |
| [mujs](../mujs/README.md) | 1.3.11 | `mujs`、`mujs-pp` | 客体安装与卸载、双 Shell |
| [pngcheck](../pngcheck/README.md) | 4.0.1 | `pngcheck` | 客体安装与卸载、双 Shell |
| [yajl](../yajl/README.md) | 2.1.0 | `json_verify`、`json_reformat` | 客体安装与卸载、双 Shell |
| [bsd_banner](../bsd_banner/README.md) | 2.17 | `banner` | 客体安装与卸载、双 Shell |
| [unifdef](../unifdef/README.md) | 2.12 | `unifdef` | 客体安装与卸载、双 Shell |
| [lzfse](../lzfse/README.md) | 1.0 | `lzfse` | 客体安装与卸载、双 Shell |
| [bsd_quiz](../bsd_quiz/README.md) | 2.17 | `quiz` | 客体安装与卸载、双 Shell |
| [clzip](../clzip/README.md) | 1.16 | `clzip` | 客体安装与卸载、双 Shell |
| [dos2unix](../dos2unix/README.md) | 7.5.8 | `dos2unix`、`unix2dos` | 客体安装与卸载、双 Shell |
| [fortune](../fortune/README.md) | 2.17 | `fortune`、`strfile` | 客体安装与卸载、双 Shell |
| [gifsicle](../gifsicle/README.md) | 1.99 | `gifsicle`、`gifdiff` | 客体安装与卸载、双 Shell |
| [par](../par/README.md) | 1.53.0 | `par` | 客体安装与卸载、双 Shell |

## 使用

在仓库根目录运行。将 PACKAGES 设为成品包的根目录，先核对包，再按需选取 port。安装命令通过现有 xypm 在离线工作盘副本上逐包操作。
输出路径应为新文件。已有盘用 --image 原盘路径 替换 --blank。省略名称时选择整组本地包。

~~~sh
python3 src/ports/_local/batch.py list
python3 src/ports/_local/batch.py verify --packages "$PACKAGES"
python3 src/ports/_local/batch.py install --packages "$PACKAGES" --blank --output-image build/notes.img sqlite one_true_awk
~~~

可在 xsh 中运行包内示例，在 dash 中省略 exec-file。

~~~text
exec-file /usr/bin/sqlite3 -batch -init /usr/share/sqlite/notes.sql /demo.db .quit
exec-file /usr/bin/awk --csv -f /usr/share/awk/total.awk /usr/share/awk/sales.csv
~~~

## 离线构建

XOS_SDK 指向已经匹配 profile 的 glibc 2.44 SDK 根目录，内含 manifest.json 和 sysroot。
使用 Python 3.12、Git、x86_64-elf GCC 16.2.0 和配套 binutils，awk 另需宿主 cc 和 GNU Bison 3.8.2。
源码归档目录默认为 .cache/xos_seed/local_ports。将 ARCHIVES 指向本地归档目录。源锁、命令用法及限制见各 port 的 README。
指定新的构建目录即可复现并核对摘要。

~~~sh
python3 src/ports/_local/batch.py build --archives "$ARCHIVES" --packages build/rebuilt_ports figlet duktape
~~~

本地检查和全仓 `scripts/ports.py check` 均读取随配方保存的 profile。
该文件绑定 glibc 2.44 SDK 的 manifest、SDK 树、工具链和链接输入；构建时仍须提供与其匹配的 SDK。
profile 的候选状态和历史客体证据分别记录，不由登记 ID 推导新的客体验收。

## 验收范围

前两轮 34 个包已通过[同盘离线安装与双 Shell 测试](../../../docs/reports/local_ports_20261213/README.md#同盘验证)，
安装后核对 481 个文件。上表的客体安装和卸载结果按组取得。每组在卸载后冷启动确认包记录和受管文件消失，用户文件保留。
逐包安装命令见各自的说明。JPEG 和 jp2a 组合复验时，先运行 JPEG 生成输入图像。
