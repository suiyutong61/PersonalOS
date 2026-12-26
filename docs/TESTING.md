# 测试体系与当前结果

> 对应仓库基线：`main`（2026-12-21 同步）｜最近一次全量：**CTest 65/65 通过（-j4，13.55s）**

## 怎么跑

```powershell
ctest --test-dir build --output-on-failure -j 4

$env:QT_QPA_PLATFORM = 'offscreen'
.\build\appPersonOS.exe --ui-check
```

- 测试使用独立临时库（QtTest 的 `QDir::temp()`）或副本；不读写 `%LOCALAPPDATA%` 的真实用户库。
- 不要用真实库做只读属性、损坏文件、删除等破坏性实验；副本可放 `_scratch/` 或临时目录。
- 并发建议 `-j 4`；`-j 8` 曾在旧有锁竞争下单次 `tst_now::recordObstacle` 偶发 `database is locked`，单独重跑和 `-j 4` 全绿。

## 四套测试样例（2026-12-21）

覆盖明细、执行命令和 bug 记录见 [TEST-CASES-20261221.md](TEST-CASES-20261221.md)。

| 套件 | 定位 | 数量 | 结果 |
| --- | --- | ---: | ---: |
| S1 全流程模拟 | 三轮端到端、快速开始、完整访谈、先开始重试、孤儿目标、下一轮预填、一键记录、现在页全命令 | 8 | 8/8 |
| S2 主链 / 核心模块 | MEL、复盘、验收、短复盘、问卷校准、操作/提醒、知识库、集合标签、资料架、保持抽查 | 10 | 10/10 |
| S3 破坏性 | 只读→可写同会话恢复；真实 ViewModel 手动知识添加后删除级联；重复「开始下一轮」；垃圾文本当数据库 | 4 | 4/4（修复后） |
| S4 缺陷回归 | 2026-12-21 修复项断言、QML smoke、模型连接、备份恢复 | 4 | 4/4 |
| 另有 | 其余域/仓储/迁移/推理/检索/AI 契约等测试 | 39 | 通过 |
| **全量** | `ctest -j 4` | **65** | **65/65** |

`--ui-check` 在副本上 exit 0、stderr 0 字节；在带标签/集合夹具的副本上逐页加载集合页（索引 13）无 QML 运行错误。

## 破坏性测试发现了什么

- **BUG-20261221-01（已修复）**：一轮 closed 后连续调用两次 `NowViewModel::startNextRound()`，修复前会建出两个 `active` MEL（`active=2, total=3`）。根因：`startNextRound()` 没有检查当前已有 active MEL，只靠 UI 属性隐藏按钮。修复：在写库前检查 `melRepo.findActive(...)`，非空返回中文错误且不写库。修复后断言 `active=1, total=2` 通过。
- 另在复核中发现并修复：`SettingsViewModel::rebuildVectorIndex()` 的 `.then` 回调未带 context，导致 worker 线程调用 `refresh()` 使用主线程数据库连接（`requested database does not belong to the calling thread` / `database not open`）；改为 `.then(this, ...)` 并在真实临时库上断言结果不含「已重建 0 条向量」、无 QWARN。
- 已通过的危险场景：只读数据库写失败后恢复权限，同会话下一次取连接自动重开成功；`KnowledgeViewModel::addItem` 手动贴士真实删除后 `knowledge_items / collection_items / item_tags` 关联清零；非 SQLite 垃圾文件调 `DatabaseManager::open()` 返回 false、错误非空、不崩溃。

## 测试层级说明（不冒充全量）

- 自动测试验证**逻辑、状态机、数据库与页面加载**；`--ui-check` 只证明 QML 可加载/基本构造，不等于人工视觉与交互验收。
- 真实第三方 AI 成功路径需要有效 Key，自动测试用 Fake / 本地 mock 覆盖成功、契约失败、不可用等分支；本仓库不含 Key。
- 部分同步/边界场景（长时间并发、3 天真实使用实验、全图逐控件 UI 点击）不在自动测试内；2026-12-17 夜间报告明确写明四套为「重点抽样+核心主链」，不是全部穷尽。
- 已知未实现：Q26 抽查偏好只落库不自动创建抽查任务（题面已说明）；旧版遗留 D-002/003 等视觉观察项部分仅代码修正、未做人工点击验收。

## 历史测试资料

- 2026-12-17 夜间验收报告（15 个 D 缺陷 + O4 修复、5 个留档、2 个功能缺口、样本与账本）：该轮完整报告存在开发工作区 `docs2/测试执行报告-20261217.md`，未随公开仓库分发（含本机路径与测试现场日志）。
- 2026-12-21 全流程 / 破坏性样例：[TEST-CASES-20261221.md](TEST-CASES-20261221.md)（随仓库分发）。
