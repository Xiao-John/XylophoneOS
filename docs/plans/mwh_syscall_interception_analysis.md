# MWH Syscall 截获方案分析

> 此文保留 2026-11-14 的方案比较。当前实现与操作分配以[执行域契约](../contracts/mwh_execution_domain.md)和 [ABI 登记](../contracts/abi_registry.md)为准。

2026-11-14。基于 XOS 系统调用入口实现、特权级切换机制及进程执行模型的分析。

## 1. XOS 现状核实

### 1.1 系统调用入口

| 项 | XOS 实现 |
|---|---|
| 入口指令 | `int 0x80`（IDT[128]） |
| 入口函数 | `syscall_stub` → `interrupt_common` → `interrupt_dispatch` |
| syscall 分发 | `dispatch_syscall` (tasks.cpp:5574) |
| 寄存器保存 | r15-r8, rbp, rdi, rsi, rdx, rcx, rbx, rax |
| 返回机制 | `iret`（中断返回） |
| 特权级切换 | IDT 门（DPL=0），自动切换到 ring 0 |

### 1.2 特权级切换

- `int 0x80` 触发 IDT[128]（DPL=0，仅 ring 3 可调用）
- CPU 自动：保存 SS:RSP、RFLAGS、CS:RIP 到内核栈
- 内核栈：从 TSS 获取（`rsp0`）
- 返回：`iret` 恢复用户态寄存器

### 1.3 进程执行模型

- 单核抢占式调度
- 线程：1:1 内核线程（T0-T2）
- 进程：独立地址空间，共享内核
- FD：对象引用，不重开路径

## 2. 三种方案比较

### 方案 A：新增通用 syscall 入口 + 用户态 syscall 代理

**机制**：
1. 在 XOS 内核添加 `syscall` 指令支持
2. 设置 IA32_LSTAR/STAR/FMASK MSRs
3. 实现 syscall 入口点（保存/恢复寄存器）
4. 翻译 Linux syscall 号 → XOS syscall

**优点**：
- 性能最优（原生执行）
- 支持所有 Linux syscall（可渐进添加）
- 线程/信号/动态库直接支持

**缺点**：
- 需要内核修改（新 MSR + 入口点）
- 需要处理 `syscall`/`sysret` 语义差异
- 需要维护两套 syscall 入口

**内核修改**：
```asm
; 新增 syscall 入口
syscall_entry_linux:
    swapgs                    ; 切换到内核 GS
    mov [gs:0x10], rsp        ; 保存用户 RSP
    mov rsp, [gs:0x08]        ; 加载内核 RSP
    push rcx                  ; 保存返回地址
    push r11                  ; 保存 RFLAGS
    ; ... 保存其他寄存器 ...
    call dispatch_syscall_linux
    ; ... 恢复寄存器 ...
    pop r11
    pop rcx
    swapgs
    sysret
```

**MSR 设置**：
```cpp
// IA32_LSTAR (0xC0000082): syscall 入口地址
wrmsr(0xC0000082, syscall_entry_linux);
// IA32_STAR (0xC0000081): 段选择器
wrmsr(0xC0000081, (user_cs << 48) | (kernel_cs << 32));
// IA32_FMASK (0xC0000084): 标志掩码
wrmsr(0xC0000084, 0x200); // 关闭 IF
```

### 方案 B：动态二进制翻译（DBT）

**机制**：
1. 在用户态拦截 `syscall` 指令
2. 翻译为 `int 0x80` 或 XOS syscall
3. 无内核修改

**优点**：
- 无内核修改
- 完全控制 syscall 语义
- 可处理 JIT/自修改代码

**缺点**：
- 性能差（10-100× 开销）
- 需要处理所有指令（不只是 syscall）
- 复杂度高（x86-64 指令集）

**实现**：
```c
// 用户态 syscall 代理
void syscall_proxy() {
    // 1. 读取用户态 syscall 号和参数
    // 2. 翻译为 XOS syscall
    // 3. 执行 XOS syscall
    // 4. 返回结果
}
```

### 方案 C：其他方案

#### C1: 修改 Linux ELF 使用 `int 0x80`

**机制**：
1. 修改 Linux ELF，将 `syscall` 替换为 `int 0x80`
2. 调整 syscall 号为 XOS 号

**优点**：
- 无内核修改
- 简单直接

**缺点**：
- 不是"未修改的 Linux ELF"
- 每个程序都需要修改
- 维护成本高

#### C2: ptrace 式追踪

**机制**：
1. 父进程 trace 子进程
2. 拦截 syscall 指令
3. 翻译并执行

**优点**：
- 无内核修改（如果 XOS 支持 ptrace）
- 调试友好

**缺点**：
- 需要 XOS 支持 ptrace
- 性能差
- 复杂度高

## 3. 推荐方案

### 首选：方案 A（新增 syscall 入口）

**理由**：
1. 性能最优
2. 支持完整 Linux ABI
3. 可渐进实现（先核心 syscall，后扩展）
4. 符合 XOS 微内核架构

**前提条件**：
- XOS 内核支持 `syscall` 指令（需新增）
- syscall 翻译层（需实现）

### 备选：方案 B（DBT）

**适用场景**：
- 如果不希望修改内核
- 如果需要完全控制 syscall 语义

### 不推荐：方案 C

**理由**：
- C1 修改 ELF，不是"未修改"
- C2 需要 XOS 支持 ptrace

## 4. 最小验证实验

### 实验 1a：验证 `syscall` 指令支持

**目标**：证明 XOS 可以添加 `syscall` 指令支持

**步骤**：
1. 在内核中添加 syscall MSR 设置
2. 添加 syscall 入口点
3. 运行简单测试程序

**验收**：`syscall` 指令可以进入内核

### 实验 1b：验证 syscall 翻译

**目标**：证明 Linux syscall 可以被翻译为 XOS syscall

**步骤**：
1. 实现 syscall 号翻译
2. 运行 Linux ELF（write + exit）
3. 验证输出正确

**验收**：`write(1, "Hello", 5)` 输出正确

## 5. 结论

**推荐方案 A**（新增 syscall 入口），理由：
1. 性能最优
2. 支持完整 Linux ABI
3. 可渐进实现

**首要阻塞项**：XOS 内核需要添加 `syscall` 指令支持。

**下一步**：实验 1a（验证 `syscall` 指令支持）
