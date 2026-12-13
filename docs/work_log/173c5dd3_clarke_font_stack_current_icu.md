# 173c5dd3 clarke font stack current icu

2026-12-13，基线 `8e8e18e9`。ClarkE runtime 线为
[字体构建器](../../src/ports/webkit/fonts/build_target.py)增加
`--icu-target DIR`。参数指向 [ICU 构建器](../../src/ports/webkit/icu/build_target.py)
的输出根。字体库编译和探针链接直接使用 `DIR/install`，省去 ICU 的再次打包和解包。

## 绑定关系

原来的 `--icu-archive` 使用 WebKit 锁中的 LLInt 归档、三个库和固定 SDK 树，
历史验收仍可按原命令重放。两种输入互斥。目录模式从
[ICU 源码锁](../../src/ports/webkit/icu/source_lock.json)和当前工具获取预期值。

- [输入模块](../../src/ports/webkit/icu/icu_target.py)调用 `verify_profile`
  核实真实 glibc C/C++ SDK 树，核对 profile、SDK 清单、源归档及签名和密钥摘要、
  五项配方文件与 GCC、G++、as、ld、ar、ranlib。构建前后均重新读取。
- 以相对路径到 SHA-256 的规范 JSON 映射绑定完整头文件目录。流式核对
  ICU4C 79.1 已锁定源码中 common、i18n、io 三组公共头共 205 个，摘要为
  `b8fade9ac4be994662790f7722f5c34b28c08e3e701d8510c4ff95948b6f4e56`。
  [ICU 说明](../../src/ports/webkit/icu/README.md)提供了可重放的命令。
- 固定读取 `libicudata.a`、`libicui18n.a`、`libicuuc.a`，核对所有成员的
  x86-64 ELF 可重定位对象头和各库摘要。库的内容摘要由本机构建产生。
  消费方先保存 `load_icu_target` 返回的清单摘要及完整绑定，再在写出回执前
  调用 `verify_icu_target`，检测期间连同清单一起替换库的情况。
- 原生数据工具使用宿主编译器。目标构建配置 `COMPILER_PATH` 和 `PATH`
  指向已核对的交叉工具，令 `pkgdata` 产生 GNU 汇编交给目标 GCC 处理。

## 定向验证

```sh
python3 -B src/ports/webkit/icu/build_target.py --help
python3 -B src/ports/webkit/fonts/build_target.py --help
python3 -B tests/webkit_icu_input_test.py -v
```

macOS 上两个入口均可启动。[十项宿主测试](../../tests/webkit_icu_input_test.py)
全部通过。测试使用临时小型 SDK 树和 GNU 归档，替代 glibc ABI 探测与工具身份查询，
实际执行 profile、文件树、严格 JSON 与归档读取检查。覆盖两种输入互斥、原归档的
SDK 约束、错误目标、清单改写、缺库、路径重定向、头文件增删和构建中途替换。

本机六件交叉工具均成功返回版本。GCC、G++ 的 `-print-prog-name=as` 和
`-print-prog-name=ld` 与目标环境 `PATH` 均解析到同一套 x86_64 ELF 工具。
从官方归档单独取出 `pkgdataMakefile.in` 执行 GNU make 递归传参检查，得到
`GENCCODE_ASSEMBLY_TYPE=-a gcc`。临时目录已回收。主代理负责用同一 SDK
实际编译 ICU、字形库与目标探针并另记客体结果。
