# ca638b2f · F23 Files 全局对象真实客体验收

认领范围：新增 `tests/f23_files_objects_guest.py` 和独立原生夹具
`tests/fixtures/file_semantics/files_objects_worker.cpp`，对应公开报告。
基于 main 4087c99a；复用既有 Files wire、FD256 / handles288 / objects512
配置和 supervisor 只读观测，无新增 ABI。共享 state 由协调者维护。

目标：多个预先启动的独立进程持有 512 个不同根目录 inode，直接观察全局
对象池触顶，在句柄及打开描述仍有余量时验证第 513 个对象的拒绝、O_TRUNC
内容保留、共享 inode、释放后重试、旧 token 失效和进程退出回收。

状态：实现准备中，测试未运行。系统构建与 QEMU 使用单个 512 MiB 硬限额
临时卷，运行前与主协调者取得独占窗口，原始证据校验归档后回收。

## 验收结果

候选 c2186b3e 的普通系统实际通过 clean/exit 两轮，直接Files对象计数512，
描述512/1024有余量；共享inode只增加描述和句柄。拒绝原子性、O_TRUNC内容
保留、单槽释放后的独立客户进展与close/exit回收通过。2603系统源码及17项
探针输入在整合#549后逐项一致。报告见
[客体证据](../reports/f23_files_objects_guest_20261206/README.md)。

执行：`python3 scripts/build.py --files-handle-capacity 288 --files-object-capacity 512 --output-dir "$SYSTEM"`，
`python3 tests/f23_files_objects_guest.py --system "$SYSTEM" --system-source "$SOURCE" --output "$OUTPUT"`。
原始280文件及SDK哈希验证后限额卷已回收；无容器。首次APFSX名称失败的准备
日志保留；真实guest一次完整通过。GNU、SMP、ECS及长时间压力未运行。
