<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# ea573233 · MU7 静态 ELF 连续读取与 Files 会话枚举

## 2026-12-27 的范围

本批从 #699 后的 MU1 组合快照分出，测量 x86-64、ATA、TCG 下的静态启动。
`src/user/loader/load.cpp` 按 Files 响应的 3,798 字节上限连续计算完整 SHA-256。
核对摘要时仍持有只读 pin，已有 VM 快照成功时直接从快照映射。普通静态 ELF 和
内存压力回退按 PT_LOAD 的文件范围连续读取，跨页保留上次响应的尾部。段首偏移、
段间空洞、BSS 和权限仍由原映射器逐页处理。只有启动参数已复制进子进程时才复用
启动暂存页。延后取得终端句柄的启动路径继续逐页读取，内存和引导镜像 reader 保持原接口。

`src/user/services/files.cpp` 和 `files_read_sweep.hpp` 在成功传输非空 read_at 后，
最多连续七轮跳过上次为空的槽。非空槽每轮都重新从内核取回真实会话身份。第八轮
全表枚举，空闲一轮后也恢复全表。混合请求、EOF、读取或发送失败都会取消跳过。
每轮仍执行延迟清理、私有服务轮询和 yield。Files 协议及内核 ABI 保持原值。

`tests/loader_file_reader.cpp` 覆盖分块次数、短读、旧服务 seek 回退、两个不对齐段
和零填充、映射中途失败、同大小错误摘要、VM 压力、pin 关闭失败和 unmap 重试。
`tests/files_read_sweep_host.cpp` 覆盖持续满表、空闲、混合和重连。
`tests/files_read_sweep_guest.py` 编译 `tests/fixtures/file_semantics/files_read_sweep.cpp`，
在图形服务运行时校验 2 MiB 加 3 字节的每个字节，启动持续定位读，在另一个
前台读的起止标记间要求后台仍有进度。随后杀后台、等待、检查 Files 池和进程资源、
重新打开并再次读取，最后停图形并核对初始资源数。

## 复验方式与结果

工具为 Python 3.12.15、Apple Clang 21.0.0、x86_64-elf-g++ 16.2.0 和
QEMU 11.1.2。客体使用 pc-i440fx-10.0、TCG、qemu64,+rdrand、512 MiB。
每个版本在独立源码快照构建。下列命令中的变量指向对应产物及空输出目录。
主机图形套件与控制器从同一个 MU1 Ninja 图提取。重编装载器对象并复用原链接输入，
以旧源码重链时会话 ELF 与原产物逐字节相同。正式套件重建由组合验收另行记录。

```sh
export XOS_QMP_TRANSPORT=pipe
python3 -B scripts/build.py --quiet-demos-on-launch
OBJCOPY=llvm-objcopy python3 -B tests/file_identity_host.py --output "$OUT/identity_host"
python3 -B tests/f20_files_resource_observation_guest.py --system build --output "$OUT/f20"
python3 -B tests/file_identity_guest.py --system build --cpus 1 --report "$OUT/identity_1/report.json"
python3 -B tests/file_identity_guest.py --system build --cpus 4 --rename-noreplace-only --report "$OUT/identity_4/report.json"
for cpu in 1 4
do
  python3 -B tests/files_read_sweep_guest.py --system build --output "$OUT/read_$cpu" --cpus "$cpu" --rounds 4
done
python3 -B tests/mobius_mu1_qt_guest.py --system build --session "$SESSION" --desktop "$DESKTOP" \
  --notes "$NOTES" --showcase "$SHOWCASE" --output "$OUT/mu1" --app-cycles 1 --check-unsaved
```

宿主三项以 `c++ -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined
-fno-omit-frame-pointer -fno-sanitize-recover=all -Isrc/shared/include` 运行，关闭 leak 检测。
会话枚举独立编译。另两项分别以 `tests/loader_file_reader.cpp`、`tests/loader_boot_reader.cpp`
配合 `-Isrc/user/loader -idirafter src/user/include`，链接 loader 的 load.cpp、elf.cpp，
SDK 的 file_client.cpp、text.cpp 和 arch/x86_64/tls.cpp。宿主 ELF 弱引用在 Mach-O
初次链接时未解析，改用逐符号 `-Wl,-U,_符号` 标注 xos_console_write_hook、
xos_dynamic_spawn_hook、xos_file_request_id 及 xos_file_session_{exchange,exchange_until,
lock,lock_until,unlock} 后三项都通过。旧装载器会触发满载读取次数断言。
File Identity 宿主初次找不到 llvm-objcopy，指向 LLVM 工具后 28 项语义、
30 项身份和 13 项 libc 检查通过。单核客体通过公共接口、保留页来源、原生 realpath、
近满盘和 rename_noreplace，四核另验 rename_noreplace。F20 检查了 256 个使用中的
句柄和 256 个描述、结束回收及挂载状态。

