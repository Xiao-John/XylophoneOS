# MWH F12：动态 Linux 用户态装载纵切

本组基于已合并 #613 的受控页/TLS 扩展，新增独立原生 MWH launcher/broker。
Linux ELF/PT_INTERP、auxv、只读 rootfs、FD 与 syscall 翻译在用户态。
输入锁及公开下载配方见 tests/fixtures/mwh/dynamic_inputs.json 和
scripts/prepare_mwh_inputs.py；它们与授权 ECS 对照输入的四个 ELF 摘要完全一致。
恢复的实验源码已重新提交并通过本组实际客体，源文件不再仅存临时目录。

## 实现与审查

新增 src/user/mwh、scripts/build_mwh.py、公开输入配方、host reader/path 测试与
动态 guest runner。低窗口/TLB 更新修复已由 #613 合入 main；本组整合 main c9325641。
修复 libc 相邻 LOAD 的 MAP_FIXED 不同文件偏移替换；为初始 ELF/堆页建立权限账本，
mprotect 整段预检并在失败时回滚；固定 mmap 真正重载文件字节；独立握手管道引用
使 stdout/stderr 保持各自输出。ELF 零大小 LOAD 的越界输入也明确拒绝。
原生构建前后冻结源码、系统与 SDK，回执记录编译器及 libgcc 身份。

## 实际验证

- `c++ -std=c++20 -Wall -Wextra -Werror -Isrc/shared/include tests/mwh_linux_elf_test.cpp src/user/mwh/linux_elf.cpp src/user/mwh/root_path.cpp -o HOST_TEST`：MWH_ELF_PATH_PASS。
- `python3 scripts/prepare_mwh_inputs.py --output INPUTS`：MWH_INPUTS_VERIFIED。
- `python3 scripts/build.py --output-dir build/mwh`：build 8e4f4b34a719372d。
- `python3 tests/mwh_dynamic_guest.py --system build/mwh --inputs INPUTS --output OUTPUT --cpus 1` 和4：各7项 passed_subset，页/任务/完成记录逐次恢复。
- VM 探针经真实 Linux ld-linux 运行，覆盖跨空洞 mprotect 拒绝与原权限保留、NONE↔RW、
  W+X 拒绝、只读写入拒绝、MAP_FIXED 重载、FD 关闭后映射存活和 brk 收缩/清零。

早期失败：libc 固定页替换返回 -95/exit127，修复后通过。一次客体功能全过后，因测试
期间修改构建脚本，末尾源码身份复核正确拒绝；该次不作为 passed 证据。最终冻结源码
4df14d3a 后两组重新运行，证据见 docs/reports/mwh_f12_dynamic。
本机 QEMU11.1.2 与配置11.1.3 有差异，固定版 CI 另行运行；保留真实工具版本。

## 后续

完整边界见 docs/contracts/mwh_dynamic_profile.md。固定替换失败事务、SIGBUS、
backing/地址回收和文件完整属性仍需补齐。下一模块 F13 首先扩充执行域多线程/多请求
与通用线程构造机制，再实现 Linux clone/futex/信号；F14 对象/事件和F15桌面分别验收。
本片不宣称微信已启动或MWH初版产品目标已完成。

资源：本轮仅根工作区与一棵稀疏开发工作树，开发树123MiB以内；单次重构建、零容器。
工作盘使用临时目录，QEMU退出后删除。公开证据不包含机器专属路径或用户内容。

固定工具链 CI：运行48009849945在源码4df14d3a通过，包含F11单核完整组、四核
integration以及动态1/4 CPU各7项；GCC16.2.0、Binutils2.47.20260726、NASM3.02、
QEMU11.1.3。链接：
https://github.com/Xiao-John/XylophoneOS/actions/runs/48009849945 。
ABI文档一致性通过；全局docs_consistency在稀疏工作树缺少README.md处未能运行，
本组新增链接已按Git对象存在性核对。
