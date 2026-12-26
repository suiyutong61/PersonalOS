# DD-001 首次完整成品详细设计

> 状态：冻结候选版 1.0  
> 日期：2026-09-27  
> 本文定义代码开始前必须遵守的对象、接口、状态机、事务和验收规则。字段定义见 `dd-001-database-schema-v1.md`。

## 1. 设计目标

Personal OS 是完全在用户设备本地运行的 Qt/C++ 模块化单体。它以用户确认的目标为中心，将知识、个人状态和现实约束组合为可执行计划，通过 MEL 执行、复盘、验收和校准形成闭环。43 个方向通过配置接入共享能力，不在公共核心中写死课程、专业、考试、健康方案或固定周期。

首次成品必须完整实现当前范围；“完整”指所有正式调用链、失败路径、数据保存和验收均可运行，不允许用空接口或假结果占位。实现仍按可验证的小提交渐进完成。

## 2. 代码边界

### 2.1 目标目录

```text
src/
  domain/              # 纯 C++ 业务对象、值对象、规则、领域事件；禁止 SQL/网络/QML
  application/         # 用例、命令/查询 DTO、事务协调、端口
  infrastructure/
    persistence/       # SQLite、迁移、Repository、索引
    knowledge/         # 摄入、解析、检索、向量模型适配
    ai/                # 多模型 Provider、结构化响应校验
    files/             # 受管文件与哈希
    notifications/     # Windows 首发通知及跨平台端口
    security/          # 系统凭据库
    backup/            # 备份恢复
  presentation/
    viewmodels/        # QObject/QAbstractListModel；只调用应用用例
    qml/               # 页面和组件
  app/                 # composition root、线程池、启动恢复
tools/
  corpus_scaffold/     # 开发者批量建库工具，不进入普通用户 UI
tests/
  unit/ integration/ contract/ migration/ e2e/
```

旧代码在迁移期间保留。`ApplicationService` 只作为旧 QML 的兼容门面，逐页转发至新用例；禁止继续加入业务判断。

### 2.2 依赖方向

`presentation -> application -> domain`。`infrastructure -> application ports/domain`。`app` 负责装配。领域层不得依赖 Qt SQL、HTTP、文件系统或具体 AI SDK；允许 QtCore 基础值类型只作为迁移过渡，最终领域接口优先使用标准 C++ 类型。

### 2.3 线程与数据库

- UI 线程不得执行 PDF 解析、网络、嵌入计算、批量导入或长检索。
- 每个工作线程创建并销毁自己的命名 `QSqlDatabase` 连接，Repository 不跨线程共享。
- 一个应用命令在一个线程和一个 Unit of Work 内完成；事务开始后不等待网络或用户输入。
- AI/摄入等长任务采用“登记任务事务 → 异步外部工作 → 校验结果事务”，不持有跨网络事务。

## 3. 领域对象与不变量

| 聚合根 | 组成 | 关键不变量 |
|---|---|---|
| `UserProfile` | 偏好、约束、协议接受 | 用户是最终决策者；隐式状态必须可查看、更正和关闭采集。 |
| `Goal` | 子目标、关系、内容地图 | 目标层级无环；掌握标准优先由用户决定，不确定时才引导。 |
| `Route` | 版本、阶段、依赖 | AI 生成的是候选版本；用户确认后才能成为活动路线。 |
| `MEL` | 任务、方法绑定、预测、转移 | 只有状态机允许的转移；时间窗、容量、休息余量和完成规则必须明确。 |
| `StateTimeline` | 状态事件、派生快照 | 原始事件不可覆盖；过期状态不得被当作当前事实，未知不能被当作正常。 |
| `Review` | 问卷、验收、结论 | 复盘必须区分执行完成与能力掌握；结论经用户确认后校准下一周期。 |
| `KnowledgeItem` | 版本、来源、证据、关系、类型详情 | AI 不得直接覆盖正式版本；论文和旧方法不可物理删除；每条建议可追溯。 |
| `DecisionRecord` | 输入快照、候选、依据、确认 | 标明知识充分度；部分/无知识支撑必须警示。 |
| `ImportJob` | 阶段、产物、错误 | 每阶段可重试、可续跑、同一来源幂等；不可信内容先隔离再入库。 |

## 4. MEL 完整状态机

### 4.1 状态

