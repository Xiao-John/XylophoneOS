# F26 persistent file objects and sparse namespace

## 范围与基线

基线为 PR #562 的 `9a5bc4be9c38f7a4cafe03d3fb54fea53b7d6236`。本 PR 叠加在
`codex/f26-application-volume-core`，仅交付文件对象层、实际离线消费者和必要测试。
F24/F25/F27 的并行改动不属于本提交。全局 state 与路线表由合并者更新。

此前应用卷只能提交不透明元数据根；本模块让同一底座存储和恢复实际命名文件。
增加 `application_files.*`，将 32 个文件记录和至多 24 个实际数据页序列化为
版本化根快照，使用既有双 checkpoint 和两次 flush 原子发布。

完成稳定对象 ID、权限、稀疏定位读写、截断补零、chmod、原子改名／替换、删除、
枚举和查询。逻辑偏移为 64 位，远处空洞不分配页面；磁盘快照仍追加且没有 GC。
每次修改预检容量、在 candidate 中执行，再按提交结果发布或要求恢复。
源状态 sequence 改变后拒绝陈旧实例写入，保护已提交的新根。

内部 status 补充 `not_found/exists/denied`，不改变任何公共 syscall、Files wire
或 SDK 编号。认证主体由未来服务接入提供，当前离线工具使用实际宿主 effective
UID/GID；校验和不承担鉴权。详细范围见[契约](../contracts/application_files.md)。

## 必要验证

GCC 14.2.0、Python 3.12.16，使用宿主已有工具、外置输出、无容器。

```sh
python3 tests/application_files_host.py --sanitize --output "$XOS_F26_FILES_OUT/host"
```

直接编译生产文件层和卷核心，ASan/UBSan 通过；LeakSanitizer 按 executor 环境
限制关闭。四组结果：

- `APPLICATION_FILES_IDENTITY_PERMISSION_SPARSE_PASS`：身份、owner/group/other、
  权限变化、跨 4 GiB 远偏移和跨页读写、空洞、截断后重新扩展、冷恢复及改名／替换。
- `APPLICATION_FILES_BOUNDED_ADMISSION_PASS`：整次数据页预检、32 文件容量、
  offset 溢出、空间拒绝不写盘、截断归还页名额、列表容量不足不部分输出。
- `APPLICATION_FILES_ATOMIC_RECOVERY_PASS cuts=4`：原子替换在两次 flush 的
  未持久／已持久失败下恢复为完整旧集合或新集合；旧缓存 sequence 拒绝覆盖新根。
- `APPLICATION_FILES_MALFORMED_ROOT_PASS`：正确封存但重复对象 ID 的快照明确拒绝。

核心另以 `-ffreestanding -fno-exceptions -fno-rtti -Wall -Wextra -Werror` 对象
编译通过。离线工具以同样严格警告编译，实际在 512 个块的镜像上执行创建、
偏移 `4294971390` 写入／导出、截断重新扩展、改名、替换、删除和再次创建；
每次命令都是独立进程重新打开并恢复，字节与 ID 断言通过。输出为
`APPLICATION_FILES_CLI_PASS sparse_offset=4294971390 reopen_per_command=true`。

没有运行完整镜像、QEMU、真实块设备、硬件掉电、SDK 文件访问或长期负载。
本提交不宣称整个 F26 完成，不把有界稀疏逻辑长度当作实际大容量数据资格。

## 后续

以真实原生块 region 接入本文件层，再实现 Files 挂载和已认证会话、打开引用和
租约。当前删除／替换目标立即使旧 ID 不存在；不是 unlink-while-open。
随后补物理日志回收、可写共享映射及相应客体功能，而非反复扩大本模块宿主验收。
