# 7fea72db MWH X11 到 Interactium

2026-12-27。基于 `4d9fa96d` 叠加本组运行时及 XCB 客户。系统构建
`f0af94c98b99b675`，使用 macOS arm64、QEMU 11.1.2 TCG 和 GCC 16.2.0。
[真实扫描输出](../reports/mwh_x11_1227/README.md)和
[客户、输入锁及 Linux 对照](09eb68b1_mwh_x11_linux_xcb_guest.md)记录本次组合。

## 改动

在[传输与启动委托](ca370150_mwh_x11_transport.md)之上，
`src/user/mwh/x11_protocol.hpp` 按字节消费 Linux 流，校验资源、请求长度和事件。
`x11_bridge.cpp` 通过已认证的原生客户映射及销毁窗口，保留最新像素，
按脏矩形上传紧凑行。每一帧共用一个五秒绝对截止时间，失败不会重放提交。
`scripts/build_mwh.py` 把生产桥编入 broker。范围见
[动态 profile](../contracts/mwh_dynamic_profile.md#私有-x11-连接)。

## 验证

`python3 -B tests/mwh_x11_protocol_host.py --sanitize` 对生产解析器做三组
ASan 和 UBSan 检查，包括逐字节拆分、回复背压、窗口与 GC 资源拒绝、
裁剪及过量绘制的原子拒绝、输入与重连。Linux 对照驱动与协议宿主夹具
在冻结系统后另编。XOS 同一系统的单、四核各通过 43 个执行域和 33 个动态
Linux 场景，结果为 `passed_subset`，含信号、重启、线程容量、描述符和共享页。
重放时先按客户记录准备 Ubuntu 运行库、头文件及系统，使用独立空输出目录。

```sh
for cpu in 1 4; do
  python3 -B tests/mwh_execution_domain_guest.py --integration --system "$SYSTEM" \
    --cpus "$cpu" --output "$OUT/domain_$cpu"
  python3 -B tests/mwh_dynamic_guest.py --system "$SYSTEM" --inputs "$OUT/ubuntu" \
    --thread-inputs "$OUT/headers" --signals --async-signals --thread-capacity \
    --cpus "$cpu" --output "$OUT/matrix_$cpu"
done
```

下一步接入本地套接字名称读取和受控进程消费者；首窗证据的客户端是独立
Ubuntu XCB 探针。完整 Linux 桌面应用和微信需要独立验收。