### 定位读实测

所有下表运行均使用同一 fixture ELF 和同一初始磁盘，计时取客体单调时钟。
四轮串行样本之外再执行并发、杀后台和重开。每行内启动前和图形退出后
的空闲页、存活任务及完成项精确相等。中间版只含摘要分块与 Files 枚举优化。

| 版本 | vCPU | 四轮秒数 | 中位数（秒） | 恢复值（页/任务/完成） |
|---|---:|---|---:|---|
| 基线 | 1 | 2.95, 3.72, 3.83, 3.3 | 3.510 | 129441/2/0 |
| 基线 | 4 | 3.29, 3.61, 2.63, 3.42 | 3.355 | 129440/2/0 |
| 中间版 | 1 | 1.87, 2.66, 2.59, 2.8 | 2.625 | 129441/2/0 |
| 中间版 | 4 | 4.39, 2.71, 3.0, 3.19 | 3.095 | 129440/2/0 |
| 交付版 | 1 | 2.59, 3.05, 3.39, 3.37 | 3.210 | 129438/2/0 |
| 交付版 | 4 | 3.07, 3.06, 3.0, 3.34 | 3.065 | 129437/2/0 |

四核初测曾在 demo 的最后一个任务回收前记下基线。脚本现等待 2 个任务、0 个完成项，
上限 15 秒。显示服务自行退出时可将两条完整的日志插入 helper 的 wait 行，脚本只移除
该退出标记和对应显示 PID 的回收标记，再严格匹配 helper PID 与退出码。最初链接仅剥除
调试节，符号表仍含不同源路径，增加 objcopy --strip-debug 后核对 ELF 和磁盘全哈希。

### 桌面启动和资源

MU1 每组执行一次真实图形会话，用 PS/2 打开两个应用、编辑 Notes、触发未保存保护、
丢弃、重开、注销及回收。下表前三列为依次达到各观测点的墙钟秒数。Notes 从选择
开始另计。多进程编译和其他客体在同一主机并发，样本不能分离各项优化的因果收益。

| 版本 | 首帧 | 桌面就绪 | 首次操作 | Notes 就绪 | 回收 |
|---|---:|---:|---:|---:|---|
| 基线 | 208.476 | 209.052 | 209.759 | 239.081 | 129441/2/0 |
| 仅重链摘要满载会话 | 141.112 | 141.727 | 142.391 | 193.581 | 129441/2/0 |
| 中间版 | 83.053 | 83.964 | 84.645 | 143.987 | 129441/2/0 |
| 交付版 | 138.755 | 140.405 | 141.229 | 183.347 | 129438/2/0 |

另用同一 512 MiB FAT32 盘直接执行 `interactium-run /bin/notes.elf`，测命令到
QT_EDITOR_READY，随后检查右箭头、Esc、输入线程退出和资源回收。第一批中间版
40.903/36.657 秒，独立暂存页试验 33.289/33.257 秒。后续反序交付版
37.544/48.636/35.910 秒，中间版 74.922/54.582/56.416 秒。该组为辅助测量。
按同一 Notes ELF 的 31,481,728 字节和三个 PT_LOAD 推算，连续完整响应时，摘要
扫描请求 15,372 → 8,290，文件映射请求 11,443 → 6,171。后者仅适用于实际从
文件读取段的路径。成功映射整份快照时无第二轮文件读取。

独立暂存页试验使 supervisor BSS 从 190,180 增至 193,988 字节，单核少 4 个空闲页。
复用启动页后 BSS 回到 190,180 字节，代码段跨页，supervisor 镜像由 151,168 增至
155,264 字节，kernel_boot.elf 由 1,263,040 增至 1,271,232 字节。交付版单核和
四核均比对应基线少 3 页，重复启动后没有继续减少。

本批未重跑 Pumpkin、终端专用客体、AArch64 和整机长稳。后续将当前桌面、QPA、
控制器和目标程序一起重建后，在同机固定负载下增加冷启动样本，并单独记录调度尾延迟。

## 原始回执标识

以下 SHA-256 来自各次本地构建和测试原件。报告包含机器相关路径，仅在此记录标识。
交付快照相对基线的系统源差集恰为上述七个实现和测试文件。

