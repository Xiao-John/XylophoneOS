# MITNC 迁移与第三方兼容边界

本文件记录本次迁移对源码的工程分类。项目自有且可独立授权的当前贡献使用
`LicenseRef-MITNC-1.0`；已有 Apache-2.0 或 MIT 授权继续依各自原有条件有效。
涉及上游代码的文件仍须保留原作者声明和适用许可；分发时按实际源码、链接方式和
选用许可核对材料。`licenses/mitnc_exceptions.json` 是自动迁移的机器可读边界，
不是对整个组件或最终二进制的许可判定。

## 自动迁移例外

清单版本为 1。每项恰有一个 `path` 或以 `/` 结尾的目录 `prefix`，并记录
`license`、`purpose`、`reason` 与 `upstream_notice`。`preserve_compatible_license`
表示保留指定现有许可；`preserve_upstream` 和 `preserve-per-file` 表示保留各文件
已有声明、上游上下文和既有授权，不推定整份补丁只有一种 GNU 许可。
`upstream_notice` 指向上游声明或包含锁定版本、来源和声明位置的端口材料入口；
对照具体修改文件及其来源包仍是必要步骤。目录前缀按目录边界匹配；例外不能借此
扩展到其同级独立文件。新增移植文件和补丁需要重新分类登记。

- glibc `sysdeps/`、`crt/` 及参与支持库构建的四个顶层适配文件保留其现有
  Apache-2.0。它们与 glibc 内部构建及运行时紧密结合，本次保留兼容授权以供组合；
  不因此把整个 `src/ports/glibc/` 或使用 glibc 的独立应用当作 GNU 派生作品。
- GCC、Binutils、glibc、GNU Make、gzip 和 gnulib 补丁包含原有上游上下文，按
  上游对应文件及适用例外保留其条款；GNU Make 内嵌的 `xos_spawn.h` 保留
  Apache-2.0。GCC 运行库例外须按实际对应文件与构建适用，不能泛化为所有 GCC 文件。
- Qt、WebKit 以及其他端口的补丁同样保留具体上游声明。Qt QPA、应用及其自有
  构建代码按其各自来源分类；链接 LGPL 库本身不改变独立应用的源码许可，具体
  分发仍需按所选许可和实际静态或动态构建满足相应条件。
- `src/ports/sbase/xos/` 五个上游 MIT 改编文件保留上游 MIT 声明；当前 XOS 新增
  部分采用 MITNC，既往 Apache 授权仍有效。sbase Make 原始上游文件保留 MIT，
  独立 XOS 后端按自有作品处理，含上游上下文的补丁保留对应声明。
- Mbed TLS / TF-PSA-Crypto 的本地记录选择 Apache-2.0 上游授权路径；原始源码及
  声明保持上游条款，独立 XOS 传输、时钟、熵和构建适配按自有作品分类。上游
  组件所载其他声明仍须按实际包含内容保留。

历史 Apache 贡献的授权、第三方 MIT 声明及上游多许可选择都不会因为项目当前
默认许可改变而消失。补丁中含多种许可时逐修改文件核对；源码登记与实际 SDK、
静态链接和发行材料应分别核验。已有发行与冻结证据保持其原始记录。

## glibc 原生支持输入闭包

静态支持库的编译单元来自 `scripts/build_glibc_terminal_support.py` 的 `SOURCES`；
共享运行库来自 `scripts/build_glibc_shared_runtime.py` 的 `NATIVE_SOURCES` 与
`PUBLIC_NATIVE_SOURCES`。以下为它们与递归解析的仓库内 XOS 头文件，按确切路径
保留已有兼容许可；声明型头也纳入组合构建的公开输入。条件分支按源码保守合并，
生成文件和外部系统头不作为仓库源文件列入。实际最终链接成员或段须另查链接证据。
`unicode_width_data.hpp` 保留其既有 newlib 来源声明。

