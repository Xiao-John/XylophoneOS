# c6246337 Vim 候选主线整合与工作树收尾

本次收齐原主工作区的 Vim、xypm 和终端修改，通过草稿 PR #696 交付。
原基线 `0e29fcad` 与当前主线 `22301a2676c9bc7e30abc271a975bcd82928a157`
合并为 `7466da9e9901755a84065d791177d3301b96275d`。来源中的修改者声明、
GCC 源码验证材料、ncurses 声明、runtime 和 SDK 来源绑定一并保留。
`docs/state.md` 按当前纪律交给合并者更新，原两处在途摘要转入各线工作记录。

Xsh 从内置映像启动 terminal，并在服务退出后重新启动。显式文件路径仍可用于
专用测试。xypm 仅在声明括号恢复能力的系统上接纳带括号的包路径，保留摘要、
目录和包事务验证。四包发布流程继续核对主线的系统、SDK、来源和候选材料。
Vim 手工工作流显式选择 `--port vim`，构建与离线验证均绑定同一提交，权限为
`contents: read`。

本地 TLS 测试入口使用独立的回环身份核验，调用共享的 `run_guest` 完成安装、
交互和冷启动回读。输入限定为 Vim、QEMU 网关、单一 TCP 端口、测试安装器回执、
匹配的 SDK/profile、CA、OCI manifest 摘要和 XPK 摘要。频道目录已退役。
回执使用 `vim_loopback_fixture` 与 `passed_loopback_fixture`，生产入口继续要求
完整 bundle 和提交绑定。该入口的 7 项宿主回归已通过，本次未执行回环网络客体。

初次完整包客体已安装 2460 个文件，版本声明检查通过，进入界面时在终端查询后
等待超过 120 秒。串口和失败报告保留在本记录的证据目录中。原现场未采集线程栈，
具体阻塞点只记录为终端查询阶段。随后用锁定上游 `src/ui.c` 的真实 `inchar_loop`
做宿主对照，确认零或到期等待跨时钟刻度后可分别产生 `-10`、`-5`，再传入无限
等待分支。`0007_nonblocking_wait.patch` 将首次到期检查钳到零，继续检查已有输入，
保留真正的无限等待。9 个修复后用例和优化、UBSan 复跑均通过。重建树的 `ui.c`
与回归使用的补丁结果一致。

系统构建执行于 `7466da9e`，系统标识为 `40d156371d11eefd`。
逐项核对 2845 份 Git 输入和 353 份输出。终端客体 10 项通过，服务从 PID 10
重启为 PID 13，8 轮容量恢复为同一基线。新旧镜像的括号恢复客体 7 项通过。
Vim 使用锁定 codeload 归档重新完整构建，沿用已核验且匹配的历史 glibc SDK、
ncurses 和 terminfo。重建候选增加上述补丁，合计 2461 个文件。本次客体 5 项全部通过，覆盖安装事务清理、
版本与 intro 修改声明、交互保存和终端恢复、冷启动数据库/runtime 回读、
全部受管文件与保存文本的离线哈希回读。该系统构建早于
新增的回环入口和上游补丁，系统运行时源码保持相同，Vim 程序由新候选提供。

工具为 Python 3.12.15、Apple Clang 21.0.0、x86_64-elf-gcc 16.2.0、QEMU 11.1.2。
实际执行的主要命令如下。相对路径对应本次临时测试目录，完成记录后清理。

```sh
python3 -B scripts/build.py --output-dir build/worktree_finish/v1_system
python3 -B tests/w1_wait_smoke.py --probe tty_exec \
  --system build/worktree_finish/v1_system --output build/worktree_finish/v1_tty
python3 -B tests/xypm_parentheses_guest.py \
  --old-system build/glibc_four_ports_current_main_system \
  --system build/worktree_finish/v1_system \
  --xypm build/vim_xpk_installer2/xypm.elf \
  --profile build/glibc_four_ports/profile.json --output build/worktree_finish/v1_parens
python3 -B tests/vim_wait_deadline_host.py --archive build/worktree_finish/vim_source.tar.gz
python3 -B src/ports/vim/build_probe.py --archive build/worktree_finish/vim_source.tar.gz \
  --sdk build/xypm_https_sdk_full --profile build/glibc_four_ports/profile.json \
  --ncurses build/vim_v0/ncurses --output build/worktree_finish/vim_fixed --jobs 6
python3 -B src/ports/vim/package.py --build build/worktree_finish/vim_fixed \
  --ncurses build/vim_v0/ncurses --terminfo build/vim_v0/terminfo \
  --sdk build/xypm_https_sdk_full --profile build/glibc_four_ports/profile.json \
  --revision 14 --output build/worktree_finish/vim_fixed.xpk
python3 -B tests/vim_release_guest.py --system build/worktree_finish/v1_system \
  --xypm build/vim_release_installer3/xypm.elf --profile build/glibc_four_ports/profile.json \
  --package build/worktree_finish/vim_fixed.xpk --output build/worktree_finish/vim_fixed_guest
```

9 套候选与发布宿主套件共 111 项，其中 110 项通过，macOS 跳过 1 项 Linux
地址空间限制检查。ABI 与工作流权限核对通过，另通过 7 项摘要、15 项包测试。
terminal_control、shell_terminal 及其失败路径在普通与 ASan/UBSan 构建下均通过。
核验原有 8 份 Vim 证据清单的 23 个条目，保留这些历史原件。

[本次实测证据](../reports/vim_candidate_integration/README.md)使用平铺根清单。
终端报告删除宿主编译与 QEMU 命令数组，派生记录保留原报告摘要和转换规则。
原始失败和修复后结果分别记录。完整 Vim 功能矩阵、runtime/ncurses 分发审查和
公开 GHCR 发版仍待专项验收。下一步由维护者审阅 #696，并沿现有移植计划完成
这些专项检查。
