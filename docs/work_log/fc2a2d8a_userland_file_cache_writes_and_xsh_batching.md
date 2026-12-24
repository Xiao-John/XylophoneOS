# fc2a2d8a · 原生文件缓存、写请求和 Xsh 批量输出

2026-12-22。基线 `7a43ff1c`，实测源码 `f4bd376d22aa4e8dc13f29579fa0f902687137e8`。
本组完成已有四处用户态优化及对应夹具，沿用 Files v2、IPC、终端和 SDK 接口。

## 实现和宿主对照

- `file_page_cache.cpp` 优先精确命中，相同 pin 和偏移的较长驻留项可为短切片提供前缀。
  供页前把前缀复制到 scratch 并清零余下字节，按原短键统计未命中和填充。
  [契约](../contracts/file_pager_v1.md)记录键、有效范围及回收顺序。
  `file_page_cache_host.cpp` 的整页、整页、37 字节序列实测只读页源一次。
  对照使用基线提供者，仅对时钟正值显式转为 u64 以通过 Clang 的符号检查，
  实测读源两次，触发一次读取的断言。另测跨 pin、错偏移、短页扩长、关闭、
  回收来源页后重试及租约槽复用。
- `file_client.cpp` 的 write、write_at、chunk_replace 共用包初始化。
  先校验长度，清零头、名称和未用尾部，直接复制载荷。编译时核对数据区位于包尾。
  `file_deadline.cpp` 逐字节比较三种操作从整块缩至零的全部请求，覆盖无效输入、
  部分写与异常回执。原生会话 35 项均通过。
- `file_ui.cpp` 按最多 256 字节批量输出，保留 UTF-8 和逐字节转义，编号区间顺序遍历。
  `file_ui_terminal_host_test.cpp` 五组通过。8192 个 ASCII 字节用 32 次写入；
  空文档、8192 个空行、非法字节、分块边界、短写和终端恢复均已测。
- `supervisor.cpp` 用 16 项环形历史替代整表搬移，重绘时续写短结果并分块回退光标。
  `supervisor_host_test.cpp` 十五组通过。2047 列 Home 用 8 次退格写入，
  覆盖多次回绕、相邻去重、零进展与中文列宽。以上计数来自宿主模拟边界。

Python 3.12.15、Apple Clang 21.0.0。普通和 sanitizer 两轮均通过。
页缓存、编辑器与 supervisor 用 ASan + UBSan，原生 Files 运行器用 UBSan。
常规入口如下，sanitizer 轮分别追加 `--sanitize` 或编译参数
`-fsanitize=address,undefined -fno-sanitize-recover=all`，运行时关闭 LeakSanitizer。

```sh
python3 tests/f22_file_page_cache_host.py
python3 tests/native_file_deadline_host.py --output build/native_file_deadline
for stem in supervisor file_ui_terminal; do
  c++ -std=c++20 -O2 -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
    -I src/shared/include -I src/user/include -D_POSIX_C_SOURCE=200809L -Dweak=weak_import \
    -Wl,-dead_strip,-U,_xos_console_read_hook,-U,_xos_console_write_hook \
    "tests/${stem}_host_test.cpp" src/user/sdk/text.cpp -o "build/${stem}_host"
  "build/${stem}_host"
done
```

上面两个 C++ 测试使用 Darwin 参数。原生 Files 运行器默认采用 GNU 链接器参数；
本机以 CXX 包装器将 `--gc-sections` 换为 `-dead_strip`，加 `-Dweak=weak_import`，
为未提供的 `xos_file_request_id` 以及 `xos_file_session_` 下的 lock、lock_until、
unlock、exchange、exchange_until 六个弱符号逐个传入 `-Wl,-U,_符号名`。
宿主适配只用于测试程序。交叉编译使用仓库锁定工具及正常参数。

## 原生系统与客体

GCC/G++ 16.2.0，x86_64-elf，GNU ld 2.47.20260726，NASM 3.02。
从上述提交执行 `python3 scripts/build.py`，默认原生 SDK，构建 ID
`da39f36d46b8ea7d`。逐项核对 2809 个已跟踪输入与 353 个产物。
QEMU 11.1.2，pc-i440fx-10.0，TCG，1 vCPU，512 MiB。

| 文件 | SHA-256 |
| --- | --- |
| 系统 manifest | `c808f6a455462c6fba1e000dd2ffb720bc71c0afb946eba09b24ef77e2861745` |
| SDK manifest | `b858ed2d302a38616bcf9688253b128e44c181c31c74af8d421c09aafe6bb630` |
| xos-install.iso | `2b6a7bfd5bc4b10aafc751c53044e7d76c91e5bc064d044898d0d91ca2f484b7` |
| user_file_page_cache.image.elf | `98921842d35028a3eb3ec3f9b9d8120ffae6ce7c3f2897804bf7a96e87325bed` |
| dash 0.5.13.5 runtime | `3daa29d22a63b17b67af9acadeca5d108f02051ce0735d48a7b19c15542cec76` |

```sh
python3 tests/f22_file_page_cache_guest.py --system build --output build/close_guest/f22
python3 tests/xsh_line_edit_smoke.py --image build/xos-install.iso --report build/close_guest/xsh.json
python3 tests/editor_f1_smoke.py --image build/xos-install.iso --manifest build/manifest.json --report build/close_guest/editor.json
python3 tests/file_smoke.py
python3 tests/utf8_text_smoke.py --image build/xos-install.iso --report build/close_guest/utf8.json
python3 scripts/build_dash.py --receipt build/close_guest/dash.json
python3 tests/xsh_ui_smoke.py --system-dir build --output-dir build/close_guest/xsh_ui_final
python3 tests/abi_doc_consistency.py
```

同一镜像六组共 46 项通过。F22 五个场景结束后空闲页、任务、完成记录均回到
`(129410, 2, 0)`，IPC 和 Files 资源回收。短切片阶段为一次命中、两次未命中、
两次填充、两页驻留。Xsh 行编辑 11 项，编辑器 3 项（含 sync 后离线逐字节核对），
Files 8 项，UTF-8 8 项，Xsh UI 11 项（含 dash 交互退出）通过。ABI 文档检查通过。

Xsh UI 首次在启动前因固定旧 dash 缓存路径缺失而停止，运行器也不接受 `--dash`。
复跑时核对当前 SDK 和 dash 回执摘要，在运行器指定的
`.cache/xos_seed/dash/439a3c7825a15e276be9/build/src/dash` 临时链接到本次回执的
`elf`，测试后删除链接。后续复跑应按当前 SDK 重建 dash 并核实该输入。
本次只测默认原生系统，未测多核、glibc 组合或端到端延迟。未保留构建目录和日志副本。
