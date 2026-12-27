<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW Apple Silicon 独立包实测

2026-12-27，Apple Silicon，macOS 27.3（26C62），Swift 6.4.4，系统 SDK 27.3。
使用 Apple Virtualization.framework、1 vCPU、512 MiB 内存，客体构建为
`114787866495cdef`。[包回执](report.json)记录宿主、客体、SDK、ZIP 和探针身份。
[同轮实机回归](suite.json)保留相同输入下的 27 组检查和两种启动方式的用时。

## 复现

在项目根目录运行 `make smoke_xew`。单独制作本地签名的包可用 `make package_xew`。
下面的命令在独立临时实例中执行包内的 XOS 程序。

```sh
tmp=$(mktemp -d)
ditto -x -k build/xew_apple_silicon.zip "$tmp"
cd "$tmp/xew_apple_silicon"
export XEW_INSTANCE="$tmp/instance"
shasum -a 256 -c SHA256SUMS
./xew start
./xew exec hello
./xew stop
./xew last-exit
```

## 检查结果

1. 相同输入打包两次的 ZIP 字节一致。102 个普通文件合计 40,981,299 字节，ZIP 为
   975,323 字节。用 `ditto` 解到带空格和中文的目录后，核对执行位、代码签名、
   文件摘要、profile 与 SDK，包内不含机器身份、EFI 变量、实例工作盘和退出记录。
2. 种子损坏、截短或换成符号链接时，首次命令均失败且未发布实例目录。打包器拒绝
   最后一个字节非零的测试盘，避免压缩时丢失盘尾数据。
3. 首次 `ping` 成功后，FAT32 盘逻辑大小为 536,870,912 字节，
   `st_blocks × 512` 为 2,097,152 字节。全盘摘要和逐字节比较均与原始模板一致。
4. 在解压目录外调用包内 CLI。常驻会话中运行 hello、取回 demo 的 42 返回值、
   导入并运行用包内 SDK 编译的探针。同步停机，冷启动导出 `proof.txt`，内容吻合。
5. 停机后移动整份安装目录，临时移走种子，用新路径再次执行 hello。
   原有 `machine.id`、`efi.store` 和 `work.img` 的 inode 全部保持一致。
6. 再次进入 [Xsh](relocated_serial.log)，读取同一文件得到 `written by XOS`，
   执行 `sync` 得到 `[files] sync=ok`。[宿主日志](relocated_host.log)记录随后
   SIGTERM 强停，退出码 143，宿主没有收到命令通道的同步应答。

运行 CLI 时仅使用系统 PATH。编译探针时另用宿主 Python、Clang 和 LLD。
本地 ad hoc 签名的验收范围限于本机，未做 Developer ID 签名、公证或远端分发。
两份日志保持原始字节，摘要统一放在平铺根清单。包回执只移除了这些日志的互引摘要。
同轮回归摘录保留系统绑定、检查、程序身份、交互启动结果及常驻测量，完整原始回执
由测试写到 `build/xew_guest/checks_*/` 和 `build/xew_guest/package_checks_*/`。
