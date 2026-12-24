# sbase 0.1 日历与表达式

## 状态

thirdparty.sbase-math 提供 cal、seq 和 expr。三条命令各有独立的静态 ELF 和上游手册。
[端口描述](port.json) 中记录包摘要和客体验证结果。

## 构建

与 [sbase_text](../sbase_text/README.md) 共用[源码归档](source_lock.json)。
将 XOS_SOURCE_ARCHIVE 指向 sbase-0.1.tar.gz，XOS_SDK 指向匹配[本地 profile](../_local/profile.json) 的 SDK。
在仓库根目录执行以下命令。

~~~sh
export XOS_OUT="$PWD/build/local_ports/sbase_math"
python3 src/ports/sbase_math/build.py
~~~

## 安装与验证

将 XOS_IMAGE 和 XOS_INSTALLED 分别设为现有工作盘和新盘的路径。

~~~sh
profile=src/ports/_local/profile.json
pkg="$XOS_OUT/thirdparty.sbase-math-0.1.xpk"
python3 scripts/xypm.py verify "$pkg" --profile "$profile"
python3 scripts/xypm.py install "$pkg" --offline --profile "$profile" --image "$XOS_IMAGE" --output-image "$XOS_INSTALLED"
python3 scripts/xypm.py verify-installed --profile "$profile" --image "$XOS_INSTALLED"
~~~

在 xsh 中执行下列命令，dash 省略 exec-file。结果依次为周一起始的闰年二月日历、
用逗号隔开的 2,5,8,11,14，以及 42。

~~~text
exec-file /usr/bin/cal -m 2 2024
exec-file /usr/bin/seq -s , 2 3 14
exec-file /usr/bin/expr 100 - 58
~~~

## 已知限制

- cal 采用上游的 1752 年 9 月历法切换。指定月份和年份即可独立于客体时钟查看日历。
- seq 使用浮点步长。[补丁](patches/0001_finite_progress.patch) 拒绝非有限值、不能前进的步长和 cal 的零列请求。
- expr 以进程状态 1 表示结果为零或空串，计算错误返回 2。操作数和运算符各自占一个参数。
