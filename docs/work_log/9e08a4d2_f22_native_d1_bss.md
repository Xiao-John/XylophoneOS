# 9e08a4d2 · F22 原生 D1 完整 BSS 页按需装入

公开基线 `8eae8650`。原生 `map_verified_image` 在已校验的 RW LOAD 内仅给完整
BSS 页设置按需清零。含文件字节的最后一页和 BSS 段尾不足一页的部分仍立即提交。
页保护和 RELRO 继续在已验证范围执行，定位读取的文件字节范围不变。准入继续按完整
LOAD 预算约束，避免把暂未使用的页当作提高地址空间额度。

分配错误和容量错误继续整段回滚。旧内核对经验证的 op7 返回 `invalid` 时沿用原
LOAD 分批提交。GNU rtld 调用仍选择原来的整段提交策略；这一入口的按需接入需要
用实际 glibc 运行库和动态应用验证。

## 验证

```sh
python3 scripts/build.py --output-dir build/f22_d1_lazy
python3 tests/glibc_d1_native_image_map_guest.py --system build/f22_d1_lazy \
    --output build/f22_d1_lazy_guest
```

使用同一新装载器与同一新探针，在旧内核源码上重建并复跑。运行器
`--expect-eager-bss` 要求旧 ABI 回退实际提交完整 LOAD。

两次实际使用同样的 ELF 布局，每份映像有 4101 个 LOAD 页，其中 4096 页是完整 BSS。
以 op6 与进程实际持有页两个读数交叉验证。新内核第一、第二份映像累计驻留 5、
10 页，关闭 Files pin 后，两次独立触页分别增至 11、12 页。旧核回退累计驻留
4101、8202 页，后两次访问仍为 8202 页。每个映像在此前未触页时少驻留 16 MiB。
两次都覆盖 R／RX／RW、部分 BSS／RELRO、实际执行、预算拒绝、回滚和读取原 inode。

为保留 #501 精确回归，先触遍首份 BSS 并显式转成普通已提交页，再将 256 个匿名
片段用满。两套都一次释放 4104 页映像、复用地址，并保持第二份映像的数据及执行。
各自进程和完成项恢复基线，空闲页恢复到新内核 129472、旧内核 129473。

旧 ABI 对照 `94021548` 的 `src/kernel/` 全树与公开 `d9b0d0b6` 逐文件一致。
两次装载器和探针源码完全一致，新内核运行输入 `bb455201`。

| 绑定项 | 新内核 | 旧内核回退 |
|---|---|---|
| 构建 ID | `95fe6069f8217c39` | `f786b51438675248` |
| 系统清单 SHA-256 | `33ffa7110f39f8dc33b82c43b9961e5552d66ab5fc4bbfd027eb3a33750c6ed3` | `162e2abff7b46884e0253f1aa0eb79007b2bb9243e8b2535e2a8f38a05bdf84a` |
| ISO SHA-256 | `f23bbd2e08c69d06b8d65b625221165ad5726d6066fd944fdd2dca02a877fe8c` | `e62700b534b6ef314f9f536b07c3faf602678bbac258f2884494d65fbbfcf9e6` |

每套 2544 项源码和 329 项产物验证通过。本机 QEMU 11.1.2，单 vCPU，TCG，
512 MiB 稀疏盘，串行，无容器。F22 共用外置区的采样峰值为 `271092 KiB`。
[回执路径派生与可逆 gzip 串口](../reports/f22_native_d1_bss_20261202/manifest.json)
由平铺索引绑定。原生 D1 完整动态闭包、GNU rtld 真实应用和 ECS 整机仍待验收。
