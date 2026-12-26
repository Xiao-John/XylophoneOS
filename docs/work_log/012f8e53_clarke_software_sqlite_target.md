# 012f8e53 clarke software sqlite target

2026-12-13，基线 `8e8e18e9`。ClarkE runtime 线负责 WebCore 的
[SQLite 静态库构建器](../../src/ports/webkit/sqlite/build_target.py)和
[内存事务探针](../../tests/fixtures/webkit/sqlite_memory.cpp)。

## 构建选择

复用 [SQLite 3.54.1 源码锁](../../src/ports/cpython/sqlite/sqlite_lock.json)、
许可与 `build_cpython_sqlite.safe_extract`。独立核对归档长度、SHA-256、
SHA3-256 和许可文件摘要，在私有副本上展开。核对版本与上游提交标识。

依赖 [173c5dd3](173c5dd3_clarke_font_stack_current_icu.md) 提供的
[`icu_target.py`](../../src/ports/webkit/icu/icu_target.py) 中的
`select_binutils`，为交叉编译器选择已与 SDK 对照的 ELF 汇编器和链接器。
该文件以 `binutils_selector_sha256` 绑定。SQLite 库直接使用 glibc pthread。

上游 `sqlite3.c` 在 `SQLITE_OS_UNIX=1` 和 `SQLITE_THREADSAFE=1` 下选择
`SQLITE_MUTEX_PTHREADS`。构建器要求同一 XOS glibc SDK 同时具备 C++ 运行时和
线程能力。归档只接收本次编译的 `sqlite3.o`，检查其强未定义符号包含
`pthread_mutex_lock`、`pthread_mutex_trylock` 与 `pthread_mutex_unlock`。
临时表使用内存，关闭动态扩展载入和数据库文件映射。磁盘锁、日志、
跨进程同步与持久化需要独立验收。

## 复验

```sh
python3 -B tests/webkit_sqlite_input_test.py -v
python3 -B src/ports/webkit/sqlite/build_target.py \
  --sdk-build "$GLIBC_BUILD" --sdk-profile "$GLIBC_CXX_PROFILE" \
  --archive "$SQLITE_ARCHIVE" --output "$SQLITE_OUT"
```

[四项宿主输入测试](../../tests/webkit_sqlite_input_test.py)通过，覆盖双摘要与许可、
编译选项、缺少线程能力或互斥函数、对象替换与额外 VFS 成员拒绝。
静态库安装到 `prefix/lib/libsqlite3.a`，两个公共头安装到 `prefix/include`，
许可随安装前缀交付。根目录回执记录来源、配方、工具、SDK 与各输出摘要。

macOS 宿主使用 `xos-x86_64-glibc-clarke-cxx-1213` 完成单任务构建。
归档只含 `sqlite3.o`，从其 ELF 符号表读到八个 pthread 互斥量和属性函数的强引用。
静态 x86-64 探针通过 `verify_elf`，重新读取全部输入和五项输出均与回执一致。
解包、编译和链接临时目录已经回收，安装前缀、探针与回执合计 7,332 KiB。

| 对象 | SHA-256 |
|---|---|
| SDK 树 | `b7085d6ae6f563bf38c5145746030fb4d2463b15f9af13569a5de1abee3c904d` |
| SDK 清单 | `fb3abc452ccf54f7ec0c0d4b0a247fde17c2614f1f6634e5b0c73cd9c718f29a` |
| SDK profile | `2ccbfb7064d77eefbb11b561afb934c164e276485773a4d316c6954a16290b9b` |
| `icu_target.py` | `a825c4f785e654709ab61ae145e223696b866319b833481d8bc2e68a2b658f97` |
| `prefix/lib/libsqlite3.a` | `6d68106d21d0508e0b143142b995b8a010ef8d702a4460aab04cd3b0dd1d896b` |
| `sqlite_memory.elf` | `19a37407d7d5ed446041592bc3c59806e35e0ae91632933e6826b367012d6dc6` |
| `manifest.json` | `58c94cd96fd2856cb16d264e3fa364d6a46fb0fa5c349e68730876ecb10da9a8` |

链接器提示上游 Unix VFS 引用 `geteuid`、`sysconf`、`fchmod`、`fchown`、
`utimes` 存根，另有 glibc `abort` 引用 `raise` 存根。这些诊断包含垃圾回收前
的引用。构建状态为 `target_sqlite_linked`，客体结果单独记录。

## 客体验收

探针调用 SQLite 的串行模式，打开 `:memory:` 数据库。主线程持有连接互斥量时，
另一个 pthread 尝试获取它并须收到 `SQLITE_BUSY`。释放后，工作线程再次尝试
取锁并执行事务。提交后两行合计 42，临时更新后合计 44，回滚后主线程重新读取
两行合计 42。关闭数据库和 SQLite 运行时后才打印成功标记。

```text
WEBKIT_SQLITE_MEMORY_PASS version=3.54.1 threadsafe=1 mutex=busy commit=42 rollback=42 rows=2
```

主代理使用 QEMU 11.1.2 执行下列命令。串口收到上面整行标记，进程
`kind=exited code=0`。前后两次资源计数均为 `free=129328 tasks=3 completions=1`。

```sh
python3 tests/qt6_sdk_probe.py --image "$SYSTEM/xos-install.iso" \
  --payload "$SQLITE_OUT/sqlite_memory.elf" \
  --marker 'WEBKIT_SQLITE_MEMORY_PASS version=3.54.1 threadsafe=1 mutex=busy commit=42 rollback=42 rows=2' \
  --report "$GUEST/result.json"
```

| 客体输入 | 身份 |
|---|---|
| 系统提交 | `182b02be94f6a08e26ec3641226e3186a272ca33` |
| 系统清单 SHA-256 | `8d33b7c23cac921da750070052655f45f29e7445042d6c32413a14980165dbbe` |
| 启动 ISO SHA-256 | `dda8784e19436654487ba3317f9ea77f18ea7b7282eae25cd1cde454058d51b3` |
| `qt6_sdk_probe.py` SHA-256 | `46cb6d8ab52ebb02d667ac28908136ef0dc1bed3816eaca6d8f018327bd72aa3` |
