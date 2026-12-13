# 用户态移植与复验 · 2026-12-13

累计 34 个本地 XPK，66 条命令，481 个受管文件，包合计 54,579,200 字节。
新增 14 个包、35 条命令。[端口索引](../../../src/ports/_local/README.md) 列出所有命令和使用说明。

- [同盘验证](combined.json) 记录全部 34 包共存时的命令、状态、输出文件与资源计数。
- 客体 xypm 的安装和卸载按组验证。首批 [8 个核心包](../local_ports_20261212/core.json) 沿用原记录。
  下面分别给出 18 个单包和 4 组双包的输入及完整日志。
- [独立构建](rebuild.json) 对照每个 XPK 和构建回执的摘要。

## 单包验证

采用原静态 glibc SDK 和既有系统 6b494fa976ac5b28。在单 vCPU、512 MiB、无网络的 QEMU TCG 中测试。
新增包由两个独立构建目录生成并逐字节比较 XPK 与回执。补验包使用[首批归档](../local_ports_20261212/README.md)中的原始 XPK。
下表中两个 Shell 的数字表示实际执行并核对退出状态与输出标记的命令数，文件数来自安装后独立读盘验证。

| 端口与记录 | 类型 | 命令 | xsh | dash | 文件 | 日志 |
| --- | --- | --- | ---: | ---: | ---: | --- |
| [minimp3](minimp3.json) | 补验 | `minimp3` | 8 | 8 | 10 | [原始串口](minimp3_serial.json.gz) |
| [pikchr](pikchr.json) | 补验 | `pikchr` | 5 | 5 | 12 | [原始串口](pikchr_serial.json.gz) |
| [tinyscheme](tinyscheme.json) | 补验 | `tinyscheme` | 6 | 6 | 12 | [原始串口](tinyscheme_serial.json.gz) |
| [minizip](minizip.json) | 补验 | `minizip`、`miniunz` | 6 | 6 | 15 | [原始串口](minizip_serial.json.gz) |
| [qoi](qoi.json) | 新增 | `qoiconv` | 6 | 6 | 12 | [原始串口](qoi_serial.json.gz) |
| [sbase_layout](sbase_layout.json) | 新增 | `fold`、`expand`、`unexpand`、`nl` | 9 | 9 | 21 | [原始串口](sbase_layout_serial.json.gz) |
| [sbase_math](sbase_math.json) | 新增 | `cal`、`expr`、`seq` | 12 | 12 | 16 | [原始串口](sbase_math_serial.json.gz) |
| [bsd_numbers](bsd_numbers.json) | 新增 | `factor`、`primes`、`number` | 6 | 6 | 16 | [原始串口](bsd_numbers_serial.json.gz) |
| [sbase_tables](sbase_tables.json) | 新增 | `paste`、`join`、`tsort` | 9 | 9 | 20 | [原始串口](sbase_tables_serial.json.gz) |
| [sbase_bytes](sbase_bytes.json) | 新增 | `od`、`strings`、`cksum`、`split` | 11 | 11 | 19 | [原始串口](sbase_bytes_serial.json.gz) |
| [bsd_games](bsd_games.json) | 新增 | `morse`、`ppt`、`bcd`、`pig` | 10 | 10 | 18 | [原始串口](bsd_games_serial.json.gz) |
| [bsd_puzzles](bsd_puzzles.json) | 新增 | `pom`、`caesar` | 6 | 6 | 14 | [原始串口](bsd_puzzles_serial.json.gz) |
| [giflib](giflib.json) | 新增 | `gifbuild`、`giftext`、`gif2rgb` | 8 | 8 | 16 | [原始串口](giflib_serial.json.gz) |
| [sbase_armor](sbase_armor.json) | 新增 | `uuencode`、`uudecode` | 10 | 10 | 15 | [原始串口](sbase_armor_serial.json.gz) |
| [brainfuck](brainfuck.json) | 新增 | `bf` | 6 | 6 | 14 | [原始串口](brainfuck_serial.json.gz) |
| [mujs](mujs.json) | 新增 | `mujs`、`mujs-pp` | 8 | 8 | 14 | [原始串口](mujs_serial.json.gz) |
| [pngcheck](pngcheck.json) | 新增 | `pngcheck` | 6 | 6 | 12 | [原始串口](pngcheck_serial.json.gz) |
| [yajl](yajl.json) | 新增 | `json_verify`、`json_reformat` | 12 | 12 | 12 | [原始串口](yajl_serial.json.gz) |