- `src/shared/include/xos/abi_types.hpp` — `MIT`
- `src/shared/include/xos/application_file_abi.hpp` — `Apache-2.0`
- `src/shared/include/xos/catalog_abi.hpp` — `Apache-2.0`
- `src/shared/include/xos/device_abi.hpp` — `Apache-2.0`
- `src/shared/include/xos/dynamic_abi.hpp` — `Apache-2.0`
- `src/shared/include/xos/dynamic_startup_abi.h` — `Apache-2.0`
- `src/shared/include/xos/file_abi.hpp` — `MIT AND Apache-2.0`
- `src/shared/include/xos/fork_control_abi.h` — `Apache-2.0`
- `src/shared/include/xos/ipc_peer_budget_abi.hpp` — `Apache-2.0`
- `src/shared/include/xos/ipc_v1_abi.hpp` — `Apache-2.0`
- `src/shared/include/xos/launch_control_abi.h` — `Apache-2.0`
- `src/shared/include/xos/observation_abi.hpp` — `Apache-2.0`
- `src/shared/include/xos/pipe_capacity.h` — `Apache-2.0`
- `src/shared/include/xos/process_abi.hpp` — `MIT AND Apache-2.0`
- `src/shared/include/xos/process_budget_abi.hpp` — `Apache-2.0`
- `src/shared/include/xos/resource_capacity.h` — `Apache-2.0`
- `src/shared/include/xos/resource_limits.h` — `Apache-2.0`
- `src/shared/include/xos/resource_profile.h` — `Apache-2.0`
- `src/shared/include/xos/startup_fd_capacity.h` — `Apache-2.0`
- `src/shared/include/xos/terminal_abi.hpp` — `Apache-2.0`
- `src/shared/include/xos/thread_abi.hpp` — `Apache-2.0`
- `src/shared/include/xos/vm_abi.hpp` — `Apache-2.0`
- `src/user/arch/x86_64/syscall.cpp` — `MIT AND Apache-2.0`
- `src/user/arch/x86_64/tls.cpp` — `Apache-2.0`
- `src/user/include/xos/channel_io.hpp` — `Apache-2.0`
- `src/user/include/xos/device.hpp` — `Apache-2.0`
- `src/user/include/xos/dynamic.hpp` — `Apache-2.0`
- `src/user/include/xos/dynamic_elf.hpp` — `Apache-2.0`
- `src/user/include/xos/dynamic_launch.hpp` — `Apache-2.0`
- `src/user/include/xos/elf.hpp` — `MIT AND Apache-2.0`
- `src/user/include/xos/execution.hpp` — `Apache-2.0`
- `src/user/include/xos/fault_sha256.hpp` — `Apache-2.0`
- `src/user/include/xos/file_client.hpp` — `MIT AND Apache-2.0`
- `src/user/include/xos/ipc_v1.hpp` — `Apache-2.0`
- `src/user/include/xos/launch_control.hpp` — `Apache-2.0`
- `src/user/include/xos/mixed_wait.hpp` — `Apache-2.0`
- `src/user/include/xos/mixed_wait_fd.hpp` — `Apache-2.0`
- `src/user/include/xos/read_chunks.hpp` — `Apache-2.0`
- `src/user/include/xos/sdk.hpp` — `MIT AND Apache-2.0`
- `src/user/include/xos/spawn.hpp` — `Apache-2.0`
- `src/user/include/xos/terminal_client.hpp` — `Apache-2.0`
- `src/user/include/xos/text.hpp` — `Apache-2.0`
- `src/user/include/xos/tls.hpp` — `Apache-2.0`
- `src/user/include/xos/unicode_width_data.hpp` — `LicenseRef-newlib-wcwidth`
- `src/user/include/xos/vm.hpp` — `Apache-2.0`
- `src/user/loader/dynamic/authority.cpp` — `Apache-2.0`
- `src/user/loader/dynamic/authority.hpp` — `Apache-2.0`
- `src/user/loader/dynamic/bootstrap_image.hpp` — `Apache-2.0`
- `src/user/loader/dynamic/closure.cpp` — `Apache-2.0`
- `src/user/loader/dynamic/elf.cpp` — `Apache-2.0`
- `src/user/loader/dynamic/generation.cpp` — `Apache-2.0`
- `src/user/loader/dynamic/identity.cpp` — `Apache-2.0`
- `src/user/loader/dynamic/rtld_control.cpp` — `Apache-2.0`
- `src/user/loader/dynamic/spawn.cpp` — `Apache-2.0`
- `src/user/loader/dynamic/startup.cpp` — `Apache-2.0`
- `src/user/loader/dynamic/startup.hpp` — `Apache-2.0`
- `src/user/loader/elf.cpp` — `MIT AND Apache-2.0`
- `src/user/loader/image_reader.hpp` — `MIT AND Apache-2.0`
- `src/user/loader/load.cpp` — `MIT AND Apache-2.0`
- `src/user/loader/read_chunks.hpp` — `Apache-2.0`
- `src/user/sdk/file_client.cpp` — `MIT AND Apache-2.0`
- `src/user/sdk/launch_control.cpp` — `Apache-2.0`
- `src/user/sdk/mixed_wait.cpp` — `Apache-2.0`
- `src/user/sdk/terminal_client.cpp` — `Apache-2.0`
- `src/user/sdk/text.cpp` — `MIT`

## WebKit 库内适配输入

WTF 构建将 `threading/xos_stack_bounds.cpp` 与 `memory/xos_memory_footprint.cpp`
直接列入源清单，StackBounds 包含前者的头文件。三份平台源码继续采用 Apache-2.0。
WebCore 补丁引入 `thread_core.hpp`、`net_transport.hpp` 及其递归本地头
`net_service_client.hpp`、`net_service_abi.hpp`，这四份头同样保留兼容授权。
精确路径由例外清单登记，WebKit 平台源与 page 层来源锁按实际字节同步。
该范围依据现有构建和补丁输入，具体条件分支及最终链接段仍以实际构建为准。

## GNU 构建配方与生成配置

GNU Make 对应源码材料明确收集 `scripts/build_gnu_make.py`，历史 GNU 源码材料
收集 GCC 和 Binutils 的 `config/xos_cache_seed.sh`。这三份现有配方按精确路径
保留 Apache-2.0，以继续提供其原有重建授权。独立宿主工具按自身许可分类。
安装到 GCC driver 的 specs 配置采用兼容声明，生成脚本本身可使用 MITNC。
历史对应源码包仍以其原始字节和登记为准。
