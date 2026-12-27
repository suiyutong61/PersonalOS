# PersonalOS — 三日周期个人执行工具

<p align="center">
  <img src="docs/logo.png" width="96" alt="PersonalOS 图标">
</p>

**PersonalOS** 是一款运行在 Windows 上的**本地优先个人执行软件**（本仓库为二代产品对外源码；内部工程可执行文件名为 `pose.exe`）。它把要做的事放进一张「三日任务单」，做完点一下打勾，三天一轮收尾、生成复盘日报、开启新一轮，历史只增不删。所有数据默认只保存在你自己的电脑上；只有你主动点击 AI 相关按钮或主动收尾时，才会向你配置的模型接口发起请求。

> **代码与成品包说明**：本分支提供完整可编译的 C++/QML 源代码与单元测试。如果你只想直接使用软件而不自己编译，请到仓库右侧的 **[Releases](https://github.com/suiyutong61/PersonalOS/releases)** 页面下载最新版 `PersonalOS-v0.30.6-clean-win64.zip`（绿色免安装包，解压双击 `pose.exe` 即可运行，首次启动为干净空库）。

## 主要界面预览

| 任务首页（行内目的句与原句） | 统一收尾确认卡（不自动倒计时取消） |
|---|---|
| ![任务首页](docs/screenshots/01-tasks-home.png) | ![确认卡](docs/screenshots/02-end-cycle-confirm.png) |

| 上一轮承接部分认领 | 目标列表（仅阶段目标） |
|---|---|
| ![承接认领](docs/screenshots/03-carry-over-claim.png) | ![目标列表](docs/screenshots/04-goals-list.png) |

## 核心功能

左侧共 **6 个模块**：

- **任务**（三日任务单）：
  - 条数不限，做完标当天序号 `1st` / `2nd` / `3rd`；已完成任务需先撤销完成才能删除，防误删。
  - 行内改原句保留目的句（默认接口另支持清空目的句的语义区分），手动上移/下移与「设为下一步」排序（记录手动顺序，跨日移动不改归属日期）。
  - 「任务总结」（opt-in AI 辅助）：把口语含糊的手写任务提炼成简短目的句，可澄清提问、确认采用后写入目的句并保留原句，可随时撤销。
  - 上一轮承接区：只收上一轮未完成的归档任务，**亲手「放入」才进新清单**，放进哪条划哪条、同名不重复加、重复认领幂等；支持收起且重启保持。
  - 全部完成后出现「去结束本周期」横幅，一键直达复盘页确认卡。
- **目标**：阶段目标文档长期保存、导入文本/Markdown/Word `.docx` 文字内容；「让 AI 过目」给克制反馈；改目标后支持**差分确认卡**（只写采用的部分）；「判定完成标准（AI 提问）」通过一轮有界选项问题给出 3–6 条可检验完成标准；归档与找回完整。
  - 注：「展望目标（kind=1）」与「AI 生成任务建议」在后端与数据库中**完整保留**，但按当前产品定位在界面默认收起（只展示阶段目标、只保留轻量 AI 辅助）。差分确认卡不在隐藏之列。
- **成就**：只读汇总已结算周期的完成任务与达成目标，按三日周期折叠展示。
- **复盘**：只显示最近结算周期日报与可搜索的**只读往期日报**（不重生成、不撤销）。顶部**统一收尾卡**处理全完成主动结束、带未完成主动提前结束、逾期待选（配模型时不自动调 AI，提供「生成 AI 日报 / 用简单清单日报结束」）与失败重试；确认卡不点确认或取消就一直保留，状态跨态变化才自动取消。
- **日历**：月视图含农历、二十四节气与节日；添加重要日子（不重复 / 每年 / 每月 / 每周重复）并在任务页横幅提示临近节点。
- **设置**：通用设置（数据位置、数据库备份与 JSON 导出）、模型（多 OpenAI 兼容提供商管理、Key 加密、连接测试）、记忆管理（维护 AI 参考的长期记忆）、归档目标、关于。

## 隐私与数据安全

- **本地存储**：数据默认位于 Qt `AppLocalDataLocation`（Windows 下为 `%LOCALAPPDATA%` 下的 `POSE\POSE\` 子目录）的 `pose.db` 与 `settings.json`。
- **API Key 加密**：使用 Windows **DPAPI**（当前用户级加密）存为密文 `apiKeyEnc`；界面与错误提示统一脱敏回显的 Key，导出 JSON 不包含 Key 或配置路径。
- **不自动调 AI**：除用户主动点击 AI 功能或主动结束收尾外不发起模型请求；已配模型的逾期周期需用户在收尾卡手动点选。服务端报错 message 中若回显 Key，会在显示到界面前替换为 `******`。

## 编译与测试

### 环境要求
- Windows 10/11（主要支持 Windows 11 + MinGW 64-bit）
- Qt **6.10+**（开发环境为 Qt 6.11.2），需包含 `Core / Gui / Quick / QuickControls2 / Sql / Network / Test` 组件
- 与 Qt 套件匹配的 **MinGW 64-bit** 编译器（当前环境 GCC 13.1）、CMake **3.24+**、Ninja（或 MinGW Makefiles）

### 构建步骤
在仓库根目录打开 PowerShell（把 `CMAKE_PREFIX_PATH` 换成你自己机器上的 Qt MinGW 套件路径）：

```powershell
cmake -S . -B build -G "Ninja" `
  -DCMAKE_BUILD_TYPE=Release `
  -DCMAKE_PREFIX_PATH="C:\Qt\6.11.2\mingw_64"
cmake --build build --parallel 4
```

编译完成后，CMake 会自动把 Qt/MinGW 运行库、QML 插件与平台插件复制进 `build/`，并在 `build/` 生成可直接运行的 `pose.exe`（复制到空文件夹连同 DLL/插件一起拷走即可独立运行）。

### 运行自动化测试
```powershell
ctest --test-dir build --output-on-failure --timeout 180 -j4
```
当前版本（`0.30.6`）共 **21 个 CTest 项目全过**，QtTest 用例合计 **188 passed / 0 failed**（涵盖任务、设置、复盘日报、日历、目标、成就、任务总结与主流程/界面离屏检查）。

### 命令行参数安全说明（开发者用）
- 软件开发自检参数（`--ui-check` 及各种流程检查）**强制要求同时指定指向副本的 `POSE_DB_PATH`**，否则在打开数据库之前就拒绝运行并退出，防止误碰默认数据文件。
- 默认单实例按数据库路径加锁：同一数据库重复双击会提示并安全退出。

## 目录结构

```text
src/            C++ 核心库（Store / ViewModel）与主程序入口 main.cpp
qml/            Qt Quick QML 界面（Main、Theme、组件与各功能模块）
tests/          QtTest 单元测试（8 个测试可执行目标）
assets/branding 应用图标资源（ico/svg/png 与 Windows rc）
docs/           使用说明与界面截图
CMakeLists.txt  CMake 构建脚本（含运行库自包含与 CTest 环境注入）
```

详细功能说明见 [docs/UserGuide.md](docs/UserGuide.md)，版本演进摘要见 [CHANGELOG.md](CHANGELOG.md)。

## 许可证

当前未指定开源许可证（保留所有权利），未经作者许可请勿假定可自由用于商业分发。
