# 5fcd7371 PR 640 x86-64 用户返回帧与缺页语义

2026-12-12，Codex 认领 #640（`a328bd70`）的 x86-64 返回检查和宿主回归。
主协调者负责对齐主线、CI 与客体验证。本次未改动公共 ABI。

## 返回检查

- `src/kernel/arch/x86_64/tasks.cpp` 对用户返回帧检查目标进程、CS、SS、
  RFLAGS 及 RIP/RSP 所在的低半规范地址空间。线程扩展栈及匿名内存位于低映像
  窗口之外。fork 后栈页可带只读 COW 映射，按需分配与文件调页也依赖首次访问。
  通用检查避免提前要求页驻留或硬件写权限，后续访问沿用用户缺页处理。
- `execution_domain.inc` 在通用检查上保留执行域要求的低窗口用户 RX 代码与
  RSP 以下八字节可写栈检查，覆盖跨页区间。
- `exceptions.cpp`、`interrupt_entry.hpp`、`interrupts.asm` 移除对内核态
  IRET 故障栈的推测性解析。普通返回、调度选中及初始进入前检查目标帧，
  内核态异常仍交原有处理路径。

## 本地验证

- Python 3.12.15、Apple Clang 21.0.0，运行
  `python3 -B tests/x86_64_user_return_test.py`。测试从生产源码提取三个检查
  函数，以最小进程记录和模拟页表查询运行。修复前原始 #640 在首个只读栈
  用例拒绝原生返回。修复后通过全部用例，覆盖两套检查、CS/SS、逐位 RFLAGS、
  非规范地址、扩展栈、匿名区、缺页、跨页和代码页权限。
- GCC 16.2.0，运行 `CXX=x86_64-elf-g++ python3 -B tests/kernel_runtime_compile.py`。
  default、eager、vm1、cow1、paging、cpu_time、exceptions 七项对象编译通过。
  NASM 3.02 执行 `nasm -f elf64 src/kernel/arch/x86_64/interrupts.asm -o interrupts.o` 通过。
- 另在 #649（`668184f7`）临时源码上叠加本次修改后的完整 #640 差异。
  同一返回测试、原有 `tests/mwh_execution_domain_table_test.cpp` 宿主测试、
  默认 COW 配置的 tasks 和 exceptions 交叉对象编译及中断汇编通过。
  对象编译使用 `tests/kernel_runtime_compile.py` 生成的声明头和仓库工具链选项。
  #640 与 #649 叠加版的 tasks.cpp SHA-256 分别为
  `3110481f8ad15e6011e584605f976d9774e716ae192c262f3965def227084b2a` 和
  `b9386f7767a8b3f4809c64848e44bb027e8aca60f0284c5b69f3ca21216257cc`。

本记录范围为宿主谓词与对象检查。尚未链接内核或启动客体。下一步在整合候选上运行
实际 COW fork、缺页、调度和 MWH 的单核及多核客体回归，核对无效返回的隔离结果。
