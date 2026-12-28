<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->

# XEW 资源配置与同进程多线程并行

2026-12-28，`codex/xew_adaptive_threads`，起点 `abbeed29`。
[使用说明](../../tools/xew_macos/README.md) · [Apple 平台](../contracts/apple_virtualization.md)
· [线程契约](../contracts/threading.md) · [实机数据](../reports/xew_adaptive/README.md)

## 平台与调度

Apple EFI 和 AArch64 内核配套更新。私有交接页在偏移 1632 传递 136 字节拓扑。
16 个槽位对应 GICv3 SGI 的低位目标列表。每个次级核心有带保护页的独立栈。
高位 PCI BAR 的检查范围扩展到 64 GiB 物理地址边界，继续排除实际 RAM。
这解决了大内存机器的 BAR 超出原 20 GiB 窗口后无法进入 Xsh 的问题。

宿主按活动处理器数和四分之一物理内存创建实例。空闲次级核心降低定时器频率，
新建进程和工作线程按轮转顺序选择空闲核心，通过 SGI 提前唤醒。
共享内核入口使用原子竞争，空闲时允许任意就绪核心获得锁，减少宿主暂停
排队核心时的等待。用户态可并发执行，内核入口仍然串行。

同地址空间的并行执行要求页表更新覆盖全部驻留核心。进入内核时发布已保存
用户上下文的标志，持锁核心可发 SGI 并等待远端到达入口。持锁期间远端无法返回 EL0。
跨批次更新使用现有页表租约阻止其他线程重新进入，延后尚未执行的系统调用或故障。
进程结束时通知所有远端核心，等最后的执行引用撤销后再回收。PC 保留进程级调度策略。

首轮交替触发退出和线程异常时，部分等待线程没有恢复。远端唤醒已发布，等待线程
在所属核心消费结果前仍显示阻塞。批量 wake 反复选中同一代次，提前耗尽计数。
现在只选择没有发布结果的等待者。测试要求同一进程的八个工作线程先全部阻塞，
第一次唤醒返回八，立即再次唤醒返回零。逐个检查 TID、PID、TLS、计算值和 join。

## 空闲策略

常驻控制器在主执行器上串行处理暂停、恢复、停机和新请求。默认空闲五秒暂停。
转换中的首个请求保留原连接并在恢复后提交一次，状态查询可直接回答。
手动暂停、活动请求、输入未交付、已接入或断开但仍存活的 Xsh 会话分别处理。
可选的 `XEW_IDLE_ACTION=stop` 经 Files 同步后结束常驻进程，下一次命令从工作盘冷启动。
自动暂停保留内存，运行中的 vCPU 数和内存容量固定。历史长连接用例关闭自动暂停，
独立实测覆盖短超时和默认包的空闲策略。

## 验收

```sh
make smoke_xew
d=build/xew_auto
python3 tests/tlb_rendezvous_host.py --output "$d/tlb" --sanitize
python3 tests/xew_adaptive.py --output "$d/adaptive" --memory 24576
python3 tests/xew_smp.py --output "$d/processes" --cpus 4
python3 tests/xew_adaptive.py --output "$d/paired" --paired 10
python3 scripts/build_aarch64.py --build-dir "$d/virt"
python3 tests/aarch64_boot_smoke.py --build-dir "$d/virt"
python3 scripts/build_aarch64.py --trusted-virtio --build-dir "$d/work"
python3 tests/aarch64_sdk_host.py --system "$d/work"
python3 tests/aarch64_native_smoke.py --system "$d/work" --denied "$d/virt"
```

实机使用 Apple Silicon，macOS 27.3，10 核、24 GiB。独立 SDK 生成原生测试程序，
每线程完成两亿次整数迭代，主线程在压力用例中反复提交、保护和解除 128 页映射。
另外交替执行进程提前退出与工作线程故障，分别检查退出码 37 和 126，再运行 hello。
QEMU virt 单核独立回归。x86-64 使用宿主页表夹具，本次未运行 PC 客体。

最终客体 `86c87824e617f187`。宿主四组、Apple 实机 36 组、独立包八组，
两种平台 SDK 各六项、QEMU 固件三项与五次启动的 14 项原生回归通过。
固定内存交叉计时加速 4.67 倍。独立包 104 个文件，1054564 字节，
SHA-256 为 `e18961711167927903186b65e0e9a08de862fcdf7eb670136f63f4679fd31b8a`。
Swift 链接器报告本机 CommandLineTools 搜索目录警告，签名和重定位检查通过。

许可检查通过 2688 个源码。公开增量结果 PUBLIC_READY，人工核对临时路径命中为
常驻测试按当前 uid 生成的本机控制端点。新增报告和索引内原始字节逐一核验。
全仓清单检查仍有 19 项既存失败，涉及的 12 份清单均与起点逐字节一致。
