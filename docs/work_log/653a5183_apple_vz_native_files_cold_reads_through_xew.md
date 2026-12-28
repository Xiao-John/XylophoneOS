<!-- SPDX-License-Identifier: LicenseRef-MITNC-1.0 -->
# 653a5183 · 通过 XEW 验证原生文件发布与冷启动回读

2026-12-28。复用 `4307d37ed3e2d03d5542b42204b078bfce9f6688` 提供的 Apple
VZ 平台和 XEW。只在隔离的 Git 对象目录组合源输入。合并应用编号登记和
许可证清单，适配 x86-64 现场字段。两次只向虚拟机导入原生客体程序和
已有文件。[结果](../reports/arm64_desktop_files_1228/README.md)列出完整摘要。

- `xew_initial` 取桌面提交 `644f3683`，组合树 `ed56dec817fc982e20cd17c0093c30afc9d4d4e4`。
- `xew` 取桌面提交 `82121b1b`，组合树 `ad09f60d3f8137578fd4598b0687d919f36cd86e`。
  此版本的文件选择器宿主夹具已经移去多余的目标机器函数，在原桌面分支及
  含共享 Files 模拟服务的组合树都通过 13 项宿主检查。

两轮分别校验 226 个系统源输入、16 个产物和 23 个宿主输入。
主机使用 Apple Swift 6.4.4、macOS SDK 27.3。虚拟机为 `apple_vz_aarch64_v1`、
单核、512 MiB，使用 UEFI 与 Virtio。`tests/arm64_desktop_files_guest.py`
令 `XEW_SYSTEM` 指向已核验的系统，`XEW_INSTANCE` 指向新建的短路径临时目录。
两次启动间只保留此实例自己的盘。程序检查 `rename_noreplace` 冲突、
同一 inode 发布和读到文件结尾，随后通过两条导出路径回读原文。

在具有上述历史对象的 macOS Apple Silicon 主机上，`SRC` 和 `OUT` 选用全新路径。
下列命令从当前检出树执行。第一轮将 `--stage xew` 改为 `--stage xew_initial`。

```sh
python3 -B tests/mobius_desktop_snapshot.py --stage xew --output "$SRC"
(cd "$SRC" && make xew)
python3 -B tests/arm64_desktop_files_guest.py --xew "$SRC/build/xew" --output "$OUT"
```

文件内容与身份规则参照 Notes 的另存为路径，用独立程序经原生 SDK 验证。
图形交互另见 [Notes 窗口和文件操作](600224d6_mobius_picker_focus_guest.md)。
