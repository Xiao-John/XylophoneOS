# XOSBND1 启动载荷容器契约（v1）

字节布局自 2026-11-05 冻结。2026-11-29 F03 更新传输容量与流式生成入口，
保留 v1 字节布局；当前验收见对应工作日志，下面 §6 为历史测量。
对应设计见 [DU4 计划](../plans/daily_utilities_iso_payload.md)。本契约只约束
宿主生成器与用户态解析；**固件/loader/内核不解析容器**，继续把 ISO 根 `DASH.ELF`
当不透明字节经 `sys_boot_payload` 交付。

## 1. 目标与非目标

- **目标**：在单一 ISO 载荷文件中携带 dash ELF + bootstrap xypm XPK + 日常工具 XPK
  等有界成员，供用户态 supervisor 校验后分别安装/启动。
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
| `install_boot_dash()`（file_ui） | 保留旧入口名，分派至 `install_boot_payload()`；容器先验证再逐成员处理，不把整个容器写入或执行为 dash；非容器 ELF 保留旧路径 |
| 通用 ELF reader | 内存、内置模块和文件源共用逐页装载；不再要求 128 KiB 整体缓冲。容器不作为 ELF 执行 |
| P2 xypm 安装 | 容器只负责**运送**；安装仍走 P2 门禁/租约/journal |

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
