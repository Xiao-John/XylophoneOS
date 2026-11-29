# 863376d1 F01–F09 整合源冻结与联合验收入口

## 汇总范围

本分支只为联合验证准备共同源码；各模块仍通过各自 PR 交付，远端操作由汇总者
执行。主线基线 `de159d25` 已含 F01、F04、F05。合入准备完成的 F06/F07/F08
`963983b3`，保留主线的 F05 工作记录和冻结报告；随后合入 F02 `00c90e23`、
F03 `d5e39f75..3372aad1` 的最终差异，以及 F09 `82af6844`/`0b16ab7c`。
追加 F03 `ed03d1d6`、F06 `fb10dc1f`/`45c710c2` 和 F08 `90e89272`
的独立验收文档，旧报告保持原字节与原始源绑定。`docs/state.md` 继续由汇总者维护。

## 冲突解决与审阅

进程查询、128 线程高地址区、VM 容量查询和线程空页表回收均保留。
glibc SDK 安装全部资源、线程、VM 公共头；构建清单保留所有三组接口。
资源 helper 同时传播 FD 和两类 VMA 配置；GNU/native overlay 的额外修复见
`35f45c16`。`build.py` 同时生成 BIOS disk 引导器和匹配资源 profile，
profile 进入内核/SDK 编译与构建身份。

F03 合入后以其最终 `3372aad1` 的 image publisher 为准，保留一次捕获的
manifest、内核及 payload 身份、复制时一致性和发布前复核。先完成尺寸/几何
拒绝再计算 payload 摘要，避免对超出 Files 上限的来源先做无用全文件读取。
F04 共享有界 ELF reader 不回退；F09 epoch 与介质状态代码保持原模块字节。
`.gitattributes` 合并各报告限定的 raw serial 规则，不改写原日志。

逐文件核对了 26 个关键文件，分别与所选 prepared 容量、动态装载、F03 和 F09
源提交完全一致。主线 F05 报告、工作记录和 state 无差异；Python 构建/客体入口
语法编译通过。生产源码的唯一跨模块合成入口是已审阅的 `build.py`；其他冲突只
选择所需模块完整定义或合并安装头列表。

## 冻结前实际宿主检查

```sh
python3 tests/boot_disk_host.py
python3 tests/boot_payload_source_host.py --out build/final_boot_source_host --sanitize
python3 tests/kernel_copyout_host_test.py
```

磁盘发布/流式源宿主 9 项、生产 pinned reader 的 UBSan、真实页表的容量输出、
高地址线程 copyout 与线程回收三组检查均通过。日志在本分支的独立 `build/`
目录；更完整的容量整合证据分别为 `f07_integration_host_20261129` 和
`f08_profile_integration_host_20261129`，它们仍只绑定各自明确记录的源码。

## 冻结后实际联合验收

本记录初次提交时，联合构建和 QEMU 尚未运行。以下为之后针对实际冻结源码
`259b4b962ba48e509e72332fe1e74bb4520ec1c8`、tree
`7aeac27eea1f14ec0282ab287db79fcc2d4910b5` 新建并运行的资格；没有改绑
之前的模块报告。新文档位于该源码提交之外，生产、构建器和测试入口保持不变。

三个新系统分别为普通 ATA `946b7bec8a279878`、默认 VM probe
`e659f8d729c504e5`、modern Virtio instance 49 `755696607e880f6b`。
普通 ATA 与 Virtio 均采用 FD512／匿名 VMA512／其他 VMA1024；VM probe
保留默认 FD256／VMA256/512。另完整新建对应的 GNU static SDK，jobs=2，
状态 `static_sdk_built`。扩展普通配置的内核、native SDK、GNU sysroot 和
terminal overlay 生成 profile 字节完全相同；默认 VM probe 保留不同的默认
容量。完整 source/SDK/artifact 回执另行冻结。

