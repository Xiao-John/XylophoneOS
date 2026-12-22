# MWH F14-M VMA 容量耗尽与恢复

2026-12-14。复用 F14-I 新增 op31–34、原 op8/9 与 J 的 memfd 生命周期。
主 agent 负责代理中失败结果、回滚与清理、契约与正式验收。vm_coverage 独占
quota_stage 下 memfd_probe.c、mwh_dynamic_guest.py 和 mwh_descriptor_output_test.py。
