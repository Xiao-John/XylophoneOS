# 48716883 · 原生 SDK 分段与内嵌程序瘦身

`scripts/user_build.py` 对原生 SDK、观测及装载库对象启用函数与数据分段，
内嵌程序链接使用 `--gc-sections`。筛选采用生成目录时的 disk_programs 分界，
并保留 durable_link 对磁盘探针的原有条件。入口、链接脚本和 SDK 接口沿用原定义。
库的字节摘要变化，绑定旧归档的消费者需要按各自清单重新构建与复验。

## 实测

基线 `4c5ff4ee8322214e951fe8116418c07644c8ee80`，macOS arm64，
x86_64-elf GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02、QEMU 11.1.2 TCG 单核。
基线执行 `python3 scripts/build.py --output-dir build/baseline`，构建
`382b412d8728337a`，ISO SHA-256
`466b76952ad5ab3b57ae443b08958e77c55a3613c8735945fc157f67f151c8ad`。
五项整合执行 `python3 scripts/build.py`，构建 `ae2fa8d57f97c2f9`，
ISO SHA-256 `507394445ad0c8a610075d532a5cadb3c6f31ecff10846573531244088a66174`。

| 产物 | 基线 | 五项整合 |
|---|---:|---:|
| xos-install.iso | 1,384,448 | 1,265,664 |
| kernel_boot.elf | 1,304,760 | 1,186,032 |
| 内嵌程序 | 888,888 | 777,496 |
| libxos.a | 2,823,980 | 3,324,484 |
| libxos_loader.a | 2,212,192 | 2,532,424 |

另以 `python3 scripts/build.py --output-dir build/boot_alone` 只应用本组改动，
已生成的 24 项内嵌程序合计 769,072 字节，减少 119,816 字节。收尾时在内核
编译阶段停止该次构建。ISO 缩小 116 KiB 的数据来自五项整合。

按字节统计 ISO、kernel_boot.elf 和 user_images.hpp 中 24 个数组对应的
`user_*.image.elf` 总和。原生 SDK 带调试信息的静态库合计增加 820,736 字节。
用 `x86_64-elf-nm -g --defined-only` 对 type、name 排序比较，
libxos.a 的 352 条和 libxos_loader.a 的 86 条记录均一致。另核对 supervisor 的
xos_console_read_hook、xos_console_write_hook，gfxdemo 的 xos_thread_enter
以及 fault 的 provoke_user_fault 均存在。

## 运行验证

整合树 `python3 tests/boot_smoke.py` 的 6 项实模式检查、`python3 tests/file_smoke.py`
的 8 项 E05 检查通过，`python3 scripts/libc_audit.py`、`python3 tests/abi_doc_consistency.py`
和 `python3 tests/docs_consistency.py` 通过。整合树 `python3 tests/process_smoke.py`
在 exec demo hello world 预期 42 时得到 91，基线重复执行同样得到 91。
demo 的启动检查要求 v1，F28 启动路径携带 spawn_options。
基线与整合版分别执行 exec libc_hello、exec slow 得到 7、-7。
`python3 scripts/license_audit.py` 报基线文件 `tests/f25_wait_handshake_model.py`
缺少 Apache-2.0 标识。记录在 `build/opt_logs/` 中。后续可单独复验旧 Seed、
外部 SDK 消费者、非默认 Pumpkin 组合和 SMP。
