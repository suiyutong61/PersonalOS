# 构建与测试

## 支持环境

- Windows 11（当前主要验证环境）
- Qt 6.11.2（CMake 要求 Qt 6.10+），套件：`Quick`、`QuickControls2`、`Sql`、`Network`、`Test`、`Widgets`
- MinGW 13.1 64-bit（Qt 套件自带 / `D:\QT\Tools\mingw1310_64`）
- CMake 3.16+

## 命令行构建

把下面的 `<Qt>` 换成你的 Qt 安装根目录：

```powershell
$env:PATH = "<Qt>\6.11.2\mingw_64\bin;<Qt>\Tools\mingw1310_64\bin;" + $env:PATH
cmake -S . -B build -G "MinGW Makefiles" `
  -DCMAKE_PREFIX_PATH="<Qt>\6.11.2\mingw_64"
cmake --build build --parallel 4
```

说明：

- `Qt6::Widgets` 只用于数据库完全打不开时的启动错误对话框（`QMessageBox`）。
- Windows 会锁定正在运行的可执行文件。重新链接前先关闭 `appPersonOS.exe`。
- 不要对同一个构建目录并行跑多个 `cmake --build`，可能产生截断目标文件。
- 开发者工具输出 `dbcheck.log`、构建目录 `build*/`、`*.exe/*.dll`、`*.db`、`*.onnx`、`*.log`、`ai_config.json` 均被 `.gitignore` 排除，不应提交。

## 自动测试

仓库共 **65** 项 CTest 测试（2026-12-21 基线，`-j 4` 全绿）：

```powershell
ctest --test-dir build --output-on-failure -j 4
```

- 测试使用各自的临时数据库（`QDir::temp()` 下）或显式 `PERSONOS_DB_PATH` 副本，不会打开用户的真实数据库。
- 建议用 `-j 4` 以内；`-j 8` 并发时旧有的 `tst_now` 事实写入曾因数据库锁竞争偶发失败，降低并发后稳定。
- 部分测试需要 Qt 离线平台；CTest 内已配置。单独跑 QML 测试时可设 `QT_QPA_PLATFORM=offscreen`。

常用定向命令：

```powershell
# 全流程模拟（8）
ctest --test-dir build -R "^(tst_e2e_three_mels|tst_quickstart|tst_onboarding|tst_start_retry|tst_orphan_goal|tst_next_round|tst_quick_actions|tst_now)$" --output-on-failure
# 主链 / 核心模块（10）
ctest --test-dir build -R "^(tst_mel|tst_review_state|tst_assessment|tst_short_review|tst_questionnaire_calibration|tst_operations|tst_knowledge|tst_collections|tst_shelf|tst_retention)$" --output-on-failure
# 破坏性（4）
ctest --test-dir build -R "^tst_destructive_20261221$" --output-on-failure
# 缺陷回归（4）
ctest --test-dir build -R "^(tst_fix_defects_20261221|tst_qml_smoke|tst_model_connection|tst_restore)$" --output-on-failure
```

## 诊断参数（开发者工具）

```powershell
# QML 页面加载检查：成功 1.5 秒后自动退出，0=成功
$env:QT_QPA_PLATFORM='offscreen'
.\build\appPersonOS.exe --ui-check

# 离屏跳到指定页面并截图（页面索引见 qml/Main.qml；现在=9，目标=1，设置=8，集合=13）
.\build\appPersonOS.exe --ui-check --ui-page=9 --ui-shot=shot.png

# 数据库打开与 schema 版本检查（写 dbcheck.log 到当前目录）
.\build\appPersonOS.exe --db-check
```

隔离数据库（只用于测试 / 预览副本）：

```powershell
$env:PERSONOS_DB_PATH = 'D:\tmp\personos-copy.db'
```

真实数据默认在 `%LOCALAPPDATA%\PersonalOS\PersonalOS\personos.db`；**不要直接对这个文件做破坏性测试**（只读权限、删除、写入实验等）。

## 运行时部署

从构建目录外单独运行 exe 时，用对应 Qt 的 `windeployqt` 部署运行库与 QML 插件：

```powershell
windeployqt --qmldir .\qml .\build\appPersonOS.exe
```

仓库没有提交构建产物；请在本地构建。当前没有提供安装包或 CI 配置。

## 测试分级（如实说明）

- **编译通过**：只说明能生成目标文件。
- **定向测试通过**：只覆盖相关模块/样例。
- **自动测试全量通过**：CTest 65/65。
- **ui-check 通过**：QML 页面能加载、基本页面能构造；不等于肉眼 UI 验收。
- **真实模型测试**：需要用户配置有效第三方 API Key；仓库不包含 Key，自动测试使用确定性 Fake / 本地模拟。
- **人工验收**：真实鼠标键盘的可用性、提醒到点、跨日等仍需人实际使用验证。