| 版本 | build ID | 系统清单 SHA-256 | SDK 清单 SHA-256 | ISO SHA-256 |
|---|---|---|---|---|
| 基线 | `e7419ed2ec229186` | `f009037d9b800c0226adebb8b5fba8a8b0be19026a884fcc3742d8b91ffdf2ea` | `d7c77594b82b251ad09b596453fc00a7844d739560e702a8fd0623d86c825850` | `85c68ec95dfe6527bf91e9a10f316139767922c0adbb0b1926f2f7c1f9eb11c1` |
| 中间版 | `4edb24be2fd1faa8` | `06df7ff20a97b133c9db452b0d4be72018e9d9f54e6803ebd21bc770511e6c46` | `9691816849193d1c9bfa5ad4e67642a2196fc4dd7c0fc36219595b9f909af360` | `8c5d3215e8d4090fd36740716d9abe90eff3ce5122d6171911afcb799c7c0a97` |
| 独立暂存页试验 | `c884bcb658f96fbf` | `86ba96adebf8afea7763463d7c07653148ed131d92938c920c5f5cd5604c0e00` | `0d09fdfb6cd2d308e019ecac2cbb6c1c769ca71abd3289c91e1d0b37b46e1931` | `c8aa3e3a213d6639aebfb64d54afc5db4560bf475ab6306d4cf80fed46e118bd` |
| 交付版 | `fed05f3717ced66e` | `8d3f7d7251fb415fbb6100ff6672f6f8bf848adcfd50bfc3642e6dee910b21ac` | `e9fd68ca5d27453296fc51a95b132c79cef9c848636543c03c94652e90463d9e` | `fbd2e2373e0e7c727e1d8784876a7b80d65557b374f64e2c9a1b4200b6c61266` |

| 输入或 report.json | SHA-256 |
|---|---|
| MU1 基线 mobius-session.elf | `6241490737e669d03316abeab47c4ff98cd1883b5bbbcf2dda54cc41d18de329` |
| MU1 基线 mobius.elf | `4c9886c92b4b876e0ae86193ed234bd8949741f8e873030664ed38cc2d4865f0` |
| MU1 基线 notes.elf | `9649751540fbdd576c4fb4e5285bebb4cf447ff9e3cca8986adc3ba04ad297db` |
| MU1 基线 qt_demo.elf | `e8835fce06e46d48802747b00c84f3bd61ef07b855d5d1415e29ea39f86e9844` |
| 摘要会话 | `85d053bb78dbdce14cf12e12aa9de43bef7015a4a6db9f823386f6a1bbe2ed73` |
| 交付会话 | `c5e8c7e208e555a0bd1867711ae14966e0cf148417b0058ae4328c8842e789ab` |
| 定位读 ELF | `3de6abaf8c6b30c65ad678a2accadd55bdaef04344a844efb4c9d1cc5dfffe1e` |
| 定位读初始盘 | `840a93ae00797ab17a727aacb40a35705d9d561d278cb04f8abccf3e0644c7b1` |
| 基线 MU1 | `139db29efb3f02b1d7d0f14c1102770f9eb388bb97dc92e62caace1f03249024` |
| 摘要 MU1 | `4bddae714cb8ab26018f59001c359837cbc77fc8f94a070d6b4edf2cd2e40c4e` |
| 中间 MU1 | `956c6e71fa10edb8d4a45931dec4137ceaeaa44c373e299e2fa281d2f9959dd4` |
| 交付 MU1 | `deaf0255bdbf6a7b61bba4be264ac3409c66bfac9c691d8127d91fa55cd06774` |
| 身份宿主 | `0276cad2eedebd5ad1f95c82b5beaf10e246970182cfbd112cd4b7178addbd6a` |
| 身份单核 | `054e577bfd8a938e405510e542367ac9718e14b861b75880b3db45267bafcbe6` |
| 身份四核 | `fe06d8ad8e2c8573745ef8cfbd93647cb4fe004e2e3333926f5ca123aa5f031b` |
| F20 | `61bdafd101bb812cd7ade7bf9384d0100fb72d6784ca502d15b198395447e3d7` |
| 中间版首次直接启动 | `70466115bf27448fff5854263ef926fc34b4c055b4a709606ec55552ddded997` |
| 独立暂存页直接启动 | `7cbae0dc8867deeb6a636653da05b82a330deeae74e133d981d145a754c40ec0` |
| 交付版直接启动 | `24561d7dd8c2c9137d003dfad68a86c8e28706f34a5ec0e738e627bc8cca6480` |
| 中间版反序直接启动 | `ef4dd12a893f47596c3af335ea8a4c62bd98b3a80acaa35ba8c7faaa36b2d89e` |
| 基线定位读 1 核 | `7e9190fb6a4b8f6d8ecf3ba24dbc85b75efb1d6c02544584cca3626cc6e538e1` |
| 基线定位读 4 核 | `467c2eb28174b6b6660f2cd17daab412dad0f6fd1312297ae078ade52fc3c89d` |
| 中间版定位读 1 核 | `5be82de13eeb4cfb98daa99492273a8e0730fe9673611a4725b3d9a532482cc6` |
| 中间版定位读 4 核 | `5bfeb21bed5a622e5ed0688de7ba7a88c440c580a53049b8be811f345776cc25` |
| 交付版定位读 1 核 | `f2d165184557713171f21dc9c3ee6cddeebfebc46633874111f51f1053fbfc6e` |
| 交付版定位读 4 核 | `f8cc281c85486800be9ae835d8048b670845ec1ab29e78f7318282763027a1fd` |
