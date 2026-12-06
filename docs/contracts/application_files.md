# F26 持久文件对象与稀疏命名空间

## 已实现范围

`src/user/storage/application_files.*` 在[应用卷提交核心](application_volume.md)之上
实现可持久恢复的扁平文件命名空间。离线镜像工具实际调用同一份生产 C++ 实现，
支持创建、枚举、查询、定位读写、截断、chmod、改名／替换与移除。
卷核心的双 checkpoint、两次真实 flush、结果未知和完整根恢复规则保持不变。

当前新建卷使用内部实验 `XOSFILE1` v3 与分区式 volume v2；旧 catalog v1/v2
保留只读导出，不能在原卷写入或隐式升级。完整格式和迁移见
[盘上数据页契约](application_paged_files.md)。
[Files op36 与原生 SDK](application_files_service.md) 接入封存应用区、认证会话、打开描述和恢复；
内核文件映射属于独立集成。接口接收的 principal 必须来自受信服务已经认证的主体；请求中
自报的 UID/GID 不能直接传入。对象 ID 是持久引用，不单独授予权限。

## 对象、名字和权限

- 一个卷根最多 32 个普通文件，名字为 1–63 个非零字节，不含 `/`，拒绝 `.`、`..`。
  没有子目录、硬链接、符号链接、名称归一化或大小写折叠。
- 每次创建使用卷核心的 `next_object_id` 并在同一提交中递增它。失败不向调用方
  发布新 ID。删除、替换、冷恢复不会重用已经提交的 ID。
- 改名保留源对象 ID；原子替换删除目标对象并把源对象绑定到目标名。默认拒绝
  覆盖，只有显式 `replace` 才允许。名字、内容、权限、ID 高水位随一个根提交。
- 文件记录持久保存 64 位长度、内容代次及 UID、GID、三组 rwx 位。内容写入或
  长度改变递增内容代次；改名和 chmod 保持内容代次。
- 目录读权限允许枚举，执行权限允许按名查询，写加执行权限允许创建、改名和移除。
  按 ID 的读写／截断仍检查文件权限；ID 可在改名后继续引用原对象。
  owner 权限优先于 group，再使用 other；UID 0 为受信管理主体。chmod 仅允许
  文件 owner 或 UID 0。当前只有一个主 GID，没有附加组、ACL、setuid 或 sticky 位。
- 受信服务在每个打开描述建立时调用 `retain(id, principal, rights)`，最后关闭时调用
  `release(id, transaction)`。引用计数有界且不溢出；它不是可直接交给客户端的能力。
  已打开的移除／替换目标成为无名对象，原 ID、内容和权限继续有效；枚举和按名查找
  不显示无名对象。最后 release 持久提交删除，再释放引用；失败保留引用并要求恢复。
  `stat_id` 是受信服务内部入口，外部请求仍须验证所属会话的句柄。
- v2/v3 允许长度为零的名字表示持久孤儿；v1 不允许。新格式恢复使全部旧引用失效，
  并以新事务持久回收孤儿，失败不能挂载成功。旧格式只读恢复隐藏无名对象而不改盘。
  内容 pin、共享映射及多级目录不由打开引用自动提供。

## 64 位稀疏内容和容量

新格式将 4 KiB 数据页和写时复制 radix 索引放在独立盘上区域，根快照只含对象根
引用与分配位图。当前 profile 最多 65536 个物理块（256 MiB），实际取卷内剩余空间，
由所有文件的数据及索引共享；不是每文件固定 extent 数组或内联页数组。逻辑长度和
页路径覆盖完整 `u64` 字节偏移；4 GiB、1 TiB 处写入只分配触及的数据和路径节点。
空洞读取为零，单纯扩展长度不分配数据。当前仍最多 32 个文件对象。

写入先检查 offset/length、事务身份和整次操作所需的新数据页／路径节点；空间不足
在任何写入前拒绝。候选页不能复用当前持久根还引用的块，因此覆盖写需要 COW
临时容量。缩短文件回收 EOF 后整页，并写时复制清零末页尾部；重新扩展不能读回
截去的字节。实际数据容量受索引开销和事务临时空间影响。

