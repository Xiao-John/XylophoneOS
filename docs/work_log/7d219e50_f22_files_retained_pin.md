# 7d219e50 · F22 Files 已打开对象内容 pin

公开基线 `470ab5b5`，验证源码 `9bb6ee17`。Files wire v2 op34 和原生
`file::client::retain_pin` 从调用会话的可读句柄获得一个独立、偏移为零的内容 pin。
旧路径被替换也不会改变该句柄指向的 inode。新 pin 与原描述共用 FatFs `FIL`，
只增加一个会话句柄、打开描述和对象引用。写者冲突、描述回收和会话关闭沿用
Files 的现有路径。原生和 glibc Files 传输都校验成功回复的句柄、大小和 inode。
[文件身份与接口](../contracts/file_identity.md)

## 验证

```sh
python3 scripts/build.py --output-dir build/f22_files_pin
python3 tests/file_identity_guest.py --retain-pin-only --system build/f22_files_pin \
    --report build/f22_files_pin_guest/report.json
python3 tests/f20_files_resource_observation_guest.py --system build/f22_files_pin \
    --output build/f22_files_pin_f20
python3 tests/file_identity_guest.py --system build/f22_files_pin \
    --report build/f22_files_pin_full_guest/report.json
python3 tests/file_identity_host.py --output build/f22_files_pin_host
```

普通 Xsh 客体从源句柄获取 pin 前先移动 A 并在原名写入 B，再确认 pin 与
原句柄偏移相互独立。关闭原句柄后仍能读 A；B 可写，A 的写入和截断保持
busy，最后一个 pin 释放后截断成功。拒绝调用保持 SDK 输出参数和资源使用。
Files 探针前后均为 1 个会话、零用户打开句柄、零描述、零文件对象和零 pin，
挂载健康。两次采样期间测试卷可用字节减少 4096。主机仅使用一台 QEMU 串行执行客体。

- 宿主生产 Files/FatFs 夹具通过 26 项，包括所有者、失效句柄、写者冲突、会话满额
  和失败后的槽位检查。此宿主缺可处理其对象的 objcopy，汇总套件随后停止在 libc
  测试链接前。
- 生产 glibc C 会话文件通过定向宿主测试及 ASan／UBSan，只替换系统调用传输。
  覆盖合格新句柄、重复源句柄、虚拟 inode 和旧服务 `invalid`。前两种异常成功
  回复会让后续 RPC 无法发送，明确错误仍可继续使用原会话。完整 glibc G3 Linux
  宿主套件与 glibc 客体未运行。
- 普通 Files 容量回归通过。普通 Xsh 身份和近满 FAT16 回归也通过。近满夹具现在
  链接产品 ELF 检查器，并在采样前停止音频自动启动，以保持 Files 压力的任务基线。
  dash 回归需要指定构建产物，未运行。

| 绑定项 | 值 |
|---|---|
| 构建 ID | `362da99acdeeec00` |
| 系统清单 SHA-256 | `f82eace010ffb31ce6dc6cace66dcf29b5503c4f94c3c18219f11e8e18212413` |
| ISO SHA-256 | `5b36e209acb44ffc129283c872db2f48f5eb78891697088754072671d91699dc` |

QEMU 11.1.2，单 vCPU，TCG。实际验证 2542 项源码和 329 项构建产物。F22 共用外置
验证区已采样峰值 `271092 KiB`，零容器。
[客体回执及可逆 gzip 串口](../reports/f22_files_retained_pin_20261202/manifest.json)
由平铺索引绑定。按需填页和真实 ECS 混跑待后续验证。