```text
draft
  -> awaiting_confirmation
      -> draft                    用户要求修改
      -> active                   用户确认且到达开始条件
active <-> paused
active -> execution_complete      必需任务达到完成规则，可提前发生
active -> overdue                 截止到达但未完成
active/paused -> cancelled        用户取消
execution_complete/overdue
  -> settling                     手动、到点或启动补结算
settling
  -> awaiting_assessment          需要能力验收
  -> reviewing                    不需要验收或验收已存在
awaiting_assessment -> reviewing  验收提交/用户选择跳过并记录原因
reviewing -> awaiting_confirmation 下一 MEL 候选需确认（当前 MEL 保持 reviewing）
reviewing -> closed               复盘结论及后续动作已确认
cancelled/closed                  终态
```

`overdue` 不是失败终态；它保存真实情况并进入结算。提前完成后剩余时间默认归用户自由安排，系统可展示休息、娱乐或可选活动，但不得自动塞入更多必做任务。

### 4.2 转移守卫

| 转移 | 守卫 |
|---|---|
| 提交确认 | 至少一个目标、时间窗、必需任务、完成规则、容量依据、知识充分度声明。 |
| 激活 | 用户已确认；计划未被更新版本取代；无阻断级风险。 |
| 执行完成 | 所有必需任务满足完成规则；进度事件可追溯。 |
| 结算 | 使用唯一幂等键 `settle:{mel_uid}:{revision}`；重复触发返回同一结果。 |
| 进入复盘 | 状态快照已生成；若要求验收则已有已提交尝试或明确跳过记录。 |
| 关闭 | 用户确认复盘；下一动作是新 MEL、暂停、改路线、结束目标之一。 |

### 4.3 触发规则

- 程序运行：调度器到点触发 `SettleDueMEL`。
- 程序未运行：启动恢复用例扫描逾期 MEL，逐个幂等结算。
- 用户提前完成：`CompleteMELExecution` 后可立即 `SettleMEL`。
- 进度更新不立即强制验收；当前 MEL 的学习内容在复盘时验收。历史内容由知识依据选出的记忆调度算法抽查，不是每次更新都抽查。

## 5. 应用用例与接口契约

### 5.1 统一返回

所有命令返回 `Result<T, ApplicationError>`。错误至少包括：`Validation`、`NotFound`、`Conflict`、`Permission`、`KnowledgeInsufficient`、`ExternalUnavailable`、`Storage`、`Cancelled`。不得只返回 `bool` 或把业务错误藏入日志。

命令共有：`command_uid`、`actor`、`expected_revision`（更新时）、`requested_at`。会重试的命令另有 `idempotency_key`。

### 5.2 核心用例

| 用例 | 输入 → 输出 | 是否需要用户确认 |
|---|---|---|
| `InitializeUser` | 初始资料、已学内容、目标、约束 → 用户与初始状态 | 是 |
| `CreateGoal/ReviseGoal` | 目标意图、掌握标准 → Goal | 是 |
| `ProposeRoute` | Goal + StateSnapshot → RouteCandidate + DecisionRecord | 是 |
| `CreateMELProposal` | Goal/Route + 状态 + 知识 → MELCandidate | 是 |
| `ConfirmAndActivateMEL` | 候选版本 → Active MEL | 是 |
| `RecordProgressReport` | 用户自然语言汇报、附件引用 → 本地追加式 ProgressReport | 用户主动提交即确认保存原文；不依赖 AI |
| `InterpretProgressReport` | 原始汇报 uid、MEL/任务修订、完成准则 → progress_interpretation_v1 + DecisionRecord | 生成候选无需；不得改正式进度 |
| `ReviseProgressUpdate` | 待确认候选 + 用户纠正 → 新候选（旧候选保留审计） | 生成候选无需 |
| `ConfirmProgressUpdate` | Pending 候选 + 选中任务/准则 + 基础修订 → ProgressEvent + 确定性任务/MEL 投影 + accepted 决策 | 是，事务内写入且幂等 |
| `AbandonProgressUpdate` | Pending 候选 → rejected 决策 | 是，不修改正式进度 |
| `SettleDueMEL` | MEL uid + trigger → Review | 否，幂等 |
| `SubmitReviewState` | 显式问卷 + 用户说明 → StateEvents/Snapshot | 是 |
| `GenerateAssessment` | 学习范围 + 验收策略 → Assessment | 出题无需；结论可更正 |
| `ScoreAssessment` | Attempt → Result | AI评分需展示依据，用户可改 |
| `CloseReview` | 复盘结论 + 下一动作 → Closed MEL + Calibration | 是 |
| `CaptureConversationState` | 对话候选状态 → 待确认/低风险状态事件 | 敏感或高影响必须确认 |
| `ImportKnowledge` | 文件/链接/文本 → ImportJob | 入正式库前确认来源与类型 |
| `DeriveMethods` | 新论文及相似证据 → 方法新版本/新方法 | 自动校验后入库，保留撤销 |
| `AskAdvisor` | 用户问题 + 当前状态 → 有依据建议 | 建议不自动执行 |
| `CreateBackup/RestoreBackup` | 位置 → 已验证备份/恢复报告 | 恢复必须确认 |
| `GenerateStageDetail` | Stage + 用户意见 + 知识检索 → 阶段详情候选版本 + 资料建议 + DecisionRecord | 是 |
| `ConfirmStageDetail` | Stage + 版本号 → 确认时间 + 决策 accepted | 是 |
| `RespondStageMaterial` | Stage + 条目 uid + 接受/拒绝 → 资料绑定状态 | 是（逐条） |

