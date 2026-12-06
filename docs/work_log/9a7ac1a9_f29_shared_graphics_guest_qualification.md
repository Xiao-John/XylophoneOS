# F29 · Shared graphics guest qualification

最终状态：原定 G3 **8/8 真实客体通过**。首次发现的 PCI 空页表残留由 #583
修复后，仅按原范围重跑一次；没有放宽精确资源回收断言。公开的
[最小 receipt](../reports/f29_graphics_20261206/receipt.json) 与
[原始串口](../reports/f29_graphics_20261206/serial.log) 记录最后结果。

## 组合与输入

图形实现按模块分别提交：输入隔离/活动区域复制 #558，共享上传 grant/SDK/服务
#570，drawable 首窗保底/借用归还 #575。本次补真实客体证据，使用包含以上代码、
并行用户态 PCM 和普通应用资源域实现的同版系统/SDK；没有用宿主模型替代客体。

- 组合 build ID：`b095958228667d05`。
- ISO SHA-256：`e0db80dc231d66f303636d66e74ddf0f6cd8b04a28a4ea7ce1f373e8b9da7a35`。
- 独立普通 SDK fixture receipt：`fb1a8f674a478a756347b0f08025c0af3f50cf7a3589bebc2a53563aa4caf420`。
- SDK tree SHA-256：`7905f5e16b9c2c3e94a093e87403a5f519ad8b0342bf6848c3bbde1a088d8e41`。
- GCC/NASM/QEMU 采用仓库锁定的 Linux host SDK，版本16.2.0/3.02/11.1.3。
  后台编译另用冻结 v0.0.2-1103 的 **XOS-native** gcc/cc1/as；发布 manifest
  SHA-256 为 `8288138e416394f69111ca48c939f4d19f8cf6289c24e46973073648159e2bfe`。
  runner 对 manifest 核冻结资产摘要，对每工具核 guest_files 摘要。

`tests/mobius_foundation_guest.py` 接受显式外置 system/fixture/native-seed/output，
`--pcm` 选择同 guest 的真实 Virtio PCM。它验证编译源码/镜像/SDK/fixture绑定，
在新工作盘导入工具和一份纯 C translation unit，用 `spawn-command` 的原有创建权
运行原生 GCC，不把 host 交叉编译器或空转负载称为客体编译。

## 首次实际客体结果

首轮整体状态为 **failed**，保留失败原因，没有把部分通过改写成整体成功。
以下五项在同一 QEMU guest 中已经完成：

1. 24 轮真实 sys88 acquire/map/release；client 的 manage 被拒绝；刻意保留的旧
   holder 经服务撤销后不能重新映射。随后 free/tasks/completions 精确回到基线。
2. 一客户端占五 drawable 后，另外两个独立进程仍各创建首窗并显示正确颜色；
   总使用七槽；借用者退出只释放自己的五窗，其余窗口继续工作。
3. GCC 与 PCM 进程在真实 `ps` 中仍活跃时，左窗收到真实键盘/指针输入，右窗
   未收到该按键；共享 tile 的局部 damage 和焦点后的层级像素正确。
4. 共享 tile 写私有 staging，提交前屏幕保持旧 front；cancel、再次写入和 commit
   后的像素均正确。
5. 客体 GCC/cc1/as 完成实际 translation unit，GCC wait 状态为 exited code=0。

PCM 客户端报告 `PCM_PROBE_PASS frames=240000 underruns=278`。这是有限真实设备
输出，不声明无欠载。随后另一窗口在 pending frame 中 fault、同位新进程重新
打开共享窗口、正常关闭均完成。全局精确回收断言发现少一页：实际
`free=121400 tasks=4 completions=2`，基线 `121401/4/2`，因此停止首轮后续场景。
首轮没有执行最终 service-loss、导出 object 或标记全回收成功。

原始串口日志 SHA-256：
`6ad06f2772f4c1bb2ff7468a8c70e5dfb7dba68cf2ab15c435f94a6a589e5df8`。

## 一次定向定位

