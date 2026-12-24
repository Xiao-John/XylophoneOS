# MWH 远端执行上下文恢复覆盖

2026-12-13。#656 的文档提交触发 CI，四核 38 个命令完成后只观察到一次同核帧恢复。process_lifetime 负责暂存 context_frames.S 和 context_frames_broker.hpp，主 agent 负责原始证据、运行器、集成和复验。