#### 5.2.1 原始汇报、解释候选与确定性投影（2026-11-21）

- `RecordProgressReport` 在任何模型预检前执行，复用 `progress_event_v4`：`event_type=shared`、`unit=report`、`task_id/amount=NULL`、`note=原文`，幂等键为 `report:v1:{uid}`；重启后可按 MEL 查询。
- `InterpretProgressReport` 使用 `progress_interpretation_v1`。`task_updates` 只覆盖实际涉及的任务，每项包含 `activity_observed`、可空 `actual_minutes` 和 `criterion_updates[{criterion_id,status,evidence_quote,rationale}]`；`status` 只允许 `met/not_met/unknown`。根级必须有 `judgement_calls`，禁止出现 `progress/state/mel_progress/execution_complete`。
- 新 MEL 任务的 `completion_rule_json` 为 `{rule_version:1,criteria:[{criterion_id,description,weight}],state:{...}}`。旧 `{}` 动态回退为单条 `task` 准则；旧部分进度保存为 `legacy_progress`，`unknown` 不覆盖既有状态或基线。
- 采用命令接收用户选中的 task uid。程序在事务内折叠已确认观察，按准则权重计算任务进度，按 `planned_effort_min>0 ? planned_effort_min : 1` 对必需任务加权计算 MEL；未选任务不变。`selected_json` 保存程序结果而非 AI 原候选。
- `paused` 不得直接转 `execution_complete`；用户确认全部准则满足时，在同一事务内先写 `paused→active` 再写 `active→execution_complete`，两次合法转移都留审计记录，避免“先恢复”提示反而让候选快照过期。修订冲突、外部任务/准则/方法引用、非原文证据或非法 AI 权威字段均拒绝。旧 `progress_update_v2` 仅走独立兼容分支，不进入新解释解析器。

#### 5.2.2 独立能力验收闭环（2026-11-21）

- 验收与执行进度严格分离：评分结果不写 `mel_tasks_v4.progress`、不写内容覆盖率，也不把执行 100% 推断为掌握；三档只描述本次表现。
- 提交作答即记录 `submitted_at`，评分前必须存在该时间边界；评分只接受本卷题目、每题恰好一次、覆盖全部题目，重复 scorer、跨卷题目、重复题目和未提交作答全部拒绝。
- 结果读取 JOIN `assessment_items_v4` 回填 `item_id`，界面按题目 UID 对齐作答、参考答案与三档结果；提交前不返回参考答案。
- 页面流程：结算 `execution_complete/overdue → awaiting_assessment` → 本地确定性模板出题（来源为 MEL 任务与完成准则，不冒充 AI 生成）→ 作答 → 用户逐题三档评价 → 确认结果 → `reviewing` 并创建复盘。
- 用户可明确选择“本轮不验收”并进入复盘，原因写状态转移；不得静默跳过或自动记为“已掌握”。
- 复盘问卷的 `answers` 必须携带 code→1–5 整数值；刷新从已存 JSON 恢复真值，越界/非整数拒绝提交，禁止用常量 3 回填。关闭复盘前必须先确认复盘内容，且 MEL 已进入 reviewing；collecting/awaiting_assessment 不允许提前关闭。关闭复盘与关闭 MEL 同事务；历史“复盘已关闭但 MEL 仍 reviewing”的半成功状态提供显式重新打开复盘，不得静默删除。

### 5.3 Repository 端口

```cpp
template<class T> class Repository {
public:
    virtual std::optional<T> get(Uid) = 0;
    virtual SaveResult insert(const T&) = 0;
    virtual SaveResult update(const T&, Revision expected) = 0;
};

class MelRepository : public Repository<MEL> {
public:
    virtual std::vector<MEL> findDue(TimePoint now, int limit) = 0;
    virtual bool existsIdempotencyKey(std::string_view key) = 0;
};

class StateRepository {
public:
    virtual void append(const StateEvent&) = 0;
    virtual StateSnapshot buildSnapshot(UserId, TimePoint,
                                        const FreshnessPolicy&) = 0;
};

class KnowledgeRepository {
public:
    virtual KnowledgeVersion appendVersion(const DraftVersion&) = 0;
    virtual std::vector<KnowledgeItem> byIds(const std::vector<Uid>&) = 0;
};
```

