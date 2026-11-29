# fe5c8bf6 Firmware ELF segments and streaming boot modules

> 下述原记录保留组件阶段的源码、测试和待办语境；最终整合结果见本文末尾及[整合验收](4fa47c5e_foundation_integration_acceptance.md)。

## Change

F02–F04 use actual ELF load segments, an E820-selected module extent, linker-sized
bootstrap tables and a common userspace image reader. Host ISO/container builders
copy bounded chunks. The implementation removes the previous 8/16/32 MiB and
whole-image 128 KiB limits, with explicit format/address/resource bounds in
[the boot streaming contract](../contracts/boot_streaming.md).

The compatible kernel remains ET_EXEC at 1 MiB. The BIOS module remains resident
in reserved RAM; the userspace installation into Files is streamed. Kernel
relocation, optical demand streaming and physical hardware are not claimed.

## Validation in progress

The production boot/memory-reader fixture and the existing pinned file-reader
fixture passed ASan/UBSan. A 41,943,712-byte XOSBND1 container and its ISO extent
passed complete SHA-256 comparison; the streaming builder's measured Python
allocation peak was 2,112,253 bytes. Descriptor tests cover >32 MiB, reserved
ranges, outside-map placement and overflow. Existing bundle and ISO name tests
passed. The first full SDK attempt exposed a second 128 KiB admission check in
`user_build.py`; that obsolete whole-image check was removed before retrying.

An independent review reproduced whole-container RSS growth through `mmap`,
unbounded reads of oversized legacy boot-stage inputs and an unnecessary raw
kernel copy. The fixes use bounded positioned reads, preflighted stage sizes
with bounded reads, stat-only kernel sizing and chunked artifact hashes. The
host gate now exercises container parsing and oversized-stage rejection under
a 48 MiB process address-space limit, in addition to Python allocation tracing.

Guest and combined-module results will be recorded after the actual candidate
is built and tested. No former image or host-only result substitutes for that
qualification.


## 2026-11-29 整合验收完成

最终整合源码的 boot profile 通过 15 项真实检查：20 MiB 内核探针、40 MiB + 333
字节载荷、196,608 字节初始化内容与 8,192 字节 BSS 的大静态 ELF、安装后流式
执行、RO/NX、畸形和 RAM 不足拒绝，以及 2 MiB/s 慢速光盘读取。通用静态 reader
扩充不取消公共动态闭包 bootstrap/controller 自身的独立 128 KiB 预算。

最终运行源码为 `86537d8c9555dd1901fe2ca9056b9a2d1106696a`。镜像身份、公开证据、
宿主范围、失败记录和重现命令统一见[整合验收](4fa47c5e_foundation_integration_acceptance.md)。
