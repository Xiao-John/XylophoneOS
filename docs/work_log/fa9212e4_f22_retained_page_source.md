# fa9212e4 · F22 Files 保留 pin 整页读取

基线 `7886cab4`，验证源码 `9281596e`。原生 SDK 的 `retained_page_source`
使用现有 Files op34，从已打开的文件取得绑定会话的独立 pin。以固定位点读取
4 KiB 页，在内部暂存完整结果，成功后才写入调用方缓冲区。部分末页以零补齐。
动态装载器在原有 pin、期限及诊断下复用页读取；关闭或隔离失败闭包时清掉缓存，
保留现有关闭重试。打包后的 XyPM 也包含共享读取头，本次通过扁平目录的目标编译。
[页源契约](../contracts/file_identity.md)

## 验证

```sh
python3 scripts/build.py --output-dir build/f22_retained_pages
python3 tests/file_identity_guest.py --system build/f22_retained_pages --retain-pin-only \
    --report build/f22_retained_file_pin/report.json
python3 tests/file_identity_guest.py --system build/f22_retained_pages \
    --report build/f22_retained_file_full/report.json
python3 tests/f20_files_resource_observation_guest.py --system build/f22_retained_pages \
    --output build/f22_retained_files_f20
python3 tests/glibc_d1_native_image_map_guest.py --system build/f22_retained_pages \
    --output build/f22_retained_d1
```

- 普通 Xsh 验证源句柄关闭、改名和原路径替换后仍读取旧 inode 的整页与尾页，
  末页为 37 个字节加零填充。越界和未对齐调用保留目标。最后一个 pin 关闭后可截断。
  Files 前后均是 1 个会话、零普通句柄、零描述、零文件对象及零 pin。
- 同一 ISO 上复验近满 FAT16、Files 描述符配额与回收，以及原生 D1 的两份大映像和
  256 个片段全满时的 4104 页整段解除。D1 回收到 129467 个空闲页、3 个任务、
  1 个完成项的初始值。
- 生产 Files/FatFs 的原有 26 项通过。将同一故障夹具的整页用例独立链接到实际
  Files 与 FatFs，第二次 `read_at` 的 `FR_DISK_ERR` 保留整个目标页。重试恰好
  再读两次，对齐 EOF 不增加请求。标准及 ASan／UBSan 两次通过。完整宿主
  libc 汇总套件因 macOS libc++ 与 XOS newlib 头冲突停在第二阶段编译。
- 定向生产 SDK 探针在普通与 ASan／UBSan 两种配置通过第二段失败、对齐 EOF、
  跨会话拒绝及关闭失败后重试。动态闭包宿主套件的基础、短读、超长和截断等
  39 个场景在普通与 ASan／UBSan 两种配置通过；本机 Apple Clang 关闭现有文件
  的 `misleading-indentation` 和夹具的 `missing-braces` 警告。

| 绑定项 | 值 |
| --- | --- |
| 构建 ID | `f65acb903cc54057` |
| 系统清单 SHA-256 | `bc6fd8a310cb48ed385b422cb7344cad09d8b5fc71860fa108cc44baccf4d604` |
| ISO SHA-256 | `a5eead23b5825c1e306ee3d04df70931dff265c02ebbe06c647babff8dcd56f4` |
| SDK 清单 SHA-256 | `277de5f6318b6ccc9ffa1f2d7f04586c957d8f0148c814413f9b21eb246ea26c` |

单 vCPU QEMU 11.1.2，串行验收，零容器。核对 2545 项源码和 330 项构建产物。
共用外置验证区采样峰值为 `271092 KiB`。
[绑定后的回执及可逆 gzip 日志](../reports/f22_retained_page_source_20261202/manifest.json)
覆盖普通原生客体和上述宿主范围。CPU 未驻留文件页的交付及撤销由独立页提供者
验收。另需实测 GNU rtld、dash 以及 4 vCPU／8 GiB／40 GiB ECS 整机。
