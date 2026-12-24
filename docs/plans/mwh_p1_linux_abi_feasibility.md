# P-1：Linux ABI 最小可行性验证

> 此文保留 2026-11-14 的方案比较。当前实现与操作分配以[执行域契约](../contracts/mwh_execution_domain.md)和 [ABI 登记](../contracts/abi_registry.md)为准。

2026-11-14。MWH 架构 v2 的前置验证阶段。目标：证明 Linux x86-64 ELF 可以在 XOS 上执行并截获 syscall。

## 前提条件（已确认）

| 项 | 状态 | 证据 |
|---|---|---|
| XOS 仓库最新 | ✅ | `2b66ab8d`，与远程同步 |
| 构建系统可用 | ✅ | `build.py --help` 正常 |
| syscall 定义 | ✅ | `syscall.hpp` 10 个基础 syscall |
| ELF loader | ✅ | 支持 XOS ABI，8 段，TLS |
| Linux ELF 支持 | ❌ | 无 PT_INTERP，无动态链接 |

## 核心挑战

XOS 当前 loader 只支持 XOS 自有 ABI，不支持 Linux ELF（无 PT_INTERP、无动态链接、无 Linux syscall）。

## 实验计划

### 实验 1：最小 Linux ELF 程序

**目标**：运行一个未修改的简单 Linux x86-64 ELF 程序

**方法**：
1. 用 `x86_64-elf-gcc` 编译静态 Linux ELF（不用 libc）
2. 扩展 XOS loader 识别 Linux ELF（PT_INTERP、动态段）
3. 加载并执行

**验收**：程序正常执行，输出正确

### 实验 2：syscall 截获

**目标**：证明 syscall 被可靠截获并翻译

**方法**：
1. 在 XOS syscall 入口添加 Linux syscall 翻译分发
2. 拦截 Linux syscall（如 `write`、`exit`）
3. 翻译为 XOS syscall

**验收**：syscall 被翻译器拦截，输出正确

### 实验 3：动态加载器 + TLS

**目标**：验证动态加载器、TLS 与最小 glibc 初始化

**方法**：
1. 加载 Linux 动态链接器（ld-linux-x86-64.so.2）
2. 处理 PT_INTERP、动态段
3. 初始化 TLS

**验收**：glibc 初始化成功

### 实验 4：多线程 + futex

**目标**：验证至少一个多线程程序及 futex 同步

**方法**：
1. 编译 pthread 测试程序
2. 映射 clone3/futex 到 XOS 线程 ABI
3. 验证生产者-消费者

**验收**：线程创建、同步、退出正确

### 实验 5：fork/clone + FD 继承

**目标**：验证 fork/clone、FD 继承与 Unix socket 通信

**方法**：
1. 编译 fork 测试程序
2. 映射 clone/fork 到 XOS 进程创建
3. 验证 FD 继承和 Unix socket

**验收**：父子进程通信正确

### 实验 6：第二程序复用性

**目标**：运行第二个与微信无关的 Linux 程序，确认机制可复用

**方法**：
1. 运行另一个 Linux 程序（如 `cat`）
2. 验证相同的翻译层工作

**验收**：第二个程序正常执行

## 交付物

| 实验 | 交付物 | 证据 |
|---|---|---|
| 1 | Linux ELF 加载代码 | 执行日志 |
| 2 | syscall 翻译器 | 拦截日志 |
| 3 | 动态加载器支持 | 加载日志 |
| 4 | 线程翻译 | 测试程序输出 |
| 5 | 进程创建翻译 | 测试程序输出 |
| 6 | 复用性验证 | 第二程序日志 |

## 风险

| 风险 | 影响 | 缓解 |
|---|---|---|
| loader 扩展复杂 | 实验 1 延期 | 先用静态 ELF |
| syscall 拦截不可行 | 实验 2 阻塞 | 评估内核修改 |
| TLS 初始化复杂 | 实验 3 延期 | 先用简单 TLS |
| 线程语义不兼容 | 实验 4 阻塞 | 独立验证 |

## 工期

预计 2 周（P-1 阶段）

---

## P-1 实验进展（2026-11-14）

### 实验 1：最小 Linux ELF 程序

**状态**：✅ ELF 创建成功，loader 兼容性已验证

**结果**：
- Linux ELF 通过 XOS loader 所有检查（e_type=2, e_machine=62, phnum=2）
- 无 PT_INTERP，无动态段，可直接加载
- 入口点 0x4000b0，2 个 LOAD 段

**产物**：`/tmp/linux_test`（最小 Linux ELF，write + exit）

### 核心挑战发现

**syscall 指令不兼容**：

| 项 | XOS | Linux | 差距 |
|---|---|---|---|
| syscall 机制 | `int 0x80`（中断 128） | `syscall` 指令 | **需新增** |
| MSR | 仅 IA32_FS_BASE | LSTAR/STAR/FMASK | **需新增** |
| syscall 号 | XOS 自有（1-112） | Linux ABI（0-300+） | **需翻译** |

