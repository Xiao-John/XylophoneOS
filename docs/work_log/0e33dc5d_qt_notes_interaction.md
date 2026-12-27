# 0e33dc5d Qt Notes 客体交互与正常失败

2026-12-27。使用含 [Files 分段保存修复](../contracts/glibc_files_v1.md)的
`4d9fa96d` 系统，构建 ID `da5084a6fb8b565e`。宿主 macOS arm64，
QEMU 11.1.2 TCG，单核 512 MiB，目标 x86-64 glibc 2.44、GCC 16.2.0、
[Qt 6.8.3 Widgets 组合](bd7b5e98_qt_widgets_macos_arm64_mobius_glibc_shell.md)。
系统 ISO 为 `4d668ed7ae2ac6f2ff1d43ae2aed6ae9a44b0377cf309afe69bfbc237aef9870`，
Notes 为 `77641ca4f41d9eb17c5dbef460cc78f402bcb7e8a7239f0a420ea61f8bc95492`。

## 行为和验收

`qxos.cpp` 在平台初始化且尚无事件循环时，连接或 hello 失败会写出原因并以 72
退出。GUI 和 Widgets 的无显示用例都要求正常退出码 72。Widgets 客体已跑，
独立 GUI 用例只同步了断言。Widgets 以独立参数记录实际装载时限，默认仍为 90 秒。
首次并行运行在装载结束前到达时限。后续用 360 秒，在每次卸载后核对资源。
原脚本在长文档打开后固定等待 1.1 秒，会读取上一次操作的采样。又发现无间隔
发送大幅 PS/2 移动会丢位移。改用 MU1 同一指针操作，并按操作后新增的完整采样
核对光标、滚动和第二次未保存保护。

```sh
for scenario in interactive no-vga lifecycle; do
  python3 -B tests/qt6_widgets_acceptance.py --image "$SYSTEM/xos-install.iso" \
    --payload "$MU1/notes.elf" --load-timeout 360 --case "$scenario" \
    --output "$PWD/build/notes_$scenario"
done
```

- interactive 通过 8 项。PS/2 多行、选区、替换、Ctrl+S、鼠标定位、长文档滚动、
  取消、放弃和新建都通过。同步关机后导回普通文件 187 字节、长文档 10511、
  BOM+CRLF 18、空文件 0、无末尾换行 10、新文件 8，逐字节相等；重启后从同一
  工作盘打开修改后的文件。该轮在另一组修改编译路径后使用冻结的 220 个源文件，
  仅将回执中的源路径重定位到该快照，逐一重算并比对全部 366 项原始摘要。
  原回执摘要为 `3c51c3acd9c0aa379b4ebb5a40b19cbb6464b776ec9bcf50b16384d8bce73bcb`。
- no-vga 通过，正常退出 72，空闲页、任务和完成槽恢复到 129368 / 3 / 1。
- lifecycle 通过 4 项。三次创建退出、强制回收、显示服务退出和重启后再运行，
  最终资源为 129367 / 3 / 1。两轮均用原始回执。

安装版 MU1 另用三份 XPK 与独立会话控制器运行 `tests/mobius_mu1_qt_guest.py
--check-unsaved`，从真实 FAT32 安装盘启动，Notes 关闭后 Qt Demo 保持运行，
再次启动 Notes，最终完整回收。本轮使用复制上传；共享上传和 #699 Shell 单独验收。
