# b7b0a932 · ClarkE local page link

2026-12-13。基线 `182b02be`。本组负责 `src/ports/webkit/page/link_local_page.py`
和 `tests/webkit_local_page_link_test.py`，为已构建的 WebCore 软件归档提供本地整页静态链接入口。

## 输入与链接选择

[两次局部链接](../reports/clarke_webcore_software_context_20261127/page_link_frontier.json)
在相同 23 个归档上分别加入 13 和 25 个单对象，观察到 2197 和 2266 个未定义符号。
加入的 12 个绘制和字体对象消除 18 个并引出 87 个。两组均缺失完整 WebCore 和 PAL
归档，JSC、WTF、bmalloc 摘要也和[完整图](../reports/clarke_webcore_full_archive_20261127/archive.json)
不同。完整图的 110 个符号来自 OOM 终止前的诊断，仅为下限。三次观察各自保留。

新入口按归档回执核对源锁、准备清单、编译数据库、CMake 缓存、Ninja 图、glibc C/C++
SDK、五个引擎归档，允许为新构建提供匹配的 `--archive-receipt`。用 WebCore 编译行
重编本地夹具及上游 `TestPage.cpp`，记录实际头依赖、对象、工具和各输入摘要。
引擎、外部依赖和 SDK 运行库放入同一 GNU ld 归档组，静态链接保持分段 CRT。
[字形探针首轮](b8dc9a24_clarke_webcore_font_stack.md)曾因 `--gc-sections` 丢失
`_init` 和 `_fini` 续段并发生启动故障，故整页入口沿用补丁 0014 的选择。

按魔数区分普通和 thin 归档。普通归档按 GNU ar 给出的成员偏移逐个查验 x86-64
目标对象，支持重名成员。thin 另按顺序对各成员原始 SHA-256 的二进制串求 SHA-256，
写入 `thin_members_sha256`，新回执可逐库给出此值用于复核。历史回执仅能匹配
thin 索引、长度和成员数，成员内容的本次观测无法回溯认证当年的对象。

`local_page_link.json` 区分准备、编译、链接、验证失败与链接成功。
`link_order`、`archives`、`sdk_link_artifacts` 和 `objects` 绑定输入。
失败时 `link_exit` 保留实际退出结果，`observed_unresolved_symbols` 和 `unresolved`
记录已观察的原始符号及全部输入中同名的引用与定义；nm 结果包含未被取用的成员。
各本地诊断文件至多保留 4 MiB，完整诊断流与落盘内容分别记录摘要。

## 验证与交接

Python 3.12.15、x86_64-elf GCC 16.2.0、GNU Binutils 2.47.20260726。
`python3 -B -W error tests/webkit_local_page_link_test.py -v` 通过 9 项。
真实小型目标测试覆盖循环归档单扫失败和同组重扫成功、两个未定义符号与截断日志、
同名长文件成员、混入 ELF32 拒绝、thin 成员改变、编译行与头依赖跟踪；
另核对不完整归档、错误配置、源锁和 SDK 拒绝。这些测试使用临时目录，未保留二进制。

本组未重编 WebCore，未执行完整页面链接或客体。下一步按
[本地整页流程](../../src/ports/webkit/page/README.md)恢复匹配的构建图与成员，
运行链接器，按成员查找缺少的真实平台单元。取得 `linked` 后再执行客体 DOM、
布局、像素与回收检查。

通过 `python3 src/ports/webkit/page/prepare_source.py --archive "$WPE_ARCHIVE" --output "$PREPARED_OUT" --patch gpatch`
重放了锁定的 49,565,492 字节发行包、17 份基础补丁、14 份软件补丁和目标平台文件。
GNU patch 2.8.1 全部零 fuzz 通过。生成的准备清单 SHA-256 为
`41395a19b600cbca8d05e34ddea48c6d9636c17ef10eb21b9f08c78b1649b233`，
与完整归档回执相符。当前本地没有那份归档及配套 Ninja 目录。

`tests/webkit_local_page_guest.py` 在启动前比较链接状态、目标 ELF、两层源锁及其
实际文件、链接器和编译驱动、归档回执、夹具与 SDK 身份。
`python3 -B -W error tests/webkit_local_page_receipt_test.py -v` 通过三项，
覆盖缺字段、字节变化、失败回执和源文件偏离；没有启动 QEMU。

CMake 4.4.4 与 Ninja 还会把数据库中的绝对 `output` 配上相对的 `-o`。
按同一编译目录解析两者后核对，9 项工具测试中的实编译用例已覆盖等价路径
与不同输出拒绝。启动前的三项测试一并复验。
