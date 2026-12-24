# 第三轮本地用户态移植验收

沿用前两轮的静态 glibc 2.44 SDK 和系统 6b494fa976ac5b28。每个新包从锁定归档在两个独立目录构建，逐字节核对 XPK 及外部回执。
同一 XPK 在无网络的单 vCPU、512 MiB QEMU TCG 客体中依次执行五次启动。先用 xypm 安装，再分别用 xsh 和 dash 实测，
最后查询并卸载、重启复查。验证阶段前后资源计数相等，安装文件摘要匹配，卸载后受管文件清空且用户输出保留。

| 端口与记录 | 命令 | xsh 用例 | dash 用例 | 安装文件 | 日志 |
| --- | --- | ---: | ---: | ---: | --- |
| [bsd_banner](bsd_banner.json) | `banner` | 5 | 5 | 12 | [原始串口](bsd_banner_serial.json.gz) |
| [unifdef](unifdef.json) | `unifdef` | 7 | 7 | 12 | [原始串口](unifdef_serial.json.gz) |
| [lzfse](lzfse.json) | `lzfse` | 7 | 7 | 10 | [原始串口](lzfse_serial.json.gz) |

记录含系统与工具摘要、两次构建的对照值、命令、退出码、输出标记和文件核验结果。构建回执中的状态为打包时点，客体结果见 phases。
日志为 gzip 压缩的 JSON，键为启动阶段，值保留完整串口文本和原始换行。启动演示进程的故障早于应用测试。
各端口的 guest_cases.py 定义参数和样本。设置与记录一致的 XOS_ISO、XOS_XYPM、XOS_DASH，
PACKAGES 指向成品目录，NEW_DIR 指向新目录，PORT 取表中端口名。

~~~sh
python3 src/ports/_local/guest.py --image "$XOS_ISO" --dash "$XOS_DASH" --xypm "$XOS_XYPM" \
  --packages "$PACKAGES" --output "$NEW_DIR" "$PORT"
~~~
