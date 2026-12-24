# MWH 跨核映射、回滚与上下文恢复

## 来源

| 目的 | 实现提交 | 本地系统与 SDK 构建 ID |
| --- | --- | --- |
| 观察缺失应答 | `b8a2085b90ab503dd618e7b11b2864751d74bb0d` | `3d3a964fae5c1c6e` |
| 独立复验八轮帧恢复 | `133c1885b74ee4ce8994e09460dccca474ba6a12` | `d023e1ed53c96446` |
| 最后一页与页表一次失效、消费者恢复 | `53670278e366b2883dfae4f9e87c9638f1e34436` | `77e8b43712f5258d` |

本地使用 QEMU 11.1.2、GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02。
三次均逐项核对系统源码与 Git，并比较已生成镜像和 SDK 清单。最终系统包括
2778 项源码输入，ISO SHA-256 为
`fd6b1d7cef0974146d49484f04701eea15e4cc19e0a224de6b22e5d15ea3f908`，
本地 SDK manifest 为
`ae0b28aef647b0308ddc9702d54a04aca5a86a4b338297b0cb6260ec326065f7`。

[首次 CI](https://github.com/Xiao-John/XylophoneOS/actions/runs/49118030045)
和[最终实现 CI](https://github.com/Xiao-John/XylophoneOS/actions/runs/49119574191)
分别用 QEMU 11.1.3 执行单核 45、四核 38、两套动态各 21 项，全部通过。
两次均核对 Git 合成树与对应实现相同、归档摘要与 ZIP 内容、报告源码与基线。
归档身份见 first_ci_receipt.json 和 ci_receipt.json。首次存四核原生记录，
最终存四组报告与串口。两套 SDK 清单分别绑定，最终 CI ISO 与本地相同。

## 观察与处理

1. first_repeat_1 至 8 均执行相同的 4 核集成子集，每轮 pages_tls 和四种
   live_vm 场景。第 2、6 轮 op9 返回 resources。发送核在 IPI 派发后观测到
   10,677,042 和 10,000,799 ns，此时复查同一组票号，仍缺相应目标的应答。
   两次失败后的空闲页、任务与完成记录都恢复到 129327/3/1。第 8 轮出现
   一次 25,755,479 ns 的失败采样，紧接的 op9 成功。旧实现中叶页移除和空表
   剪枝分别失效，一次失败采样不能直接推断应用返回值。以上时间包含虚拟机调度
   的影响，无法测得物理 IPI 延迟。first_targeted_1 和 first_native_4 分别为
   单核 5 项和四核完整 38 项。
2. frames_1 为单核一次，frames_2 至 6 为四核连续五次。各轮执行八次真实
   活跃同伴下的独立工作线程帧恢复，分别核验新令牌、旧帧拒绝、TLS、通用及浮点
   寄存器。五次四核均记录至少一个 cpu 与 owner 不同的实际恢复。原失败见
   [远端上下文恢复记录](../mwh_remote_context_frames/README.md)。
3. repeat_1 至 8 加入 context_frames。每轮 6 项，其中四种 live_vm 共 83 次
   页操作。8 轮的 664 次计划操作均取得远端成功记录。663 次首次完成，第 2 轮
   live_vm_none_fault 的第 3 步 op9 首次返回 -7。保留原 10 ms 时限，报告的
   首次缺应答采样为 13,572,284 ns。应用让出执行后核验同伴进度与原页首字
   610839777，再以原受控事件令牌发起新请求并成功。该案标记为
   passed_after_recovery。其它测试不改写这次首次失败。
4. strict 另起四核，启用 `--strict-page-updates`，83 次首次完成，其中
   82 次有远端成功记录。单核 targeted_1 六项，四核 native_4 完整 38 项，
   以及最终 CI 原生矩阵均无页请求重提。单核基线 129328/3/1，四核 129327/3/1。
   smp_vm 为四核普通线程生命周期与 fork、COW、保护和释放，两个场景均精确回收。

## 复验

```sh
python3 tests/tlb_rendezvous_host.py --sanitize --output "$OUT/tlb"
python3 tests/mwh_page_update_host.py --sanitize
python3 tests/foundation_vma_host.py --case continuation_grant_teardown --sanitize --out "$OUT/vma"
python3 tests/mwh_execution_domain_guest.py --system "$SYSTEM" --cpus 4 --integration \
    --case pages_tls --case live_vm --case live_vm_read_fault --case live_vm_none_fault \
    --case live_vm_unmap_fault --case context_frames --output "$OUT/trial"
python3 tests/smp_vm_recovery_guest.py --system "$SYSTEM" --output "$OUT/smp"
```

host.txt 涵盖生产页表和 70 组用户态重提边界，continuation.txt 是实际页表下的
取消和授权释放回归。cross.txt 为八个通用源文件的 AArch64 编译检查。
license.txt 记录完整许可检查因既有 tests/f25_wait_handshake_model.py 缺 SPDX 停止。
本组只覆盖有进展的处理器、有限实例与单页操作，未验证核失效恢复或真实硬件时延。

[帧恢复 CI](https://github.com/Xiao-John/XylophoneOS/actions/runs/49119447254)
另在 `133c1885` 的同树合成提交运行 45、38、21、21 项。核验与上述两次 CI
一致，frames_ci_4 为其中的四核原生报告与串口，frames_ci_receipt.json
绑定归档、合成提交和 SDK 身份。
