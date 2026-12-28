# XOSBND1 启动载荷容器契约（v1）

字节布局自 2026-11-05 冻结。2026-11-29 F03 更新传输容量与流式生成入口，
保留 v1 字节布局；当前验收见对应工作日志，下面 §6 为历史测量。
对应设计见 [DU4 计划](../plans/daily_utilities_iso_payload.md)。本契约只约束
宿主生成器与用户态解析；**固件/loader/内核不解析容器**，继续把 ISO 根 `DASH.ELF`
当不透明字节经 `sys_boot_payload` 交付。PC EFI 也支持从 ESP 根加载同名文件。
同一 ESP 上的 AArch64 引导器跳过该 PC 载荷。

## 1. 目标与非目标

- **目标**：在单一 ISO 载荷文件中携带 dash ELF + bootstrap xypm XPK + 日常工具 XPK
  等有界成员，供用户态启动安装器校验，按成员类型安装或暂存。
- **非目标**：签名与发布者身份（摘要只检损坏）；内核内包解析；绕过 P2 维护门禁的
  授权；自动升级旧 dash ISO；改变 `sys_boot_payload` ABI。

## 2. 字节布局（全部小端）

### 2.1 头（固定 64 字节）

| 偏移 | 宽度 | 字段 | 约束 |
|---:|---:|---|---|
| 0 | 8 | `magic` | ASCII `XOSBND1` + `NUL`（`58 4f 53 42 4e 44 31 00`） |
| 8 | 4 | `version` | `u32` = **1**；未知版本拒绝 |
| 12 | 4 | `member_count` | `u32`，**1..16**（首版） |
| 16 | 8 | `total_bytes` | `u64`，等于容器文件总长；当前 BIOS ISO 单 extent 传输上界 `0xfffff800`，实际还须容纳于可用 RAM |
| 24 | 4 | `names_bytes` | `u32`，名称区字节数；`≤ 2048` |
| 28 | 4 | `reserved0` | 必须为 0 |
| 32 | 16 | `reserved1` | 16 字节，必须全 0 |
| 48 | 16 | `reserved2` | 16 字节，必须全 0 |

### 2.2 成员表（每项固定 64 字节，紧跟头）

| 偏移（项内） | 宽度 | 字段 | 约束 |
|---:|---:|---|---|
| 0 | 4 | `type` | `u32`，见 §3；未知类型拒绝 |
| 4 | 4 | `name_off` | `u32`，相对名称区起点；`name_off + name_len ≤ names_bytes` |
| 8 | 4 | `name_len` | `u32`，`1..127` |
| 12 | 4 | `reserved` | 必须为 0 |
| 16 | 8 | `data_off` | `u64`，相对**容器起点** |
| 24 | 8 | `data_len` | `u64`，`≥ 1` |
| 32 | 32 | `sha256` | 数据区 32 字节 SHA-256 |

布局顺序：`header(64) | entries(64*count) | names(names_bytes) | data…`。
名称区与数据区之间可有 0–3 字节填充使 `data_off` **4 字节对齐**；填充必须为 0。

### 2.3 名称区

- 紧凑拼接的 ASCII 可打印名称（`0x20..0x7e`），无 NUL；每个名称必须是**单个 FAT
  文件名**：不得含 `/`、`\`、`: * ? " < > |` 或控制字符；不得为 `.`/`..`；不得以点或
  空格结尾；不得使用 DOS 保留名（`CON`/`PRN`/`AUX`/`NUL`/`COM1..9`/`LPT1..9`）。
- 同一容器内名称按 ASCII 大小写折叠后唯一（FAT 大小写不敏感）。
- `type=5` 的 `<name>` 是 `/usr/bin/<name>` 的安装文件名，因此受上述路径约束，且不得
  为 `dash`（该目标保留给 `type=1`）。其他类型的名称只用于诊断与 staging 文件名。

### 2.4 数据区

- 各成员 `[data_off, data_off+data_len)` **互不重叠**，且完全落在
  `[names_end_aligned, total_bytes)` 内。
- 成员按 `data_off` 升序排列（生成器保证；解析器校验无重叠即可不要求顺序）。
- 间隙填充为 0。

## 3. 成员类型（首版冻结）

| type | 名称 | 数量 | 内容 |
|---:|---|---|---|
| 1 | `dash_elf` | **恰好 1** | 合法 ELF64（`0x7fELF`），作 `/usr/bin/dash` 候选 |
| 2 | `bootstrap_xypm` | 0..1 | 合法 `.xpk`（ustar 子集，见 packages.md P0 v1） |
| 3 | `daily_tools_xpk` | 0..1 | 合法 `.xpk` |
| 4 | `auxiliary_xpk` | 0..N | 合法 `.xpk`；首版允许但生成器默认不产出 |
| 5 | `tool_elf` | 0..N | 合法 ELF64，装入 `/usr/bin/<name>`（如 bootstrap `xypm`）；名称唯一 |

