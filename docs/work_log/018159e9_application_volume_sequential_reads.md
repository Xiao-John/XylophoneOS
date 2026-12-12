# 018159e9 · 应用卷单次顺序读复用已验证索引

`src/user/storage/application_files.{cpp,hpp}` 在同一次 read 的连续页间复用
已校验的公共基数树路径。首页从根重读，后续页只在进入新子树时读取对应索引，
每个实际数据页都核验摘要。稀疏区返回零，下一次请求、写入、旧格式各按自己的
读取流程处理。复用原有每层缓冲。范围见[分页文件契约](../contracts/application_paged_files.md)。

## 验证与复现

基线 `4c5ff4ee8322214e951fe8116418c07644c8ee80`，macOS arm64、Apple Clang 21.0.0。
以 `git show 4c5ff4ee:src/user/storage/application_files.cpp` 及对应头文件在
`build/old/storage/` 还原基线。用本次 `tests/fixtures/application_paged_host.cpp`
及基线实现直编对照，旧代码因新增读取次数上限按预期失败。旧版严格转换检查在
两个有限目录下标返回处失败，对照编译省去 `-Wconversion`，现已明确转换。

```sh
c++ -std=c++20 -O2 -Wall -Wextra -Werror -Ibuild/old -Isrc/user -Isrc/shared/include -idirafter src/user/include tests/fixtures/application_paged_host.cpp src/user/storage/application_volume.cpp build/old/storage/application_files.cpp -o build/old/paged
build/old/paged
python3 tests/application_paged_host.py --output build/paged
python3 tests/application_files_host.py --sanitize --output build/app_files
python3 tests/application_service_host.py --sanitize --output build/app_service2
```

分页宿主通过 62,467 次检查。直接调用存储层读取 3 MiB 的后端块读取从 7,680
降至 788，跨两页同叶从 20 到 11、跨叶从 20 到 12，三轮结果一致。
补测缺失子树边界和再次请求时的损坏检测。文件宿主通过。
`tests/fixtures/file_semantics/application_service_host.cpp` 为 macOS 链接补足
可选请求 ID 钩子，原来链接缺符号。服务宿主通过 658 次检查，实际 SDK 在
4 GiB + 4094 处的 8 字节跨页 RPC 读了 11 块。3 MiB 是直接调用规模，
单个 SDK 请求上限为 3,600 字节。计数衡量块读取次数。

五模块整合树使用 x86_64-elf GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02，
本机 QEMU 11.1.2 TCG 单核。应用卷专用构建 `e2af834d30128aa6`，
ISO SHA-256 `d19ed62bbfce0d2e7f4e8c9d749b00cf8ba2e714741b0cc2779556e4d7fc31ad`。

```sh
python3 scripts/build.py --output-dir build/f26 --application-volume-start 4096 --application-volume-blocks 256
python3 scripts/make_application_work_disk.py build/opt_app.img --fat-mib 16 --application-blocks 256 --uuid 00112233445566778899aabbccddeeff
python3 tests/application_files_guest.py --system build/f26 --work-disk build/opt_app.img
python3 scripts/application_volume_image.py --region-start 4096 --region-blocks 256 file-get build/opt_app.img app-target 4294971390 13 build/opt_app_export --uid 1 --gid 1
```

F26 原生协议、64 位稀疏偏移、原子替换、同步、冷启动恢复均通过，离线导出
13 字节与 `persistent-v1` 一致。日志在 `build/opt_logs/`。
下一步可在独立分支及固定 QEMU 11.1.3 上复跑，SMP 与吞吐率未测。