正式实现还需 `GoalRepository`、`RouteRepository`、`ReviewRepository`、`AssessmentRepository`、`JobRepository`、`DecisionRepository`、`AuditRepository`。端口不得泄漏 SQL 行、`QSqlQuery` 或 UI 对象。

### 5.4a 阶段详情（2026-09-30 追加）

回答"如何真正完成这一阶段"。用户四项决策：资料=AI 推荐+用户逐条接受/拒绝；详情整版确认、版本只追加；离线只读+引导、不做手动编辑表单；本期不做阶段完成状态（留待与 MEL/验收一起设计）。

- 契约 `stage_detail_v1`：`stage_uid`（原样回显）、`outcomes` 1~4（可验证结果）、`tasks` 2~6（少量内部任务，含 `sequence_no/title/description/estimated_effort_min`）、`projects` 0~3（项目/练习，含 `verifiable_result`）、`criteria` 1~5（可核对完成标准，不得写空洞表述）、`suggested_materials`（`item_uid` 必须取自检索召回候选，不得凭空引用）、`rationale`、`source_mode`。全部字段必填；提示词形状与 `promptSchema` 双通道同步。
- 硬约束（DecisionValidator `stage_detail_v1` 分支）：数量门禁与标题非空如上；`source_mode` 三值。阶段存在性/路线已确认门禁与资料子集校验在用例层（需要运行时检索候选集，不引入构造器依赖）。
- 流程：`locateStage`（阶段必须属于已确认路线）→ 知识校准（检索+支持判定+快照）→ 状态上下文 → `runJob("stage_detail", "stage_detail_v1")` → 契约+硬约束+回显/子集校验 → 全成功才写（详情新版本 + 资料 upsert + DecisionRecord(Pending) + 审计）。
- 确认：仅最新未确认版本可确认（`expectedVersionNo` 防陈旧确认）；确认后更新对应 Pending 决策为 accepted；资料接受/拒绝为逐条状态转移，写审计。

用例时序（实现于 `AiPlanningUseCases::generateStageDetail` 与 `RouteStageDetailUseCases`）：

1. `locateStage`（阶段必须属于 confirmed/active 路线，否则 Conflict）→ 解析 `key_contents`（completionRuleJson）→ `calibrate("stage_detail", 阶段标题+描述+key_contents)`（检索→支持判定→快照，`CalibrationContext.hits` 承载命中集）→ 状态上下文。
2. 资料候选集 = 命中 top-8 中 `findItem` 成功者 → payload `_material_candidates:[{item_uid,title}]`（提示词候选 = 校验子集，同一来源同一过滤）；payload 另含 stage 信息、路线版本依据、用户意见、`_instruction`（协议+`stageContractHint`）。
3. `runJob("stage_detail", "stage_detail_v1")` → 契约 → `DecisionValidator` 硬约束 → 用例层 stage_uid 回显 + 资料子集校验（凭空引用 → Validation 且零写入）。
4. 全成功才写：详情新版本（version_no = max+1，created_by=ai）→ 资料逐条 upsert（version uid 经 `findItem`+`currentVersionUid` 解析）→ `DecisionRecord`（decisionType=stage_detail，aggregateType=route_stage，userStatus=Pending，jobUid 关联底层任务）→ 审计 `route.stage_detail_generated`。
5. 用户确认：`confirmStageDetail` = locateStage 门禁 → 最新版本匹配 → `markStageDetailConfirmed`（只追加）→ 最新 Pending 决策 accepted → 审计 `route.stage_detail_confirmed`。资料：`respondStageMaterial` = choice 白名单 → `updateStageMaterialChoice`（行不存在 NotFound，不插入）→ 审计 `route.stage_material_responded`。

- `AiProviderPort::submit(StructuredRequest, CancellationToken)`；
- `CredentialStorePort::read/write/remove(reference)`；
- `ContentFetcherPort::fetch(uri, policy)`；
- `DocumentExtractorPort::extract(asset)`；
- `EmbeddingPort::embed(chunks, model)`；
- `NotificationPort::schedule/cancel/deliver`；
- `ManagedFileStorePort::put/open/verify/quarantine`；
- `ClockPort`、`UuidPort`、`BackupPort`。