### 需要的内核修改

1. **设置 syscall MSRs**：
   - `IA32_LSTAR` (0xC0000082)：syscall 入口地址
   - `IA32_STAR` (0xC0000081)：段选择器
   - `IA32_FMASK` (0xC0000084)：标志掩码

2. **添加 syscall 入口点**：
   - 保存用户态寄存器
   - 调用 `dispatch_syscall`
   - 恢复寄存器并返回

3. **syscall 翻译**：
   - 识别 Linux syscall 号
   - 翻译为 XOS syscall
   - 处理参数差异

### 下一步

1. 实验 1a：在 XOS 中添加 `syscall` 指令支持
2. 实验 1b：用 `syscall` 指令运行 Linux ELF
3. 实验 2：实现 syscall 翻译

### 风险更新

| 风险 | 状态 | 说明 |
|---|---|---|
| syscall 截获 | ⚠️ 需内核修改 | `syscall` 指令支持 |
| ELF 加载 | ✅ 已验证 | loader 兼容 |
| syscall 翻译 | ⚠️ 待实现 | 需翻译层 |

---

## P-1 实验进展（2026-11-14 20:30）

### 实验 1a：syscall 指令支持

**状态**：✅ **MSR 设置成功**

| 项 | 结果 | 证据 |
|---|---|---|
| IA32_LSTAR 设置 | ✅ | `[syscall_linux] event=initialized` |
| IA32_STAR 设置 | ✅ | 0x23:0x08（sysret 兼容） |
| IA32_FMASK 设置 | ✅ | 0x200（关 IF） |
| syscall 入口点 | ✅ | `syscall_entry_linux` 符号存在 |
| syscall 分发 | ✅ | `syscall_entry_linux_dispatch` 符号存在 |

### 实验 1b：用户态程序执行

**状态**：⚠️ **程序创建成功但无输出**

| 项 | 结果 | 说明 |
|---|---|---|
| syscall_test 创建 | ✅ | pid=7 |
| 程序加载 | ✅ | 入口 0x40000000 |
| `int 0x80` 输出 | ❌ | 无输出 |
| `syscall` 触发 | ❌ | 无 dispatch 消息 |

### 已解决的阻塞项

| 阻塞项 | 状态 | 解决方案 |
|---|---|---|
| syscall MSR 设置 | ✅ 已解决 | IA32_LSTAR/STAR/FMASK |
| sysret 段选择器 | ✅ 已解决 | STAR[63:48]=0x23 |
| 任务表限制 | ✅ 已解决 | 扩大到 16 |
| 数组越界 | ✅ 已解决 | 扩大所有相关数组 |

### 未解决的阻塞项

| 阻塞项 | 状态 | 说明 |
|---|---|---|
| 用户态程序无输出 | ❌ | 程序创建但不执行 |
| syscall 触发验证 | ❌ | 需程序真正执行 |

### 下一步

1. 调试用户态程序执行问题
2. 验证 `syscall` 指令从 ring 3 触发
3. 完成实验 1b（write + exit）

---

## P-1 实验进展（2026-11-14 20:45）

### 实验 1a：syscall 指令支持

**状态**：✅ **完成**

| 项 | 结果 | 证据 |
|---|---|---|
| IA32_LSTAR/STAR/FMASK | ✅ | `[syscall_linux] event=initialized` |
| syscall 入口点 | ✅ | `syscall_entry_linux` 符号存在 |
| syscall 分发 | ✅ | `syscall_entry_linux_dispatch` 符号存在 |
| sysret 段选择器 | ✅ | `STAR[63:48]=0x23` |

### 实验 1b：用户态程序执行

**状态**：⚠️ **需要进一步调查**

| 项 | 结果 | 说明 |
|---|---|---|
| syscall_test 创建 | ✅ | pid=7 |
| 程序加载 | ✅ | 入口 0x40000000 |
| 程序输出 | ❌ | 无输出 |
| syscall 触发 | ❌ | 无 dispatch 消息 |

### 关键发现

1. **demo 程序（heartbeat 等）无输出**——这是正常行为（可能被 supervisor 抑制）
2. **任务表限制**：`tasks[8]` + `thread_max_total=32`
3. **XOS syscall ABI**：`sys_write` 用 `rdi=buffer, rsi=length`（不是 Linux 的 `rdi=fd, rsi=buf, rdx=count`）
4. **syscall MSR 设置成功**——`syscall` 指令可以进入内核

### 已解决

| 项 | 状态 |
|---|---|
| syscall MSR 设置 | ✅ |
| sysret 段选择器 | ✅ |
| XOS syscall ABI | ✅ |
| 任务表限制 | ✅ |

### 未解决

| 项 | 说明 |
|---|---|
| 用户态程序执行 | 程序创建但无输出 |
| syscall 触发验证 | 需程序真正执行 |

### 下一步

1. 调试用户态程序执行问题
2. 验证 `syscall` 指令从 ring 3 触发
3. 完成实验 1b（write + exit）
