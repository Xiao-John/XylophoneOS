# 35f45c16 F08 与 VMA 配置的完整构建透传

## 分支与实现

独立 F08 整合分支基于准备好的 F07 `657ba0d0`，移植 F08
`a4272add` 与 `fba5c6f5`。FAT 依赖修复已在 F07 中，不重复移植
`88e220e8`。普通 system、native SDK、线程 SDK 和 glibc SDK 同时接受
FD、匿名 VMA、其他 VMA 三个配置；共用 helper 首个位置参数仍为 FD，
两类 VMA 使用命名参数。保留 F05 查询、F06 mode 2 和 F07 所有清单字段。

整合审阅发现两个实际缺口：GNU shared runtime 仅从 C SDK 清单恢复 FD，
会把非默认 VMA 预算恢复为源码默认；随后 native PIC 的私有头又会盖回源码
默认 profile。现在 shared runtime 读取完整策略，验证实际安装 profile 与
生成策略完全一致，GNU 与 native PIC 都保留选定配置。静态 terminal adapter
使用同一份安装 profile，缺失时明确失败。生成器本身也纳入两个构建输入摘要。
旧 SDK 缺少完整策略时需要重建，不沿用未知或不匹配的容量资格。

## 实际宿主验证

生产源固定为 `e04471bcd1d57ee39c38df2347655f451328df88`，树对象
`58cc2fa096ea4c349b0f0517e6a65b730d4205ec`。宿主 GCC/G++ 14.2.0：

```sh
python3 tests/resource_profile_integration_host.py --output build/f08_mixed_integration_host
python3 tests/descriptor_profile_host.py --output build/f08_descriptor_integration_host
```

混合 FD512／匿名 VMA512／其他 VMA1024 检查全部 29 项通过。调用实际普通
native builder 到首次 assembler 之前，确认输出头与策略一致；直接调用生产
GNU profile staging，并验证原生私有头覆盖逻辑。生产 getrlimit/getdtablesize
与 VMA 模型 fixture 均用同一混合策略编译执行，VMA 同时通过 ASan/UBSan。
四项宏覆盖、缺失字段、不同 SDK 头、关联 FD 预算不一致及三个 builder 的
非法 CLI 配置均明确拒绝。独立 FD 查询的 32、256、512 三种配置也通过。

公开报告 `docs/reports/f08_profile_integration_host_20261129/` 使用平铺清单，
源摘要、数值、结果保持不变；宿主路径参数化并保存转换前后摘要。旧报告原样保留。

## 未运行和交接

本组只准备和核查整合接口，没有构建 GNU runtime、目标 system 或运行 QEMU。
原 F08 真实客体证据仍绑定它的独立源提交，不能把它转记为本整合树资格。
准备分支差异明确为 `657ba0d0..HEAD`，内核 tasks.cpp 没有 F08 增量。
汇总者负责独立 PR 映射，再在合并全部模块后的新冻结树重建 system 与 GNU SDK，
运行 FD512、VMA512/1024 和 GNU128 线程等实际客体验收。