每个 Provider 必须经过同一契约测试。首发 Windows 适配器不得进入领域层；Mac/Linux 后续只替换通知、凭据和少量文件适配器。

## 6. 计划生成与个人校准

### 6.1 固定流水线

1. 读取目标、路线、基本状态和仍在有效期内的十类拓展状态。
2. 计算现实可用容量：从日历与用户约束扣除固定生活、课程/工作、恢复和不可用时间。
3. 通过领域配置获得工作流、所需状态、知识筛选器、参数规格、风险级别和验收策略。
4. 混合检索论文、方案、方法、贴士与协议，建立本次 `KnowledgeSnapshot`。
5. AI 只生成结构化候选：任务、依据、预计投入、上下界、休息余量、适用方法、风险和不确定项。
6. 硬规则校验容量、依赖、时间、健康/安全警戒、知识充分度和字段完整性。
7. 生成 `DecisionRecord`，展示“为什么这样安排”和知识支撑级别。
8. 用户确认、修改或拒绝；确认后才写正式 MEL。
9. MEL 结束记录预测与实际差异，生成校准记录，下一次作为输入；不得因一次波动永久改变参数。

### 6.2 状态影响规则

- 基本状态决定“当前做到哪里、下一步是什么”。
- 拓展状态调整强度、时长、节奏、方法、提醒和是否建议休息，不擅自改变用户大目标。
- 新鲜状态优先；过期状态显示“未知/需确认”，不可自动补成正常。
- 高疲劳、明显不适或高压力时优先降低负荷、延后或建议休息；医疗风险只提示寻求专业帮助，不诊断。
- 娱乐需要是独立拓展类别：可作为恢复需求、用户自由选择和计划余量，不一概视为懒惰或任务失败。
- 计划上下界来自知识库规则与个人历史；知识不足时展示警示并退化为外部 AI 的一般建议。

### 6.3 量化但不伪精确

保存预测完成率、预计时长、实际完成率、实际投入、延期、主观负荷、掌握类别等原始量。系统可计算移动窗口偏差用于校准，但不得向用户声称“掌握 83%”这类缺少可靠测量意义的数字。掌握反馈采用：流利掌握、提示后想起、无法想起。

## 7. 知识决策与五库调用

### 7.1 调用时机

知识检索至少在：路线/目标规划、MEL 下达、MEL 复盘、能力验收/抽查、用户主动咨询、方法生成与内容冲突检查时执行。普通页面刷新不重新调用 AI 或重做检索。

### 7.2 检索顺序

1. 用领域、用户目标、任务、状态和风险生成检索意图。
2. 结构化过滤：库类型、方向/子方向标签、适用人群、风险、有效状态和语言。
3. FTS 词法召回与向量语义召回并行。
4. 归一化后融合，来源多样性去重；同一知识项只保留当前允许版本。
5. 对高风险建议提高论文/协议权重并要求明确适用与无效范围。
6. 固化命中项及版本到 `KnowledgeSnapshot`；后续复现不受知识库新版本漂移影响。

### 7.3a 知识冲突标志（2026-09-30 接线）

- 确定性检测（DR-028 第一版，AI 评估接入点预留于 `calibrate` 的 reasoning 合并处）：①检索命中条目间存在 `knowledge_relations_v5.relation='contradicts'`；②命中条目当前版本挂有 `evidence_links_v5.relation='contradicts'` 链路（paper analysis 管线真实写入的形态）。命中即置 `hasMaterialConflict`，与三档覆盖判定正交（冲突≠知识不足）。
- 传播：route/mel/stage_detail/advisor 四条管线的决策记录统一写入 `warning_json={"conflict":true}`；AI 请求 payload 注入 `_conflict` 布尔字段，协议第 6 条要求冲突时降低结论强度并说明不确定性。
- 枚举映射说明：架构文档的 `strict_conflict` 即代码 `contradicts` 的存储载体（条件差异/可替代/执行互斥按 R4.8 口径不判冲突）；`similar_to/supersedes` 不参与冲突判定。
- 如实记录：知识级 contradicts 暂无写入方（现存写入全为 derived_from），未来录入/分析管线写 contradicts 后第 ① 层自动生效；knowledge_snapshots_v6 不加冲突列（decision_records.warning_json 可追溯）；AI 评估部分留待后续。

- `grounded`：证据覆盖核心结论；正常展示来源。
- `partially_grounded`：部分由库支持；醒目标明哪些是推断。
- `ungrounded`：没有可用知识；允许外部 AI 给一般建议，但必须显示“未经过本地知识库校准”，不得自动改计划或状态。

