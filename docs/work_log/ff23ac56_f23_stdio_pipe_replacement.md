# F23 · pipe 引用满额时替换标准流

基线 `71466dfd`。子进程的 pipe token 和 pipe 标准流共同计入 16 项引用上限。
sys34 的固定标准流模式在替换 pipe 路由时，此前按新增引用检查上限，
导致同样占用一个引用的替换被拒。现在先验证来源和目标，再保留新管道、释放旧路由，
按替换后的实际引用数计费。空或 console 路由改为 pipe 仍需空闲额度。
见[pipe 引用契约](../contracts/independent_pipe_transfer.md)。

生产分支的宿主夹具用 7 条私有管道和 2 条标准流占满额度。旧实现拒绝替换，
新实现通过原始 token 与标准流两条路径。夹具还验证拒绝新增引用和错误方向、
释放被替换的最后一个引用、重绑同一管道及完整回收。运行
`python3 tests/f23_pipe_objects_host.py`。普通及 ASan/UBSan 宿主检查通过，
后者在当前环境关闭 LeakSanitizer。新增场景的客体验收待运行。
