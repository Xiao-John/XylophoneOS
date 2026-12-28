# 6e6b7a39 · Files 无覆盖改名和桌面移动

2026-12-27。以 `998f3bbf` 的独立源码快照叠加本组改动和
[Qt 目录修复](b7c07467_mobius_work_disk_file_enumeration.md) 构建。
测试使用 x86-64 BIOS/ATA、QEMU 11.1.2 TCG、512 MiB、GCC 16.2.0。
宿主为 macOS arm64、Apple Clang 21.0.0、LLVM objcopy 23.1.8。

## 从文件管理器追到服务

在工作盘放置公用的 Welcome.txt，创建带 child.txt 的目录并递归复制。
[Qt 的 XOS 文件系统适配](../../src/ports/qt6/patches/0007-xos-filesystem.patch)
缺少原子无覆盖改名原语，Qt 普通文件移动走复制后删除。原 FileStore 经移动再改名后
文件 inode 从 8 变为 10、11。非空目录的复制成功，移动与改名均失败。
Files 原 op16 允许替换普通文件和空目录，已有服务还会忽略附加的 flags。
先检查名字再调用 op16 会覆盖检查之后创建的文件。

- [登记](../contracts/abi_registry.md) 与[契约](../contracts/file_identity.md) 规定
  Files v2 op45 `rename_noreplace`，沿用 op16 的双路径布局和 4096 字节封包。
  [Files 服务](../../src/user/services/files.cpp) 在同一次串行请求中检查目标并移动，
  目标已存在返回 `exists`。同一对象、大小写与短名别名、已有空目录和虚拟设备都受保护。
  使用现有的维护、授权、staging、祖先检查、目录引用、打开描述和恢复机制。
- [共享头](../../src/shared/include/xos/file_abi.hpp)、[客户端头](../../src/user/include/xos/file_client.hpp)
  和[原生 SDK](../../src/user/sdk/file_client.cpp) 复用原双路径封包，成功回执的载荷字段必须为零。
  旧服务的 `invalid` 原样返回。普通改名仍发送 op16。原生、线程 SDK 的 `file_identity`
  清单登记 45，[SDK 速查](../e04_loader_sdk.md) 与 ABI 一致性检查同步。
- [FileStore](../../src/ports/qt6/aurora/shell/fileworkspace.cpp) 的单项改名、跨目录移动、
  多项失败后的逆序回滚均走 op45。使用现有 glibc 共享文件会话，无需改变 glibc ABI。
  多项移动逐项生效，回滚遇到新占用的源名字会拒绝覆盖，调用方仍应检查各项目。
  其他应用直接调用 Qt 文件引擎时继续遵循该引擎原有行为。

## 验证与重放

`OLD_ROOT` 指向含完整旧源码和原始 `build/` 的只读对照。
`OUT` 为本次独立的测试输出目录。Darwin 环境使用 LLVM 的 objcopy。
新旧两个系统均由 `bind_system` 对照各自的源码、系统产物和 SDK 清单。

```sh
python3 -B tests/abi_doc_consistency.py --output-dir "$OUT/abi"
OBJCOPY=llvm-objcopy python3 -B tests/file_identity_host.py --output "$OUT/host"
python3 -B scripts/build.py --quiet-demos-on-launch
python3 -B scripts/build_dash.py --sdk build/sdk --receipt "$OUT/dash.json"
DASH_ELF=$(python3 -B -c 'import json,sys; print(json.load(open(sys.argv[1]))["elf"])' "$OUT/dash.json")
export XOS_QMP_TRANSPORT=pipe
python3 -B tests/file_identity_guest.py --system build --cpus 1 --dash-elf "$DASH_ELF" \
  --legacy-root "$OLD_ROOT" --report "$OUT/final_1/report.json"
python3 -B tests/file_identity_guest.py --system build --cpus 4 --rename-noreplace-only \
  --legacy-root "$OLD_ROOT" --report "$OUT/final_4/report.json"
```