### 7.4 论文转方法

新增论文只检索同方向、相似主旨和相关标签的候选，不全库两两组合。流程为：提取核心论点/适用范围/限制 → 单篇候选方法 → 与 Top-K 相关论文组合推导 → 去重/合并 → 风险与证据校验 → 写入方法新版本及来源关系。

高度相似方法由 AI 提议自动合并，保留所有来源标签、旧版本、合并记录和撤销能力。逻辑上互斥但可能因情境不同而有效的方法同时保留，交由适用范围、用户试验和反馈选择。新证据产生新版本，不删除旧方法；证据不足或有风险必须警示。

## 8. 内容摄入与批量脚手架

### 8.1 普通摄入状态机

`queued -> fetching/copying -> quarantined -> extracting -> normalizing -> classifying -> deduplicating -> deriving -> validating -> awaiting_confirmation -> committed`，任一步可进入 `failed_retryable` 或 `failed_terminal`。

文件先复制进隔离区，计算哈希、校验类型与大小，再解析；不能仅信扩展名。链接抓取遵守网站许可、登录边界和用户触发原则；无法合法/可靠获取时请求用户提供 PDF 或文本，不绕过访问控制。

视频链接首发流程允许获取公开可用的字幕/文本并总结贴士；若没有合法可用文本，不强制下载视频。每条贴士保存原链接、提取内容、推断使用场景、可信度和验证状态。

### 8.2 开发者批量脚手架

`tools/corpus_scaffold` 与产品共享解析、分类、去重和验证库，但独立可执行、独立配置、输出可导入包和报告。临时下载、调度日志和中间文本可清理；原始文献、结构化结果、来源清单、哈希和导入报告必须保留。删除临时产物前先核对路径位于脚手架工作目录且不在正式受管文件区。

## 9. AI 双通道与安全写入

AI 请求包含：任务契约、允许的字段 schema、用户状态快照、知识快照、风险规则和输出语言。响应先保存为原始哈希，再经过 JSON Schema、引用完整性、数值范围、业务守卫和风险检查。

两条通道：

- 对话通道：可自然交流、解释和提出建议；不直接写正式对象。
- 结构化动作通道：只返回允许的命令草案；应用层校验，必要时用户确认，再进入事务。

AI 不可自行读取明文密钥、删除历史知识、绕过用户确认、把聊天推断冒充显式事实，或在知识不足时伪造来源。

## 10. 事务、事件和异步任务

### 10.1 事务边界

一个命令事务通常包含：加载聚合 → 校验 revision/守卫 → 写聚合及追加事实 → 写 `audit_event` → 写 `outbox_event` → 提交。通知、AI、嵌入、索引和文件解析在提交后消费 outbox，不置于该事务内。

### 10.2 领域事件

至少包含：`GoalCreated`、`RouteConfirmed`、`MELConfirmed`、`MELActivated`、`ProgressRecorded`、`MELExecutionCompleted`、`MELOverdue`、`MELSettled`、`ReviewClosed`、`StateObserved`、`AssessmentScored`、`KnowledgeImported`、`KnowledgeVersionActivated`、`MethodDerived`、`ReminderDue`、`AchievementEarned`。

事件处理器必须幂等；outbox 只有在处理成功后填写 `published_at`。应用崩溃后重新消费未发布事件。

### 10.3 作业重试

指数退避加随机抖动，最大次数由作业类型配置；网络、限流和临时锁为可重试，schema 不合法、权限拒绝、文件损坏为终止或等待用户处理。用户取消通过 `CancellationToken` 传播，已提交的正式数据不回滚为不存在。

## 11. ViewModel 与 UI 契约

不创建一个万能 ViewModel。至少拆分：

- `DashboardViewModel`：大目标进度、当前 MEL、今日状态、提醒和快速记录；
- `GoalRouteViewModel`：目标树、路线版本、内容地图和大目标进度；
- `MELViewModel`：候选、确认、任务、MEL 进度、提前完成与结算；
- `ReviewViewModel`：问卷、验收、掌握列表、复盘和下一步；
- `KnowledgeViewModel`：五库浏览、导入任务、冲突/版本/来源；
- `AdvisorViewModel`：对话、建议依据、知识充分度和动作草案；
- `HistoryAchievementViewModel`：完成记录、里程碑和成就；
- `SettingsViewModel`：模型、提醒、隐私、数据和备份。

每个 ViewModel 暴露 `loading/empty/ready/error` 状态、可取消命令、可读错误和重试入口。进度必须区分：大目标/内容地图进度与当前 MEL 进度。视觉可以精致丰富，但颜色不是唯一状态表达；动画可关闭；高风险警示和知识不足提示不得只靠装饰。