上表中每个模块使用独立的临时 FAT32 工作盘，顺次启动五次，执行客体 xypm 安装、xsh、dash、查询与卸载、重启复查。
每个阶段结束核对资源计数与工作盘上的包记录、文件摘要。最后检查卸载后保留用户文件和测试结果。
启动演示进程的故障发生在应用测试前。记录中的 guest_command 从客体根目录解析，xsh 加 exec-file，
dash 通过独立脚本逐项输出状态。构建回执保留打包时的原始状态，实测结果见 phases。
日志为 gzip 压缩的 JSON，键为阶段名，值为保留换行符的完整串口文本。

将 XOS_ISO 指向自带同目录 manifest.json 的安装镜像，XOS_XYPM 和 XOS_DASH 指向记录中对应的客体 ELF，
PACKAGES 指向含各端口子目录的本地包目录，PORT 取上表端口名。以新的输出目录复验单个端口。

~~~sh
python3 src/ports/_local/guest.py --image "$XOS_ISO" --xypm "$XOS_XYPM" --dash "$XOS_DASH" \
  --packages "$PACKAGES" --output "$NEW_DIR" "$PORT"
~~~

minimp3 的客体输入由宿主 LAME 生成。上表各端口的 guest_cases.py 提供命令、样本及文件检查。

## 独立构建

[完整对照表](rebuild.json) 覆盖 34 个包。每个包都核对 XPK 与外部 build_receipt.json 的完整字节。
[首批 5 项](../local_ports_20261212/rebuild.json) 沿用上轮字节比对结果，并重新核对当前归档。
另 15 个首批包以原 SDK 和源码分别构建，与首批成品比较。14 个新包各从锁定输入构建两次。
两份产物的 SHA-256 都记录在表内。以独立空目录复建时，每个包都应与表中两项摘要一致。

~~~sh
python3 src/ports/_local/batch.py build --archives "$ARCHIVES" --packages "$NEW_PACKAGES"
~~~

ARCHIVES 为全部锁定源码所在的目录，NEW_PACKAGES 为新的输出根目录，SDK 和宿主依赖见[端口说明](../../../src/ports/_local/README.md)。
命令还将检查 SDK 绑定和内嵌回执。编译器的链接诊断及复现见 [SDK 记录](sdk_notes.md)。

## 首批双包补验

复用首批归档中经离线装盘验证的原始 XPK。每行用独立工作盘，按列出的顺序在客体内完成两个包的安装、双 Shell 验证与卸载，
冷启动复查受管文件和包记录清空、用户文件保留。复现时将上文命令的最后一个端口名换为同一行的两个端口名，顺序保持一致。
其中 jp2a 使用同盘 cjpeg 刚生成的 JPEG，SQLite 在 dash 冷启动后重开 xsh 写入的数据库。

| 包与记录 | xsh | dash | 安装文件 | 日志 |
| --- | ---: | ---: | ---: | --- |
| [kudoku · befunge](pair_games.json) | 6 | 6 | 22 | [原始串口](pair_games_serial.json.gz) |
| [sbase_text · sbase_check](pair_lines.json) | 29 | 29 | 45 | [原始串口](pair_lines_serial.json.gz) |
| [jpeg · jp2a](pair_pictures.json) | 11 | 11 | 27 | [原始串口](pair_pictures_serial.json.gz) |
| [sqlite · tinyxxd](pair_records.json) | 8 | 9 | 23 | [原始串口](pair_records_serial.json.gz) |

## 同盘验证

宿主 xypm 在一块 512 MiB 空白 FAT32 工作盘的连续副本中逐个安装 34 个包。每次事务使用前次结果。
先独立核对包 ID、XPK 摘要、文件数与内容，再为测试导入同一套 xypm、dash 和用户文件。
在同盘上分别冷启动 xsh 与 dash，覆盖 66 个命令。xsh 执行 230 次，dash 执行 231 次。
多出的一项在 dash 下重开 xsh 生成的 SQLite 数据库，检查回滚结果和完整性。
每阶段对照退出码、输出标记、文件及测试前后的资源计数，结束后重新核验全部 481 个受管文件。
以 Shell 分别比较同盘记录与分组记录，命令、期望状态和输出标记逐条一致。两种 Shell 各核对 36 项文件内容摘要
和 12 项预期不存在的路径，同盘结果与分组结果全部相符。

[输入和结果](combined.json) · [xsh 和 dash 原始串口](combined_serial.json.gz)

在仓库根目录设置前述镜像、客体程序、包目录及新的结果目录。客体测试还使用宿主 brotli 和 lame。
以下命令会创建临时盘。34 包同盘测试的范围为离线安装和双 Shell 运行，客体卸载证据见分组记录。

~~~sh
python3 src/ports/_local/guest.py --phase offline --image "$XOS_ISO" \
  --xypm "$XOS_XYPM" --dash "$XOS_DASH" --packages "$PACKAGES" --output "$NEW_DIR" \
  $(python3 src/ports/_local/batch.py list | cut -d ' ' -f 1)
~~~
