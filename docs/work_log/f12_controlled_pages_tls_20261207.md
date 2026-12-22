# F12 controlled execution-domain pages and TLS

基于 #610 合并后的 main 实现 sys128 operations 7–10，保留 96/64/128-byte wire layouts 和 operations 0–6。

- operation 7：为暂停目标建立单页 image 映射，零填、可选最多 4096-byte 初始内容，按目标与祖先页预算计费。
- operation 8：修改单页权限，接受 NONE/R/RW/RX，拒绝 W+X。
- operation 9：移除单页并归还物理页及页表资源。
- operation 10：设置目标主线程 FS thread pointer；调度恢复目标时通过现有 per-thread thread_pointer 加载。
- query flags=1 显式发现 features bit 1；flags=0 与原 SDK available() 行为保持不变。
- 受控页操作仅允许当前 broker、binding/image generation 和 delivered token；地址限于契约规定的 image window。

测试新增 pages_tls 静态客体：broker 映射带有自指针和签名的 TCB，执行 RW→R→RX→RW 权限转换，设置目标 FS base，目标通过 FS:0 验证后再次陷入并解除映射。guest harness 在完整和 SMP integration 路径均加入该用例。

未完成资格声明：尚未获得本轮实际构建/客体执行回执前，不宣称动态 Linux ld-linux/libc 已通过。