### 11.1 阶段详情投影（2026-09-30 追加）

- `GoalRouteViewModel` 阶段层属性：`stageInfoTitle/Description/KeyContents`（阶段头）、`stageDetailBadge`（"候选 vN · 待确认"/"已确认 vN"）、`stageDetailRationale`、`stageDetailVersion`、`stageDetailConfirmable`（最新未确认且路线已确认）、`stageRouteConfirmed`、`stageMissing`（路线重生成后旧阶段 uid 失效，如实标记不伪造）、`stageAiState`（独立于路线层 `aiState`，防止 Connections 文案串台）。
- 模型：`stageDetailModel`（kind=outcome/task/project/criterion，任务带序号与预估时长）、`stageMaterialsModel`（uid=条目 uid、kind=user_choice 原始键、badge=中文标签、`retractable=kind=="pending"`）。**QML 判断只用 kind/retractable/stageDetailConfirmable/stageRouteConfirmed，展示文案走 VmSupport 标签映射**（badge 中文化后不再用原始串比较的既有教训）。
- 命令：`selectStage(uid)`（进入第 4 层前调用）、`aiGenerateStageDetail(guidance)`（五步曲：预检 offline→stageAiState=ai_waiting→后台线程命名连接 "ai_stage_detail"→then 刷新）、`confirmStageDetail()`（传当前版本号防陈旧确认）、`respondStageMaterial(itemUid, choice)`。
- uid 贯通：subjectsModel 行 uid 与 routeGraphJson 节点 `uid` 均为 route_stages_v3 真实 uid（原合成键 "routeUid:序号" 已废弃）。
- `refreshSelection` 末尾挂钩 `refreshStageDetail`：路线重生成（全新阶段 uid 集）后选中阶段失效 → `stageMissing=true`，页面显示"该阶段已被新版本路线取代"。

- 日历与提醒在核心使用抽象端口。用户可以调整、静音、关闭、稍后提醒；安静时段不得强制打扰。
- 提醒投递记录与业务事实分离；通知失败不改变 MEL 状态。
- 提醒调度语义（2026-09-30 接线）：v1 只调度绑定 MEL 的规则——到期时刻 = MEL Deadline − `offsetMin`；未到期不产生投递；幂等键 = rule uid + 到期时刻（重启补发与同一次到期去重，DB-06）；未确认/已关闭/已取消/已执行完成的 MEL 不投递（提前完成的 MEL 不在 Deadline 时打扰用户）。活跃 MEL 无任何规则（含停用）时自动建立默认 Deadline 规则（app 渠道、提前 0 分钟）——`ReminderService::ensureMelDeadlineReminders`，启动恢复与周期扫描共用；停用视为用户决定，不自动重建。
- 投递语义：静默时段（`quiet_hours_json` `{"start":"HH:mm","end":"HH:mm"}`，支持跨午夜）内记 `suppressed` 如实留痕；通知内容绑定 MEL 时包含标题与 Deadline 语义；失败记 `failed` 并计入 `attempt_count`（v12），达上限（默认 3）后终态失败不再重选。
- 通知通道（2026-09-30 用户决策）：v1 仅应用内横幅；`channel` 字段保留但当前唯一实现为应用内展示（R3.3.1 "原生不可用时应用内显示提醒"回退语义），Windows 系统通知适配器留待后续。实现：`AppNotifier` 单例（presentation，实现 NotificationPort）驱动 `Toast.qml` 全局覆盖横幅（8 秒自动消失/手动关闭/reducedMotion 无动画）；QML 单例经 `qmlRegisterSingletonInstance` 以独立 URI `PersonOS.App` 注册（与模块 URI 区分，避免模块插件被同名手动注册挡住）。主线程 30 秒周期扫描（确保默认规则→调度→投递，每 tick 幂等；启动即先扫一次补发），ui-check 模式跳过。
- 成就只由真实进度、验收、连续复盘或里程碑事件产生，不奖励无意义点击，不用惩罚性连续签到绑架用户。
- 程序启动依次执行：数据库迁移检查 → 恢复未完成作业/outbox → 逾期 MEL 检测 → 提醒恢复 → 索引健康抽查。
- 备份/恢复遵守数据库文档中的校验和原子切换规则。

## 13. 测试设计

### 13.1 测试层次

