# PersonalOS 应用图标（暂沿用一代 PersonalOS 图标）

> 当前图标按用户决定**直接沿用一代 PersonalOS 的图标内容**（源文件来自 `assets/branding` 同一套设计：`#2F5FE0` 品牌蓝圆角方块、白色 P、进度横线与绿色完成勾），作为二代对外版本 的暂用产品图标；后续若确定独立品牌标识，保持下方文件名与尺寸不变直接替换即可。

- `pose-icon.svg`：矢量源文件。
- `pose-icon.png`：原尺寸 PNG。
- `pose-icon-256.png`：窗口标题栏 / 任务栏 / 侧边栏 Logo 使用的 256×256 PNG（打进 Qt qrc 资源 `:/branding/pose-icon-256.png`）。
- `pose-icon.ico`：Windows 可执行文件图标（含 16/24/32/48/64/128/256 多尺寸）。
- `pose.rc`：Windows 资源脚本，编译进 `pose.exe`（exe 文件图标与快捷方式图标来源）。