数据页在新根持久发布后成为可回收空闲页，重复覆盖、truncate、unlink 和最后一次
orphan release 均遵循同一位图。元数据快照只在块 2–65 的独立区域回绕；不会越入
数据区或覆盖当前根。实际 3 MiB 内容已通过反复覆盖／恢复和离线镜像读写，不能据此
宣称无界容量、复杂目录或并发写入能力。

## 发布与恢复

每次修改先在独立 candidate 中完成；只有底层提交返回 `ok`，candidate 才成为
当前可见文件集合。写入失败或结果未知后要求恢复，避免向调用方暴露半个命名空间。
事务 ID 由受信调用方单调分配，操作不自动重试；再次执行操作使用旧 ID 时拒绝
冲突，不承诺在文件操作层缓存历史请求结果。结果未知时先恢复并检查持久根。

恢复不仅验证卷根摘要，还检查命名空间 magic/version、精确长度、保留字节、
数量上限、重复名字／ID、对象 ID 高水位、模式位、radix 层级／路径／所属对象、
每个数据／索引引用的摘要、重复物理引用、位图精确可达性和 EOF 尾部零。
已正确封存但语义畸形的根返回 `corrupt`，不创建新卷或静默忽略坏对象。

一个 `file_store` 绑定它加载的 checkpoint sequence。另一调用方提交了新根时，
旧实例必须重新恢复，不能把旧缓存覆盖到新根。本机制检测顺序变化，不代替多线程
锁；所有卷与文件操作仍由一个受信所有者串行执行。

## 离线消费者

`scripts/application_volume_image.py` 的原 `format/inspect/commit` 命令保持原样；
新增 `files-init`、`file-create/list/stat/put/get/truncate/chmod/rename/unlink`。
各命令真实重新打开镜像并恢复文件集合。每次修改使用最新事务 ID 加一，只提交一次。
主体默认采用宿主实际 effective UID/GID；受信离线管理者可显式提供配对的 `--uid`/`--gid`，
用于与原生兼容 profile 的 UID/GID 1 匹配。创建的文件属性由显式 octal mode 指定。
原始卷检查工具是受信镜像所有者的管理入口，不受文件内权限限制。

例如，以下命令在专用镜像中写入大于 4 GiB 的逻辑偏移：

```sh
python3 scripts/application_volume_image.py format "$XOS_IMAGE" 512 00112233445566778899aabbccddeeff
python3 scripts/application_volume_image.py files-init "$XOS_IMAGE" 0770
python3 scripts/application_volume_image.py file-create "$XOS_IMAGE" alpha 0640
python3 scripts/application_volume_image.py file-put "$XOS_IMAGE" alpha 4294971390 "$XOS_INPUT"
python3 scripts/application_volume_image.py file-get "$XOS_IMAGE" alpha 4294971386 8 "$XOS_OUTPUT"
python3 scripts/application_volume_image.py file-rename "$XOS_IMAGE" alpha renamed
```

输入和单次导出限制为 128 KiB；输出通过 `O_EXCL` 新建，拒绝覆盖已有路径。
stat/list 用 `name_hex` 无损输出原始名字字节，避免不合法 UTF-8 破坏 JSON。
镜像独占锁、常规文件检查、偏移检查、真实 fsync 和失败不自动重放继续适用。

## 证据和下一步

[工作记录](../work_log/36ccfe30_f26_persistent_file_objects_and_sparse_namespace.md)
记录生产代码的权限、身份、远偏移、尾部补零、容量和原子替换恢复测试，以及真实
离线文件读写。打开引用、孤儿回收及磁盘快照复用见
[后续工作记录](../work_log/13483ec0_f26_retained_file_objects_and_snapshot_space_rec.md)。
盘上 COW 数据与实际容量见[工作记录](../work_log/a9bf640e_f26_on_disk_cow_file_data_and_physical_page_recl.md)。
Files 挂载／会话授权、串行多客户端、原生块适配和 SDK 见
[服务接入契约](application_files_service.md)。共享映射和硬件掉电资格不能由普通 retain
或宿主检查推导为已完成；实际运行配置按对应工作记录标明。