- 单元：领域状态机、容量/上下界、状态新鲜度、校准、风险规则、合并与版本不变量。
- Repository 集成：SQLite 外键、事务、并发 revision、幂等、查询和投影。
- 迁移：空库 v1→v6、真实 v2 样本、失败注入、续跑、恢复。
- 适配器契约：每个 AI Provider、凭据、通知、文件、解析与嵌入适配器使用统一用例。
- QML/ViewModel：状态、命令禁用、错误、取消和无障碍属性。
- E2E：使用真实本地数据库和受管文件；外部服务只在可重复的契约环境中替代。

### 13.2 端到端验收

| 编号 | 场景 |
|---|---|
| E2E-01 | 新用户录入资料与目标，AI 补充未知信息，用户确认路线。 |
| E2E-02 | 系统依据状态与知识生成 MEL，显示容量、休息余量、方法、依据和警示，用户修改后激活。 |
| E2E-03 | 用户多次更新学习内容和进度；大目标与 MEL 两条进度分别正确。 |
| E2E-04 | 必需任务提前完成，用户结算，剩余时间不被自动追加必做任务。 |
| E2E-05 | 程序关闭跨过截止时间，再启动自动发现逾期 MEL 且只结算一次。 |
| E2E-06 | 复盘完成十类拓展状态问卷、能力验收和三档掌握反馈，形成下一周期校准。 |
| E2E-07 | 历史内容按配置算法抽查，不因每次进度更新而触发。 |
| E2E-08 | 导入新论文，生成单篇及相关多篇候选方法，合并保留双重来源与撤销记录。 |
| E2E-09 | 冲突但适用情境不同的方法同时保留，推荐时列出适用/无效范围。 |
| E2E-10 | 输入公开内容链接，能合法获取文本则形成贴士；不能获取时明确要求替代输入。 |
| E2E-11 | 知识部分不足和完全不足时分别降级并醒目标记，结果不自动执行。 |
| E2E-12 | 更换兼容 AI Provider 后相同结构化契约继续工作，密钥不进入 SQLite/日志。 |
| E2E-13 | 提醒可调整、静音、关闭；通知失败不损坏 MEL。 |
| E2E-14 | 完成历史与成就可视化正确，重新启动后不丢失。 |
| E2E-15 | 备份并恢复至验证区后，数据库、文件、知识版本和进度一致。 |
| E2E-16 | 健康/作息等新领域仅增加 manifest、知识与 UI 配置即可复用通用流程。 |
| E2E-17 | 开发者脚手架批量处理中断后续跑，临时产物可清理且正式来源不丢。 |
| E2E-18 | 从现有 v2 用户数据迁移，旧数据保留、映射报告完整、新旧投影可核对。 |

## 14. 实现顺序（冻结）

1. `IMP-001`：测试底座、错误类型、UID/Clock、线程连接工厂、v3–v6 空结构迁移。
2. `IMP-002`：Goal/Route/领域配置和旧目标只读适配。
3. `IMP-003`：完整 MEL、进度、状态、复盘和能力验收闭环。
4. `IMP-004`：五库共享骨架、文件存储、版本/来源/关系、FTS。
5. `IMP-005`：嵌入与混合检索、知识快照、知识不足分级。
6. `IMP-006`：AI 网关、结构化动作、内容摄入、论文转方法、贴士链接。
7. `IMP-007`：提醒/日历、成就、备份恢复、启动恢复。
8. `IMP-008`：完整 QML 页面、视觉与无障碍、旧门面退役。
9. `IMP-009`：批量脚手架、真实 v2 数据迁移、全量 E2E 和发布审计。

每一步必须构建、运行新增及既有测试、更新追踪表和当前状态。顺序是依赖顺序，不代表前一步可作为缺功能的正式产品发布。

## 15. 冻结结论

DD-001 的代码边界、数据模型、MEL 状态机、接口、事务、异步机制、五库调用、摄入、AI、安全写入、UI 合同和验收已形成可实现基线。实现中若发现需要改变正式需求或不变量，必须先记录设计变更并审查四份核心文档；普通类名、私有函数和不改变契约的内部算法可在测试保护下调整。

## 16. 主要依据

- Qt SQL 连接线程归属与事务规则：<https://doc.qt.io/qt-6/qsqldatabase.html>
- SQLite STRICT Tables：<https://www.sqlite.org/stricttables.html>
- SQLite FTS5：<https://www.sqlite.org/fts5.html>
- SQLite Online Backup API：<https://www.sqlite.org/backup.html>
- JSON Schema 2020-12：<https://json-schema.org/draft/2020-12>
- W3C PROV-O（来源与派生关系）：<https://www.w3.org/TR/prov-o/>
- OMG DMN（可审计的决策输入、规则和结果）：<https://www.omg.org/spec/DMN/>