- `type=1` 缺失、或 `type∈{2,3}` 重复出现 → 拒绝。
- 数据魔数校验：type1/type5 前 4 字节 `7f 45 4c 46`；type∈{2,3,4} 前 5 字节 `ustar` 出现在
  偏移 257 的 ustar 标志（或按 xpk v1 规则校验 tar header checksum）。
  校验失败 → 拒绝，**不得**把整个容器当 dash 执行。

## 4. 解析器必须拒绝

未知 `version`/`type`；`member_count`/`names_bytes`/`total_bytes` 越界或溢出；
头/表/名称/数据越界；成员区重叠或与头表重叠；名称非法或重复；`reserved≠0`；
SHA-256 不符；type1/type5 非 ELF；type∈{2,3,4} 非 xpk（偏移 257 无 `ustar`）；
名称非法/大小写折叠后重复/type5 名为 `dash`；`dash_elf` 数量 ≠1；
`bootstrap_xypm`/`daily_tools_xpk` 重复。拒绝时不得部分安装、不得回退执行容器字节。

## 5. 与现有机制的关系

| 机制 | 关系 |
|---|---|
| `sys_boot_payload(off, buf, len)` | 按不透明字节分块拷贝；总长与物理地址来自经验证的动态 RAM 载荷描述符 |
| `boot_install`（PC 内置用户程序） | 在同一个维护写租约中完成来源固定、全容器校验与逐文件写入。裸 ELF 仅在缺少 `/usr/bin/dash` 时安装 |
| 通用 ELF reader | 内存、内置模块和文件源共用逐页装载；不再要求 128 KiB 整体缓冲。容器不作为 ELF 执行 |
| P2 xypm 安装 | 容器只负责**运送**；安装仍走 P2 门禁/租约/journal |

### 5.1 启动顺序与写入权限

supervisor 先检查 `transaction`、`txdata` 和 `transaction_commit`。发现恢复材料或无法
确认其缺失时，只连接 Files 供诊断，跳过启动安装和 `hello.elf` 初始化。
有可用载荷时先停止启动演示，通过 `sys_process_guard` 建立准入屏障，再从内置映像目录
启动 `boot_install`。Files 只向此会话指定的 worker 发放维护写租约。

仅 supervisor 调用 `sys_boot_payload`。两条私有管道连接 worker 的 fd 0 和 fd 2，
fd 1 用于诊断。先传长度，再按请求传输有界分片。引用型 `XOSBREF1` 由 worker 获得
租约后固定源文件并校验全文件摘要。所有成员均通过格式和摘要检查后才创建目录，
逐文件提交时保留已有文件。发现同名同长但摘要不同的成员即报冲突。

worker 关闭源后回报结果。supervisor 检查状态、数量和每个暂存路径，等其正常退出，
复查恢复标记，由 Files 完成同步并释放写租约，最后解除准入屏障。正常拒绝的载荷
打印 `boot installation incomplete`，无暂存路径交给后续包安装。通信中断、worker
异常及清理失败保留恢复门禁。通过检查的 XPK 仍逐个交给独立的 xypm 维护会话。
单文件替换只保证该文件的提交，写盘中途失败时可在下次启动按摘要重试。

## 6. 实测基线（2026-11-05）

| 项 | 值 |
|---|---|
| `image_buffer`/`spawn_buffer` | 131072（128 KiB） |
| `iso_payload_max_bytes` | 33554432（32 MiB） |
| dash.runtime | 277064 |
| xypm.xpk | 1382400 |
| daily_utils.xpk | 11458560 |
| idna.xpk | 368640 |
| 合计（候选组合） | ≈ 12.9 MiB ≪ 32 MiB（含容器头/表余量充足） |

## 7. 边界

F03 的文件生成器 `build_files` 与 `parse_file` 使用有界分块和定位读取，不把
整个容器复制到 Python 堆。安装继续经固定缓冲与 Files staging/journal；格式
范围、内存放置、磁盘空间与维护授权分别验证。旧版本可以继续拒绝大于旧预算的
容器，因此大容器要求匹配的新 loader/kernel/installer；字节布局不变不等于旧
实现获得新容量。详见 [boot_streaming.md](boot_streaming.md)。

- 本契约为工程冻结，不是安全证明；摘要不提供 authenticity。
- DU4 的空盘安装、重启复用、失败恢复与 P2 安装矩阵保留各自冻结证据，见
  [DU4 交付记录](../plans/daily_utilities_iso_payload.md)。本轮大载荷资格另见
  [F01–F09 整合验收](../work_log/4fa47c5e_foundation_integration_acceptance.md)，不改绑旧结果。
