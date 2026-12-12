# One True Awk 20250116

## 状态

`thirdparty.awk` 把 [One True Awk](https://github.com/onetrueawk/awk/tree/20250116)
安装为 `/usr/bin/awk`。附手册和一个含带引号逗号字段的销售清单示例。
[port.json](port.json) 记录 XPK 摘要和客体证据。

## 构建

从仓库根运行。将 `XOS_SDK` 指向和 [profile](../_local/profile.json) 匹配的
glibc 构建目录，将[锁定归档](source_lock.json)放进本地缓存。
复现本次包使用 GNU Bison 3.8.2，`cc` 编译只在宿主运行的上游 `maketab`。

```sh
export XOS_SOURCE_ARCHIVE="$PWD/.cache/xos_seed/local_ports/awk-20250116.tar.gz"
export XOS_OUT="$PWD/build/local_ports/one_true_awk"
python3 src/ports/one_true_awk/build.py
```

直接构建上游代码。Bison 对原始语法报告 44 项移入与归约冲突、85 项归约与归约冲突。
包内回执记录生成器版本，`/usr/share/licenses/thirdparty.awk/LICENSE` 保留授权原文。

## 安装与验证

`XOS_IMAGE` 指定原工作盘，`XOS_INSTALLED` 指定新的输出盘。

```sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.awk-20250116.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --profile "$profile" --offline \
  --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
```

在 xsh 输入下列命令。在 dash 里直接输入从 `/usr/bin/awk` 开始的部分。

```text
exec-file /usr/bin/awk --csv -f /usr/share/awk/total.awk /usr/share/awk/sales.csv
```

```text
mallets, pair: 24
stand: 18
2 items, total 42
```

[脚本](samples/total.awk) 首行跳过表头，对其余行的两列数字求积并累计。
`awk -f /missing.awk` 应报告打不开脚本并以 2 退出。

## 已知限制

此 glibc SDK 的 `system()` 仍是桩。使用脚本与数据文件参数，外部命令、
进程管道与信号处理超出这次验证范围。手册位于 `/usr/share/awk/awk.1`。
