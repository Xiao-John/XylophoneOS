# f7b078ad · F21 有界文件页缓存压力回收

基线 `de7ce45bc2f0b91e39f6c290ddf4d7d87a6b6143`。本模块修改原生
`file_page_cache` 提供者的资源失败恢复，复用已存在的八页 FIFO 缓存和静态
scratch 页。没有修改 syscall、IPC 布局、权限、内核分配策略或容量上限。

## 缺口与行为

旧 `provider::answer_fault` 在 `pager_supply` 返回资源不足后只释放一页缓存、
重试一次。实际内核 `pager_complete_fault` 先分配一页私有数据，再通过
`vm_prepare_page_in` 准备最多三级缺失页表。失败会回滚这些临时分配。因此，
一次冷供页可能需要累计腾出二至四页；旧路径会在仍持有可回收缓存时终止故障。

现在首次资源拒绝后，若供页命中缓存，先将内容复制到已有 scratch。随后按 FIFO
逐页 decommit，只有成功释放一页才重试，最多处理八页。每次释放前后均检查原
故障的绝对期限，原 token 不变。成功、非资源拒绝、到期、时钟错误、缓存耗尽或
decommit 错误立即停止。成功回收仍使用原有 eviction/resident 计数；失败释放
保留缓存内容和计数。正常供页无需回收。

本模块依靠真实可回收所有者取得进度，不预留通用应急池或设置软水位。
若错误来自进程／树额度，或其他分配者消耗刚归还的页，仍可失败。最终失败
保持原有 `pager_fail` 行为。未命中的成功供页仍按现有规则尝试可选缓存填充。

修改范围：生产提供者、既有 host 运行器与夹具、物理内存和文件供页契约。
`docs/state.md` 由合并者统一维护。

## 定向验证

宿主 GCC 14.2.0。运行器直接抽取生产 `backing`、`resident_cache`、
`files_alive` 和 `answer_fault`；使用真实 SDK VM/IPC 包装器，仅替换 syscall、
时钟和 Files 整页读取边界。模型中失败供页不保留临时分配，成功消耗指定数量的
数据／页表页。它验证提供者决策，不冒充真实内核分配或客体压力。

```sh
python3 tests/f22_file_page_cache_host.py
ASAN_OPTIONS=detect_leaks=0 python3 tests/f22_file_page_cache_host.py --sanitize
```

两轮均通过。覆盖：

- 原有部分提交容量下 FIFO 复用、满缓存替换与 lease 回收。
- 一至四页供页需求成功，按需释放且保留其余缓存；四页需求的未命中路径成功。
- 首个命中页自身被淘汰后，所有重试仍保持完整 4 KiB 内容。
- 正常供页不逐出缓存；空缓存立即终止；持续资源拒绝最多释放八页、供页九次。
- 初次及重试的非资源错误立即终止；busy/resources 释放错误不丢失所有权和计数。
- 初次资源拒绝后到期或时钟失败时不回收；第二次 decommit 跨过期限后不再供页。

负控通过 `--source` 提供同基线的旧生产文件，其余夹具和 SDK 不变：

```sh
git show de7ce45bc2f0b91e39f6c290ddf4d7d87a6b6143:src/user/programs/file_page_cache.cpp > "$F21_BASELINE_SOURCE"
python3 tests/f22_file_page_cache_host.py --source "$F21_BASELINE_SOURCE"
```

旧实现进入两页需求场景后触发 `check_fault_demand` 成功断言，进程以 SIGABRT
结束；单页恢复不足得到直接复现。负控执行关闭 core dump，临时源码随后删除。

另用仓库 `scripts/toolchain.py` 的 `COMMON_FLAGS` 和 `X86_FLAGS`、源目录共享／
用户头，单独编译完整 `src/user/programs/file_page_cache.cpp`。宿主 `c++` 的
严格 freestanding 编译通过，临时对象为 169144 字节。随后通过预发布 SDK
wrapper 执行同一组参数的锁定 GCC 16.2.0、`x86_64-elf` 单文件编译，亦通过：
对象 168912 字节，SHA-256 为
`c6f60eed56fcff0d519cef61d026234251650e1ea8b0c38cc5cce7e153d2df71`。
两次对象随后删除。这些都是编译检查，不代表完整系统构建或 guest 运行。

本轮没有运行客体、整机混跑或全套回归，也不新增二进制日志或抓包。普通及
sanitizer 临时输出均由运行器清理。工作树约 54 MiB，执行时文件系统剩余超过
13 GiB。后续整合若运行组合客体，应使用匹配的新提供者镜像与 SDK，并单独
记录真正物理压力下的结果；本 PR 不依赖该扩大验收来交付有界恢复修复。
