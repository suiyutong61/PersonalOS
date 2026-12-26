# 架构概览

> 详细设计见 `architecture-v1.md`（v1.3 基线）与 `dd-001-*.md`；本页是面向 GitHub 读者的速览，并反映 2026-12-21 的实现状态。

## 分层

```text
qml/ (Qt Quick 页面)
 └─ Presentation / ViewModels (src/presentation/viewmodels)
     └─ Application / Use Cases + Ports (src/application)
         ├─ Domain / Entities + State Machines (src/domain)
         └─ Infrastructure / SQLite + AI + Retrieval + OS adapters (src/infrastructure)
```

- `domain` 不依赖 Qt UI、网络或具体数据库。
- `application` 编排业务流程，定义仓储与外部能力端口；AI 只生成候选，正式数据需用户确认。
- `infrastructure` 实现 SQLite 仓储、检索（FTS5 + 可选本地 embedding）、模型连接凭据、提醒、备份等。
- `presentation` 把用例暴露为 QML ViewModel；后台任务（如重建向量索引）的回调必须回到对象所属线程再刷新页面。
- 旧 `personos_core` 模块在渐进迁移中仍存在（领域种子、部分旧服务）；新功能进入上述分层。

## 页面与入口（当前实现）

侧栏主入口：**现在 / 目标 / 资料 / 操作手册 / 设置 / ⋯ 更多**（更多里含日历与提醒、收尾与复盘、AI 助手等；页面索引与兼容页保留）。

- `qml/pages/NowPage.qml` + `NowViewModel`：下一步、做完了、详细记录、分钟记录、短复盘、低能量「今天只做一件事」、待决定。
- `qml/pages/GoalRoutePage.qml` + `GoalRouteViewModel`：目标列表/详情、设为当前、内容地图、路线、阶段详情。
- `qml/pages/ReviewPage.qml` + `ReviewViewModel`：收尾、可选自测三档、16 项状态问卷分步视图、复盘、结束本轮。
- `qml/pages/ShortReviewPage.qml` + `ShortReviewViewModel`：三问短复盘（暂停/继续/调整/结束）。
- `qml/pages/KnowledgePage.qml` / `ShelfPage.qml` / `CollectionsPage.qml` + ViewModels：知识条目、收件箱/在用、集合与标签。
- `qml/pages/CalendarPage.qml` + `CalendarViewModel`：提醒规则、待处理、投递记录。
- `qml/pages/SettingsPage.qml` + `SettingsViewModel`：模型连接、备份/恢复/校验、重建向量索引、工具路径、主题。
- 其他：`ManualPage`（操作手册）、`EvidenceReportPage`、`AiReceiptsPage`、`PendingPage`、`AdvisorPage`、`OnboardingPage`、`MelPage` 等。

## 主要聚合 / 数据模型

- **Goal**：长期目标；状态 draft / active / paused / achieved / abandoned / archived。`GoalUseCases::activateGoal` 把 draft/paused 设为当前，其它 active 目标降为 paused。
- **Route / Stage Detail / Content Map**：版本化的粗粒度阶段图、阶段详情与资料建议；正式采用需确认。
- **MEL（本轮计划）**：任务（必做/可选）、计划容量、截止时间与状态机（draft → awaiting_confirmation → active ⇄ paused → execution_complete/overdue → settling → awaiting_assessment/reviewing → closed/cancelled）。进度事件追加式；`recordProgress`、`completeExecution`、`settleMel`、`proceedToReviewing`、`closeMel` 等用例带幂等键与乐观并发校验。
- **Assessment / Questionnaire / Review**：可选自测（三档自评 `fluent/prompted/not_recalled`）、16 项状态问卷、复盘（总结+下一动作）。
- **Knowledge**：论文 / 方案 / 方法 / 贴士 / 协议五类；版本、来源、关系、FTS、可选 embedding；集合（v19）、标签、在用清单。
- **Retention**：保持抽查调度模型与用例已实现并有独立测试（`tst_retention`）；但 Q26 偏好目前**不自动创建**抽查任务，题面已如实说明这一限制。
- **Operations**：提醒规则 / 投递、备份记录、审计。

## 关键不变量

- AI 输出是候选；未确认的路线、阶段详情、MEL 或进度不成为正式事实。
- 必需任务全部达到完成规则后才能进入 `execution_complete`；进度 100% 不等同于已掌握。
- MEL 状态转移必须经过状态机守卫和 revision 乐观并发；重复触发（如结算幂等、开始下一轮）必须安全。
- 多表写入使用 Unit of Work / 仓储嵌套事务；任一步失败整体回滚。
- 进度、状态转移、预测与审计尽量采用追加式事实；已完成任务不物理删除。
- 删除知识条目级联清理版本、关系、详情、证据链接、集合 / 标签 / 在用关联、FTS 与向量行。
- 凭据不进入 SQLite 明文字段、日志或 Git。

## 数据持久化

- SQLite 是本地唯一事实来源；Schema 已到 v19（迁移见 `src/database/Migrations.h`），已发布迁移不重写、只追加。
- 默认数据库：`%LOCALAPPDATA%\PersonalOS\PersonalOS\personos.db`；可用 `PERSONOS_DB_PATH` 指向测试副本。
- 用户数据/备份/模型权重/向量与源仓库分离；`.gitignore` 排除 `*.db*`、`models/`、`*.onnx`、`ai_config.json`、`*.log` 等。
- `DatabaseManager` 负责打开连接与迁移；只读打开后若文件恢复可写，下一次取连接会在同会话自动重连（D-025）。
- 备份恢复走 `DatabaseManagerSwitch`，恢复前保留 `.pre-restore-*` 快照。

## 本地检索与 AI

- 文本检索：SQLite FTS5。向量检索：本地 embedding（`build/embedding/model.onnx` + tokenizer，模型文件不入库）；缺失时检索自动降级。
- 设置「重建向量索引」：清空当前模型向量 → 回填知识条目 → 重种 43 个领域向量；回调带 `this` context 回主线程刷新，结果提示实际写入总数（知识 + 领域）。
- 模型连接：OpenAI-compatible endpoint/model/Key；Key 写 Windows Credential Manager（`WindowsCredentialStore`）；连接测试通过后才能启用；首次启动/无 Key 不阻断本地功能。
- AI 规划/解释/候选都经契约与引用校验，并在审计 / AI 调用记录中保留元数据；不发提示词正文到收据页。
- 当前测试环境中真实第三方 AI 成功路径需要用户自备 Key，自动测试使用本地 mock / 契约测试，不冒充真实调用。

## 测试与质量

- 65 项 CTest：域/用例、仓储/迁移、ViewModel、QML smoke、全流程、回归、破坏性测试。
- 2026-12-21 测试样例：`docs/TEST-CASES-20261221.md`、`docs/TESTING.md`。
- 测试只操作临时数据库或真实库副本；`--ui-check` 为离屏加载检查，不能替代人工 UI 验收。
