# ece0f2ac clarke webcore guest staging

2026-12-13，基线 `413736bf`。按 `STATE_L.md` 分工为 ClarkE 的本地页面与
独立组件入口共用一套流式工作盘校验，核对已写入 FAT32 的实际字节。

## 工作盘约定

[读取器](../../tests/webkit_guest_disk.py) 仅处理
[`create_fat32`](../../scripts/make_work_disk.py) 创建的新盘，读取发生在
FatFs 导入结束后和启动 QEMU 前。参数为镜像路径与按写入顺序排列的
`{客体绝对路径: (字节数, SHA-256)}`，成功返回逐文件的实际 SHA-256。
两种目录布局如下。

| 入口 | 写入顺序 |
|---|---|
| 独立组件 | `/PROBE.ELF` |
| 本地页面 | `/PAGE.ELF`、`/PAGE.HTML`、`/WRONG.HTML` |

核对 FAT32 引导扇区及其备份、实际盘长、两份 FAT、根目录簇、目录项、
大小、链尾和数据簇范围。两个 `.HTML` 扩展名各使 FatFs 生成一个长文件名
记录，逐字节检查 UTF-16LE 名称、填充和与 `PAGE~1.HTM`、`WRONG~1.HTM`
短别名对应的校验和。每个数据簇按文件剩余长度最多读取 4 KiB，并在内存中
将访问过的 FAT 链接清零。重复访问、环、跨文件共享、遗漏的分配和额外目录
记录均会拒绝启动。

[本地页面入口](../../tests/webkit_local_page_guest.py) 将一份 ELF 和两份 HTML
导入临时工作盘，直接计算簇链摘要，省去完整 ELF 导出副本。正例使用
[`local_page.html`](../../tests/fixtures/webkit/local_page.html)，反例只把唯一
蓝色背景规则改为黄色。每次 `exec-file` 默认等待 120 秒，大文件可显式给出
`--timeout 120` 至 `--timeout 600`。回执记录所用时间上限与读取器摘要。
关闭客体后释放临时盘。

正例要求退出码 0 和一次 `XOS_WEBCORE_LOCAL_PAGE_PASS 120x90 DOM CSS red blue white`，
反例要求退出码 11 且无成功标记。两次运行后均复核启动前的空闲页、任务及
完成记录数。

## 定向验证

```sh
python3 -B tests/webkit_guest_disk_test.py -v
python3 -B tests/webkit_local_page_receipt_test.py -v
python3 -B tests/webkit_local_page_guest.py --help
```

[工作盘测试](../../tests/webkit_guest_disk_test.py) 11 项和页面回执测试 3 项通过。
并行开发的组件入口另行联调 12 项通过，命令和范围见工作记录 `492c26e7`。
工作盘测试在独立临时目录使用仓库 FatFs 工具，
覆盖真实单文件、三文件、多簇、非连续高簇号、内容及长度差异、长短名称、
截断、链路与额外文件。模拟客体响应验证默认和延长超时、正反例、资源变化
及退出清理。另逐个核对 512–2048 MiB 整数档的 FAT 扇区数计算。

宿主测试在 52 次回读入口采样，临时目录文件的物理分配最高 1,236,992 字节，
回收后确认临时根目录已消失。真实页面的目标编译、链接和 QEMU 验收由主代理执行。