| 联合入口 | 实际结果 |
|---|---|
| VMA capacity | 5 项通过：真实容量、严格 query、跨页只读输出原子失败、碎片耗尽回滚、拆合及精确回收；COW 输出另见真实 PTE host 检查。 |
| FD native/GNU | 两个 libc 各 2 次，共 4 次；每次 508 个不同文件、FD511、查询 512、耗尽时 O_TRUNC 保护和 alias/CLOEXEC，资源均恢复至 129338/3/1。 |
| GNU pthread | 扩展 128 线程两次、每次三轮，另 legacy join 与 detached/TSD 两次；共 4 次通过并精确回收。pthread_cancel 明确为 ENOTSUP。 |
| F04 动态 reader | 新 host fixtures 的 39 ordinary＋39 ASan/UBSan 项通过；同一普通系统 guest 的大闭包/BSS/RX、真实 RO/NX fault 与回收 3 项通过。 |
| F03 modern Virtio 单盘流式链 | 未通过：128-byte 引导引用与初次 40 MiB 全源 hash 已通过，但安装完成标记未在原 900 秒预算出现；后续 cold boot 与负控尚未执行。 |
| F01 内存与显示 | 同一扩展普通 ISO 的 1/5 GiB 客体均通过，5 GiB 下实际使用 4 GiB 物理页，各 23 项显示检查与精确回收。 |
| VM2/VM3 | 默认 probe 的 pages9＋foundation10＋lifecycle3＋native/newlib libc5，共 27 项通过。 |
| F09 三后端 | ATA3＋modern5＋transitional-modern5，共 13 项、8 次独立 QEMU；分区、冷启动读回和两 Virtio RO 全盘摘要保护通过。 |

首轮 FD 与 F03 在内核启动前遇到环境禁止 Unix QMP socket，均保留失败报告、
stderr 和空串口；新独立输出使用已有 `XOS_QMP_TRANSPORT=pipe` 重跑。
没有调整生产代码、测试断言或超时，也不覆盖失败结果。

F03 pipe 重跑在实际 Files 安装阶段持续写盘，最后因原 900 秒预算自然超时，
runner 已关闭 QEMU 并保存 `status=failed`。该失败与先前 QMP 启动失败分开
记录，原磁盘、payload、串口、镜像回执与 trace 均保留。此时联合资格仍未完成；
正在按实际 I/O 路径调查吞吐原因，不改写失败结果，不降低 40 MiB 用例。

首候选 `259b/609` 的冻结入口为
[foundation_combined_first_20261129](../reports/foundation_combined_first_20261129/README.md)，
其原始/公开摘要 ledger、完整压缩构建回执和唯一平铺 manifest 记录派生规则。
串口字节保真；包含机器路径的命令日志仅以明确的 XOS 参数替换对应路径。
内存、VM 和块设备的独立组合证据分别见
[memory](../reports/foundation_memory_combined_20261129/README.md)、
[VM](../reports/foundation_vm_combined_20261129/README.md)、
[block](../reports/foundation_block_combined_20261129/README.md)。
[source audit](../reports/foundation_source_audit_20261129/README.md) 核实 81 个选定源码
以及 ABI/文档链；384 个旧报告树原样保留，仓库原有 19 个历史清单格式错误
仍与基线完全相同，没有借本次验收改写或宣称全库格式通过。

未覆盖实机/云机、UEFI、SMP、长期压力、完整 4096-position VM2 sweep、
新 C++ thread SDK、Qt VM3、专用 COW2 parent-exit case、GNU shared online
128 线程与组合树重复的 64-process 耗尽。F04 使用有界解释器 fixture，
VM3 libc 使用 native/newlib；上述结果不等价于 GNU 动态加载器或完整 V1–V7
资格。每个旧模块验收仍只绑定其原记录的源码。

## 独立 PR 与发布源映射

九个模块保持各自独立 PR，合并状态和全局里程碑由 `docs/state.md` 汇总：

