# MWH F13-C1 受控用户现场资格

基线 main `4c5ff4ee`，执行源 `7ccdb5b2b62b7f40cebc804c0cba240a7dd1eb35`，
system/SDK build `9844bd656887db44`。sys128新增op21–23，指定broker可读取
已delivery上下文并完整预检后单次恢复；Linux策略由后续用户态模块解释。
[接口与限制](../../contracts/mwh_context_frames.md) ·
[命令和交接](../../work_log/624f0a9d_mwh_context_frames.md)

| 验证 | 结果与实际范围 | 原始证据 |
|---|---|---|
| 本地1 CPU通用 | 37项；包含三组100轮、35秒等待及完整现场往返 | [报告](static_1.json)、[串口](static_1.serial.txt) |
| 本地4 CPU通用 | 30项integration；实际cpu3到owner0恢复 | [报告](static_4.json)、[串口](static_4.serial.txt) |
| 本地动态消费者 | 单核/四核各10项；每组两次未修改glibc pthread | [单核](dynamic_1.json)、[四核](dynamic_4.json) |
| 固定QEMU11.1.3 CI | 通用37/30项；动态各10项；cpu2到owner0恢复 | [通用1](ci_static_1.json)、[通用4](ci_static_4.json)、[动态1](ci_dynamic_1.json)、[动态4](ci_dynamic_4.json) |
| 生产helper host | 2378项断言及ASan/UBSan通过 | [日志](host_sanitizer.log) |
| 既有线程consumer host | 命名空间及robust退出sanitizer通过 | [日志](threads_host_sanitizer.log) |
| 构建输入与Git | 全2762项与执行源一致 | [核对](source_check.json) |

现场夹具实际执行GPR/RIP/RSP/RFLAGS/FS与x87/XMM往返，含处理函数式RSP%16=8、
bit63为1的RAX、FCW/MXCSR改值、新token恢复旧现场、错身份/权限/保留位后同token
重试、未发布上下文回滚以及活计算同伴。四核检查直接读取新增frame_restore日志，
并要求实际cpu!=owner；随后目标执行观察指令核对恢复结果。每例页/任务/完成项精确
恢复：单核129329/3/1、四核129328/3/1。动态pthread继续核对真实对象范围内park与join。

CI [48238483621](https://github.com/Xiao-John/XylophoneOS/actions/runs/48238483621)
运行head `7ccdb5b2`，checkout为合成merge `65ea41f086bce004be26d661da91601473ee633c`。
所有原始报告、串口从实际artifact下载并逐字节复制。本地QEMU11.1.2；CI使用
11.1.3。相同pthread ELF在Linux与锁定官方loader/libc退出0，七类行为标记通过，
对照回执保存在CI动态报告。两处ISO、SDK和工具摘要分别绑定，资格范围独立。

首次本地四核运行记录[失败](first_four_cpu.json)及[原始串口](first_four_cpu.serial.txt)：
30项行为和回收都通过，但只有cpu2/owner2恢复，未满足远owner证据门。原件保持
failed。修订夹具以实际heartbeat确保同伴运行，远owner断言继续保留。相同初版源
CI曾取得远owner成功，其成功不覆盖这次本地失败。

[license_audit](license_audit.log)仍在主线已有f25_wait_handshake_model.py缺SPDX处
失败；此前材料和SDK副本检查已完成。本组未新增第三方依赖。
DAZ现场snapshot拒绝仅host覆盖，线程SDK完整重建、异步capture/park中断、
Linux signal frame/sigreturn、受控fork/exec/wait、同进程SMP与微信仍未验。

[资格边界](qualification.json)、[复制来源](provenance.json)和
[平铺清单](manifest.json)共同保留执行身份及证据范围；Git提交为字节完整性根。
