# c4dd3a90 · F22 单进程多段只读文件映射

基线 `81cd3d41`，验收源码 `42f0832f`。客户端可通过独立端点在同一映像中
建立多段只读文件映射。缺页用当前进程映像、VMA 地址及所有者键选择端点。每段自己的
驻留计数放入 VMA 原有填充，记录仍为 32 字节。已经关闭的提供者端点归还 IPC
池，离线 VMA 仍保留地址和已驻留私有页。映像退出和成功 exec 清理该映像的所有
绑定。已有 sys67、IPC v1 请求、SDK 方法及数值保持。
[页提供者契约](../contracts/file_pager_v1.md)

## 可复验范围

```sh
python3 scripts/build.py --output-dir build/f22_multi_pager
python3 tests/f22_multi_file_pager_guest.py --system build/f22_multi_pager \
    --output build/f22_multi_pager_guest
python3 tests/f22_file_pager_guest.py --system build/f22_multi_pager \
    --output build/f22_multi_pager_base_regression
```

两套提供者使用相同 cookie、badge 和页号，各自持有不同的 Files 内容 pin。
三个客体场景覆盖精确解除、先读一页再失去提供者、冷区间先失去提供者。A 的
端点与 pin 释放时客户端和 B 仍活跃。精确解除 A 后可复用其地址，B 已驻留
的数据保持正确，第二个冷页仍从 B 供给，末页按实际长度补零。A 在离线后
只保留已经交付的页，其冷页按精确地址结束。各段保留与驻留通过 sys67 op6
和进程持有页数交叉检查。资源逐轮回到 129545 个空闲页、2 个任务和 0 个完成项。

同一探针源码以各自绑定的 SDK 构建。用 `--expect-single-mapping` 与
`--system-source` 运行旧对照。其内核源码与公开 `81cd3d41` 的 `src/kernel`
一致。在两个受让句柄都取得后，旧内核成功建立 A，拒绝 B，随后仍能读取和释放
A。两个控制环境分别核验探针哈希。

原生 pager 的原有八项客体回归通过。IPC 委派宿主 24 项通过普通及 ASan／UBSan。
匿名按需清零客体回归通过。VMA 宿主套件通过四档配置的 192000 次模型操作以及
COW copyout 与生命周期检查。本机以 x86-64 执行那套 VMA 宿主夹具和 GNU C 头检查。
实际验证使用单 vCPU、512 MiB RAM 和 16 MiB FAT16 工作盘，串行、零容器。

| 绑定项 | 多映射 | 旧单映射对照 |
| --- | --- | --- |
| 构建 ID | `2b02dd8a78411d48` | `a4f0ac90feed78f7` |
| 系统清单 SHA-256 | `7f20c05a41aab72490a7abae6ca1276b5ea055fcf9cd67bdb48c3ea3d36acf0c` | `87be42478fd76b2f5967a3eb3f3481780527f79fb7c866b8bb5c9a9adb54549b` |
| ISO SHA-256 | `d5a84f2e80fcf75b6d6d7774ff1e1a7408a0d403ece6501ef4542131cbd492c7` | `62dc54ea2037806b58693d26a596da55fdaba3f2b1af2f2834fa8d03211d9ffd` |

多映射镜像核对 2553 项源码和 330 项构建产物。
[回执及可逆 gzip 串口](../reports/f22_multiple_file_pagers_20261202/manifest.json)
绑定本轮证据。多线程供页、共享缓存、写回与实际 ECS 运行仍待交付。