| 模块 | 独立 PR |
|---|---|
| F01 | [#477](https://github.com/Xiao-John/XylophoneOS/pull/477) |
| F02 | [#478](https://github.com/Xiao-John/XylophoneOS/pull/478) |
| F03 | [#482](https://github.com/Xiao-John/XylophoneOS/pull/482) |
| F04 | [#479](https://github.com/Xiao-John/XylophoneOS/pull/479) |
| F05 | [#480](https://github.com/Xiao-John/XylophoneOS/pull/480) |
| F06 | [#481](https://github.com/Xiao-John/XylophoneOS/pull/481) |
| F07 | [#483](https://github.com/Xiao-John/XylophoneOS/pull/483) |
| F08 | [#484](https://github.com/Xiao-John/XylophoneOS/pull/484) |
| F09 | [#485](https://github.com/Xiao-John/XylophoneOS/pull/485) |

联合验收使用本记录明确给出的本地冻结源 `259b4b96`。远端逐模块发布具有
独立提交身份；F09 最终发布准备源 `aacc2790` 的 `src/`、`scripts/`、`tests/`
与冻结源逐字节一致，报告不会把已执行构建的原始提交 SHA 替换为发布 SHA。
该准备树已公开为
[609aef3112b8250e5a8baa1b5fe2927b7c696234](https://github.com/Xiao-John/XylophoneOS/commit/609aef3112b8250e5a8baa1b5fe2927b7c696234)，
公共 tree `5d94a698f75864c191efd333866e955be752f1f3` 与准备树完全一致。
[public_source_mapping.json](../reports/foundation_combined_first_20261129/public_source_mapping.json)
另逐项验证三个 system 清单各 2524 个源文件与该公开源相符，可用公开 commit
重建；实际执行回执继续记录原本地源身份。最终联合证据和状态文档由 F09 PR
承载；发布者另行保存 index 检查。

## 最小窗口修复与 H2 独立重验

首候选失败后只改实际造成额外拆读的窗口声明：原 FileUI 使用 3800-byte
写窗口，而 pinned Files 的响应只有 3798 bytes，导致一个完整写窗口拆成
3798+2 两次读取。`boot_payload_source.hpp` 与 `file_ui.cpp` 改用两者容量
较小值按 512-byte 扇区向下对齐的 3584-byte 公共窗口。尾块保留真实长度，
pin、SHA、短读/范围、事务发布和 F09 等待策略没有改变。生产只改这两处声明，
另扩展真实 reader host fixture；40 MiB+333、11703 个单读窗口/遍、3405-byte
尾部、逐字节/摘要与跨窗检查的普通/UBSan 均通过。独立 host 证据见
[f03_stream_window_20261129](../reports/f03_stream_window_20261129/README.md)。

source-only `2113b9c0` 已 clean cherry-pick 为新的实际验收源
`2a620d80ec5d5b8241d4a6dc87b38f76a2f34234`，tree
`dd988ab212d021bceb54fcb5bfde5003e8cb87fb`（H2）。十二个既有客体/dynamic-host
入口逐字节未改，40 MiB 用例和 900 秒断言保留。旧181叶总包原字节移至
`foundation_combined_first_20261129`，旧 memory/VM/block/source-audit 报告未改。
移动时执行了全部182文件前后SHA内存比较，但没有另存pre-move摘要回执；
新审计明确这一证据边界，不把当前manifest摘要冒充旧时间锚定。

H2 下重新构建三种系统，并在开跑前逐项核对各2524源、328系统产物以及完整
native SDK：普通 ATA `b218acc64b144a0d`、默认 VM probe
`5410f427fa26a61d`、modern Virtio49 `1d2903453b891a0a`。
原 GNU SDK 的411输入/1150产物与terminal172输入/173产物均重新hash，
与三文件delta交集为空，因此保留原SDK的真实身份而在H2上重新验收运行。
扩展配置的六份kernel/native/GNU/terminal profile头字节一致；默认probe仍为
FD256/VMA256/512。

H2 VMA首次尚未执行probe便遇到既有command helper采到旧提示符后返回stats
半行的串口竞争，止于`completions=`；失败报告的checks为空并完整保留。
同源、同system/SDK、同runner和断言的新目录单次重跑通过全部5项。
随后FD native/GNU各两次、GNU128两次×三轮与两legacy、F04新host78项和
guest3项均通过，资源各自精确回到新基线129339/3/1。根重新运行的同一普通
ISO的1/5GiB内存和显示亦通过，各23项显示与精确回收。modern Virtio完整链
通过新一轮整源hash，但随后记录bundle-write=-8/bootstrap=-8，原900秒
安装完成断言到期，H2该项仍FAILED。新的VM27与block13/8boots
均按原范围通过且前后绑定一致；VM新基线129456/4/1、foundation最后idle
129478/3/1各自精确恢复。H2整体未完成，后续cold/negative/u64没有执行。

H2真实supervisor ELF反汇编证明weak exchange已解为0，FileUI默认deadline0
且未设置deadline。native client却只做8192次recv/yield，耗尽会合成-8；
Files replace_chunk/commit服务端没有该would_block返回。只读FAT复现又证明
目标dash已经完整发布41943373 bytes且全SHA匹配，两个FAT一致、无事务临时
项，磁盘读取前后完整SHA相同。这支持客户端误判完成回复，仍不能把原失败
客体验收转成通过；串口共用标签不够区分具体耗尽的RPC。下一轮须使用新源
修复真实等待语义、重建匹配SDK和系统，保留H2全套原件。

H2 失败候选的冻结总根为
[foundation_combined_second_20261129](../reports/foundation_combined_second_20261129/README.md)。
等价公开源码为
[b5fc5ece455caf35ca93b97488ac4eb1fda5d114](https://github.com/Xiao-John/XylophoneOS/commit/b5fc5ece455caf35ca93b97488ac4eb1fda5d114)，
tree `85fc24e65c3140c4325ff4d6d2fcc1fe545b6200`；源映射再对三个新system
各2524条输入逐项核验，实际执行源和公开提交身份继续分开记录。根统一维护
state、stage/index公开扫描和最终各PR合并，本文不修改其状态。


## 原生客户端等待修复与 H3

H2 失败包在保留原始结果的状态下完成公开路径扫描与唯一平铺清单校验，
253 叶加 manifest 共 254 文件。改名前先把每个文件的 SHA256、大小、实际
权限模式和 Git 文件模式写入持久清单并 fsync；改名后再次逐文件比较完全
相等，另存执行回执。两份原件为 `build/h2_report_pre_move_inventory.json`
和 `build/h2_report_rename_receipt.json`，将在新 H3 总根公开。H1 缺少持久
pre-move 回执的边界继续保留，不以 H2 的新记录补造 H1 历史。

独立修复 `72b27329` 经审阅后 clean cherry-pick 为实际新源
`49ba054a014c30dd3ad7bb54613c1275c5e83125`，tree
`dca63bace8adacda422d48ff2c96f5724c950941`（H3）。生产只修改
`src/user/sdk/file_client.cpp`，另有四个 host 测试文件。零 deadline 使用既有
`file_reply_until`（IPC wait mode 4）和无限 deadline 哨兵，保留同一请求
等待匹配回复。旧内核返回 invalid 时才退回无次数上限的 yield；其他不确定
wait 错误或坏回复标记 session 不再可用，不重新发送可能已经提交的请求。
现有有限 deadline 路径和合法服务端 would_block 返回仍保留。

修复的独立 host 普通与 sanitizer 结果覆盖 native35、GNU63+16、kernel18
以及 FB0 客户端回归；它们并不替代 H3 客体验收。十二个既有客体与 dynamic-host
入口、40 MiB+333 用例和原 900 秒安装断言逐字节不变。旧 GNU411 与 terminal172
输入清单均包含此次修改的 client，因此 H3 不复用旧 SDK；由汇总者从验证过的
上游源重新构建 `build/final_glibc_extended_v3`。三系统分别新建于
`build/final_system_extended_v3`、`build/final_system_vmprobe_v3` 和
`build/final_system_virtio49_v3`，profile 与 H2 相同。三个新 build ID 分别是
`8619656f7f2d1091`、`bea924f488e8396d`、`49749d3cc927b568`，各2524源、
328产物与258个native SDK文件在执行前后逐项核验。新GNU SDK manifest为
`381b2e581b88781bfb3ef296d4d20b0a342eaf2e67f1d62b53b92d2ee2a2138b`；
411输入/1150产物、terminal172输入/173产物与53步骤日志全部对应，扩展
kernel/native/GNU/terminal六份profile头一致。

H3 使用新的 [foundation_combined_20261129](../reports/foundation_combined_20261129/README.md)
记录实际源、全新 SDK、三系统和重新执行的原范围 gate；H1、H2 及所有旧模块
报告保持各自源码与产物身份。H3已实际重新通过VMA5、FD4、GNU线程4、
F04 host78/guest3、1/5GiB内存各23显示检查、VM27、block13/8boots；
VMA/FD/GNU/F04基线129339/3/1，VM基线129456/4/1与最后idle129478/3/1，
内存1G260275/3/1、5G1307763/3/1均精确恢复。

H3首个stream执行的代理被报告interrupted；恢复时session54574已不存在，
只有128-byte引用与initial source hash日志，无final report、无close后的串口、
无可观察exit code。SDK launcher带die-with-parent。现存6原件已逐SHA和metadata
冻结，exit明确null；这次不冒称自然900秒超时或客体通过/故障。再核3system与
全部SDK绑定仍相同后，原runner以同源、同镜像、同40MiB/900秒断言在独立
`build/final_streamed_virtio_guest_v3_retry`完整重跑；其他H3通过项不改绑旧资格。

H3等价公开源码是
[79d0be61d13ce3bcd88eb3c598ef4dd7eac61f6e](https://github.com/Xiao-John/XylophoneOS/commit/79d0be61d13ce3bcd88eb3c598ef4dd7eac61f6e)，
tree `845d3b72dad8f675f403e5b2556df8485a5808c9`。H1/H2冻结包已在公共checkpoint
`f443574389cff6fd0254e9718c06b49b1b3c5c4b`保留。新独立source审计只验证
身份和保留事实，不提前宣布stream或全部联合通过。

## H3 完整 retry 与最终证据封存

实际源码仍为 `49ba054a014c30dd3ad7bb54613c1275c5e83125`，公开等价源
`79d0be61d13ce3bcd88eb3c598ef4dd7eac61f6e`。独立目录
`build/final_streamed_virtio_guest_v3_retry` 使用原 runner、modern Virtio49
系统 `49749d3cc927b568`、40 MiB+333 payload 和原 900 秒安装断言完成
完整 6/6；持有执行会话的代理实际消费完成结果并观察 exit0，另存完成回执，
没有通过文件存在或进程消失推断成功。

六项为：仅 128-byte boot reference 的无光驱单盘引导；流式安装、完整 SHA
与执行；冷启动持久文件执行及完整 SHA；损坏来源在任何安装写入前拒绝；
从 3 TiB 磁盘偏移读取源内大于 4 GiB 的真实 ELF 头/段并进入内核；越界段
在内核进入前拒绝。初次与冷启动安装文件均为 41,943,373 bytes，SHA256
`6e21e11d5e3f6dc31e34cd8f14dbf1a50e45d068af4b31cc8cac54205ef7b80b`，引导前缀保持相同。
sparse fixture 只绑定实际写入的各 extent，不声称完整多 TiB 磁盘摘要，
也不扩展为 FAT32 超过 4 GiB 文件、UEFI 或内核重定位资格。

全部 runner 退出后，再次逐项核对三系统各2524源/328产物/258 native SDK
文件，以及新 GNU411输入/1150产物、terminal172输入/173产物与六份扩展
profile头，仍保持同一冻结身份。联合结果连同既有 H3 VMA5、FD4、GNU线程4、
F04 host78/guest3、1/5GiB内存/显示、VM27和block13/8boots一起封存在
[foundation_combined_20261129](../reports/foundation_combined_20261129/README.md)。
每项计数保持各自 runner 的含义，不合并成一个可互换的断言总数。

原 H3 `_v3` 尝试仍是外部执行会话中断：exit未知、无final report/serial，
现存原件和绑定回执完整保留；没有改写为产品超时或通过。H1、H2及旧模块
报告保持原状态和字节，公共 checkpoint `f4435743` 仍提供其独立封存锚点。
新总根使用唯一 version1 path→SHA256 字符串平铺清单。公开路径扫描与新根
逐叶验证通过；全库清单检查仍精确保留基线的19个历史错误，不宣称全库通过。
受保护的11个memory、61个VM/block、13个静态gzip及source mapping/审计文件
在打包前后字节、大小、mode一致。所有原有限定范围继续有效，state、index、
远端发布和各模块PR合并由汇总者单独处理。

## H3 公开验签证据的最小身份脱敏修订

自动发布审查阻断了新公开 GPG 日志中的不必要 signer UID 身份元数据。
本次仅替换公开 `gnu_source_gpgv.log` 的13个带引号 UID payload，以及
`gnu_source_gpgv_status.log` 的1个 GOODSIG UID payload；姓名、邮箱和UID
原值不写入修订说明。其余字节、GOOD签名状态、完整fingerprint/keyid、时间、
警告和行结构原样保留。公开副本明确标记为 identity-redacted derivation，
没有把脱敏内容冒充原始 gpgv 输出，也没有用改编码或改传输重试被阻断的字节。

SDK/build中的原始日志保持原SHA和字节，verification JSON及所有13个压缩
manifest/日志/图像保持原样；其中的证据摘要继续绑定原始未脱敏日志。新派生
副本的SHA/大小、替换字段位置和完整验签标识另见
[gpg_identity_redaction.json](../reports/foundation_combined_20261129/gpg_identity_redaction.json)。
original_hashes中的两个public摘要与转换说明、source audit中的两个public-copy
记录已明确修订，原audit摘要保留在修订注记中。原85项保护清单不改写：84/85
仍原样，唯一受保护例外为此次必要的h3_source_audit文档修订。H1/H2、生产源、
SDK产物及已实测的全部H3结果均未改变；未因发布修订重跑客体或扩张资格。
