# 19c50093 MWH F13-D1 受控进程快照与单次等待

2026-12-27。分别以 1、4 vCPU 启动同一 x86-64 BIOS 镜像，各通过
`--integration` 的 52 项，包括 9 项受控进程案例。另用新 SDK 编译探针，
在旧内核验证 v8 可用、v9 停用。Linux fork 和 wait4 的代理策略由后续消费者接入。

## 范围和实现

[受控进程契约](../contracts/mwh_controlled_processes.md)与
[SDK 说明](../e04_loader_sdk.md)记录 sys128 op35–37 和 op1 flags=2。
共享头 `execution_domain_abi.hpp` 提供 208 字节 v9 回执。用户头
`execution_domain.hpp` 验证前缀、容量、保留位及新字段。普通与线程 SDK 的
构建脚本补齐共享页和受控进程的 manifest 描述。构建回执仍标记客体未运行，
实际运行结果见下文。

内核 `core/execution_domain.hpp` 用不可复用的源绑定号、token 和游标追踪快照，
16 槽表实测 1680 字节。x86-64 的 `execution_domain.inc` 负责发现、请求形状、
身份检查和撤销，`execution_processes.inc` 负责私有页复制、现场验证与发布。
`tasks.cpp` 和 `device_tasks.inc` 冻结空白子目标的原生构造入口。
复制批次复用既有页表遍历，每批最多 16 步，不跨调用保留 VM 更新租约。
预留使用 sys16 已有的真实进程、主线程、文件会话和未发布完成槽。
发布时一并转移亲子、取消和等待归属。op37 成功复制现成的 process_status
后才记账并清空完成槽。

## 重放

独立源码快照以 `4d9fa96d78eb5c2acc871f7d4a8a5635e0db9dba` 为基线，
再覆入本组内核、SDK、构建描述与测试。运行器在快照外层仓库读取到同时推进的
`8eb73279`，该值只反映执行时的外层 HEAD。下面的系统源码、程序和 SDK
散列标识本次实测输入。宿主 macOS arm64、Python 3.12.15、
Apple Clang 21.0.0、x86_64-elf GCC 16.2.0、Binutils 2.47.20260726、
QEMU 11.1.2 TCG。每轮使用独立临时 FAT32 工作盘。

以空目录为 `OUT`，在对应源码快照执行以下命令。

```sh
python3 -B scripts/build.py --quiet-demos-on-launch
for probe in mwh_execution_domain_table_test mwh_process_profile_host; do
  c++ -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-omit-frame-pointer -Isrc/shared/include -Isrc/user/include \
    "tests/$probe.cpp" -o "$OUT/$probe"
  "$OUT/$probe"
done
python3 -B tests/abi_doc_consistency.py --output-dir "$OUT"
for cpu in 1 4; do
  XOS_QMP_TRANSPORT=pipe python3 -B tests/mwh_execution_domain_guest.py \
    --system build --output "$OUT/guest-$cpu" --cpus "$cpu" --integration
done
```

宿主执行域表测试、ABI 文档一致性和 SDK 回执检查通过。
[回执测试](../../tests/mwh_process_profile_host.cpp)独立构造 wire 字节，
逐位修改固定字段的 1632 个 bit，逐一拒绝且保留调用方输出。
可配置线程总容量单独检查零值拒绝与非零容量接受。

## 客体结果

[汇编目标](../../tests/fixtures/mwh/controlled_processes.S)从同一陷入点
分成两个真实 PID，检查栈、通用寄存器、FS、XMM9 和 x87。
[代理与控制者](../../tests/fixtures/mwh/controlled_processes_broker.hpp)
核对子进程修改 TLS 字后读到 222，父进程仍读到 111。私有 NONE 页复制后依然
不可访问，子进程单独恢复 R 权限后读出 777，父进程仍不可读。

| 用例 | 两档 vCPU 的观察 |
| --- | --- |
| process_normal | 父 140、子 141，208 批，子正常退出 37。拒绝来自同一控制者但不同已确认代理的子绑定 |
| process_fault | 父 147、子 148，208 批，子访问 NONE 页后收到 vector 14，地址 0x52000000，等待记录与内核故障行吻合 |
| process_kill | 父 152、子 153，208 批，撤销已发布子绑定后领取 killed/-9 |
| process_budget | 父 158、子 159，页用量从 228 增至上限 360。复制被拒时仍为 360，释放至 228 后原 token 成功复制 208 批，子正常退出 37 |
| process_abort、process_revoke | 已复制首批后分别由控制者 sys19 和代理 op6 中止。被中止的子绑定失效，父 token 仍可完成 |
| process_broker_exit、process_parent_revoke、process_timeout | 复制中退出代理、撤销父绑定、等待父 token 到期，均清理未发布目标并回收资源 |

