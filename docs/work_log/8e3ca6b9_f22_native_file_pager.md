# 8e3ca6b9 · F22 原生只读文件页按需供给

基线 `8d1580e0`，验收源码 `bbc6e99f`。sys67 op8/9 和 sys88 action 28
接入独立用户态页提供者。端点只接收已授权客户端的 CPU 读缺页。等待中的线程保留
原异常帧，成功供页后按原指令恢复。供页事务核对映像、端点、绑定、期限和源页后，
复制并发布一个私有 R+NX 叶项。页按客户端额度计入实际驻留。

VMA 和 IPC 分别记录虚拟区间及单次故障。提供者以 Files op34 内容 pin 决定实际
要读的内容。客户端整段解除或退出可关闭端点并使提供者释放 pin。提供者先退出时，
已经交付的页保留，后续冷页仍按原缺页记录结束。
[接口与生命周期](../contracts/file_pager_v1.md)

## 普通客体

```sh
python3 scripts/build.py --output-dir build/f22_file_pager
python3 tests/f22_file_pager_guest.py --system build/f22_file_pager \
    --output build/f22_file_pager_capacity_final
python3 tests/f22_demand_zero_guest.py --system build/f22_file_pager \
    --output build/f22_file_pager_demand_final
python3 tests/f20_ipc_resource_guest.py --system build/f22_file_pager \
    --output build/f22_file_pager_ipc_final
```

- 同一普通 QEMU 客体顺序通过八个场景。客户端映射 3 页，关闭源句柄并用新文件替换
  原路径。实际 CPU 读取页 0、2 时各增加 1 页驻留，读回旧 inode 的 4096 和 37
  个有效字节，末页其余字节为零。重复读取跳过 IPC，页 1 保持未驻留。进程持有页数
  与 sys67 op6 的非匿名保留、驻留字节和记录数量互相核对。
- 普通 IPC call/reply 不能驱动该专用端点或完成故障。提供者使用一页对齐、已保留
  但未驻留的地址供页时返回地址错误。前后保持 129416 个空闲页、1 个已交付 IPC
  调用及 1 个 Files pin，原 token 仍可供给正确页。
- 从未触页就整段解除时，等待集只观察到一个 `closed`，既有句柄失效。同址可重用，
  原 inode 恢复截断，Files pin 在客户端退出前已释放。提供者死后，已驻留页再次
  读取仍正确，第二个冷页按确切故障地址结束，无额外请求。冷写、冷取指、超时、
  客户端被杀和提供者等待中被杀的资源也都回收。
- 每轮返回 129546 个空闲页、2 个任务、0 个完成项。IPC 池归零，Files 回到 1 个
  会话和零打开、描述、对象与 pin。兼容回归包括同镜像的匿名按需清零和 F20 IPC
  端点满额、拒绝和回收。

| 绑定项 | 值 |
| --- | --- |
| 构建 ID | `15fc83eb9ca3e47a` |
| 系统清单 SHA-256 | `df8a320965fd8b85a976b5bc8dbe94136309d8810af3788f42e6b608d8c13da5` |
| ISO SHA-256 | `1838fdc5d57f15f05e455b83f0c0bd748cd98b981215049bda828fc0a37e8bde` |
| SDK 清单 SHA-256 | `fc1e20e4a24c1cccff2d2258c1c2ce6e234a47e20228834ff9a2bbbacbb51482` |

## 宿主回归

生产代码抽取的 IPC 委派 24 项、IPC 期限与进程等待 18 项分别通过普通及
ASan／UBSan。任务容量 12 项通过。进程等待在 Darwin 以 x86-64 执行，保留
映射地址相等的断言，用普通 mmap 地址提示适配 Linux 的 `MAP_FIXED_NOREPLACE`。
本机 arm64 低地址执行尝试由宿主终止，以上述 x86-64 结果为准。

核对 2549 项源码和 330 项构建产物。QEMU 11.1.2，单 vCPU、512 MiB RAM、
16 MiB FAT16 工作盘，串行，零容器。共用外置验证区采样峰值为 `276816 KiB`。
[回执及可逆 gzip 串口](../reports/f22_native_file_pager_20261202/manifest.json)
记录可复验的原生只读范围。GNU 运行时、多映射、共享缓存、文件 COW 与写回仍需
后续交付。4 vCPU／8 GiB／40 GiB ECS 的实际整机运行仍待验。
