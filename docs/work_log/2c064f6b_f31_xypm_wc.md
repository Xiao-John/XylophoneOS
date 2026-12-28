# 2c064f6b · F31 客体内重建 xypm 和 wc

2026-12-28。按 [C05、C06](../xos_plan.md) 和 [F31](../plans/foundation_expansion.md) 验证
x86-64 系统内工具链重建生产用户态组件。记录覆盖文件计数、离线包管理和工作盘持久化。
GCC/G++ 自举比较归 E11，整机并发峰值和交互延迟需要单独测量。

## 使用的代码和工具

系统为 `e1eb5cc5f4089db7`，从 `2bec1d71b39e82400b6b2985aa7696e8d0d97b73` 加
[Binutils 构建器](../../scripts/build_binutils.py)、[ELF 测试](../../tests/f31_binutils_elf.py) 和
[本轮客体入口](../../tests/f31_native_rebuild_guest.py)三个文件构建。逐个核对系统清单的
3,203 项输入，另核对 [GNU Make 配方](../../tests/fixtures/f31_native_rebuild/rebuild.mk) 和
[宿主输入负例](../../tests/f31_native_inputs_host.py)。
[回执和串口导出](../reports/f31_native_components_1228/README.md)绑定每项输入和读回值。

GNU Make 4.4.1 和新程序使用同一套 glibc 2.44 C/C++ SDK 与
`xos-x86_64-glibc-desktop-cxx-1227` profile。复用 [Preview 4 认证输入](ac6502dd_gcc_preview_4_keyring.md)。
GNU Make 的[归档和签名](../../src/ports/gnu_make/source_lock.json)符合源锁。gpgv 按项目入口返回 0，
`VALIDSIG` 记录 2023-02-26 的历史签名和锁定主指纹，另有 `KEYEXPIRED` 与 `EXPKEYSIG`。
GCC/G++ 16.2.0 与 Binutils 2.47 工具进程来自[已冻结发行](../releases/release_0_0_2_1103.json)，
沿用其静态运行库。核验镜像归档、发行清单和 12 个工具原件，提取工具及许可。
新的 512 MiB FAT32 工作盘另装本轮 GNU Make、specs 与应用 SDK 的头文件和链接输入。
首尾按路径核对全部 1,385 项 Seed 文件。

宿主为 macOS arm64，Python 3.12.15，交叉 GCC 16.2.0，Binutils 2.47.20260726，
NASM 3.02，GNU Make 4.4.1，gpgv 2.5.24。虚拟机使用 QEMU 11.1.2 TCG、单 vCPU、
512 MiB 内存和 ATA 主盘。两轮通过串口操作同一个 XOS 工作盘，换轮时关闭虚拟机重新启动。

## 构建与复跑

`KIT` 下放置已核验的 `sdk/` 和 `profile.json`。`OUT` 为独立工作目录，
`OUT/donor` 含冻结发行的 `release_manifest.json` 和 `xylophoneos_revival_0.0.2-1103_images.tar.gz`。
`MAKE_ARCHIVE`、`MAKE_SIG`、`GNU_KEYRING` 分别指向上列 GNU Make 源、签名和 GNU keyring。
[快照工具](../../tests/f31_snapshot_host.py)可从本地历史重建源码树和系统。源文件的生产项目回执来自 `scripts/build_xypm.py`，编译盘只导入
该项目的 `src/`。启动前还会检查 `/usr/bin/wc`、`/usr/bin/xypm` 和待安装的源码都不存在。

```sh
python3 -B tests/f31_snapshot_host.py --target components --output "$OUT/component_source"
cd "$OUT/component_source"
python3 -B scripts/create_xypm_profile.py verify --runtime-family glibc \
  --sdk-build "$KIT/sdk" --profile "$KIT/profile.json"
python3 -B scripts/build_gnu_make.py --archive "$MAKE_ARCHIVE" --signature "$MAKE_SIG" \
  --keyring "$GNU_KEYRING" --sdk "$KIT/sdk" --profile "$KIT/profile.json" --output-dir "$OUT/make"
python3 -B scripts/build_xypm.py --sdk "$KIT/sdk" --profile "$KIT/profile.json" > "$OUT/xypm.json"
PROJECT=$(python3 -c 'import json,sys,pathlib; print(pathlib.Path(json.load(open(sys.argv[1]))["elf"]).parents[1])' "$OUT/xypm.json")
python3 -B tests/f31_native_inputs_host.py --kit "$KIT" --xypm-project "$PROJECT" \
  --make-receipt "$OUT/make/manifest.json" --output "$OUT/host_rejections.json"
XOS_QMP_TRANSPORT=pipe python3 -B tests/f31_native_rebuild_guest.py --system build/f31_ata3 \
  --kit "$KIT" --donor-dir "$OUT/donor" --make-receipt "$OUT/make/manifest.json" \
  --xypm-project "$PROJECT" --output "$OUT/components"
```

