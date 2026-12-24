# MWH F13-C10 同步等待和远端页操作复核

## 运行身份

- 源码 `5e5f57ae1c923dd7d7121260ccf1b8bac26f175e`，构建 `89c5d2a7f4a84fac`。
  本地使用 QEMU 11.1.2、GCC 16.2.0、Binutils 2.47.20260726、NASM 3.02。
  本地整机 2776 个源码输入与 Git 内容逐一比较通过，ISO 和 SDK 清单按产物重新计算。
- [CI 49115167229](https://github.com/Xiao-John/XylophoneOS/actions/runs/49115167229)
  使用 QEMU 11.1.3，合成提交 `809ffc6c1b32bf45d312ec00187863f56a672d4b`
  的父提交为 `8ddf9985` 和上述源码，Git 树与源码完全相同。
  原归档 16677061406 的 SHA-256 为
  `3489daf1b99d936b94b038b72720aea2fb13e97ce70deba30599045ea866deb9`。
  已核对下载摘要、ZIP 完整性、报告中的源码及各项回收，按原字节提取报告和串口。
- 两处 ISO SHA-256 均为
  `78bde163c512e873574024d9aa0113556e3c7b55afb2b8a70c6a4c1c89e81f3e`。
  本地 SDK manifest 为
  `8a80c1a33ab4ae5aab44715caba1a2cd31ea61ece90ec7f2f8604f4f95aec26d`，
  CI 为 `2a9f7546c23c4077a25acf5a76f223a2552e0a1e0909e4e0ccb568410f32288c`。
  Linux 对照在各自环境使用该环境构建的同一份探针。两地编译输出按各自身份记录。

## 结果与边界

本地和 CI 均完成单核原生 45 项、四核集成 38 项、单核和四核动态各 21 项通过。
资源基线按空闲页、任务、完成记录分别为单核 129328/3/1、四核 129327/3/1。
原生矩阵末项另查无绑定程序拒绝。动态探针逐例核对退出状态和三项资源。
四次 sigwait 均记录 18 次 syscall 128、7 次挂起、5 次捕获和 8 次领取。
TID 5 在超时后发生运行中捕获，TID 6 被其他处理函数打断，TID 7 解屏蔽后发出的
被忽略信号由已阻塞并等待它的主线程领取一次。Linux 对照见
`ci_sigwait_linux.txt` 和 `local_sigwait_linux.serial.txt`。
宿主 23 组 Linux 线程测试及 2378 项现场检查在 ASan/UBSan 下通过。
全库许可检查在既有 `tests/f25_wait_handshake_model.py` 缺少 SPDX 处停止。

[旧 CI 48950174823](https://github.com/Xiao-John/XylophoneOS/actions/runs/48950174823)
的 16607170802 归档摘要为
`bfca405f555043241dc9961caf1a1fae79a22dab12e6f8f38379fe62fd24f7ed`，
合成提交 `4a9be971` 与 `2efec686` 同树。保留其四核失败报告和原始串口。
当时取消映射故障例只记录到远端 8、9。三个终态故障场景各增加三轮同址
映射、读回、改权、写回和解除，保留逐次返回值、心跳与远端动作断言。
新版 CI 的四个场景分别记录 41、12、13、16 条真实远端页操作。

本地连续五轮四核专项的前三轮各通过四例。第四和第五轮在普通 live_vm 中
分别于第 20、34 条远端记录看到移除返回 -3，保留失败结果与原始串口。
这两轮在资源复查前终止，无法据其判断最终资源是否回到基线。该版本把
底层失效失败也报告为地址错误，既有日志无法区分失效等待失败与缺少映射。
另行跟踪失效应答和错误分类。上述单次 CI 通过不能证明持续压力已稳定。

## 复现

按 `.github/workflows/mwh_f12_runtime.yml` 准备锁定的动态库和线程输入，
执行文件中整机、SDK、宿主和客体命令。Linux 对照需要 Linux x86-64 环境。
四核专项每次指定空的新输出目录。

```sh
python3 tests/mwh_execution_domain_guest.py --system "$SYSTEM" --cpus 4 --integration \
    --case live_vm --case live_vm_read_fault --case live_vm_none_fault \
    --case live_vm_unmap_fault --output "$OUT"
```

尚未覆盖实时信号排队、pthread 取消、进程组信号、同进程多核并跑及真实微信。