- [宿主测试](../../tests/file_identity_host.py) 通过 28 项文件语义、30 项身份和 13 项 libc/SDK。
  使用真实 Files、FatFs 和私有内存盘。新增检查涵盖保留字段、路径和回执异常、别名、
  已打开文件、非空目录、cwd、受保护路径、维护、staging 与恢复门禁。
  畸形成功回执使原生会话失效，后续请求没有重发。Darwin 初跑遇到 libc++ 与 newlib
  同名头、freestanding 入口和可选弱符号链接问题。夹具采用 C 兼容头和 C 链接入口，
  链接器只放行列明的可选弱符号，随后完整测试通过。
- [客体探针](../../tests/fixtures/file_semantics/file_identity_guest.cpp) 让父子进程各自查询
  同一个空闲目的地，再用两条管道同步起跑。单核、四核各四轮，均恰有一个请求成功，
  另一方得到 `exists`（-9）。逐轮检查源和目标的 inode、内容与命名状态。
  已打开普通文件改名后可经原 FD 继续写入。移动、改名非空 cwd 后，子文件和 cwd 保留身份。
  op16 仍能替换既有目标。
- [客体入口](../../tests/file_identity_guest.py) 单核完整运行 Xsh、仅剩一簇的 FAT16、
  同 SDK 重建的 dash 0.5.13.5 及新旧服务对照，共通过十项检查。四核单独复验新旧服务。
  旧服务对空闲和已占用目标都返回 `invalid`（-2），两条旧名字保留。两种 CPU 配置下，
  op45 探针退出后新系统的空闲页、任务、完成记录分别回到 129441/2/0、129440/2/0。
  Files 的会话、句柄、描述、对象均回到 1/0/0/0，closing、pinned 和 recovery_failed 均为零。
- Qt 6.8.3 + Interactium 独立 FileStore 诊断使用 512 MiB FAT32 工作盘。
  新服务上 Welcome.txt 移动、改名后 inode 保持 8，非空目录和 child.txt 分别保持 10、11，
  递归复制的文本读回一致。相同应用在旧服务上拒绝文件与目录的移动、改名，源路径保持。
  这是定位用的独立应用对照，整套桌面指针交互由整合组另外验收。

## 证据标识

新系统 `e7419ed2ec229186`，旧系统 `da5084a6fb8b565e`。
两个报告旁的 `file_identity_*_serial.log` 保存各轮真实串口。

| 输入或输出 | SHA-256 |
| --- | --- |
| 系统 manifest | `f009037d9b800c0226adebb8b5fba8a8b0be19026a884fcc3742d8b91ffdf2ea` |
| 新 ISO | `85c68ec95dfe6527bf91e9a10f316139767922c0adbb0b1926f2f7c1f9eb11c1` |
| 旧 ISO | `4d668ed7ae2ac6f2ff1d43ae2aed6ae9a44b0377cf309afe69bfbc237aef9870` |
| 原生 SDK manifest | `d7c77594b82b251ad09b596453fc00a7844d739560e702a8fd0623d86c825850` |
| 同候选 dash | `20c83a315c528d75ebb5de7a6c577bba65a6cdedc03a8c1f5da81c50995e21f2` |
| 两个系统共用的探针 ELF | `1bb106235fb3b22c1e9e4ac4455ffa20e8ab98e76705d271c15fcf1a4f993b61` |
| 单核完整报告 | `d3afeea4da4d631b9b3669fd336303e3a2e78f4c1fcf134f4a9e804e64b98288` |
| 四核对照报告 | `ff19d046d442333ba1627acf17a3ec80280f8c509471bf3369ef216810ca0a77` |

下一步在带 op45 的整合系统上，使用重建后的 Widgets 套件验证真实鼠标拖放和就地改名。
本组客体验收限于上述 x86-64 配置，未运行 AArch64 桌面或断电恢复实验。
