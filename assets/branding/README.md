# PersonalOS 应用图标

PersonalOS 的品牌图标以品牌蓝（`#2F5FE0`）圆角方块为底，搭配白色字母 P、两条进度横线与绿色完成勾组成的几何图形，简洁直观，在 Windows 任务栏、窗口标题栏与桌面图标等小尺寸下也能清晰辨认。

- `pose-icon.svg`：矢量源文件，可用于网页或高清展示缩放。
- `pose-icon.png`：高分辨率 PNG 图片。
- `pose-icon-256.png`：窗口标题栏、任务栏与侧边栏 Logo 使用的 256×256 PNG（通过 Qt 资源 `:/branding/pose-icon-256.png` 加载）。
- `pose-icon.ico`：Windows 可执行文件图标（含 16 / 24 / 32 / 48 / 64 / 128 / 256 多尺寸）。
- `pose.rc`：Windows 资源脚本，随构建编译进 `pose.exe`，提供程序文件图标与桌面快捷方式图标。
