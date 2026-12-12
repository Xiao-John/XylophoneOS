# 47076269 · Files 会话句柄表瘦身

`src/user/services/files.cpp` 以非零 handle 表示槽位已占用。
`next_handle` 在最大值后返回 full，释放仍整项清零。普通 open、匿名对象、
目录、空设备和 retain_pin 共用描述与句柄的发布，transfer 仍只增加别名引用。
查找直接比较已验证非零的句柄。没有 pin 或写位的普通读打开跳过全局描述冲突扫描。
[Files 容量与身份](../contracts/resource_capacity.md)中的各池限额、wire 与错误语义保持。

## 结果和复验

基线为 `4c5ff4ee8322214e951fe8116418c07644c8ee80`。本次宿主为 macOS arm64，Apple Clang 21.0.0。
普通系统由 `python3 scripts/build.py` 构建，x86_64-elf GCC 16.2.0、
Binutils 2.47.20260726、NASM 3.02。下述客体结果属于本轮五项优化的整合树
`ae2fa8d57f97c2f9`，ISO SHA-256
`507394445ad0c8a610075d532a5cadb3c6f31ecff10846573531244088a66174`。
本机 QEMU 11.1.2 TCG，单 vCPU。单独分支的镜像、固定 QEMU 11.1.3 与 SMP 需另验。

`x86_64-elf-nm -SC user_files.elf` 中 sessions 从 198,656 降至 133,120 字节，
64 会话 × 256 槽每槽节省 4 字节。Files 的 BSS 从 991,904 降至 926,368 字节。
新夹具 `tests/fixtures/file_semantics/files_resource_observation_host.cpp`
锁定两字段大小，并验证零句柄、旧代、最高代关闭和耗尽后不回绕。

通过的检查如下。

```sh
python3 tests/f20_files_resource_observation_host.py --sanitize
python3 tests/f20_files_resource_observation_host.py --descriptor-capacity 256 --files-handle-capacity 288 --files-description-capacity 1280
python3 tests/file_identity_host.py --service-only
python3 tests/file_smoke.py
python3 tests/f20_files_resource_observation_guest.py --system build --output build/opt_f20
python3 tests/f23_files_capacity_guest.py --system build --handles 256 --output ../opt_f23
```

两档宿主均覆盖 28 项 Files 语义、满额拒绝、别名、独立描述与回收。身份专项 27 项
包括 fork、pin 和近满盘。普通客体 E05 通过 8 项，F20 资源观测与 F23 默认档
clean、exit、launch 均通过。F23 首次指定系统目录下的输出被拒，改用同级独立目录后通过。
本地日志在 `build/opt_logs/`，F23 回执在 `../opt_f23/`。
下一步可在独立分支执行相同命令并复跑 Files288 客体。
