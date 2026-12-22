# F26 原生应用卷服务、认证授权与 SDK

日期：2026-12-06。基线：`c32ea349d3167d69fd2ffb67dbe4069672e30868`，
即打开引用／孤儿回收与快照空间复用 PR #580。分支：`codex/f26-files-service`。

## 问题与完成行为

已有持久文件核心只能由离线管理工具调用，应用进程无法通过 Files 使用它。
本组把同一生产核心接到封存的真实块设备区域，增加 Files op36、原生 SDK 和
Xshell `app-files` 消费者，闭合挂载、认证会话、描述引用、权限、同步与恢复。

- 构建封存应用区起点／块数；FatFs 容量裁到该区域前，应用 I/O 每次恰好一个
  4 KiB 块。默认关闭；拒绝与私有槽位 broker 布局重叠。
- Files 从内核会话取 PID、parent 和槽位，bootstrap 要求两个认证端点都匹配。
  新客户端没有默认权限；父进程只能向自己的直接子进程委派已有权限。
- 64 个会话句柄／128 个服务打开描述，真实 retain、clone、last-close、退出清理。
  猜测另一会话的句柄不能访问对象；健康挂载有打开描述时拒绝重新 mount。
- 读写、chmod、64 位截断、枚举、stat/fstat、append、rename/replace、unlink、
  sync 都调用生产文件层。替换后旧 open 仍读原对象；后续 chmod 不追溯撤回既有 open。
- 成功响应带持久卷 UUID、单调挂载代次、对象 ID 和内容代次。恢复撤销旧授权和
  句柄，编号不回绕。失败或格式错误不向 SDK 输出伪造身份或半帧数据。
- SDK 复用 Files 的同一会话锁、请求所有权和绝对期限；修改只发一次。
  flush 失败返回结果未知并要求恢复，不重放、不假报同步成功。
- 离线工具可按显式区域和受信 UID/GID 检查同一盘；新建盘工具只独占创建新文件，
  fsync 完成后发布，已有盘与符号链接不能被覆盖。

公共接口与旧版本行为见 [应用卷服务契约](../contracts/application_files_service.md)，
op36 与内层 v1 已登记于 ABI 表。没有新增 syscall、newlib 私有依赖或隐式格式化。

## 修改边界

生产实现位于 `src/user/services/application_files_service.*`、
`application_files_native.cpp`，共享载荷为 `application_file_abi.hpp`；
`application_file.hpp` 是原生 client，`application_file_shell.hpp` 为实际终端入口。
Files 分派、FatFs 范围、构建选项和 SDK 只增加该功能必要的连接。
原文件核心增加 constexpr 初始化、真实 synchronize，并修正 GCC16 严格编译发现的
4 字节名字长度窄化告警。没有在此切片引入其它 F24/F25/F27 的修改。

## 针对性验证

```sh
python3 tests/application_service_host.py --sanitize --output "$XOS_F26_OUTPUT/host"
python3 scripts/make_application_work_disk.py "$XOS_F26_DISK" \
  --fat-mib 16 --application-blocks 256 --uuid 00112233445566778899aabbccddeeff
xos-sdk --workdir "$XOS_SOURCE" /bin/bash -c \
  'python3 scripts/build.py --output-dir build/f26_service --application-volume-start 4096 --application-volume-blocks 256'
python3 tests/application_files_guest.py --system build/f26_service --work-disk "$XOS_F26_DISK"
python3 scripts/application_volume_image.py --region-start 4096 --region-blocks 256 \
  file-get "$XOS_F26_DISK" app-target 4294971390 13 "$XOS_F26_EXPORT" --uid 1 --gid 1
```

宿主 fixture 链接真实 Files 分派器、原生区域适配器、文件／卷核心和公开 SDK；
只替换块 syscall 与内核会话传输。ASan/UBSan 下 403 项断言通过，覆盖：
认证委派与缩权、跨会话拒绝、继承引用、打开后权限、替换与孤儿、远偏移／零洞、
部分页截断、恢复身份／句柄失效、错误响应拒绝、真实 flush 失败后的离线状态。

固定预发布 SDK 的 GCC 16.2.0 按仓库原生严格 flags 编译六个生产单元通过，
随后完整系统构建通过。工具链为 GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02、
QEMU 11.1.3，未混用 libc 头和库。

离线操作独占创建 16 MiB FAT 前缀＋1 MiB 应用区域；以 UID/GID 1 在
4294971390 偏移写入后，从同一区域导出逐字节相等，FAT 前缀 SHA-256 不变。
重复创建同一路径被拒绝，整张盘字节不变。

实际 QEMU 客体使用 ATA、单 CPU 和同一张显式准备的盘。第一轮经原生 Xshell
创建、远偏移写入、原子替换和 sync；关闭 QEMU 后第二轮重新启动。
冷启动读到相同对象 ID 2、长度 4294971403、内容代次 2，完整 `persistent-v1`
及前置两个零洞字节正确。该流程未使用测试专用 syscall 或客户端伪造身份。

客体使用当时并行工作树的完整源快照，包含 F24 已发布启动基础和 F27 源码；
该配置关闭 NVMe／VT-d。发布 index 只保留 F26 修改，客体清单明确绑定实际
2656 个源文件和 339 个构建产物，不把它写成一个不同独立树的完整资格。

| 证据 | SHA-256 / 身份 |
|---|---|
| build ID | `3b63c8ad98ed8978` |
| ISO | `9985659a4546493eed3c0702ce5d84aeb52411e6712128621dbc631dd4ab0d1d` |
| system manifest | `c789c486b587ddaca8735ed0fd6d494e435c19de1965ee53438302fd35e21ebb` |
| host report | `53e9c15f5d309aeefbb918b99b6d67fdf18843fc4afb3306206c30184fa90d90` |
| guest report | `0383930ab519a17893ea0fc13ec91fb2ad2487ba2c086daca9e55fd676c93564` |
| offline region report | `2263e14a077612e61d145f0cf28aa629a13be1928d7208bb5fc8f813ce258040` |
| first boot serial | `7deb728a910677c22813e8cb931ccb951e2245f2bc92bd9d94d9136a654831c4` |
| cold boot serial | `4dad5f54caa1589bc5dd3cc919a4f1751c8c91358a95d9d5b6fda3414595f18b` |

报告与盘可在调用者指定输出目录重建；关键结果及哈希保留于本记录。
暂存差异的 whitespace 与 public evidence path 检查通过。

## 后续切片边界

本组闭合服务使用路径，仍沿用 32 对象／24 个内联数据页的实验格式；真实大容量
数据分配正由独立 COW 盘上数据模块继续实现。F27 的显式设备恢复还需在其组合
分支接入应用卷 suspend/recover，避免保留旧缓存；相关接口已留在服务内部，
未把未接通的组合行为写成通过。共享可写映射、物理掉电和广泛混跑不属于这里的
客体证据，不能从普通 retain 或单次冷启动推导。