同一镜像另外只运行短场景，不重复长 TU：初始 `129523/2/0`，启动图形后
`121401/4/2`；三个共享客户端全部退出后仍为 `121401/4/2`。接着仅启动 PCM、
播放100毫秒、停止服务后变为 `121400/4/2`；图形服务退出后 `129522/2/0`。
这个差异在没有运行 GCC 的情况下出现，定位到 PCM 首次使用路径，排除了本轮
多客户端共享图形回收与 compiler；未把一页自动当作泄漏或正常缓存放过。

根因随后定位为 PCI reset observer 的临时 MMIO 窗口第一次分配共享 kernel
leaf PT，普通 unmap 没有回收空的 kernel leaf。#583 只在该窗口回收已空 leaf，
保留活跃邻居与上层 PD。它不是 PCM 数据、DMA缓存或 supervisor 的正常长寿页。

## 修复后同版完整闭环

组合验证基线 `42d8a0f73f1bcd002d2e5ab7d95ce58b2dfb2ace`，tree
`3ea32110e199e097150d272341754a46a8895e40`，保留各独立模块 PR 的交付。
本 PR 只增加 runner、工作记录与必要证据，不重复这些生产代码。

- build ID：`4b8cf98237493d89`。
- ISO SHA-256：`7f429f76d115c43b9fb24175c310c7001064bb5925547fc01bc43807b803173a`。
- fixture receipt：`cc23d57b3af9779f15ecd04cb406db02d4901bbdad1e59b657a0b953ba93ab0b`。
- SDK tree：`e2d262712e024f83f606b7a0ffe9c9950e6bc1ebf05b16162d1c2bfab24aa3e5`。

原先五项全部再次通过；新增的通过结果是原场景尚未到达的尾部，不是新验收范围：

- 一个 shared owner 在 pending frame 中 fault，另一个窗口画面、输入和共享上传
  保持；新进程在回收槽重新接入，全部 client 正常退出后精确回到服务基线。
- 直接终止 compositor，存活 client 观察 service lost 并释放剩余 shared holder。
  display 随后停止，初始和最终 `(free,tasks,completions)` 都是 `(129523,2,0)`。
- 原生 GCC 输出成功导出为真实 x86-64 ELF ET_REL，226808 字节，SHA-256
  `3412aa980b50638ca940f9262eba02ff75c003f661bbe784779115b1ca61211b`。
- 同 guest 的 PCM probe 实际接受/消费240000帧，报告272次欠载；捕获共370560帧，
  48 kHz、双声道、S16LE、peak4000。多出的设备帧包括补静音，不改称有效音频帧。
  原始 WAV 保留 QEMU streaming size=0，另生成只修长度字段的可播放 WAV。
  不声明无欠载、物理声卡资格或硬实时延迟。

最终 runner report SHA-256：
`117c61835433b379c8f61c967d1904fb4ab67d152cf957337969b8de4375cc71`；
原始串口 SHA-256：
`a59d548dc06ca64a2d92269baceabf8f9df757ba9c1b36d38454150fd8e945e7`。
结束时再次校验完整源码/产物/SDK/fixture binding 通过，未用旧 guest 证据贴到新镜像。

![三应用共享窗口与 drawable 借用](../reports/f29_graphics_20261206/shared_windows_with_borrower.png)

![后台 native build 与 PCM 活跃时的输入和局部共享帧更新](../reports/f29_graphics_20261206/shared_input_during_native_build.png)

复现使用调用者指定的外置目录；native-seed 来自冻结 release 工具闭包：

```sh
python3 scripts/build_mobius_multiwindow_probe.py \
    --sdk "${XOS_SYSTEM}/sdk" --output "${XOS_FIXTURE}"
python3 tests/mobius_foundation_guest.py \
    --system "${XOS_SYSTEM}" --fixture "${XOS_FIXTURE}" \
    --native-seed "${XOS_NATIVE_SEED}" --output "${XOS_GUEST_OUTPUT}" --pcm
```

只有一份原定客体场景在具体缺陷修复后重跑；另一次短定位只区分图形与 PCM，
没有重复 GNU 编译、增加压力矩阵或运行全仓测试。功能交付见 #558/#570/#575，
PCM及集成依赖见 #567/#573/#577/#576/#579/#583/#584。F29 本轮图形基础与
编译/PCM共存闭环完成；物理 GPU/音频、长时间压力、新 GNU runtime 全量资格
仍不在本次结果范围。
