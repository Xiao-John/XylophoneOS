# 0ae0e935 · glibc xypm 构建与离线工作盘恢复

2026-12-27。基线 `32e2a178`，macOS arm64、Python 3.12.15、GCC 16.2.0、
glibc 2.44，x86-64 BIOS、QEMU 11.1.2 TCG、单核 512 MiB。系统
`e7419ed2ec229186`，profile `xos-x86_64-glibc-desktop-cxx-1227`。

## 复现与修复

- glibc xypm 从原生 Files、console 和 syscall 源文件重编时首先缺
  `xos/pipe_capacity.h`。`scripts/build_xypm.py` 补入该文件和应用文件、
  IPC 对端预算、线程、设备四份 ABI 头。三份资源配置头继续使用所选 SDK。
  普通版和故障注入版各打出含 44 个文件的 XPK，故障版包内 18 个原生输入与源码逐一相符。
- 原离线工具在带有 `/var/lib/xypm/txdata/prepare` 的三应用盘副本上仍能导出
  升级后的 Notes 盘，执行 108 次变更，恢复材料仍在。按
  [P2 恢复契约](../plans/packages.md) 和 supervisor 的 `marker_is_absent`，
  `scripts/xypm_image.py` 在源文件加锁复制后、修改私有副本前检查
  `transaction`、`txdata`、`transaction_commit`。有任一项就要求先执行客体恢复。
  只读查询仍可诊断，未发布的 `txprep` 保留。
- `tests/package_p1_cases.py` 通过 14 组，覆盖四种待恢复状态分别拒绝
  install、upgrade 和 remove，源盘摘要逐次相同且无输出盘。空的 `txprep`
  允许升级并原样保留。宿主工具缓存测试和 SDK/profile 的 45 项合成检查均通过。

## 实测

`tests/package_p2_transactions.py` 用普通版启动五次，8 组通过。验证缺少维护租约、
错误包摘要、恢复、安装、重启回读、升级、卸载，以及两种用户数据保留场景。
`tests/xypm_offline_recovery_guest.py` 用故障版在三张独立 FAT32 盘上安装
三文件 `friends.p2`，按同步检查点中断进程，逐盘检查实际日志阶段。每次离线写入
均遭拒绝，原盘摘要相同且未导出候选。冷启动该盘后由系统内置恢复器执行
`maint-recover-boot`，再从宿主重试，3 个文件逐一核验，用户数据和工作程序字节保持一致。

| 检查点 | 中断时磁盘状态 | 恢复结果 | 重试 |
| --- | --- | --- | --- |
| 6 | 已发布准备目录，尚无日志 | 清理准备目录，安装集为空 | install |
| 24 | 已发布日志，尚无提交标志 | 回滚，安装集为空 | install |
| 34 | 已有提交标志 | 清理，保留 friends.p2 | upgrade |

六次中断与恢复启动均回到 129441 空闲页、2 个任务、0 个完成槽。
本轮覆盖进程同步中断，物理断电、扇区撕裂和非同步写缓存丢失未运行。
以后调整事务步骤时，先核对每个检查点在盘上的实际标志，再重跑此组。

## 复跑

`SYSTEM` 为含 ISO 和 manifest 的构建目录，`KIT` 含 sdk 和 profile.json。
工作程序从独立源码快照构建，在该快照运行已有的 P2 测试，使用独立 build 目录。
`OUT` 指向本地验收目录，下列相对输出名对应原始回执。

```sh
export XOS_QMP_TRANSPORT=pipe
python3 -B scripts/build_xypm.py --sdk "$KIT/sdk" --profile "$KIT/profile.json" > "$OUT/normal_build_2.log"
python3 -B scripts/build_xypm.py --fault-injection --sdk "$KIT/sdk" --profile "$KIT/profile.json" > "$OUT/fault_build_2.log"
python3 -B tests/package_p1_cases.py --report "$OUT/p1.json"
python3 -B tests/xypm_host_cache.py
python3 -B tests/xypm_sdk_profile_host.py --output "$OUT/profiles"
python3 -B tests/package_p2_transactions.py --system "$SYSTEM" --profile "$KIT/profile.json" \
  --xypm-build "$OUT/normal_build_2.log" --output "$OUT/normal_guest"
python3 -B tests/xypm_offline_recovery_guest.py --system "$SYSTEM" --profile "$KIT/profile.json" \
  --fault-build "$OUT/fault_build_2.log" --output "$OUT/recovery_final"
```

| 输入或回执 | SHA-256 |
| --- | --- |
| 系统 ISO | `85c68ec95dfe6527bf91e9a10f316139767922c0adbb0b1926f2f7c1f9eb11c1` |
| 系统 manifest | `f009037d9b800c0226adebb8b5fba8a8b0be19026a884fcc3742d8b91ffdf2ea` |
| SDK manifest | `9bd27efae657fa4bbc38fff4602f26f82e53f664c09a5363d6084f50efcc64b1` |
| profile | `48a1366917b9f7d931d65ed6579921abb5495c253d7857bb6817866e87bc9d4c` |
| 普通版 ELF | `cac732d434141a2b4ccdf418b5f96ccc768e3721fc4ece4ea1179ba2d8fa6231` |
| 普通版 XPK | `5ac6e48df01f2cb0cb3a14af95e748f5047f7bde4b345255c2b5c36c2dafe1da` |
| 故障版 ELF | `e525c6747fa6f58c4157553c39228908b133ea7deb7e4bd4d9d86149e94bb5af` |
| 故障版 XPK | `b9f672d1d3f2fef58ecbf893c69106ba257d5eb0f78d2bc7583f9cbfe7d2d8a5` |
| 普通版 normal_guest/transaction_report.json | `6913add728c53b4fdb65dc913c7ef9157fbd6be7a826c800c58fc185ae52200f` |
| 故障版 recovery_final/report.json | `c29efed255d62ab825512139bbf6b8ab30b8986d52e45edaee184aa5e08eab4b` |