正向路径另核对预备上下文、共享视图、未授权调用、重复发布、普通 start/map、
继承 stdio、复制中写入和完成请求均被拒绝。控制者在发布后失去原生子 PID
等待权。代理得到未就绪 -8、错误父子关系 -4、旧 token -5、未对齐输出与
未映射输出 -3。有效复制只成功一次，重复领取返回 -4。

旧上下文、异步捕获、期限、字更新和共享页回归通过。四类活动地址空间更新
两档均为首试通过。四核记录到 CPU 0、1、2 的陷入和六个不同的跨核恢复方向。
每项结束后空闲页、任务数和完成槽数回到各自基线。

| vCPU | 基线和最终值 | report.json SHA-256 | serial.txt SHA-256 |
| --- | --- | --- | --- |
| 1 | 129366 / 3 / 1 | `a681bcce197d582887975f66ce7ba108ff995d0bac11d9381f35d16247db35c9` | `81d40ee6a349cca77cf46f04fd30ccda52aebe56f77367445aa6f09ac705bcd9` |
| 4 | 129365 / 3 / 1 | `8468704e6ebaa7fb8e4c4442bfb31cd4ae2495d6e56dcb5cc15a2f14fcbe6096` | `944c226161ee7a1a5a9181fe1b6269017828011d8f2ba152504026ee4187a99e` |

| 输入 | SHA-256 |
| --- | --- |
| 系统源码 | `faa4e6be94f06f87247938bfe9612f478aa8ebcc4878097dbcc07ed8dc028891` |
| 系统 manifest | `8f3035a151db5ed5be5fd55d483b839be46b1ee9f91ed8962373bbadf2881064` |
| kernel.bin | `498608fe065f86a8262d17fa7784d47f8ef8786d2c304a56f9f2a853cf0b87c6` |
| ISO | `f5ec3f4d18abb46356b41d423b634dd36206d5778cd40e97338a330512b76ade` |
| SDK manifest | `fd1db37179dd7cc4257937474b607c9b0451af100479b8204ace07eed61163d5` |
| domain_probe.elf | `68c91396fa81fa52fb7bbe0a91402227de58161b06a3dbff6e3be77997e2a86d` |
| 汇编源码，单列于客体回执 | `11e5fb68b05d7d226b130e651b139e4c75b5dd042049f771d236711140dd4304` |
| controlled_processes.elf | `e4a59eb760f8c56c407f13431e01d0e3fda4d2912fdb1f4cc4660a019dbf6440` |

## 兼容、先前失败和后续

单核旧系统 `da5084a6fb8b565e` 的 ISO SHA-256 为
`4d668ed7ae2ac6f2ff1d43ae2aed6ae9a44b0377cf309afe69bfbc237aef9870`。
新 SDK 编译的独立探针先验证 `available_shared_pages`，再以非零哨兵检查
`available_processes` 返回 false 且保留输出，逐一调用 op35、36、37 和
op1 flags=2。使用 `trace on`、`exec-driver /bin/probe`，实测四项均返回
shape/-2，程序退出 0，资源回到 129367 / 3 / 1。探针 ELF SHA-256 为
`6a95263f6da38e985a61667e007ca7291a2dc7fab109b68cd8095181348ca836`，
串口 SHA-256 为 `8fb92df6582fe4c5159f575b92b98d0d4ee3676f99f8bf1785f4582df44b0ee2`。

初次加入夹具后源码指纹变化，运行器拒绝旧构建，已从冻结输入重建。
预算夹具初版在 exec-driver 已有根预算上重复调用 set，实际返回 state/-6。
调整为给新建控制者施加更窄的预算后再启动。旧系统首轮未启用 trace，
读取到兼容标记但缺少等待结果行，开启 trace 后重新核验并记录上述结果。

本组覆盖真实受控进程机制与静态 ELF。物理分配故障注入、100 轮压力、
线程 SDK 单独构建、多个活上下文或共享映射的快照均未取得本组资格。
后续代理应先在单主上下文私有地址空间中，分别跟踪子绑定、原生 PID、
Linux PID 和描述符引用，再验证 Linux fork、wait4 及失败清理。
