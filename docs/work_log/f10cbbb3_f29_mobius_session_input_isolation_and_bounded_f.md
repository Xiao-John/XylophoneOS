# F29 · Mobius 会话输入隔离与有界帧复制

## 范围与基线

基线 `762a21e0d841175a8470113d7d5d130d1f3514f6`，独立分支
`codex/f29-technical-debt`。本轮偿还 F29 的 Mobius 输入容量、回收和小窗口帧复制债务。
修改 `src/user/interactium/service.hpp/.cpp`、现有两个宿主夹具及
`docs/contracts/mobius_multiwindow.md`；不修改全局 state、公共 wire、SDK 布局、
syscall 或 ABI 分配。许可沿用 Apache-2.0，无新依赖。

## 已完成行为与选择

原先 64 项输入环满后直接淘汰全局最旧项，某应用持续接收指针事件会删除其他
应用尚未读取的输入。现在每个已准入会话在压力时保留 16 项：已有 16 项的入队
会话只淘汰自己的最旧项；不足 16 项则从积压最多的会话取回一项。空闲额度可借用，
单一会话仍能使用全部 64 项，未扩大生产者汇总容量。窗口共享所属会话额度，
队列项在服务内部记录经认证会话的 owner，不接受客户端自报 owner。

真实输入和合成 resync 走同一队列；丢弃 resync 时归还其原有 lost，不把报告本身
重复计为丢失事件。隐藏窗口同时清除队列和待报告损失，断连、销毁及槽位复用
继续回收原窗口状态，其他会话的输入保留。

begin/commit 的 front/staging 拷贝限于当前窗口宽高，保留固定 stride；例如
40×20 窗口每次拷贝 800 像素，原先为 480000 像素。该数值来自循环边界，
不是性能测量。完整提交、取消、局部更新、缩小再扩大及合成损伤语义保持。
32,640,000 字节像素池未缩减，也未引入共享可写映射。

## 定向验证

工具：`g++ (Debian 14.2.0-19) 14.2.0`。直接编译生产 `window_manager`、
`service`、`dispatcher`、`service_loop`，使用已有两项宿主夹具；输出置于工作树外。
命令形式如下，`XOS_F29_CHECKS` 指向调用者指定的独立外置输出目录：

```sh
for case_name in interactium_model_test mobius_multiwindow_host; do
    g++ -std=c++20 -Wall -Wextra -Werror -Wconversion -Wshadow \
        -fsanitize=address,undefined -fno-omit-frame-pointer \
        -I src/shared/include -I src/user/include \
        "tests/${case_name}.cpp" \
        src/user/interactium/window_manager.cpp \
        src/user/interactium/service.cpp src/user/interactium/dispatcher.cpp \
        src/user/interactium/service_loop.cpp -o "${XOS_F29_CHECKS}/${case_name}"
    ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
        "${XOS_F29_CHECKS}/${case_name}"
done
```

- `interactium_model_test`：通过。覆盖原有协议/输入模型；新增四会话中一方持续
  输入、三方各自保留 move/leave，过载方断连后的独立回收、同 owner 新会话/
  窗口槽复用、空闲额度借用、未读 resync 再次被淘汰后的 loss 保留，以及隐藏/
  重显无陈旧输入。两个会话的既有压力案例现在保留安静方全部 41 项，过载方
  正确报告 7 项损失并保持严格递增序列。
- `mobius_multiwindow_host`：通过，`MOBIUS_MULTIWINDOW_HOST_PASS checks=259`。
  保留实际 dispatcher 与完整参考合成对照，覆盖局部帧、取消、越权、移动、
  resize、捕获和服务断连；新增缩小/提交/扩大后已丢弃像素不再出现。
- ASan/UBSan：上述两项无错误；LeakSanitizer 按既有 runner 配置禁用，未声明
  泄漏检测资格。`git diff --check` 与暂存差异公开路径检查通过。

未运行整镜像构建、QEMU、Qt 包重建、后台构建混跑、延迟测量或长期压力。宿主结果
只证明这些生产模型和协议路径，不升级旧客体证据。没有新增报告目录或重新绑定旧产物。

## 后续边界

本 PR 完成上述可独立交付的 F29 债务切片，不代表整个 F29 退出条件完成。
共享可写缓冲/零拷贝、新的合成后端，以及用户态 PCM 设备/帧流仍待独立建设。
现有音频仅 PC Speaker；PCM 必须沿 `plans/audio_output.md` 的 AU3 补齐用户态
设备访问、DMA 停止与隔离、固定帧格式、欠载静音和有限 drain，不能用单音或宿主
模型冒充 PCM。下一步先以同版本 SDK/镜像运行多应用输入与退出定向客体，整机
后台构建响应性和音频会话回收在其真实实现后另验。
