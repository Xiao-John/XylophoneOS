# SVG 鼠标指针

根据 `cursor_00000.png` 重绘，共 13 个 SVG。文件名沿用原图标注的大小写、空格和拼写：

- `Right Cursor.svg`
- `Left Cursor.svg`
- `Hover.svg`
- `background running.svg`
- `busy.svg`
- `Not Avaiable.svg`
- `Scale.svg`
- `left-right scale.svg`
- `down-up scale.svg`
- `left-angled scale.svg`
- `right-angled scale.svg`
- `scaleup.svg`
- `scaledown.svg`

所有文件为透明背景，使用 `viewBox="0 0 160 160"`，颜色为 `#595959`。
SVG 内不包含下方文字标注、位图或外部资源。

`Right Cursor` 与 `background running` 共用完全相同的箭头路径和坐标，
后者仅增加右上方的运行圆环。加载时应使用相同画布尺寸，不要分别裁剪到可见图形边界。
主体箭头尖端坐标为 `(26, 20)`；作为系统鼠标指针使用时，需在宿主程序中设置热点，
若缩放为 `S × S`，热点坐标按 `(26 × S / 160, 20 × S / 160)` 换算。

- `preview.png`：全部光标预览。
- `_source/pointer-alignment.png`：箭头叠加对齐检查，额外圆环标为蓝色。
- `_source/generate_cursors.py`：重建及检查脚本，需要 Python、PySide6、Pillow。

脚本使用 Qt 检查 24、32、48、160、640 像素渲染，并验证两个箭头的路径属性和像素对齐。
