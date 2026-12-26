# da9f11c4 · ClarkE 软件绘制裁剪复位

2026-12-14。负责 `src/ports/webkit/page/clip_reset.patch`、
`tests/fixtures/webkit/clip_reset.cpp` 和本工作记录。面向 XOS 软件 Skia 绘制，
让裁剪复位、画布状态重放及保存恢复保留调用者的设备限制。

## 实现

WPE WebKit 2.54.2 的 `RenderSVGImage.cpp`、`RenderSVGText.cpp` 在绘制轮廓时
先保存上下文，再调用 `resetClip()`。原 `GraphicsContextSkia.cpp` 只记录
`notImplemented()`。补丁在 XOS 软件路径使用锁定 Skia 的
`SkCanvasPriv::ResetClip`，保留当前保存层、设备限制和变换矩阵。

初始化时按设备坐标保存宿主的原始 `SkRegion`，复位后重新与该区域求交。
这会保留矩形、孔洞和空区域。画布录制时将复位作为一项 `ClipRecord` 按序保存。
`replayStateOnCanvas` 在应用第一项状态前取得目标自己的宿主裁剪，重放遇到复位
时以该区域为限，后续裁剪仍按各自记录的矩阵运算。普通保存和还原沿用 Skia 栈。

Skia 的区域导出会把外部抗锯齿软裁剪降为边界框。此时复位保留当前裁剪，
避免画到遮罩之外。未按设备像素对齐或只能给出保守边界的非矩形无像素设备
也采用此处理。完整软遮罩恢复和着色器裁剪移除仍未覆盖。

## 验证与交接

夹具以 `page_owner.hpp` 在独立线程上建立三张 16 × 10 的软件栅格表面。
前两张分别带有不同的矩形和孔洞，先裁空，再复位、平移绘制、限制绘制范围、
重放及还原，逐像素检查两表面。随后再次复位确认只能覆盖宿主允许的区域。
第三张检查外部空区域和抗锯齿圆形边缘保护。成功标记为
`XOS_WEBCORE_CLIP_RESET_PASS`。

在 macOS arm64 上以 GNU patch 2.8.1 的 `--batch --fuzz=0 -N -p1`
对两个上游文件副本应用成功。临时目录核对时占用 64 KiB，已回收。
用 `x86_64-elf-nm` 检查目标 Skia 的 `SkCanvas.cpp.obj`、
`SkBitmapDevice.cpp.obj` 和 `SkDevice.cpp.obj`，确认复位、区域读写、
抗锯齿及像素对齐查询的实现。已核实实际编译行含锁定 Skia 源码包含路径。

独立按整数像素集合核算夹具预期。首轮源表面白、蓝、绿、红分别为
80、40、24、16 个像素，重放表面白、蓝、绿分别为 112、30、18 个像素。
第二轮两张表面可绘范围分别为 80 和 60 个像素。

- 补丁 SHA-256 为 `2579585518f664120d14d097e0672ed9db98f3bde3a673bdeb27364707218170`。
- 夹具 SHA-256 为 `7653fc7f224351f7c830d72268bcacf34910f78c8851053a0918d0ef0eb8dd51`。

本轮仅验证接口、目标库符号和采样预期。软件图中对应
`UnifiedSource-platform-231.cpp.obj`。主代理接管源锁、实际交叉编译、链接及
客体像素验收。