## 运行与回收

客体完成 25 项命令，首次从空输出目录构建 `wc` 和离线 `xypm 0.4.0`。
`main.cpp`、`xypm_recover.cpp`、`native_file_client.cpp`、`native_console.cpp` 和
`native_syscall.cpp` 均用原生 G++ 编译，恢复库保留生产选项 `XYP_RECOVERY_LIBRARY`。
xypm 在客体内核验源码包、拒绝错误摘要并执行维护安装，错误摘要退出 3，wc 的错误选项退出 2。
计数结果为 `50 390 2387`。同步关机后，以同一 ISO 和工作盘冷启，先复用首轮工具查询
已安装包并读取源码，再以安装后的 wc.c 和相同五个 xypm 单元在 `/out/b` 重建。
两轮六个目标文件和两个静态 ELF 均逐字节相同。四张链接图分别按所在轮次核对
wc 的 14 个、xypm 的 20 个 LOAD 项。每条命令结束后均回到 129,436 个空闲页、
两个任务和零个未收集完成记录。

| 产物 | 字节 | 首轮秒数 | 次轮秒数 | 两轮 SHA-256 |
| --- | ---: | ---: | ---: | --- |
| wc | 2,955,240 | 349.028 | 220.207 | `8c6a95d6d40a4db76cf38af22c9311b8d1ef300c222a952e7c6e521ae242f87d` |
| xypm | 3,261,328 | 1479.197 | 937.202 | `38eded761c4f43d8971da044a2709cf7f13397d689d2b38f0d572dd0d4bb2919` |

从本地历史另取临时目录重建后，ISO、kernel_boot.elf、libxos.a 和 libxos_loader.a
分别逐字节一致。SDK 清单摘要随归档溯源记录变化，各次验收使用自己的清单绑定。

六项宿主负例覆盖修改生产源码、改写回执后替换源码、篡改生成的功能表、GNU Make 绑定
错误 SDK、源码包摘要错误与不完整链接图。维护模式安装后独立核对事务回收、包数据库、
索引和三个归属文件。两组链接图要求按顺序匹配全部启动对象、目标文件、静态库和终止对象，
包括 g++ 驱动附加的 C++ 与数学库。链接时有 glibc `raise` 占位警告，串口保留该诊断。

此前并发负载下的短时限试跑分别在 GNU ld 和 C++ 前端到期，另一次在用户要求暂停时中止。
本轮在全新盘上重跑，两类构建命令分别给出 1,800 秒与 7,200 秒上限。
表中的耗时取自宿主观察，资源为每条命令结束后的空闲页、任务数和未收集完成记录。

## 原生 Binutils 的宿主交叉构建

静态 SDK 的链接脚本会生成空的 `PT_TLS` 标记。构建器复用 XPK 对 ELF 程序头的检查，
允许文件和内存长度都为零的标记，继续拒绝有内容的 TLS、纯零填充模板或 TLS 节。
四项宿主测试覆盖上述三种程序头和长度越界。用相同的 3,203 项源输入、Virtio 配置
`b0e0576d66bdbb10` 的 SDK 交叉构建 [Binutils 2.47](../../src/ports/binutils/source_lock.json)，
九个原生工具均完成静态 ELF 和文件摘要检查。两轮 ATA 重建使用上文列出的发行 Seed。
从本轮工程根目录复跑，`OUT/component_source` 为前文的组件快照。

```sh
python3 -B tests/f31_binutils_elf.py
python3 -B tests/f31_snapshot_host.py --target components --output "$OUT/virtio" \
  --system "$OUT/component_source/build/f31_ata3"
mv "$OUT/virtio/tests/f31_native_inputs_host.py" "$OUT/virtio_native_inputs_host.py"
cd "$OUT/virtio"
python3 -B scripts/build.py --quiet-demos-on-launch --virtio-block-instance 49 \
  --trusted-dma-without-remapping --output-dir build/f31_virtio
SDK="$PWD/build/f31_virtio/sdk"
SDK_SHA=$(sha256sum "$SDK/manifest.json" | cut -d' ' -f1)
python3 -B scripts/build_binutils.py --sdk "$SDK" --jobs 1 --expected-sdk-manifest-sha256 "$SDK_SHA"
```
