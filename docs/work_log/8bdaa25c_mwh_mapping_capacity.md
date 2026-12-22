# MWH F14-M VMA 容量耗尽与恢复

2026-12-14。复用 F14-I 新增 op31–34、原 op8/9 与 J 的 memfd 生命周期。
主 agent 负责代理中失败结果、回滚与清理、契约与正式验收。vm_coverage 独占
quota_stage 下 memfd_probe.c、mwh_dynamic_guest.py 和 mwh_descriptor_output_test.py。

2026-12-22 收尾。执行源码 `c177071a`，构建 `b9849cce4fa984b3`。
本地与 CI 各完成 159 项。命令、范围、资源回收与许可检查结果见
[联合验收](../reports/mwh_shared_pages/README.md)。
