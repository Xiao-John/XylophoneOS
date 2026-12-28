# ef14ad5e MWH 本地套接字名称与 XCB 自动连接

2026-12-27。按[本地流与显示契约](../contracts/mwh_linux_descriptors.md)，
broker 分派 x86-64 51 和 52。linux_display 和 linux_socket 按连接记录名字，
共享描述引用维持其生命周期。XCB 探针核对未绑定本地地址、完整对端、
截断与尾部哨兵。客体运行器同时检查系统调用轨迹与两种对端形式。

以 998f3bbf 和本组的三个用户态文件、三份测试建立独立源码快照。
宿主 macOS arm64，Clang 21、x86_64-elf GCC 16.2.0、QEMU 11.1.2 TCG。
按[上轮获取步骤](09eb68b1_mwh_x11_linux_xcb_guest.md)准备冻结的 Ubuntu 运行库、
头文件和 XCB 闭包，使用下列命令。每轮自动创建和释放新的 FAT32 工作盘。

```sh
python3 -B tests/mwh_linux_socket_host.py --sanitize
python3 -B scripts/build.py --quiet-demos-on-launch
for cpu in 1 4; do
  XOS_QMP_TRANSPORT=pipe python3 -B tests/mwh_x11_guest.py --system build \
    --inputs "$RUNTIME" --thread-inputs "$HEADERS" --x11-inputs "$XCB" \
    --output "$OUT/names_$cpu" --cpus "$cpu"
done
```

ASan/UBSan 六组通过，覆盖别名、出错、关闭、重用。系统源码摘要
`66abe07a5b6f10ea6004fb49a7f2a71b88768d495c3f9c764158e3d8d19ddcea`，
ISO `84eb5a245fc2eec8f37f968a7392f94f8aa1dcb9a2432a79446b7bf68a4fe99c`，
MWH `966c7bc58b8046cb60c5eda557ffa4e9fd049af2706280837e5f2fe9f47baf59`，
Linux 探针 `6dcc55afd25750b5e74608f5da4c7f6025d2bc4e18da82d2f4fd9cd747d504f4`。

单核、四核每轮四项通过。显式路径中 51/52 各调用 1/2 次，libxcb 自动选择
抽象地址时为 1/3 次。两种连接都产生红、绿和关窗帧，六类桌面资源回零，
停止服务后空闲页、任务、完成槽各自恢复至启动前的 129441/2/0 和 129440/2/0。
轨迹中余下的 ENOSYS 为 334。上轮 Linux Xvfb 对照使用当时的探针，本次增加
地址断言后的 ELF 单独验收。后续可用同一 ELF 复跑独立 Linux 对照和多客户场景。
