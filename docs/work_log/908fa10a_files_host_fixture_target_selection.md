<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# Files host fixture target selection

2026-12-27，[PR #700](https://github.com/Xiao-John/XylophoneOS/pull/700)。
初始提交 `d1d502d6` 与 `main` 的 `ad6aca11` 试合并得到树 `c82bae14`。
[Linux 首次检查](https://github.com/Xiao-John/XylophoneOS/actions/runs/52116104703/job/161149950097)
在链接 `file_semantics` 时找不到 `xos::sdk::target_elf_machine()`。
在本机从同一棵树提取测试输入，文件语义、恢复故障和 F20 夹具均复现。

双架构 Files 通过 SDK 判断可执行文件的目标。宿主夹具模拟 x86-64 XOS，
应当在提供 SDK 边界的地方返回 `elf::machine_x86_64`，与宿主 CPU 无关。
在 `tests/fixtures/file_semantics/file_semantics.cpp` 共享这个定义，让使用外部
syscall 的夹具也能取得它，删除 `libc_identity.cpp` 的重复定义。
单独编译的 `tests/fixtures/recovery/recovery_faults.cpp` 自行提供相同目标。

补齐 ELF 目标后，Mach-O 链接器还要求存储观测和应用卷恢复夹具解析
`xos_file_request_id`。沿用应用服务夹具的处理方式，两处都要求通过完整的
session exchange 传送请求。若走到备用请求号路径，测试立即失败。

## 复验

macOS 27.3，Apple Clang 21.0.0，Python 3.12.15。以下命令在隔离的输入目录
运行，构建输出和 FAT 镜像只供本轮检查使用。

```sh
python3 tests/file_semantics.py
python3 tests/file_recovery_faults.py
python3 tests/file_identity_host.py --service-only --output build/identity_service
python3 tests/f20_files_resource_observation_host.py --sanitize
python3 tests/f27_storage_observation_host.py --sanitize --output build/f27
python3 tests/application_service_host.py --sanitize --output build/app
python3 tests/application_storage_recovery_host.py --sanitize --output build/recovery
```

文件语义 28 项、恢复故障 21 项、Files 身份 27 项通过。
F20 和 F27 资源、设备观测及恢复通过。应用服务 658 项通过，两种应用卷布局
分别通过 277 和 281 项。上述结果为宿主夹具，XEW 客体记录见
[标准输入验收](../reports/xew_stdin/README.md)。

另运行 `python3 tests/file_identity_host.py --output build/identity`，
macOS 上服务阶段通过，完整 libc 阶段遇到[此前记录的 libc++ 与 newlib 头冲突](fa9212e4_f22_retained_page_source.md)。
在 `pr_review_validation.yml` 的 Linux 检查中加入完整身份测试和独立恢复测试，
可从 PR 的 `linux_host` 查看对应提交的结果。
