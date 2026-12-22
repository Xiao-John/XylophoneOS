# c24be942 clarke page owner

2026-12-13，基线 `182b02be`。ClarkE runtime 线负责 WebCore 本地页的所有者线程、
独立探针与宿主回归。静态链接和整页客体另行交接。

## 页面生命周期

[JSC shell 实测](3eba7c25_clarke_jsc_guest.md)中，128 KiB 启动栈与解释器
128 KiB 软件保留区相冲突。WebCore 本地页原先直接在启动栈上初始化 JSC。
[页面入口](../../src/ports/webkit/threading/page_owner.hpp)沿用 JSC shell 的
1 MiB pthread 栈，并请求 4096 字节保护区。XOS glibc 的
[pthread_create](../../src/ports/glibc/sysdeps/xos/pthread_create.c)
接受 64 KiB 至 2 MiB 的系统栈，线程间保留未映射间隙。

[本地页](../../tests/fixtures/webkit/local_page.cpp)在该线程中完成文件读取、
JSC 和 WTF 初始化、建页、DOM 与像素检查、局部对象析构。启动线程只在
成功 join 且页函数返回 0 后发布原通过标记，保留原页面错误码 2 至 11。
线程属性或创建失败返回 12。join 失败时线程仍可能引用启动栈，直接
用 [XOS glibc 的 `_Exit`](../../src/ports/glibc/sysdeps/xos/_exit.c)
以 13 结束进程。所有者提前 `pthread_exit`、没有正常交回结果时返回 14。
沿用[单 VM 所有者约束](../contracts/clarke_jsc_threading.md)，公开 ABI 沿用既有版本。

## 验证

在 arm64 Darwin 上用 Python 3.12.15 和 Apple Clang 21.0.0 执行，均通过。

```sh
python3 -B tests/webkit_page_owner_test.py
python3 -B tests/webkit_page_owner_test.py --sanitize
```

两组均以 C++20、关闭异常和 RTTI、启用编译警告检查运行，第二组开启
ASan 与 UBSan。临时二进制随测试目录回收。

- [线程探针](../../tests/fixtures/webkit/page_owner_smoke.cpp)直接走页面入口，
  依次检查返回 0、页面错误 11、提前退出 14、再次成功 0。四次均核对
  启动参数、活动栈位置、线程身份和 TSD 析构，进程退出 0。
- [失败注入](../../tests/fixtures/webkit/page_owner_failure_host.cpp)逐项覆盖
  保护区设置、创建、属性释放和 join 失败。前两项不启动页函数，属性释放
  失败仍等待所有者。最后让所有者等待启动线程持有的锁，强制 join 报错，
  验证进程按 13 退出，跳过普通退出回调。
- 首轮 Darwin 栈检查读到 1,060,864 字节。该宿主页长 16,384 字节，
  多出的 12,288 字节小于一页。宿主检查现在分别核对创建时的精确栈请求、
  保护区属性与 Darwin 返回的栈范围。XOS 探针严格核对 1,048,576 字节栈和
  至少 4096 字节保护区属性。检查属性不能证明越界访问实际触发页故障。

此处只测量线程入口。XOS glibc 探针可用下列命令单独构建。

```sh
python3 scripts/build_glibc_program.py --sdk "$SDK/sysroot" --profile "$PROFILE" \
  --cxx --source tests/fixtures/webkit/page_owner_smoke.cpp --output "$OUT/page_owner.elf"
python3 tests/qt6_sdk_probe.py --image "$ISO" --payload "$OUT/page_owner.elf" \
  --marker 'CLARKE_PAGE_OWNER_PASS stack=1048576 cleanups=4' --report "$OUT/owner.json"
```

## XOS 客体

在系统源 `182b02be94f6a08e26ec3641226e3186a272ca33` 上运行
`python3 scripts/build.py --output-dir "$SYSTEM_OUT"`。用 GCC 16.2.0
构建的静态 glibc C/C++ kit 编译探针。QEMU 11.1.2 以独立 FAT 工作盘启动，
结果为 `PASSED`，串口记录 `CLARKE_PAGE_OWNER_PASS stack=1048576 cleanups=4`，
退出码 0。运行前后资源读数均为 `[129328, 3, 1]`。已将所有者头的 SHA-256
加入本地页链接器和启动前检查，缺失或改动均拒绝。

| 对象 | SHA-256 |
| --- | --- |
| 系统清单 | `8d33b7c23cac921da750070052655f45f29e7445042d6c32413a14980165dbbe` |
| 启动 ISO | `dda8784e19436654487ba3317f9ea77f18ea7b7282eae25cd1cde454058d51b3` |
| SDK 清单 | `fb3abc452ccf54f7ec0c0d4b0a247fde17c2614f1f6634e5b0c73cd9c718f29a` |
| 配置 | `2ccbfb7064d77eefbb11b561afb934c164e276485773a4d316c6954a16290b9b` |
| 目标 ELF | `e0748fb47d7624ed55338548ee4710e631db9cce973a4fe70aec352ed6a95de1` |

本次客体覆盖页面线程入口、栈、返回路径和 TSD 回收。整页仍待使用同一
入口链接 WebCore 后运行 DOM、布局、像素正反例和退出回收。
