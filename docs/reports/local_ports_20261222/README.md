# 第四轮本地用户态移植验收

六个 XPK 共 7,434,240 字节，包含九个命令。每个包从锁定源码独立构建两次，
两次的 XPK 和外部构建回执均逐字节相同。客体在同一张新建的 512 MiB FAT32
工作盘上依次安装六包。测试使用系统 `6b494fa976ac5b28`、静态 glibc 2.44、
GCC 16.2.0 和 QEMU 11.1.2 TCG，配置为单 vCPU、512 MiB RAM、无网络。

| 端口 | 命令 | 逐个 Shell 的用例数 | 受管文件 | 主要检查 |
| --- | --- | ---: | ---: | --- |
| [bsd_quiz](../../../src/ports/bsd_quiz/guest_cases.py) | quiz | 7 | 16 | 正反向问答、重试计分、无效题组 |
| [clzip](../../../src/ports/clzip/guest_cases.py) | clzip | 8 | 11 | 压缩流与原文逐字节核对、CRC 错误清理 |
| [dos2unix](../../../src/ports/dos2unix/guest_cases.py) | dos2unix、unix2dos | 8 | 13 | 换行往返、拒绝覆盖、二进制跳过 |
| [fortune](../../../src/ports/fortune/guest_cases.py) | fortune、strfile | 10 | 16 | 抽取、按模式搜索、自建语料索引字节 |
| [gifsicle](../../../src/ports/gifsicle/guest_cases.py) | gifsicle、gifdiff | 9 | 14 | 双帧动画、优化前后画面比较、缩放、坏输入 |
| [par](../../../src/ports/par/guest_cases.py) | par | 6 | 12 | 折行、两端对齐、邮件引用及错误参数 |

[构建、输入与测试记录](results.json) 中的 `builds` 保存两次构建的对照与原始打包回执。
`inputs` 绑定 ISO、xypm、dash、profile 与具体包。`phases` 记录五次启动。
客体 xypm 安装后核对 82 个文件。xsh 与 dash 分别运行 48 条命令，校验退出码、
文本标记和工作盘内容。查询、卸载和重启复查后，受管文件为零，用户文件及输出仍在。
五阶段资源计数各自回到起点。[串口记录](serial.json) 按启动阶段保存原始行，
将相应数组按空串连接即可恢复全部字节。每次启动的 pid 5 演示故障早于应用测试。

## 复现

在仓库根目录设置 `XOS_SDK` 指向配套 SDK，`ARCHIVES` 指向源锁中列出的归档目录。
设置 `XOS_ISO`、`XOS_XYPM` 和 `XOS_DASH` 指向与记录一致的输入，其中 ISO 同目录须有
系统 manifest。选用新的输出目录 `RUN`，执行以下命令。

```sh
set -eu
set -- bsd_quiz clzip dos2unix fortune gifsicle par
for dir in one two
do
  python3 src/ports/_local/batch.py build --archives "$ARCHIVES" --packages "$RUN/$dir" "$@"
done
diff -r "$RUN/one" "$RUN/two"
python3 src/ports/_local/guest.py --image "$XOS_ISO" --xypm "$XOS_XYPM" --dash "$XOS_DASH" \
  --packages "$RUN/one" --output "$RUN/guest" "$@"
```

## SDK 边界

以下命令可复核本轮 SDK 头文件标出的占位接口，相关适配见[端口反馈账本](../../ports_ledger.md)
PL-0020、PL-0022 至 PL-0026。链接器对 libc.a 的 abort.o 给出 `raise` 警告。
用例覆盖命令的正常退出、错误返回和失败文件清理，未测试信号投递与中断清理。

```sh
grep -nE '__stub_(chmod|fchmod|fchown|raise|remove|signal|sleep|umask|utime)$' \
  "$XOS_SDK/sysroot/usr/include/gnu/stubs.h"
```

此处只验证[本地 profile](../../../src/ports/_local/profile.json) 的六包组合。
所有 43 个包的宿主核验范围见[工作记录](../../work_log/38851870_six_local_glibc_ports_on_one_guest_disk.md)。
