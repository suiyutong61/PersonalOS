# Personal OS v1 系统设计说明

> 文档状态：统一文档集基线 v1.3（核心架构已确认，2026-12-14 初始化/四入口/快速记录修订）  
> 更新日期：2026-11-21（R3.2 原始事实/AI 解释/确定性投影分层）  
> 关联需求：`requirements.md`  
> 关联范围：`scope-v1.md`  
> 文档用途：记录 Personal OS v1 的架构、模块边界、数据设计、接口设计及关键技术决策。

---

## 1. 设计目标

本阶段负责回答“系统如何实现已经确认的需求”，但不得擅自扩大或改变 v1 范围。

v1 设计应优先保证：

- 学习目标到连续 MEL 的核心闭环可以实际运行；
- 业务规则具有通用性，不围绕某门课程、考试或当前测试数据写死；
- 外部 AI 必须经过知识库和系统协议生成重要内容；
- 用户保留最终决策权；
- 原始事实、用户陈述和 AI 推断能够分开保存；
- 重要过程可追溯、可纠错、可备份和恢复；
- 后续能够扩展至习惯、作息、饮食、运动和其他生活领域。

---

## 2. 已确认的技术约束

- 产品形态：本地桌面应用；
- 开发基础：在现有项目 `PersonOS 主仓库` 上持续修改和重构，不另建一套互不相干的新项目；`PersonOSUpload` 仅作为后续同步到 GitHub 的副本，不得反向覆盖主目录；
- UI：Qt Quick / QML；
- 后端业务逻辑：C++；
- v1 提供 DeepSeek V4 Pro API 预设，并允许用户配置多个其他模型连接；
- AI 接口必须可替换，不得与单一模型深度绑定；
- v1 面向单个用户，不实现公开多用户系统；
- API Key 和访问令牌不得进入知识库、源代码、普通日志或版本库；
- 程序完全关闭后自行驻留后台通知，不属于 v1 必须完成范围。

尚未确认的技术选择不得在本节写成既定事实。

### 2.1 现有项目代码检查结果

已检查现有项目：`PersonOS 主仓库`。

旧项目当前采用：

```text
Qt Quick / QML 界面
→ ApplicationService C++ 门面
→ 目标、计划、执行、反馈、复盘等业务服务
→ Repository 数据访问层
→ SQLite 本地数据库
```

旧项目还包含 OpenAI 兼容格式的 AI 适配器、DeepSeek 调用、数据库迁移和自动化测试。其基本分层可以作为新设计的参考，但现有业务结构以“每日计划”为中心，与当前约三天 MEL、知识库检索、能力验收、日历提醒和外部内容摄入需求不完全一致，因此不能直接把旧结构视为新系统最终架构。

初步复用判断：

- **可以优先保留或改造**：CMake 工程结构、QML 与 C++ 分离方式、ApplicationService 门面、Repository 模式、SQLite 迁移机制、AI Provider Adapter 和测试框架；
- **需要重新设计**：目标与 MEL 数据模型、三天周期及结算、五层知识库、AI 检索上下文、验收资源、日历提醒、贴士库与外部内容摄入；
- **需要更换或加强**：旧项目默认模型名称、AI 结构化输出验证、失败降级和 API Key 存储方式；
- **开发决定**：直接以旧项目作为新版本代码基础，在保留可复用基础设施的同时，按照新需求逐步重构业务模型和模块边界。

---

## 3. 初步架构边界

```mermaid
flowchart TB
    UI[Qt UI]
    APP[应用协调层]

    subgraph DOMAIN[业务逻辑层]
        R1[目标与路径规划]
        R2[子问题检测]
        R3[MEL 执行闭环]
        R5[外围监督与主动建议]
        R6[AI 决策与资源分配]
    end

    AI[外部 AI 网关]
    KB[知识与检索服务]
    DATA[本地数据与历史记录]
    INGEST[外部内容摄入]
    CAL[日历与提醒]

    UI <--> APP
    APP <--> DOMAIN
    DOMAIN <--> AI
    AI <--> KB
    DOMAIN <--> DATA
    APP <--> CAL
    INGEST --> KB
```

该图只确定第一层模块边界。模块内部类、进程、线程、数据库表和具体接口将在后续章节逐步确定。

---

## 4. 模块职责

### 4.1 Qt 交互界面

负责展示和收集用户输入，不承载核心业务判断。

v1 至少需要支持：

- 用户初始化；
- 目标和路线查看；
- MEL 创建、确认、执行、结算和复盘；
- 日历和提醒设置；
- 能力验收；
- 论文、方案、方法和贴士提交；
- AI 建议、依据和不确定性查看；
- 用户确认、拒绝、修改和复核。

#### 4.1.1 总体视觉方向

UI总体方向是精美、精致、现代、丰富且有秩序的本地桌面应用。进度和成就只是功能层之一，不能用游戏化组件代替整体视觉品质。界面使用清楚的信息层级、柔和分层背景、卡片、适度渐变、统一图标和必要插图形成视觉丰富度，同时避免过量颜色、阴影、动画或信息堆叠。

QML层建立统一设计系统，不允许各页面自行散落颜色和尺寸常量。至少提供：

- `ThemeTokens`：浅色/深色主题、背景层级、正文与弱化文字、边框、强调色、成功、警告、错误及各领域颜色；
- `Typography`：页面标题、分区标题、正文、说明、数字和标签层级；
- `Spacing`、`Radius`、`Elevation`：间距、圆角、描边和阴影规则；
- `Motion`：页面切换、进度变化、完成反馈的时长和缓动，并支持 reduced motion；
- 通用组件：导航栏、页面头部、卡片、按钮、输入框、进度条、状态徽标、图表、空状态、提示条、对话框和骨架加载。

#### 4.1.2 信息架构

主导航采用稳定的侧边栏或适合桌面的等价结构，四个一级入口（2026-12-14 修订）：

1. **现在**：当前下一步、本轮其他任务、快速记录、休息/阻碍/无进展、待决定与待处理；
2. **目标**：大目标、阶段路线/阶段详情、内容地图与长期覆盖；
3. **资料**：知识库五库浏览、检索、导入、来源和版本关系；
4. **历史**：完成时间轴、验收与复盘、里程碑、成就与作品。

页脚：**设置**（模型API、通知、主题、动画、备份、隐私和数据管理）。**高级模式**（统一开关，默认关闭）展开：日历与提醒、验收与复盘、AI 助手、首页总览。一键记录与 AI 可选解释并存；既有九页页面与能力保留，不删除。

首页只提供概览与高频入口，不承担所有详细操作。页面内部采用渐进展开：先显示用户当前需要理解的内容，证据、历史版本和详细计算过程按需展开。

#### 4.1.3 进度、历史与成就

进度组件必须明确标注含义：长期内容覆盖率、MEL执行率和能力验收状态使用不同组件或清楚标签。当前MEL可以使用主进度条或环形概览，任务使用分项进度，但这些进度只读展示 AI 根据用户汇报提出且经用户确认的结果，不提供手工百分比编辑；目标页使用阶段路线图和长期进度；验收页使用三档状态，不制造伪精确掌握百分比。

任务完成后，`mel_task`、`progress_event`、完成时间和相关审计事件构成事实来源。界面从这些真实事件生成近期完成记录、历史时间轴和里程碑，不建立一套与业务状态不一致的手工成就数据。

需要保存独立展示状态时增加：

- `achievement_definition`：成就名称、说明、图标、触发规则版本、展示等级及启用状态；
- `achievement_unlock`：用户、成就、触发业务事件、解锁时间和规则版本，使用唯一约束避免重复解锁；
- `showcase_entry`：用户选择展示的目标、MEL、项目、附件或学习作品及排序。

基础成就来自完成MEL、达到目标阶段、完成实践项目、提交作品或解决曾经不能完成的问题。默认不采用连续签到、断签归零、排行榜和休息惩罚。用户可关闭成就提醒、庆祝动画或整个成就入口，但历史完成记录仍可正常查看。

#### 4.1.4 状态、无障碍与性能

每个核心页面必须设计正常、空内容、首次使用、加载、离线、AI等待、可重试失败、最终失败、知识支持有限、无本地知识支持和证据冲突等状态。警告与建议同时出现，不能只依靠颜色或隐藏到详情页。

普通文字与背景对比度至少达到 4.5:1，大号文字至少达到 3:1；交互控件具备可见键盘焦点。颜色、图标和文字共同表达状态。非必要动画可以关闭或降低，动画不得阻断输入、延长关键操作或造成频繁视觉干扰。

复杂图表和装饰资源延迟加载；进度变化采用局部更新，不因刷新一项任务重建整个页面。视图只通过ViewModel或应用协调层读取状态，不直接访问Repository或数据库。

设计依据包括游戏化和动机研究中对自主性、能力感和真实进展的关注，以及WCAG 2.2关于颜色、对比度、焦点和交互动效的要求。相关参考包括游戏化理论系统综述、教育游戏化批判性综述、进度反馈研究和W3C无障碍指南。

### 4.2 应用协调层

负责接收 UI 请求，调用业务模块、知识服务、AI 网关和数据存储，并控制完整工作流程。

#### 4.2.1 架构风格：模块化单体＋端口与适配器

v1 采用单进程、单部署单元的模块化单体，不拆分微服务。进程内部借鉴 Ports and Adapters：业务核心定义需要的端口，SQLite、外部AI、文件、通知、凭据、OCR和备份作为适配器实现端口。这样既保持个人桌面应用的部署简单性，又允许在测试中替换数据库、AI和操作系统能力。

```text
Qt Quick / QML View
        ↓
ViewModel / QAbstractItemModel
        ↓
Application Use Case（命令、查询、事务、权限与确认）
        ↓
Domain Model / Domain Policy（业务规则与不变量）
        ↑
Application Ports（Repository、AI、文件、通知等接口）
        ↑
Infrastructure Adapters（SQLite、HTTP模型、受管文件、Windows通知等）
```

编译期依赖只允许向业务核心方向流动：

- Presentation依赖Application DTO和用例接口；
- Application依赖Domain及由Application/Core定义的端口；
- Infrastructure依赖并实现端口，可以依赖Domain值类型；
- Domain不得依赖Presentation、QML、QSql、QNetwork、具体模型SDK或操作系统API；
- Domain可以使用标准C++以及必要的Qt Core值类型，但不得派生 `QObject` 或持有数据库和网络对象。

不为每个简单读写动作套用复杂DDD模式。目标关系、MEL状态机、方法版本和能力验收等具有明确不变量的部分采用富领域对象或领域策略；纯展示查询和简单配置允许直接使用查询服务。该取舍避免把本地应用过度架构化。

#### 4.2.2 QML、ViewModel与应用用例边界

QML只负责布局、视觉状态、动画、输入收集和调用ViewModel公开动作。业务规则、SQL、网络请求、提示词和文件路径不得出现在QML或QML JavaScript中。

每个主要页面使用独立ViewModel，例如 `DashboardViewModel`、`GoalsViewModel`、`CurrentMelViewModel`、`ReviewViewModel`、`KnowledgeViewModel` 和 `SettingsViewModel`。ViewModel：

- 通过 `Q_PROPERTY`、信号和 `Q_INVOKABLE` 暴露页面状态与动作；
- 把Domain/Application DTO转换为适合界面显示的只读状态；
- 保存 `idle/loading/success/error/offline/knowledge_limited` 等短期页面状态；
- 不保存正式业务事实，不自行计算MEL结算、掌握状态或知识可信度；
- 列表、树和表格使用 `QAbstractListModel` / `QAbstractItemModel`，不向QML暴露Repository或SQL结果。

C++类型通过正式QML模块和类型注册提供，优先使用 `QML_ELEMENT`、明确的单例或required property注入；不以全局context property作为主要依赖注入方式。C++不反向查找和操纵QML对象。

现有 `ApplicationService` 暂时保留为兼容门面和组合入口，但不得继续膨胀为包含所有业务规则的“万能类”。新页面优先调用细分用例；旧调用逐步迁移后，`ApplicationService`只负责顶层会话、导航相关协调和兼容转发。

#### 4.2.3 应用用例与模块职责

应用层以用户可理解的完整操作为接口，而不是向UI暴露大量底层CRUD。v1核心用例至少包括：

| 模块 | 核心用例 |
|---|---|
| Profile | `InitializeProfile`、`UpdateProfileAttribute`、`ExportPersonalData`、`DeletePersonalData` |
| Goal/Route | `DefineGoal`、`GenerateRoute`、`ConfirmRoute`、`ReviseRoute`、`PauseGoal`、`ResumeGoal` |
| MEL | `GenerateMel`、`ConfirmMel`、`RecordProgress`、`CompleteMelEarly`、`SettleMel`、`PauseMel` |
| Assessment/Review | `CreateAssessment`、`SubmitAttempt`、`CompleteAssessment`、`ReviewMel`、`ScheduleRetentionCheck` |
| Knowledge | `ImportPaper`、`ImportTipLink`、`ConvertPaperToMethods`、`MergeMethods`、`RevertMethodMerge`、`SearchKnowledge` |
| Advice | `RequestAdvice`、`EvaluateAdviceTrigger`、`AcceptAdvice`、`RejectAdvice`、`SnoozeAdvice` |
| Settings/Operations | `TestAiConnection`、`UpdateReminderSettings`、`CreateBackup`、`RestoreBackup` |

每个写用例接收有版本的Command DTO，返回 `OperationResult` 或持久化 `job_id`。`OperationResult`至少包含成功状态、用户可理解的消息、稳定错误码、受影响实体UID及新版本；不得把数据库错误文本直接显示给用户。查询使用Query DTO和专用只读结果，不返回可被UI任意修改的领域实体。

#### 4.2.4 领域服务与端口

主要业务模块及边界如下：

- `GoalService`：目标生命周期、依赖和路线版本规则；
- `PlanningService`：基于容量、依赖、知识依据和用户状态生成候选路线与MEL，不直接落库；
- `MelService`：MEL状态机、进度计算、执行完成和结算不变量；
- `AssessmentService`：验收蓝图、尝试、三档结果和保持抽查；
- `KnowledgeService`：知识版本、关系、来源、冲突、方法合并与回退；
- `AdviceService`：触发、静默、频率、建议状态和用户反馈；
- `AchievementService`：根据已提交业务事件生成真实里程碑，不自行认定任务完成。

应用核心定义下列出站端口，基础设施层提供实现：

- Repository：`IProfileRepository`、`IGoalRepository`、`IRouteRepository`、`IMelRepository`、`IAssessmentRepository`、`IKnowledgeRepository`、`IAuditRepository`、`IJobRepository`；
- 外部能力：`IAiGateway`、`IKnowledgeSearchPort`、`IFileStore`、`IContentExtractor`、`INotificationPort`、`ICredentialStore`、`IBackupPort`；
- 可测试系统能力：`IClock`、`IIdGenerator`、`ITransactionManager`。

端口接口使用领域值、DTO或稳定错误类型，不泄露 `QSqlQuery`、HTTP响应、供应商JSON、Windows句柄或内部文件绝对路径。适配器负责把外部错误转换为统一错误码。

#### 4.2.5 事务、外部调用与一致性

Application Use Case是事务边界。一次用户确认导致的正式状态变化及对应审计事件必须在同一数据库事务中提交。Repository不得自行悄悄提交，也不得跨用例长期持有事务。

网络、AI、OCR和大文件处理不得包含在数据库事务中。需要外部结果的流程拆成：

```text
保存任务与输入版本快照
→ 提交事务
→ 执行外部调用
→ 验证结构、来源和业务规则
→ 重新检查目标/MEL/知识版本是否变化
→ 新事务写入结果与审计事件
```

版本已经变化且可能影响结果时，任务进入 `stale_input`，重新生成上下文或请求用户确认，不能把旧结果直接覆盖新状态。重复回调使用稳定幂等键，保证同一结果最多生效一次。

#### 4.2.6 领域事件与跨模块协作

跨模块协作采用进程内、带类型的领域事件，避免一个业务模块直接调用另一个模块的内部Repository。首批事件包括：

- `GoalConfirmed`、`RouteConfirmed`；
- `MelConfirmed`、`ProgressRecorded`、`MelExecutionCompleted`、`MelSettled`；
- `AssessmentCompleted`、`ReviewCompleted`；
- `KnowledgeVersionAdded`、`MethodMerged`、`MethodMergeReverted`；
- `AchievementUnlocked`。

同一事务中维持业务一致性的处理器同步执行并随事务一起成功或回滚；通知、索引重建、AI再分析等可延后工作写入持久化任务队列，在事务提交后执行。领域事件不是审计记录的替代品：事件负责模块协作，审计记录负责人类可追溯的变更历史。

#### 4.2.7 异步任务与线程规则

AI调用、OCR、PDF解析、向量生成、链接摄入、备份和批量导入统一表现为持久化Job，至少具有 `queued/running/succeeded/failed_retryable/failed_final/cancelled/stale_input` 状态、进度、尝试次数和稳定错误码。应用异常退出后可以恢复未完成任务。

- GUI线程只运行QML、ViewModel状态更新和短时应用协调，不运行阻塞网络、OCR、PDF解析或批量数据库循环；
- HTTP模型调用优先使用Qt异步网络API；CPU密集工作使用受控 `QThreadPool` / Qt Concurrent；需要事件循环的工作对象使用worker-object方式；
- 跨线程只使用queued signal/slot、Future/Watcher或线程安全队列返回结果，不从工作线程直接修改ViewModel；
- `QObject`遵守线程亲和性，父子对象不得跨线程移动；
- 每个数据库工作线程使用自己的具名SQLite连接，不跨线程共享 `QSqlDatabase` / `QSqlQuery`；
- 取消采用协作式取消；无法立即取消的外部调用标记取消请求，结果返回后不再写入正式状态。

#### 4.2.8 组合根与代码组织

依赖只在应用启动的Composition Root中组装。构造函数显式接收所需接口，不在业务代码中通过全局单例或Service Locator临时寻找依赖。`DatabaseManager`可以继续管理连接创建和迁移，但领域服务不得直接调用其单例。

建议逐步形成以下CMake目标或等价的强边界：

```text
personos_domain          # 领域实体、值对象、策略、事件；无QML/SQL/网络
personos_application     # 用例、DTO、端口、事务协调、Job编排
personos_infrastructure  # SQLite、AI、文件、通知、凭据、OCR、备份适配器
personos_presentation    # ViewModel、QAbstractItemModel、QML模块和设计系统
personos_app             # Composition Root与可执行程序
```

CMake依赖检查应阻止Domain链接Presentation或Infrastructure。测试使用内存Repository、固定时钟、固定ID生成器和模拟AI端口，不需要启动QML或真实网络即可验证业务规则。

#### 4.2.9 参考依据

- Qt官方QML/C++集成文档建议把UI放在QML、应用逻辑和动态数据放在C++，避免C++反向操纵QML对象，并建议避免以context property作为主要集成方式；
- Qt Model/View明确将数据模型与展示分离，动态列表和树采用 `QAbstractItemModel` 系列接口；
- Ports and Adapters原始方案强调让应用在没有UI或数据库时仍可运行和测试；
- 依赖倒置与DDD分层资料强调领域规则不依赖持久化与UI，应用层负责协调而不拥有领域规则；
- Qt线程文档要求遵守 `QObject` 线程亲和性，并使用queued connection、Future/Watcher等机制避免阻塞GUI事件循环。

参考：[Qt QML/C++ Integration](https://doc.qt.io/qt-6/qtqml-cppintegration-overview.html)、[Qt Quick Best Practices](https://doc.qt.io/qt-6/qtquick-bestpractices.html)、[Qt Model/View](https://doc.qt.io/qt-6/model-view-programming.html)、[Qt Threads and QObjects](https://doc.qt.io/qt-6/threads-qobject.html)、[Hexagonal Architecture原文](https://alistair.cockburn.us/hexagonal-architecture)、[Microsoft DDD分层说明](https://learn.microsoft.com/en-us/dotnet/architecture/microservices/microservice-ddd-cqrs-patterns/ddd-oriented-microservice)、[Domain Events](https://learn.microsoft.com/en-us/dotnet/architecture/microservices/microservice-ddd-cqrs-patterns/domain-events-design-implementation)。

### 4.3 业务逻辑层

业务逻辑层承载 R1、R2、R3、R5 和 R6。关键协议必须由程序执行，不能只写在提示词里交给 AI 自觉遵守。

#### 4.3.1 目标、路线与 MEL 关系

- 大目标通过父子关系拆分为子目标，子目标继续使用同一通用目标实体，不为具体学科建立专用目标表；
- 每次目标拆分保存拆分依据，包括完成标准、依赖关系、用户基础、现实资源、知识来源和 AI 推断；
- 每个目标可以有多个路线版本，但同一时间只有一个当前路线版本；旧路线永久保留；
- 路线由阶段节点和依赖边组成，允许顺序、并行和条件分支，不限定为单一线性列表；
- MEL 是一个周期容器，通过 MEL 任务关联一个或多个目标、子目标和路线阶段；同一 MEL 可以组合多个目标的任务；
- MEL 结果更新状态库并成为路线调整依据，但不得原地覆盖目标和路线历史。

目标拆分必须经过知识服务校准。AI 需要为每个子目标返回 `rationale`、`source_refs`、`dependency_refs` 和 `expected_outcome`；程序验证这些依据能够关联到用户目标、状态、协议或知识库内容。缺乏依据的子目标不得直接进入已确认路线。

#### 4.3.2 人性化负荷与逐任务方法建议

MEL 规划使用“可持续容量”而不是理论最大可用时间。容量计算应考虑用户上报及历史中可观察到的精力、疲劳、兴趣波动、启动困难、拖延、现实事务、近期负荷、休息和娱乐需求，并保留缓冲。偶尔不想执行或选择休息属于正常状态，不得被系统直接解释为道德或自律问题。

每个 MEL 任务可以关联零个或多个方法。计划展示顺序为：先显示本轮目标、任务、工作量、时间和完成标准，再在末尾显示“逐任务方法建议”。每条建议至少包含任务 ID、方法 ID 与版本、匹配理由、适用范围、已知无效范围、风险、证据充分程度和来源。方法建议不得自动创建额外任务；没有足够依据时明确标记无可靠推荐。

#### 4.3.3 基于证据的计划生成与负荷校准

统一流程为：明确用户目标与完成标准 → 检索适用论文、方案、方法和用户状态 → 有依据地拆分子目标与依赖 → 预留生活、休息、娱乐和缓冲 → 参考相似任务历史估计耗时区间 → 按优先级、截止时间、依赖、切换成本和个人偏好组合 MEL 任务 → 在计划末尾附逐任务方法建议 → 用户确认 → 执行、验收和复盘 → 校准下一周期。

计划服务分别处理两类边界：

- **负荷上界**：综合时间容量、任务难度、新内容量、已有基础和近期自评负担判断，不以固定小时数代替认知负荷；过载时提出减量、分阶段或调整方法的建议。
- **持续停滞预警**：根据用户认可的目标、可调整的观察周期、成果和执行记录识别持续偏离；正常休息、主动暂停、提前完成后的空闲不计为停滞，缺失记录先请求补充。预警后了解原因，再建议调整，不自动加压或追加任务。

边界及估时参数记录适用条件、知识来源、个人历史依据、版本和调整理由。文献未提供具体数值时，明确标记为待验证的产品参数；样本不足时显示不确定性，使用可修改的初始估计。分配比例、时长、缓冲和预警周期均不得在公共核心中写死。

基础可视化分别展示预计与实际耗时、阶段成果、延迟验收表现、自评负担及休息安排，显示缺失数据，区分用户报告、程序观察与 AI 推断。不同难度任务不简单按完成数量比较；自定义指标须说明计算口径，不宣称为经过验证的科学量表。

论文库和方法库提供安排依据，AI 结合个人历史提出方案，程序负责记录、规则检查、计算与展示，用户确认正式计划。休息可安排在执行期间，提前完成后仍按既定规则自由支配剩余时间。每项任务的方法建议应包含具体启动方式和遇到困难时的调整选项，适用时采用提取练习、间隔练习或示范后练习，不强制所有任务使用相同方法。

上述机制属于基于研究的产品设计推论，不是文献已经验证的完整 Person OS 算法。设计参考：

- [认知负荷实践指南](https://education.nsw.gov.au/about-us/education-data-and-research/cese/publications/practical-guides-for-educators/cognitive-load-theory-in-practice.html)：根据基础与复杂度调整任务。
- [规划谬误研究](https://web.mit.edu/curhan/www/docs/Articles/biases/67_J_Personality_and_Social_Psychology_366%2C_1994.pdf)：参考相似任务历史校准估时。
- [学习技术综述](https://www.psychologicalscience.org/journals/pspi/1529100612453266/)与[实施意图元分析](https://doi.org/10.1016/S0065-2601%2806%2938002-1)：选择学习方法并明确行动情境。
- [进度监测元分析](https://pubmed.ncbi.nlm.nih.gov/26479070/)与[拖延和情绪调节研究](https://pubmed.ncbi.nlm.nih.gov/33250800/)：跟踪进展并考察停滞原因，不据此推出统一预警阈值。
- [短休息元分析](https://pubmed.ncbi.nlm.nih.gov/36044424/)：支持恢复与减轻疲劳，不保证任意固定休息节奏提高表现。

#### 4.3.3.1 基本状态、拓展状态与动态校准

状态模型采用两层语义：基本状态描述目标与执行事实，拓展状态描述影响计划可行性和用户体验的个人与情境因素。两层都使用追加状态事件形成历史，由查询服务生成特定时点的状态快照。

基本状态包括目标与完成标准、阶段与路线、起点和前置、内容地图、长期覆盖进度、MEL执行进度、任务与阻塞、能力表现、尚未检测状态及版本依据。内容覆盖、任务执行和能力掌握分别建模。

拓展状态使用稳定类别 ID，并允许每类继续扩展字段：

1. `energy_cognition`：精力、疲劳、注意力和认知负担；
2. `emotion_stress`：情绪、压力、挫败及其行动影响；
3. `motivation_autonomy`：意愿、兴趣、目标认同、自主性、信心和成就感；
4. `physical_recovery`：身体限制、睡眠感受、饮食、运动和恢复；
5. `environment_resources`：时间、场所、设备、资料、经济、干扰和无障碍条件；
6. `relationships_responsibilities`：支持、人际、工作、学业、家庭、照护和生活变化；
7. `behavior_methods`：习惯、数字行为、方法试用、效果和负担；
8. `life_system_experience`：生活平衡、计划合理性、提醒负担和产品体验；
9. `domain_specific`：由领域清单定义的专用状态；
10. `leisure_recovery_need`：休闲娱乐需求、偏好、自由时间和恢复效果。

状态来源至少区分 `user_explicit`、`review_questionnaire`、`conversation_candidate`、`local_observation` 和 `ai_inference`。聊天提取由用户设置控制，先生成候选记录；敏感状态实施最小保留、可查看、可更正和可删除。原始聊天与结构化状态分离，不以保存完整对话作为状态建模前提。

状态记录至少携带 `observed_at`、描述时间范围、来源、关联目标或领域、敏感级别、当前有效性和被修正关系。默认在每轮约三天 MEL 复盘进行全面核对，周期内事件实时追加。查询时根据状态性质、年龄和明确有效期生成 `current`、`last_known`、`stale` 或 `unknown` 语义；未回答不生成“无变化”，用户明确确认后才刷新状态时间。

计划生成先建立基本状态视图，再用拓展状态产生候选修正。状态变化经过影响评估后可以选择保存而不调整、改变建议呈现、生成轻量调整候选或建议重新规划；只有用户确认才能修改正式 MEL。高疲劳、高压力或身体限制可以提高减量、换序、延期和暂停建议优先级，但公共核心不写死跨用户通用分数阈值。

个人校准记录计划生成时的任务量、权重、预计时间、目标结果和依据，并与实际执行完成度、目标达成等级、能力验收、实际时间、主观负荷、方法效果及用户评价比较。校准结果只更新个人状态和用户—方法适配权重，不自动修改论文库或通用方法。具体阈值通过论文和方法依据、代表性测试、个人历史与用户反馈逐步确定。

该设计参考生态瞬时评估和即时自适应干预中的主动评估、时间变化状态、决策点、调整变量、干预选项与决策规则思想。产品必须允许“保持当前计划”和“不发送建议”，并记录建议是否被采用及后续效果，避免频繁干预造成负担或习惯化。

#### 4.3.4 进度事件、学习内容与执行完成

MEL 执行采用“原始汇报本地追加 → AI 解释候选 → 用户逐项确认/纠正 → 程序确定性投影”的命令链。用户可以在周期内任意时刻提交自然语言汇报及实际耗时、章节或主题、内容说明、困难、感受、附件和时间，但不直接提交或编辑任务完成比例。更新频率由用户决定，系统可以按提醒设置提示，但不强制每天上报。原始汇报在任何外部 AI 调用之前写入本地追加式事实；离线或分析失败保留原文，后续按汇报 uid 重试，不要求用户重打。

应用层把原始汇报、当前 MEL/任务修订、任务完成准则、内容地图和必要知识上下文交给 AI，得到结构化 `progress_interpretation_v1`。候选包含观察、涉及的准则及 `met/not_met/unknown` 解释、可空实际耗时、证据摘录、判断点、下一步和依据，并保存原始汇报 uid 与生成时的 MEL/任务修订号。AI 不输出正式任务百分比、MEL 总进度或执行完成结论；未提及任务不产生更新。界面展示更新前后对比、未知项与 `judgement_calls`，提供逐项采用、“告诉 AI 如何修改”和“放弃本次更新”；主流程不得提供手工百分比、手工任务状态或逐任务更新表单。同一 MEL 同时最多一个 Pending 候选，新候选取代旧 Pending 候选但保留审计。

确认命令在同一事务内重新校验用户归属、MEL 可执行状态、候选 Pending 状态和基础修订号，然后只处理用户选中的解释，追加 `progress_event`、更新任务投影/MEL 进度/内容节点、标记决策 accepted 并写审计。候选过期、重复确认或引用非本 MEL 任务/准则时拒绝写入。程序根据已确认准则确定性判断是否全部完成，用户确认后才转移 MEL 状态。

照片属于进度证据和学习内容输入，不属于论文库的主要知识输入。内容处理服务对书页、目录、笔记或学习成果进行 OCR 或多模态识别，生成待确认的章节、主题和摘要；用户确认或更正后，才创建正式进度事件并更新状态库。原图、提取文本、用户更正和处理版本分别保存或关联，附件保留策略由用户设置。

每个 MEL 任务保存结构化完成准则、计划权重和当前已确认完成比例。AI 只解释准则是否 `met/not_met/unknown`；用户确认后，程序按已满足准则计算任务完成比例，`unknown` 保持未确认且不得伪造数值。任务进度是只读投影，不是 AI 或用户的直接输入字段。`planned_effort_min>0` 时以计划分钟作为任务权重；全部为 0 时显式采用等权回退。MEL 总进度根据已确认的任务权重计算：

```text
MEL 总进度 = Σ（任务权重 × 任务完成比例）
```

任务权重在 MEL 确认时确定；执行中调整权重必须保留修改记录，不能用调整权重掩盖未完成任务。全部正式任务达到 100% 时，状态变为 `execution_completed`，系统可以提示用户立即结算。`execution_completed`、`settled` 和能力验收状态分别保存，因此任务全部完成不自动产生“已经掌握”的结论。

自由学习分享使用 `learning_journal_entry` 保存，可包含文字、照片、主题、感受和用户选择的关联目标。默认不计入正式 MEL 进度；用户确认关联某项任务且符合该任务完成标准时，才可以形成进度事件。系统可以回应和整理分享内容，但不能因此自动追加任务。

Qt 界面应提供 MEL 总进度条、明确百分比、分任务进度、原始汇报保存/分析状态、最近更新和已学习主题列表，但全部为只读展示。执行阶段主要输入是“保存并分析汇报”；AI 不可用时显示“已保存，待分析”和重试入口，返回后显示前后对比、证据、未知项、判断点与逐项确认区。达到阶段节点或 100% 时提供适度的正向反馈，使用户能够感知进展；界面不得用进度条暗示能力已经通过验收，也不得因一段时间未更新而展示羞辱性反馈。

#### 4.3.5 长期内容地图与双层进度

长期目标进度和 MEL 进度使用不同的数据对象：

- `goal_progress_snapshot` 保存某一大目标、路线或主要学习资源在某个时间点的内容覆盖进度、计算口径和来源版本；
- `mel_progress_snapshot` 保存当前 MEL 的执行进度，由其任务权重和任务完成比例汇总；
- `content_node` 保存书籍、课程或路线的章、节、主题等层级节点；
- `task_content_link` 关联 MEL 任务与其计划覆盖的内容节点；
- `content_progress_event` 保存用户对内容节点的未开始、进行中、已覆盖等状态更新。

用户提交目录照片、目录文本或结构化文件后，内容处理服务提取层级并生成待确认的内容树。确认后的内容树带有版本；目录修正或更换教材时生成新版本并保留已有进度映射。未经确认的 OCR 结果不得直接改变长期进度。

长期内容覆盖率按内容节点权重汇总：

```text
长期内容覆盖率 = Σ（已覆盖节点权重）÷ Σ（纳入当前口径的全部节点权重）
```

默认情况下，同一层级的章节等权，因此十章完成一章可以显示 10%。当章节规模明显不同或目标还包含项目、练习等其他里程碑时，系统可以提出不同权重，用户确认后生效。进度页面必须显示当前口径，例如“按十个章节等权计算”，避免产生虚假的精确感。

长期覆盖率、MEL 执行率和能力验收结果是三类独立状态。内容节点标记为已覆盖后，可成为复习、随机抽查和验收的候选范围；AI 默认只从确认学过的节点提问。诊断前置知识或迁移能力需要超出范围时，响应中必须标记目的和范围来源。

Qt UI 分为两个主要入口：目标与路线页面展示当前大目标、内容地图、长期覆盖率和阶段位置；当前 MEL 页面展示本轮结果、当前任务、只读进度、Deadline、最近确认的进度事件和“向 AI 汇报进展”入口。方法与详细任务信息渐进展开，手工进度编辑退出主流程。两个页面可以互相跳转，但不得用同一个未标注的百分比同时表示长期目标和短期执行。

#### 4.3.6 当前内容验收与历史保持抽查

进度更新、当前内容验收和历史内容抽查是三个独立事件：

```text
进度更新 → 记录刚学内容，不立即检测
MEL 复盘或验收 → 检测本轮新学习内容
保持调度到期 → 从以前学过的内容中抽查
```

当本轮内容完成初次 MEL 验收后，系统可以为重要内容节点建立 `retention_item`。保持调度服务保存 `review_schedule`，至少包括内容节点、上次学习时间、上次检测时间、历史表现、重要程度、当前到期状态、调度方法 ID 与版本、知识来源和下一建议时间。每次抽查形成 `review_attempt`，保存题目范围、结果、错误类型和用户反馈。

调度策略从论文库和方法库检索适用知识，由 AI 结合用户状态提出抽查范围、形式和下一时间，程序负责执行频率上限、允许时段、提醒设置、状态一致性和可靠触发。策略可以参考间隔学习和遗忘相关方法，但不得把单一公式或固定间隔写死为普遍规律。

历史抽查候选至少按距上次接触时间、内容重要性、以往作答、错误模式、目标相关性和预计遗忘风险排序，再结合当前 MEL 负荷、疲劳、休息安排和用户设置抽样。所谓“突击”只表示具体内容不完全预告，不表示系统可以在不合适时段频繁打扰用户。

抽查提醒允许立即开始、稍后提醒、推迟和关闭非关键抽查。未响应或推迟只记录为未检测，不能直接记录为遗忘或失败。抽查失败时，AI可以提出复习建议或下一次抽查安排；任何新增正式任务仍须用户确认。

本轮验收和历史抽查可以在 MEL 复盘界面统一呈现，但数据分别保存。当前 MEL 验收结果影响本轮复盘，历史抽查更新内容保持状态；两者都不得反向改变 MEL 执行百分比。

#### 4.3.7 三档验收状态与简明反馈

验收结果按内容节点或技能保存 `assessment_item_result`，不计算伪精确的掌握百分比。公共核心只定义三种结果：

- `independent`：无需提示即可较流利、较独立地完成；
- `with_prompt`：初次卡住或遗忘，经过少量提示后能够完成；
- `not_recalled`：经过合理提示后仍不能完成。

“完成”根据检测类型解释为回忆、解释、解题、迁移或实际操作，因此三档结构可以复用于不同学科。具体什么表现算合理提示、流利或完成，由验收蓝图和相应领域规则决定，并保存判断依据。

用户界面以列表展示主题名称、三档状态、最近检测时间和一句必要说明。默认隐藏逐题分析、详细评分和提示轨迹；用户查看详情或提出异议时再展开原题、原始回答、提示过程、AI 判断和来源。状态仅代表该次检测，不覆盖历史结果。

`with_prompt` 和 `not_recalled` 可提高该内容在保持调度中的优先级，并形成复习建议。状态变化通过新的检测记录表达，不修改历史记录、长期内容覆盖率或 MEL 执行率，新增正式复习任务仍需用户确认。

### 4.4 外部 AI 网关


统一封装模型调用，负责：

- 组装当前问题、个人状态、知识检索结果和适用协议；
- 根据任务所需能力选择用户启用的模型连接；
- 请求结构化输出；
- 验证返回数据格式；
- 记录模型、参数、知识来源和调用结果；
- 处理超时、失败、重试和降级；
- 为以后替换或增加模型保留统一接口。

#### 4.4.1 模型连接配置与凭据

外部 AI 网关通过 `AiProviderAdapter` 使用模型，不直接依赖 DeepSeek 或其他服务商。v1 至少提供 DeepSeek 预设和通用兼容接口适配器；服务商协议不兼容时，通过新增适配器扩展。

一个 `ai_connection_profile` 保存：

- 用户自定义连接名称；
- 适配器或协议类型；
- API 基础地址；
- 模型标识；
- 已检测或用户确认的能力，例如文本、结构化输出、图片理解、向量生成和语音转写；
- 可选的组织、项目或账户标识，以及适配器定义的非敏感参数；
- 超时、启用状态、默认用途、最近测试时间和测试结果；
- 指向安全凭据库的 `credential_ref`，不保存 API Key 本文。

设置页面提供新增、编辑、测试、启用、设为默认和删除配置。多数 API 采用 API Key 鉴权，因此公共界面不要求普通用户名和密码；某适配器需要额外身份字段时，由适配器声明并动态显示。用户修改地址、模型或凭据后，连接状态变为待测试，测试通过后才能用于正式业务。

连接测试发送不包含用户档案、状态和知识库内容的最小请求，分别检查网络、认证、模型存在性、响应格式和所需能力。测试结果只保存错误类别、时间和脱敏信息，不保存完整密钥或认证头。测试请求可能产生的少量 API 消耗应在界面中说明。

密钥通过 `CredentialStore` 接口保存。v1 的 Windows 实现使用 Windows 系统凭据存储；未来 macOS 使用钥匙串适配器，Linux 使用系统密钥服务适配器。SQLite 只保存 `credential_ref` 和非敏感连接元数据，日志和错误信息必须对地址中的敏感查询参数及认证内容脱敏。

`AiRequestRouter` 根据任务能力和用户选择路由请求。例如规划与复盘可以使用默认文本模型，照片理解使用支持图片的模型，向量生成使用嵌入模型。没有满足能力要求的已测试连接时，系统明确提示配置，不得把请求发送给不兼容模型或静默更换服务商。

#### 4.4.2 知识库校准与检索上下文

每次外部 AI 调用都必须先经过知识库校准，但不得把整个知识库加载到提示词中。

```text
用户请求或系统触发
→ 读取适用协议
→ 读取最小必要状态
→ 检索相关知识，或记录“未找到相关知识”
→ 组装最小检索上下文
→ 调用 AI
→ 保存本次使用的状态、知识和协议版本
```

检索上下文分为三层：

- 基础校准：适用协议、当前请求、最小必要状态和检索结果；每次调用必需；
- 业务检索：相关方法、方案、贴士、当前 MEL 和历史复盘；按请求需要加入；
- 深度证据：相关论文片段、证据冲突和适用限制；用于重要计划、复盘、能力验收、高影响建议或需要核验的场景。

创建 MEL 时，系统应保存本轮所用的方案、方法、论文和贴士，形成可追溯的 MEL 知识上下文。执行期的普通交互可以复用该上下文；复盘、重新规划、能力验收和用户主动寻求建议时应进行新的相关检索。检索不到相关知识时，AI 必须明确标记为 AI 推断，不得暗示知识库已经支持该结论。

#### 4.4.3 知识不足时的透明降级

AI 网关在每次需要知识支持的调用前生成 `knowledge_support_status`：

- `sufficient`：检索结果能够较完整地支持当前问题，按正常知识校准流程生成；
- `limited`：只有少量、局部或适用性不足的知识，允许 AI 结合现有知识与自身判断生成，但输出必须显示“知识库支持有限”；
- `none`：未检索到相关知识，允许外部 AI 独立生成，但输出必须显示“未获得本地知识库支持，本回答主要由外部 AI 生成”。

支持程度不能由检索条数、最高向量相似度或生成模型的自报置信度单独决定。判定器按以下步骤运行：

1. 把用户问题拆成形成可用答案所必需的关键子问题；
2. 对每条候选知识评估其相关性、来源可信度以及对当前用户、目标和情境的适用性；
3. 计算关键子问题的实质覆盖情况，表面词义相似但不能支持回答的内容不计入覆盖；
4. 检查不同证据是否存在会改变结论的重要冲突；
5. 综合规则检查与独立的 AI 评估，输出支持状态、判断理由和冲突标志。

建议为判定结果保存 `support_status`、`coverage_summary`、`relevance_summary`、`applicability_summary`、`source_quality_summary`、`has_material_conflict`、`reasoning_summary` 和所用知识 ID。`has_material_conflict` 独立于支持状态：资料可能很多且覆盖充分，但仍然存在重要冲突，此时界面必须同时显示冲突警示。

第一版使用可解释规则和 AI 评估组合，不设置一个适用于全部领域的固定相似度阈值。知识库具备实际数据后，建立由人工确认的代表性问题集，分别包含充足、部分、无关、缺失和冲突情形；依据实际误判结果校准不同领域与风险等级的阈值。健康、安全等高影响领域采用更严格的覆盖和来源要求。

`limited` 和 `none` 都属于正常且可追溯的降级状态，不作为调用故障。知识检索服务应把检索条件、命中知识 ID、支持状态和判断理由交给 AI 网关；AI 输出应把知识库直接支持的内容与 AI 补充判断分开。调用记录保存支持状态、知识引用、模型、协议版本和用户是否确认，不得生成虚假引用或把 AI 常识标记为本地证据。

透明降级只跳过不存在的知识内容，不跳过系统协议、最小必要用户状态、现实约束、输出结构验证、风险控制和重要操作确认。对于健康、安全等高影响事项，支持状态为 `limited` 或 `none` 时应降低结论强度并显示更强警示；如果无法安全回答，可以只说明缺口并建议补充可靠资料或寻求专业帮助。

界面中的警示应与建议同时显示，而不是隐藏在详情页。用户可以查看“为什么知识不足”和“本次使用了哪些知识”，并可据此向论文库、方案库、方法库或贴士库补充内容，但补充不是获得本次回答的强制条件。

#### 4.4.4 双通道响应与验证

凡是只进行普通对话且不改变系统数据的请求，可以只返回自然语言。凡是需要保存知识、创建或调整目标与 MEL、记录复盘、生成验收、改变状态或触发其他业务操作的请求，AI 必须返回同一个响应包中的两部分：

- **用户说明**：供用户阅读的结论、理由、风险、不确定性和需要确认的事项；
- **结构化结果**：供程序验证和执行的数据，包括响应类型、结构版本、业务字段、知识来源 ID、状态依据、风险、警告和建议操作。

不同业务操作使用独立、带版本号的响应结构，不使用一个包含大量可选字段的万能 JSON。外部模型适配器负责把供应商返回内容转换为内部统一响应包，业务模块不得直接解析某一模型的专用格式。

结构化结果按以下顺序验证：

1. 能否解析，响应类型和结构版本是否受支持；
2. 必填字段、数据类型、枚举值和数量范围是否正确；
3. 引用的知识、用户状态、目标和 MEL 是否真实存在且版本匹配；
4. 是否满足系统协议、业务不变量、权限和用户确认规则；
5. 用户说明与结构化结果是否表达一致。

首次验证失败时，AI 网关可以携带明确错误信息要求模型修正，重试次数必须有上限。最终仍失败时，本次响应整体判定为失败：不写入正式业务表、不触发状态变化，只保存请求 ID、模型、响应结构版本、错误类型、时间、重试次数及必要的脱敏诊断信息，并向用户提供可理解的失败说明。原始响应如包含个人状态或其他敏感内容，不得无条件写入普通日志。

结构验证通过只表示格式和基本规则正确，不代表用户已经同意重要计划或调整。需要用户确认的业务操作仍须经过确认后，才能由应用协调层写入数据库。

#### 4.4.5 AI 不可用时的待处理队列

外部 AI 请求由持久化任务记录承载。任务至少保存请求 ID、业务类型、关联目标或 MEL、输入数据版本、知识上下文版本、响应结构版本、创建时间、当前状态、尝试次数和最近错误。任务状态至少包括：`pending`、`running`、`succeeded`、`failed_retryable`、`failed_final` 和 `cancelled`。

网络中断、超时、服务限流或模型暂时不可用时，任务进入可重试状态。系统可以按有限次数和退避间隔自动重试，也允许用户手动重试或取消；同一请求使用稳定的幂等标识，避免恢复后重复写入同一个业务结果。

AI 不可用期间，以下本地能力继续工作：已有知识和计划查看、执行事件记录、进度更新、提前完成、本地提醒、到期检测以及由确定性规则完成的 MEL 状态结算。需要 AI 的规划、复盘分析、能力验收、建议和知识提炼只标记为等待处理，不伪造结果，也不显示为已完成。

待处理任务恢复执行前，应检查它引用的目标、MEL、用户状态、知识和协议版本是否已经变化。若变化可能影响结果，则使用最新必要上下文重新组装请求，或提示用户确认是否继续原请求；不得把基于过期状态的结果直接写入系统。

### 4.5 知识与检索服务

负责管理和检索五个业务库：

- 论文库：论文、系统综述和权威指南；
- 方案库：现实路径、专家方案和案例；
- 状态库：用户基础信息、动态状态、目标、MEL 与历史；
- 方法库：由论文、专家或用户实践转化出的可执行方法；
- 贴士库：来自外部内容的待评估或已确认小贴士。

系统运行协议和验收资源属于支撑资料，由知识服务管理，但不计入五层业务库。

知识库是一级核心模块，不是普通附件目录。R1 路线规划、R2 子问题检测、R3 MEL 与能力验收、R5 主动建议、R6 决策和贴士处理，都必须通过统一接口读取适用的知识、协议和状态。

知识检索采用结构化筛选、全文检索、向量检索和 AI 重排组合的混合方案。业务模块通过统一检索接口访问，不得直接依赖某一种向量数据库、文件格式、嵌入模型或模型供应商。

#### 4.5.1 文献到方法的转化服务

知识模块应提供独立的文献转化工作流：

```text
论文原文与元数据
→ 分类与标签
→ 论文主张和证据片段
→ 方法提取结果生成
→ 最低可信度、可追溯性及适用性检查
→ 达标方法直接入库
→ 方法与证据关系
```

转化服务先生成方法提取结果，再执行统一的最低可信度与可追溯性判定。达到标准的结果即成为候选方法并直接写入方法库，不需要用户逐条批准；未达标准的结果只保留为处理记录或证据说明，不进入方法库。方法和论文之间采用多对多关系，并保留证据片段、推断说明、可信度、处理状态和版本。论文内容或状态发生重要变化时，系统通过关系找到受影响的方法并标记为待复核，但不静默覆盖或自动删除。

入库前应由 AI 进行方法相似度检测。目标、核心步骤、适用条件和预期结果均高度相似的方法自动合并为一个方法实体；每篇来源论文分别建立一条 `paper_method_evidence` 关系，保存关系类型、证据片段、推断说明和可信度。因此同一个方法可以同时显示由论文 A 与论文 B 独立推导或支持。合并方法的分类标签取相关标签的并集，但来源论文不得仅以标签表示，以免丢失证据出处。若方法只是部分相似或适用条件不同，则保留独立方法并建立 `related_to` 或 `conditional_variant` 关系。

自动合并采用可逆的非破坏性操作：合并前的方法记录不得物理删除，而应标记为已合并并指向新的主方法；合并事件保存来源方法 ID、目标方法 ID、相似性判断依据、AI 模型与处理版本、时间和结果。用户撤销时，系统恢复原方法状态及各自的标签和证据关系，不得要求重新处理原论文。

新论文对现有方法形成补充时，AI 自动建立新的 `method_version`，不得原地覆盖当前版本；若核心原理、步骤或适用范围发生实质变化，则建立新的 `method`，并通过 `evolves_from` 关系关联旧方法。新增步骤、条件、限制和解释以字段级来源关系关联到论文及证据片段；版本记录保存变更摘要、生成依据、AI 模型与处理版本和创建时间。默认使用最新有效版本，用户可以比较差异、回退到任一历史版本或撤销本次补充。

方法库采用追加式历史模型：任何已经入库的 `method`、`method_version` 和关键证据关系均禁止物理删除或原地覆盖。停用、归档、合并、撤销和停止推荐通过状态或新事件表达，旧记录仍可查询和追溯。数据库外键和服务接口均不得提供级联删除方法历史的能力。

方法实体和版本必须保存适用范围、已知无效范围、不确定范围、风险等级、证据充分程度及对应来源。推荐服务输出方法时必须一并显示这些信息。证据不足或存在风险时显示警告状态；高风险状态默认从自动推荐候选中排除，但方法本身仍永久保留。

知识关系应至少区分：`supports`（支持）、`limits`（限制）、`strict_conflict`（同条件下主张不能同时成立）、`conditional_variant`（适用条件不同）、`alternative_to`（同一目标的可替代做法）和 `cannot_run_together`（执行时不能同时采用）。`alternative_to` 和 `cannot_run_together` 不得被自动当作证据冲突。多个可替代方法可以同时入库，由建议服务结合用户状态提供试用选项；试用结果写入状态库的用户—方法适配记录。

初始知识库采用开发者预构建方式：开发者通过批处理工具导入预置论文，生成方法提取结果并执行统一的入库判定，然后生成带版本和完整性校验的初始知识库包。开发者可以抽查、纠正和停用结果，但不需要逐条批准。普通用户首次启动时只导入该知识库包并建立本地检索索引，不重复调用 AI 转换全部预置论文。

知识库包更新时，应区分开发者提供的基础内容和用户本地新增、修改或停用的内容，不得用新版基础包静默覆盖用户数据。

#### 4.5.2 五库概念数据模型

五个库是五个逻辑业务模块，不建立五个互相隔离的数据库文件。v1 使用同一个 SQLite 数据库保存结构化数据，由独立服务和 Repository 控制访问；PDF 原文继续保存在受管文件仓库。

```mermaid
flowchart LR
    PAPER[论文库]
    PLAN[方案库]
    STATE[状态库]
    METHOD[方法库]
    TIP[贴士库]

    PAPER -->|支持/限制/反对| METHOD
    PAPER -->|支持/修正| PLAN
    TIP -->|审核后转化| METHOD
    PLAN -->|提供路径模板| STATE
    METHOD -->|提供执行方法| STATE
    STATE -->|实际效果反馈| METHOD
    STATE -->|适用性反馈| PLAN
```

##### 公共结构

论文、方案、方法和贴士共享少量公共属性，但各自保留专用结构，不使用一张包含大量空字段的万能表。

公共属性至少包括：

- 全局唯一 ID；
- 名称或标题；
- 内容类型；
- 简介；
- 来源和创建者；
- 当前状态；
- 版本；
- 创建和更新时间；
- 审核状态；
- 可追溯的导入或生成记录。

##### 分类树与标签

大方向和小方向使用统一的分类节点保存。小方向通过父节点指向所属大方向，形成树状关系。论文、方案、方法和贴士均可关联一个或多个分类节点，其中可以指定主要方向。

分类节点作为数据库数据维护，不写死在 C++ 代码中。名称调整、增加方向或增加层级时，不要求修改公共业务代码。

##### 论文库结构

论文库至少包含：

- 论文元数据：标题、作者、年份、DOI、来源和链接；
- PDF 文件记录：内部文件 ID、内容指纹、版本和受管路径；
- 提取文本及分段；
- 论文主张和对应原文片段；
- 研究对象、主要结论、适用条件、限制和证据评价；
- 大方向、小方向及其他标签；
- 与其他论文、方法和方案的关系；
- 导入、解析、分类、审核和转方法的处理状态。

##### 方案库结构

方案不能只保存成一段长文本，应拆分为：

- 方案基本信息、来源、适用人群、目标和有效时间；
- 前提条件和现实限制；
- 路径阶段；
- 阶段之间的先后、依赖和可并行关系；
- 就业、考试、兴趣或其他条件分支；
- 风险、常见失败模式和退出条件；
- 关联论文、方法、案例和状态条件；
- 版本、审核状态和过期检查时间。

##### 状态库结构

状态库使用业务专用数据结构保存：

- 用户基础档案和长期限制；
- 目标、阶段目标和路线选择；
- MEL、任务、Deadline 和完成标准；
- 执行事件、实际耗时和进度；
- 状态快照；
- 能力验收和复盘；
- AI 推断、用户更正和确认记录；
- 方法、方案和贴士的实际使用效果。

状态库同时维护基本状态与十类拓展状态。状态事件保存来源、时间范围、有效性、敏感级别、关联目标或领域和修正关系；状态快照只作为可重新生成的时点汇总，不覆盖原始事件。复盘问卷的题目版本、回答、跳过和“无明显变化”确认分别保存，避免把缺失值解释为正常状态。

原始事实、用户自述和 AI 推断必须分别标识，不得写入同一个无来源字段。

##### 方法库结构

方法库至少包含：

- 方法目标；
- 适用人群、目标和情境；
- 前置条件；
- 可执行步骤；
- 预计成本和使用频率；
- 风险、限制和不适用条件；
- 支持、限制或反对该方法的论文和证据片段；
- 专家来源或用户实践来源；
- 用户使用记录和效果；
- 候选、已审核、待复核、停用等状态及版本。

##### 贴士库结构

贴士库至少包含：

- 原始链接、文字、作者或发布者；
- AI 提炼的核心主张和建议做法；
- 可能适用的情境；
- 可信度、风险和不确定性；
- 与论文、方法和方案的一致或冲突关系；
- 用户是否采用及实际效果；
- 收藏、待审核、可选使用、已转方法、停用等状态。

##### 关系、版本与检索

- 论文与方法、论文与方案、方法与方案均允许多对多关系；
- 每条关系保存关系类型，例如支持、限制、反对、补充、来源或适用于；
- 正式内容不得被新内容直接覆盖，修改产生新版本并保留历史；
- 所有导入、AI 提取、自动判定、人工修正和状态变更写入审计记录；
- 向量属于可重建的检索索引，按知识条目或文本片段关联，不作为唯一原始数据；
- 向量记录使用的模型和版本，模型更换后可以重新生成；
- 批量论文处理使用任务队列保存进度、失败原因和重试状态，支持中断后继续。

##### v1 逻辑表蓝图

表名表示职责边界，最终列类型、索引名称和迁移顺序在物理数据库设计时确定。

**共享知识骨架：**

- `knowledge_item`：知识对象身份、类型、生命周期状态和当前版本；适用于论文、方案、方法、贴士及协议，不承载各类型的全部正文；
- `knowledge_version`：不可覆盖的版本正文、摘要、版本号、变更说明和创建信息；
- `source_record`：作者、机构、标题、出版信息、DOI、URL、获取时间及来源类型；
- `evidence_fragment`：来源中的页码、章节、时间戳或文本位置以及必要原文片段；
- `evidence_link`：知识版本或具体字段与证据片段之间的支持、限制、反对、派生等关系；
- `knowledge_relation`：两个知识对象或版本之间的支持、限制、严格冲突、条件变体、替代、派生、修订等有类型关系；
- `category`：可无限扩展的父子分类树；
- `tag`、`knowledge_tag`：标签及知识对象的多对多关联；
- `file_asset`：受管文件标识、内容指纹、媒体类型、版本和存储引用；
- `embedding_record`：被索引对象、文本摘要、嵌入模型与版本、向量存储引用和重建状态。

**知识类型专用结构：**

- 论文：`paper`、`paper_author`、`paper_claim`；论文元数据参照 DOI、作者、出版时间、版本等通行文献字段；
- 方案：`plan_template`、`plan_stage`、`plan_stage_relation`、`plan_condition`；阶段和分支独立保存，不把整套路线压成一段文本；
- 方法：`method`、`method_step`、`method_applicability`；步骤、适用范围、无效范围、风险和证据充分程度可独立查询；
- 贴士：`tip`、`tip_claim`；原始主张、AI 提炼结果、适用情境、风险及审核状态分开保存；
- 协议：`protocol`、`protocol_rule`；规则按范围、优先级和版本管理，协议仍属于支撑资料而非第六个业务库。

**状态库与执行数据：**

- `user_profile`、`user_constraint`：相对稳定的用户信息与现实限制；
- `goal`、`goal_relation`：目标、子目标、依赖和拆分依据；
- `route`、`route_version`、`route_stage`：用户实际选择的路线及历史；
- `mel`、`mel_task`：MEL 周期、任务、权重、Deadline 和完成标准；
- `progress_event`：用户每次进度上报及附件关联，采用追加事件而非覆盖旧记录；
- `state_snapshot`：特定时点的动态状态汇总；
- `state_event`、`state_category`：基本或拓展状态事件、稳定类别、来源、时间范围、有效性、敏感级别和修正关系；
- `review_questionnaire`、`review_response`：复盘问卷版本、题目、回答、跳过和明确的无变化确认；
- `review`、`assessment`、`assessment_result`：复盘、能力验收与三档掌握结果；
- `method_trial`、`plan_outcome`：用户实际采用方法或方案后的个人效果。
- `plan_prediction`、`personal_calibration`：计划时的任务量、权重、预计时间和预期结果，以及预测与实际的比较、个人调整建议和所用依据。

验收题目、答案、评分标准和作答使用独立的验收资源表，不放进五库公共骨架；审计事件、AI 调用记录和处理任务也使用基础设施专用表。

##### 数据完整性与扩展规则

- SQLite 每个连接显式启用外键，所有外键子列建立必要索引；历史方法、知识版本和关键证据关系使用 `RESTRICT` 或逻辑停用，不使用级联物理删除；
- 适合稳定约束的表优先使用 SQLite `STRICT` 模式，状态、类型和关系类型使用受控值并由应用层与数据库约束共同校验；
- 核心且需要筛选、排序或约束的字段使用明确列；JSON 仅保存少量低频、来源特有或尚未稳定的扩展属性，不替代核心关系表；
- 可搜索正文和摘要通过 FTS5 建立全文索引；向量和全文索引都是可重建派生数据；
- 所有结构变更通过有版本的数据库迁移完成，不在发布后直接修改历史迁移；
- 该模型参考 W3C PROV 的实体、活动、主体和派生关系思想；实现保持关系数据库形式，不要求引入 RDF 数据库。

##### v1 物理字段设计

所有正式表采用 `INTEGER PRIMARY KEY` 作为本地连接键；需要导入、导出、备份合并或跨设备识别的主要实体同时保存 `uid TEXT NOT NULL UNIQUE`。`uid` 由应用生成，不把自增 ID 暴露为跨库身份。时间统一保存为 UTC ISO 8601 文本，用户时区另存，界面显示时再转换。

知识正文采用不可变版本快照。修改知识时插入新版本，再更新 `knowledge_item.current_version_id`；不得原地改写旧版本。下面列出的 `PK`、`FK`、`UQ` 分别表示主键、外键和唯一约束。

**A. 共享知识与溯源表**

| 表 | 主要字段与约束 |
|---|---|
| `knowledge_item` | `id PK`，`uid UQ`，`kind`，`lifecycle_status`，`current_version_id FK`，`created_at`，`created_by_type`；`kind` 支持 `paper/plan/method/tip/protocol` |
| `knowledge_version` | `id PK`，`item_id FK`，`version_no`，`title`，`summary`，`body`，`change_note`，`content_hash`，`created_at`，`created_by_type`，`created_by_ref`；`UQ(item_id, version_no)` |
| `source_record` | `id PK`，`uid UQ`，`source_type`，`title`，`doi`，`url`，`publisher`，`published_at`，`retrieved_at`，`language`，`license`；非空 DOI 建唯一索引 |
| `source_contributor` | `id PK`，`source_id FK`，`name`，`role`，`orcid`，`sort_order` |
| `knowledge_version_source` | `version_id FK`，`source_id FK`，`source_role`；复合主键 `(version_id, source_id, source_role)` |
| `evidence_fragment` | `id PK`，`source_id FK`，`file_asset_id FK NULL`，`locator_type`，`locator_value`，`quoted_text`，`content_hash` |
| `knowledge_claim` | `id PK`，`version_id FK`，`claim_type`，`claim_text`，`sort_order` |
| `claim_evidence` | `claim_id FK`，`fragment_id FK`，`relation_type`，`strength`，`note`；复合主键 `(claim_id, fragment_id, relation_type)` |
| `knowledge_relation` | `id PK`，`subject_version_id FK`，`relation_type`，`object_version_id FK`，`evidence_fragment_id FK NULL`，`confidence`，`created_at`；禁止主客体相同的无意义自关系 |
| `category` | `id PK`，`uid UQ`，`parent_id FK NULL`，`name`，`description`，`sort_order`，`status`；同一父节点下名称唯一 |
| `knowledge_category` | `version_id FK`，`category_id FK`，`is_primary`；复合主键 `(version_id, category_id)`，每个版本最多一个主要分类 |
| `tag` | `id PK`，`name UQ`，`description` |
| `knowledge_tag` | `version_id FK`，`tag_id FK`；复合主键 `(version_id, tag_id)` |
| `file_asset` | `id PK`，`uid UQ`，`media_type`，`original_name`，`managed_path`，`sha256 UQ`，`byte_size`，`created_at`，`status` |
| `knowledge_file` | `version_id FK`，`file_id FK`，`file_role`；复合主键 `(version_id, file_id, file_role)` |
| `index_document` | `id PK`，`version_id FK NULL`，`claim_id FK NULL`，`index_text`，`text_hash`；约束版本或主张恰有一个作为索引对象 |
| `embedding_record` | `id PK`，`index_document_id FK`，`model_id`，`model_version`，`dimensions`，`vector_ref`，`created_at`，`status`；`UQ(index_document_id, model_id, model_version)` |

`strength`、`confidence`等数值只保存判定结果和排序信号，不向用户伪装成绝对科学概率。关键判断同时保留文字理由和来源。

**B. 各知识类型专用表**

这些表以 `knowledge_version.id` 作为主键和外键，形成“一条公共版本＋一条对应专用版本”的结构。

| 表 | 主要字段与约束 |
|---|---|
| `paper_version` | `version_id PK/FK`，`publication_year`，`study_type`，`population_summary`，`applicability`，`limitations`，`evidence_assessment`，`processing_status` |
| `plan_version` | `version_id PK/FK`，`target_pattern`，`audience`，`prerequisites`，`constraints_text`，`risks`，`valid_from`，`valid_until`，`review_due_at` |
| `plan_stage` | `id PK`，`plan_version_id FK`，`title`，`description`，`completion_criteria`，`sort_order` |
| `plan_stage_relation` | `from_stage_id FK`，`relation_type`，`to_stage_id FK`，`condition_text`；复合主键 `(from_stage_id, relation_type, to_stage_id)` |
| `plan_condition` | `id PK`，`plan_version_id FK`，`condition_type`，`expression_text`，`target_stage_id FK NULL`，`result_text` |
| `method_version` | `version_id PK/FK`，`objective`，`prerequisites`，`applicability`，`known_ineffective_scope`，`uncertain_scope`，`risk_level`，`evidence_level`，`expected_cost`，`frequency_guidance` |
| `method_step` | `id PK`，`method_version_id FK`，`instruction`，`purpose`，`completion_signal`，`sort_order` |
| `tip_version` | `version_id PK/FK`，`raw_claim`，`suggested_action`，`use_context`，`evidence_status`，`risk_level`，`review_status` |
| `protocol_version` | `version_id PK/FK`，`scope`，`priority`，`effective_from`，`effective_until`，`status` |
| `protocol_rule` | `id PK`，`protocol_version_id FK`，`rule_key`，`condition_text`，`action_text`，`severity`，`sort_order` |

**C. 用户状态、目标与 MEL 表**

| 表 | 主要字段与约束 |
|---|---|
| `user_profile` | `id PK`，`uid UQ`，`display_name`，`timezone`，`locale`，`created_at`，`updated_at`；v1只允许一个活动用户档案，但不把单用户假设写入其他表 |
| `profile_attribute` | `id PK`，`profile_id FK`，`attribute_key`，`value_type`，`value_text`，`source_type`，`valid_from`，`valid_until`，`created_at`；用于年级、专业及以后新增领域属性 |
| `goal` | `id PK`，`uid UQ`，`profile_id FK`，`domain`，`title`，`description`，`desired_depth`，`completion_criteria`，`priority`，`status`，`target_at`，`created_at`，`updated_at` |
| `goal_relation` | `from_goal_id FK`，`relation_type`，`to_goal_id FK`，`basis_text`，`created_at`；复合主键 `(from_goal_id, relation_type, to_goal_id)` |
| `route` | `id PK`，`uid UQ`，`profile_id FK`，`goal_id FK`，`current_version_id FK`，`status`，`created_at` |
| `route_version` | `id PK`，`route_id FK`，`version_no`，`rationale`，`knowledge_context_id FK NULL`，`created_at`；`UQ(route_id, version_no)` |
| `route_stage` | `id PK`，`route_version_id FK`，`title`，`description`，`completion_criteria`，`sort_order`，`status` |
| `route_stage_relation` | `from_stage_id FK`，`relation_type`，`to_stage_id FK`，`basis_text`；复合主键 `(from_stage_id, relation_type, to_stage_id)` |
| `mel` | `id PK`，`uid UQ`，`profile_id FK`，`start_at`，`deadline_at`，`timezone`，`status`，`capacity_minutes`，`execution_completed_at`，`settled_at`，`created_at`；`deadline_at > start_at` |
| `mel_task` | `id PK`，`uid UQ`，`mel_id FK`，`route_stage_id FK NULL`，`title`，`description`，`planned_minutes`，`weight`，`completion_criteria`，`progress_percent`，`status`，`sort_order`；进度限定 `0..100`，权重大于零 |
| `mel_task_goal` | `task_id FK`，`goal_id FK`；复合主键 `(task_id, goal_id)`，支持一个任务服务多个目标 |
| `mel_task_method` | `task_id FK`，`method_version_id FK`，`match_reason`，`is_user_accepted`；复合主键 `(task_id, method_version_id)` |
| `progress_event` | `id PK`，`uid UQ`，`task_id FK`，`reported_percent`，`actual_minutes`，`content_summary`，`difficulty_note`，`feeling_note`，`occurred_at`，`created_at`；只追加，不覆盖 |
| `progress_attachment` | `progress_event_id FK`，`file_id FK`，`description`；复合主键 `(progress_event_id, file_id)` |
| `state_snapshot` | `id PK`，`profile_id FK`，`snapshot_type`，`energy_level`，`fatigue_level`，`mood_level`，`available_minutes`，`note`，`captured_at`，`source_type` |
| `review` | `id PK`，`uid UQ`，`profile_id FK`，`mel_id FK NULL`，`summary`，`problems`，`cause_hypotheses`，`next_actions`，`created_at` |
| `assessment` | `id PK`，`uid UQ`，`profile_id FK`，`goal_id FK NULL`，`mel_id FK NULL`，`scope_text`，`assessment_type`，`status`，`created_at`，`completed_at` |
| `assessment_item` | `id PK`，`assessment_id FK`，`item_type`，`prompt`，`reference_answer`，`rubric`，`source_id FK NULL`，`sort_order` |
| `assessment_attempt` | `id PK`，`item_id FK`，`response_text`，`attachment_file_id FK NULL`，`result_level`，`feedback`，`attempted_at`；结果为完全掌握、提示后想起或无法想起 |
| `method_trial` | `id PK`，`profile_id FK`，`method_version_id FK`，`goal_id FK NULL`，`mel_task_id FK NULL`，`user_rating`，`observed_effect`，`started_at`，`ended_at`，`status` |

长期目标内容地图后续通过 `content_node`、`content_node_relation` 和 `goal_content_progress` 扩展；v1可以先随目标或路线导入目录节点，但该结构仍保持领域中立，不命名为课程章节专用表。

**D. 关键索引与事务边界**

- 索引：`knowledge_item(kind, lifecycle_status)`、`knowledge_version(item_id, version_no)`、`knowledge_relation(subject_version_id, relation_type)`、`knowledge_relation(object_version_id, relation_type)`、`knowledge_category(category_id)`、`source_record(doi)`、`mel(profile_id, status, deadline_at)`、`mel_task(mel_id, status)`、`progress_event(task_id, occurred_at)`、`assessment(profile_id, status)`；
- FTS5索引覆盖当前知识版本的标题、摘要、正文、主张和可检索的证据片段；历史版本单独查询，不默认混入普通推荐；
- 导入一份知识时，知识身份、版本、来源、证据、分类和关系在同一数据库事务提交；文件先写临时位置并校验指纹，事务成功后再完成受管文件切换；
- MEL确认、进度更新、结算和审计事件分别使用明确事务边界，任何一步失败都不得留下“业务已改变但审计未记录”的半完成状态。

##### 旧项目数据库迁移策略

旧项目的 `Migrations.h`、事务式迁移器、连接级外键、WAL和Repository结构继续复用。已经存在的迁移 v1 不修改；新结构通过后续迁移版本追加。

旧表中的 `goals.level`、`plans.period_type`等枚举围绕旧版日/周/月模型写死，不能直接作为新模型。迁移程序应先备份，再把能够映射的目标、任务、事件、状态快照和复盘导入新表；无法可靠映射的字段保存在迁移报告或旧表中等待用户确认。迁移验证完成前不删除旧表。

#### 4.5.3 临时批量脚手架与永久处理核心

未来构建完整的一千多篇论文基础库时，采用“临时批量编排层＋永久单文献处理核心”的结构。该批量脚手架属于开发者侧建库工具，不属于 `scope-v1.md` 规定的产品验收范围；v1 只使用小规模、可验证的知识库证明同一处理核心能够工作。

```text
临时 Worker Body / 批处理脚本
→ 遍历开发者提供的网址或文件清单
→ 下载有权访问的 PDF
→ 将 PDF 转换为文本
→ 逐条调用永久单文献处理核心
→ 汇总成功、失败和待审核结果

永久单文献处理核心
→ 文本和元数据提取
→ 指纹与重复检测
→ 大方向、小方向分类
→ 论文主张和证据片段提取
→ 检索索引和向量生成
→ 方法提取、可信度判定和入库
→ 按正式数据结构保存
```

临时 Worker Body 或脚本只负责为超大工作量进行循环、并发、任务分配、失败重试和进度汇总，不包含另一套论文分类或转方法规则。永久处理核心属于 Person OS 项目，供开发者批量构建和用户后续单篇导入共同使用。

##### 脚手架清理规则

批量任务完成后，可以删除：

- 临时 Worker Body 任务；
- 一次性批处理脚本；
- 重复下载缓存；
- OCR 临时图片；
- 尚未纳入正式数据结构的中间文本；
- 临时任务标记和工作目录。

下列内容必须保留：

- 永久单文献处理核心及其测试；
- 最终论文 PDF 或经确认的原始文本；
- 论文结构化数据、分类、向量、方法提取结果和入库方法；
- 原始网址或文件清单；
- 成功、失败和待审核清单；
- 文件指纹、处理版本和必要审计记录；
- 最终知识库包及其完整性校验。

#### 4.5.4 混合检索流程

统一检索服务按以下流程工作：

```text
当前问题、目标与最小必要用户状态
→ 提取领域、知识类型、适用条件、风险等结构化条件
→ 结构化筛选候选范围
→ 全文检索召回关键词和专有名词匹配结果
→ 向量检索召回语义相近结果
→ 合并、去重并保留各路检索分数
→ AI 结合适用性、可信度、风险和用户状态重排
→ 返回带来源、证据片段和适用边界的最小知识上下文
```

结构化筛选负责知识类型、领域分类、状态、版本、风险等级、适用人群和当前目标等确定条件；全文检索负责原词、术语、标题和精确片段；向量检索负责表达不同但语义相近的内容。三者互相补充，任何一路都不能单独决定最终答案。

AI 重排只能在已召回内容中选择、排序和说明理由，不得凭空增加知识库中不存在的来源。每条最终结果保留知识 ID、版本、来源、证据片段、各路检索分数和选择理由。方法的历史版本仍可用于追溯检索，但停用、归档或高风险方法默认不进入普通推荐结果；用户明确查看历史或进行证据分析时仍可检索。

向量索引属于可重建派生数据。嵌入模型更换、文本切分规则变化或索引损坏时可以重建，不影响原始知识。向量服务不可用时，系统降级为结构化筛选加全文检索，不得因此阻断基本知识查询。

##### 各类知识的索引粒度

- **论文库**：不默认对全文逐段生成向量。每篇论文生成一份可追溯的语义主旨记录，至少包括所属大方向和小方向、核心论点、适用范围、主要限制及对应原文位置；论文包含多个相对独立的核心论点时，可以为各论点分别建立向量；
- **实验细节**：实验过程、逐项统计数据和低检索价值段落默认不生成向量，但原文完整保留并可通过全文检索或来源定位访问。研究设计、研究对象、关键结果和重要局限等影响证据判断的信息保存为结构化元数据，不因不向量化而丢失；
- **方法库、方案库和协议**：按可独立理解和调用的条目建立索引，较长方案可以按阶段建立子条目；
- **贴士库**：按单条贴士的主张、适用情境和风险建立索引；
- **状态库**：采用更细粒度记录，按目标、MEL、执行记录、复盘、能力结果和状态事件组织；检索时优先使用结构化条件，必要时为叙述性记录生成向量。

检索论文时先召回主题主旨或核心论点，再根据知识 ID 定位原论文及具体证据。提供给 AI 的上下文应同时包含主旨、所属方向、适用范围、限制和来源定位；只有需要核验可信度或处理高影响问题时，才进一步加载实验与证据细节。

清理只能在导入数量核对、知识库包校验、失败清单生成和备份完成后执行。清理失败不得影响正式知识库，批处理失败时不得自动删除仍用于恢复的临时内容。

### 4.6 外部内容摄入模块

负责接收用户提供的视频、文章或其他内容链接，并将其转换为贴士库可以保存和检索的结构化内容。摄入流程作为持久化异步任务执行，允许失败重试和用户取消。

已确认的目标流程为：

```text
用户提交链接
→ URL 规范化、重复检测和来源识别
→ 获取标题、作者、发布时间等元数据
→ 获取可访问的字幕、转写或正文
→ AI 拆分并总结一条或多条独立贴士
→ 分析具体做法、适用范围、无效范围、风险和不确定性
→ 与论文库、方法库及已有贴士比较
→ 自动进入贴士库并向用户展示结果
```

内容获取层提供统一的 `ContentSourceAdapter` 接口。适配器至少负责判断是否支持链接、规范化 URL、获取元数据、获取正文或字幕以及返回原文位置。通用网页适配器作为基础实现，特定平台通过新增适配器扩展；贴士提取服务不得依赖具体网站字段。

内容优先使用来源页面正文、平台公开字幕或用户有权提供的文本。必要时可以调用可替换的语音转写服务，但不得为绕过平台访问限制而建立抓取逻辑。系统默认不长期保存视频文件，只保存原链接、必要文本、内容指纹、来源位置和提炼结果。

同一链接或相同内容使用 URL、内容指纹和语义相似度进行重复检测。一个来源可以产生多条 `tip`；每条贴士分别保存核心主张、操作步骤、适用范围、无效范围、风险、可信度状态及来源定位。可信度状态至少包括：`personal_experience`、`plausible_unverified`、`knowledge_aligned` 和 `conflict_or_risk`。

与知识库比较时，系统保存支持、补充、限制或冲突关系及对应知识 ID。贴士可以自动入库，但不得自动转为方法、正式建议或 MEL 任务。用户能够更正、停用或删除贴士；转为方法仍遵循贴士评估与用户确认规则。

无法获取正文、字幕或转写时，摄入任务进入 `needs_user_content` 状态，展示失败原因并允许用户粘贴文本或提交截图后继续。标题、封面和作者信息只能作为元数据，不能单独用于生成贴士。

### 4.7 本地数据与历史记录

负责保存用户档案、目标、路线、MEL、执行事件、验收、复盘、建议、知识来源和审计记录。

Personal OS 不部署或依赖项目自建业务服务器。Qt应用、业务服务、SQLite、文件仓库、五库、协议、检索索引、状态模型、个人校准、提醒和审计均在用户设备运行。初始知识以带版本与完整性校验的本地知识库包交付。外部 AI、链接摄入和用户明确触发的联网检索由本地适配器直接连接相应第三方，不经过 Personal OS 中转服务，也不进行未授权的后台联网。

v1 采用 SQLite 数据库与受管文件仓库组合存储：

- SQLite 保存结构化业务数据、知识条目元数据、提取后的文本、文本分段、来源、版本、文件指纹、处理状态和审计记录；
- 受管文件仓库保存导入的 PDF 原文；
- 普通文本可以直接保存到数据库，不要求另外生成外部文本文件；
- v1 不以用户上传视频和图片作为论文库等通用知识的主要输入；视频内容采用链接摄入，并优先保存来源、字幕或转写文本和提炼结果，不长期保存视频本体。用户可以上传照片作为 MEL 进度证据、学习内容说明或自由分享；
- 用户导入 PDF 后，系统复制到自己的内部仓库并生成唯一文献 ID，不长期依赖用户原始文件路径；
- 业务模块只通过文献 ID 和存储服务访问文献，不直接读取或拼接内部文件路径；
- PDF 导入时计算内容指纹，用于重复检测和发现异常修改；
- 原始版本默认不可被业务流程直接覆盖，更新文献时建立新版本并保留变更记录；
- 数据库和文件仓库必须能够作为一个整体备份、恢复和迁移。

内部仓库的目录结构、文件命名、权限、备份格式和加密方式将在详细设计中确定。

### 4.8 日历与提醒

负责显示 MEL 开始时间、计划节点和 Deadline，并按照用户设置触发提醒。提醒不得擅自修改 MEL 或自动追加任务。

模块分为平台无关的内部调度和平台通知适配器：

```text
SQLite 中的日历事件和提醒规则
→ ReminderScheduler（计算应触发、错过和待补发事件）
→ NotificationProvider 接口
   ├─ WindowsNotificationProvider（v1）
   ├─ MacOSNotificationProvider（后续）
   └─ LinuxNotificationProvider（后续）
→ 原生通知或应用内提醒
```

`ReminderScheduler` 是时间状态的唯一业务来源，保存事件 ID、关联目标或 MEL、计划触发时间、时区、提前量、重复或补发规则、启用状态、最近触发时间和处理状态。Deadline 到达、MEL 结算和逾期检查由内部业务服务判断，不以原生通知是否成功显示为条件。

`NotificationProvider` 只接收已经形成的显示请求，返回成功、失败或不支持状态。业务层不得直接调用 Windows API。v1 提供 Windows 实现；以后移植到 macOS 或 Linux 时增加新的适配器和平台打包配置，核心数据结构和调度规则保持不变。原生通知失败时，程序运行期间回退为应用内提醒。

v1 不要求程序退出后驻留。应用启动时，调度器读取数据库，检查从上次正常运行到当前时间之间的待触发提醒和逾期 MEL，按补发规则处理并避免重复通知。所有绝对时间采用统一时间表示并保留原始时区，防止跨时区或夏令时变化破坏 Deadline。

### 4.9 日志、审计、备份与恢复

日志、审计和备份服务作为独立基础设施能力，不与具体学习科目或业务领域绑定。上层模块只提交结构化事件和备份请求，具体存储、轮转、校验与恢复由基础设施层统一处理。

#### 4.9.1 三类数据分离

1. **运行日志**：记录错误等级、组件、时间、关联编号和必要的脱敏诊断信息，用于排查故障；按时间或文件大小轮转，并依据用户配置清理。
2. **审计事件**：记录目标修改、计划生成与调整、MEL 结算、状态变更、方法合并与迭代、AI 关键判断、用户确认和纠正等重要行为；采用追加式记录，修改和撤销也生成新事件，不覆盖旧记录。
3. **备份包**：保存能够恢复系统核心状态的数据快照，不把运行日志当作备份，也不把备份包当作在线数据库使用。

审计事件至少包含：事件编号、事件类型、操作者（用户、系统或 AI）、发生时间、对象类型与编号、对象版本、变更摘要、原因或来源、协议或模型版本以及关联编号。审计记录不保存 API Key、密码等秘密；用户删除敏感数据时，仅保留不含原始敏感内容的最小删除痕迹。

#### 4.9.2 备份内容

备份包包括：

- SQLite 的一致性快照；
- 受管理文件仓库中的论文 PDF、用户上传图片和其他附件；
- 非敏感配置、协议版本、数据库结构版本和迁移信息；
- 描述备份时间、应用版本、文件清单和校验值的清单文件。

向量索引、缓存、临时文件和可重新生成的中间产物默认不进入备份包，恢复后由系统根据数据库与原始文件重新构建。保存在操作系统安全凭据服务中的 API Key 和密码也不进入普通备份包。

#### 4.9.3 备份触发与保存策略

- 用户可随时创建手动备份，并自行选择保存目录；手动备份不得被系统自动删除。
- 用户可开启、关闭和调整周期自动备份，并设置自动备份的保留数量或期限。
- 软件升级、数据库结构迁移和正式恢复操作开始前，系统自动创建一次当前状态的安全备份。
- 备份支持密码保护或加密。加密应采用带完整性认证的方案；备份密码不写入数据库、日志或备份包。

#### 4.9.4 安全恢复流程

恢复按以下顺序执行：

1. 读取备份清单，校验文件完整性、数据库结构版本和应用兼容性；
2. 为当前数据库与文件仓库创建恢复前安全快照；
3. 将备份恢复到临时目录，并执行数据库完整性检查与必要迁移；
4. 所有检查成功后再整体切换到恢复后的数据；
5. 任一步骤失败时停止切换，继续使用原数据，并保留可供诊断的脱敏错误信息。

数据库与文件仓库必须共享同一备份编号和清单，避免只恢复数据库或只恢复附件后产生引用断裂。路径处理应通过 Qt 的跨平台文件接口实现，不依赖 Windows 固定路径。

建议提供 `LogService`、`AuditService`、`BackupService` 和 `RestoreService` 四个接口。业务模块不得直接写日志文件或自行复制数据库，以免不同模块产生不一致的保留和安全策略。

---

## 5. 关键设计原则

1. 业务规则与具体课程、考试、教材和项目数据分离。
2. AI 负责分析和生成，程序负责权限、状态、数据一致性和强制规则。
3. AI 生成结果必须经过结构验证和必要的用户确认。
4. 知识库检索结果、AI 推断和用户原始信息分别保存。
5. MEL 默认约三天，但周期可以调整，不在代码中写死。
6. 用户提前完成后，剩余时间归用户自由支配，不自动追加任务。
7. 贴士库中的贴士不得在未经评估和确认的情况下转入方法库。
8. 外部资源访问必须遵守权限、隐私、版权和平台限制。
9. 学习只是第一个领域。目标、MEL、状态、建议、知识和验收等核心模型应保持领域中立，学习领域的专有规则放入相应领域服务或配置，不得写进公共核心。
10. 新增习惯、作息、饮食、运动或健康等领域时，应尽可能通过新增领域规则、数据类型和界面页面扩展，不修改与其无关的现有模块。
11. UI、业务逻辑、数据存储、知识检索、外部 AI 和内容摄入之间通过明确接口连接，避免跨层直接访问。
12. 数据库结构只通过版本迁移演进，不修改已经发布的历史迁移；新增字段和表时保持旧数据可读取或提供明确迁移。
13. 不在代码中写死具体课程、考试、教材、视频平台、知识库实现或 AI 模型名称；具体内容作为数据或可替换配置进入系统。
14. 优先形成小而清楚的模块，不为了未来可能性建立无法验证的复杂抽象；每次扩展都必须能够测试。

---

## 6. 设计完成度与实施待办

| 项目 | 设计状态 | 剩余工作 |
|---|---|---|
| SQLite数据结构 | 已确认 | 编写迁移脚本，以样例数据验证约束、迁移和查询性能 |
| 文献转方法 | 已确认 | 固化提示结构、最低判定规则和回归样例 |
| 混合检索 | 已确认 | 选择嵌入实现并用代表性问题校准排序参数 |
| AI网关 | 已确认 | 为各业务操作定义带版本的响应结构和契约测试 |
| 目标、路线与MEL关系 | 已确认 | 实现Repository和事务边界 |
| 多目标MEL | 已确认 | 使用真实目标验证权重、容量和解释输出 |
| 能力验收 | 已确认 | 固化验收资源结构、题型适配器和评分回归样例 |
| 链接内容摄入 | 已确认 | 实现首批平台适配器及失败回退 |
| 日历与提醒 | 已确认 | 实现Windows通知适配器和启动补发测试 |
| API凭据 | 已确认 | 实现Windows Credential Manager适配器和脱敏测试 |
| 日志、审计、备份恢复 | 已确认 | 选择加密实现，试用后确定默认周期与保留数量 |
| 网络、AI与知识不足降级 | 已确认 | 校准重试参数、知识支持阈值和警示视觉 |
| UI设计系统 | 已确认 | 制作视觉样稿、组件库和关键页面原型并进行可用性检查 |
| C++模块边界与接口 | 已确认 | 按模块逐步替换旧门面直连，建立端口、用例、ViewModel和依赖检查 |

### 6.1 架构验证策略

- **单元测试**：目标关系、MEL状态机、进度计算、结算、知识关系、版本保护和协议规则；
- **数据库集成测试**：从空库升级、旧v1数据迁移、外键、唯一约束、事务回滚、FTS重建和备份恢复；
- **AI契约测试**：合法响应、缺字段、错误类型、虚假引用、超时、限流、重复响应和模型能力不匹配；测试使用固定夹具或模拟服务，不依赖在线模型稳定性；
- **端到端测试**：按照 `scope-v1.md` 第8节运行至少三个连续MEL，包括提前完成、到期未完成、能力验收、复盘和下一轮生成；
- **故障注入测试**：断网、AI不可用、数据库写入失败、附件缺失、恢复包损坏和应用异常退出；
- **UI验证**：核心任务操作、视觉一致性、不同窗口尺寸、浅色/深色、键盘焦点、对比度、减少动画及所有异常状态；
- **安全检查**：仓库、配置、SQLite、日志和备份中不得出现API Key；外发AI请求只包含当前任务所需的最小数据；
- **性能基准**：在记录的参考环境与代表性数据量下验证 `requirements.md` 10.9，并保存结果用于回归比较。

每个实现项的完成定义为：关联需求和设计决策可追踪，代码评审通过，必要迁移可回滚或安全失败，自动测试通过，错误与日志不泄露凭据，用户可见行为与文档一致。

---

## 7. 设计决策记录

每项重要设计决定应记录：

- 问题；
- 候选方案；
- 最终决定；
- 选择理由；
- 主要代价；
- 对需求和其他模块的影响；
- 决策日期和后续修改记录。

### DR-001：Qt 界面技术

- **问题**：v1 使用 Qt Widgets、QML 还是混合界面；
- **决定**：沿用旧项目的 Qt Quick / QML 界面和 C++ 后端结构；
- **理由**：旧项目已经具有可运行的 QML 页面、C++ 门面和构建配置，可以减少重新搭建界面基础的工作；
- **边界**：只确认界面技术，不代表旧页面和旧业务模型全部继续使用；
- **日期**：2026-09-26。

### DR-002：现有项目的使用方式

- **问题**：另建新项目，还是在旧项目上继续开发；
- **决定**：以 `PersonOS 主仓库` 为唯一代码基础，直接修改并逐步重构；`GitHub 发布仓库` 仅从主目录同步到 GitHub，不得反向覆盖主目录；
- **理由**：旧项目已经具备 QML、C++、SQLite、AI 适配器、迁移和测试基础，可以减少重复工作；
- **约束**：不得因为复用旧代码而沿用不符合新需求的每日计划模型或写死的领域结构；
- **保护措施**：保持 Git 历史，重构与新功能分步提交，数据库变化使用迁移，关键流程增加自动化测试；
- **日期**：2026-09-26。

### DR-003：本地数据与文献存储

- **问题**：结构化业务数据和未来一千多篇文献如何保存；
- **决定**：采用 SQLite 数据库与 Person OS 受管文件仓库组合存储；
- **数据库职责**：保存业务数据、文本内容、知识元数据、来源、版本、指纹、关系和审计记录；
- **文件仓库职责**：保存导入的 PDF 原文；
- **访问规则**：业务模块使用文献 ID，通过统一存储服务访问，不直接依赖用户原始路径或内部文件路径；
- **完整性保护**：使用内容指纹、不可覆盖的原始版本、版本记录及整体备份发现和恢复异常修改；
- **输入边界**：知识摄入主要支持 PDF、文本和视频链接提取出的文本；图片不作为论文库的主要输入，但允许作为 MEL 进度证据、学习内容说明和自由分享；
- **日期**：2026-09-26。

### DR-004：文献到方法的转化

- **问题**：开发者预置论文之外，用户后续添加的新论文如何进入可执行方法库；
- **决定**：实现由用户主动触发、AI 辅助并由系统执行最低可信度与可追溯性判定的文献到方法转化工作流；达到标准的方法直接进入方法库，不要求用户逐条批准；
- **关系**：论文与方法采用多对多关系，并保留具体证据片段和推断说明；
- **限制**：系统不强迫每篇论文产生方法；未达到最低标准的提取结果不得称为候选方法或进入方法库；
- **采用**：方法入库与用户采用相互独立；用户可以合并、停用、归档和回退，但不能删除已入库方法及历史版本；
- **维护**：论文更新、撤回或发生严格证据冲突时，关联方法被标记为待复核；
- **日期**：2026-09-26。

### DR-005：初始方法库的生成时机

- **问题**：预置论文是在开发者发布前转换，还是由普通用户首次启动时转换；
- **决定**：开发者在发布前批量生成方法提取结果，由系统按统一规则判定并写入初始方法库，形成版本化的初始知识库包；开发者负责抽查和纠错，不逐条批准；
- **首次启动**：只导入知识库包并建立本地索引，不重复进行大规模 AI 转换；
- **后续新增**：用户新加入的论文继续使用相同的 AI 辅助转化和自动入库判定；
- **原因**：避免首次启动时间过长、重复消耗 API、处理中断以及不同用户得到不一致的基础方法；
- **数据保护**：基础知识库更新不得静默覆盖用户本地方法、修正和停用结果；
- **日期**：2026-09-26。

### DR-006：知识库的统一五层命名

- **第一层：论文库**：保存论文、系统综述、权威指南及其分类和证据关系；
- **第二层：方案库**：保存专家方案、现实路径和案例；
- **第三层：状态库**：保存用户基础信息、动态状态、目标、MEL 与历史；
- **第四层：方法库**：保存由论文、专家或用户实践转化出的可执行方法；
- **第五层：贴士库**：保存来自外部内容的待评估或已确认小贴士；
- **支撑资料**：系统协议和验收资源由知识服务管理，但不计入五层业务库；
- **日期**：2026-09-26。

### DR-007：AI 的知识库校准方式

- **决定**：每次 AI 调用均经过知识库校准；只检索和传入与当前任务相关的最小内容，不加载整个知识库；
- **普通执行期**：复用创建 MEL 时保存的本轮知识上下文；
- **重新检索场景**：创建或调整 MEL、复盘、能力验收、重要建议和用户主动寻求建议；
- **透明性**：保存本次调用所用的协议、状态和知识来源；无相关知识时明确标记为 AI 推断；
- **日期**：2026-09-27。

### DR-008：五库数据建模方式

- **决定**：五个库是同一 SQLite 数据库中的五个逻辑业务模块，不建立五个互相隔离的数据库文件；
- **建模顺序**：先确定概念实体和关系，再设计逻辑表结构，最后通过数据库迁移实现物理结构；
- **公共结构**：共享 ID、来源、版本、状态、可信度判定和审计信息；
- **专用结构**：论文、方案、状态、方法和贴士分别使用专用表，不使用包含大量空字段的万能表；
- **分类**：大方向和小方向保存为可扩展分类树，通过多对多关系关联知识条目；
- **关系**：关键知识关系保存类型、证据片段和版本，并支持多对多；
- **检索**：向量只是可重建索引，不是原始知识的唯一保存形式；
- **日期**：2026-09-27。

### DR-009：初始论文库的临时批量脚手架

- **决定**：使用外部 Worker Body 或一次性脚本承担一千多篇论文的批量遍历、下载、转换和任务编排；
- **永久部分**：论文解析、分类、关系、向量、方法提取、可信度判定和正式保存逻辑由 Person OS 的单文献处理核心提供；
- **临时部分**：Worker Body、批处理任务、下载缓存和中间工作文件在验证和备份完成后可以清理；
- **边界**：临时批量工具不打包为普通用户功能，也不得维护一套与 Person OS 不同的知识处理规则；
- **保留记录**：来源清单、成功/失败结果、指纹、处理版本、审计信息和最终知识库包必须保留；
- **日期**：2026-09-27。

### DR-010：高度相似方法的合并与证据保留

- **问题**：不同论文独立得到内容高度相似的方法时，如何避免重复，又能体现每篇论文都推导或支持了该方法；
- **决定**：由 AI 自动把高度相似的方法合并为一个方法实体，不重复展示同义方法；
- **证据关系**：每篇论文分别与合并后的方法建立独立证据关系，保留证据片段、推断说明和可信度；
- **分类标签**：合并两边确实适用的分类标签，但标签不替代论文与方法的证据关系；
- **相似但不同**：仅部分相似或适用条件不同的方法保持独立，并建立相关或条件变体关系；
- **可逆性**：合并前记录不物理删除；系统保存合并依据和完整审计记录，用户可以撤销并恢复原方法及其关系；
- **日期**：2026-09-27。

### DR-011：新论文对已有方法的补充

- **问题**：新论文没有产生重复方法，但补充了已有方法的步骤、条件、限制或解释时如何处理；
- **决定**：AI 自动创建方法新版本；若形成实质不同的做法，则创建通过演进关系关联的新方法；不原地覆盖旧版本；
- **可追溯性**：每项关键新增或修改内容分别关联来源论文和证据片段；
- **版本控制**：保留变更摘要、生成依据、AI 模型与处理版本及时间；
- **恢复能力**：用户可以查看差异、恢复旧版本或撤销本次补充；
- **日期**：2026-09-27。

### DR-012：方法永久保留及推荐警告

- **不可删除**：已经进入方法库的方法、历史版本和关键证据关系永久保留，不允许物理删除或覆盖；
- **状态替代**：不再使用的方法通过停用、归档、合并、撤销或停止推荐表达；
- **迭代方式**：新论文通过创建新版本或新的关联方法迭代旧方法，旧方法继续保留；
- **警告**：证据不足、存在风险或存在重要无效情形时，方法必须显示明显警告；
- **推荐要求**：每次推荐必须列出适用范围、已知无效范围、不确定范围、风险和证据充分程度；高风险方法默认不自动推荐；
- **日期**：2026-09-27。

### DR-013：知识库混合检索

- **决定**：采用“结构化筛选＋全文检索＋向量检索＋AI 重排”的混合检索流程；
- **职责**：结构化筛选处理确定条件，全文检索处理关键词和术语，向量检索处理语义相似，AI 结合适用性、可信度、风险和用户状态进行最终排序；
- **可追溯性**：结果必须保留知识 ID、版本、来源、证据片段、检索分数和选择理由；
- **约束**：AI 重排不得创造未被检索到的知识来源；向量索引不作为原始知识的唯一保存形式；
- **降级**：向量服务不可用时使用结构化筛选加全文检索继续工作；
- **日期**：2026-09-27。

### DR-014：不同知识类型的索引粒度

- **论文**：只对所属方向、核心论点、适用范围和主要限制等主题主旨建立向量；多个独立论点可以分别建立向量；
- **实验细节**：默认不向量化逐项实验过程和数据，但完整原文仍被保存；影响可信度判断的研究设计、对象、关键结果和局限以结构化信息保留；
- **其他知识**：方法、方案和协议按独立条目索引，贴士按单条主张索引；
- **状态库**：按目标、MEL、执行、复盘、能力结果和状态事件保存较细数据，主要通过结构化条件检索，必要时补充语义向量；
- **检索顺序**：先查主旨和论点，再按来源定位证据细节；
- **日期**：2026-09-27。

### DR-015：外部 AI 双通道响应

- **决定**：需要保存或执行的 AI 调用同时返回用户说明和结构化结果；普通非持久化对话可以只返回自然语言；
- **结构**：不同业务操作使用独立且带版本号的内部响应结构，不使用万能 JSON，也不让业务模块依赖模型供应商格式；
- **验证**：依次检查解析与版本、字段结构、引用完整性、业务规则以及两部分内容的一致性；
- **修正**：验证失败时允许在限定次数内要求 AI 修正；最终失败则不写入正式业务数据、不改变状态；
- **错误记录**：只保存必要且脱敏的诊断信息，不记录 API Key，不默认把含个人状态的完整提示和响应写入普通日志；
- **用户确认**：结构验证通过不代替重要操作所需的用户确认；
- **日期**：2026-09-27。

### DR-016：外部 AI 不可用时的运行方式

- **本地可用**：资料和计划查看、原始汇报追加保存与重启恢复、执行记录、进度、任务完成、提醒、到期检测及确定性状态结算不依赖外部 AI；模型不可用时汇报显示“已保存，待分析”，不得丢弃原文；
- **待处理任务**：依赖 AI 的规划、复盘、验收、建议和知识提炼写入持久化队列；
- **恢复方式**：服务恢复后有限自动重试，也允许用户手动重试或取消，并通过幂等标识防止重复写入；
- **真实性**：不得伪造 AI 结果，不得把待处理任务显示为已完成；
- **过期检查**：重试前检查目标、MEL、状态、知识和协议版本，避免写入基于过期上下文的结果；
- **日期**：2026-09-27。

### DR-017：目标、路线、MEL 与人性化任务设计

- **目标结构**：大目标可以拆分为子目标，每个拆分必须保存并展示用户目标、完成标准、依赖、个人基础、现实资源和知识来源等依据；
- **路线结构**：每个目标保留一个当前路线版本，路线支持顺序、并行和条件分支；调整产生新版本，旧版本保留；
- **MEL 关系**：一个 MEL 可以通过任务关联多个目标、子目标和路线阶段；
- **可持续负荷**：规划考虑疲劳、兴趣波动、启动困难、拖延、现实事务、休息和娱乐，并保留缓冲，不按理论最大时间填满；
- **方法附录**：计划末尾按任务逐条给出匹配的方法、理由、适用与无效范围、风险、证据充分程度和来源，不借方法建议增加任务；
- **日期**：2026-09-27。

### DR-018：基于证据的 MEL 任务安排与动态边界

- **决定**：采用 4.3.3 的目标拆分、容量评估、任务分配、方法建议及执行反馈流程；
- **边界**：上界用于预防负荷过高，下界用于持续停滞预警；正常休息和缺失数据不得等同于停滞；
- **依据**：论文库、方法库、个人历史和用户反馈共同校准；具体阈值和算法仍需实现与试用验证；
- **可视化**：先展示有明确口径的耗时、成果、验收、自评负担和休息信息；
- **日期**：2026-09-27。

### DR-019：MEL 进度、照片记录与执行完成

- **唯一更新链**：用户在 MEL 内通过自然语言及可选耗时、章节、主题和照片汇报；原文先本地追加，AI 生成准则解释候选，用户逐项确认后由程序写正式进度，不强制每天上报；
- **禁止手工进度**：用户不直接填写百分比或修改任务状态；AI 也不直接给出正式百分比，任务比例和 MEL 总进度由程序按已确认准则与权重计算；
- **候选确认**：界面显示前后对比、证据、未知项和判断点，允许逐项采用、要求 AI 修改或放弃；同一 MEL 最多一个 Pending 候选，基础修订变化则失效，确认操作幂等；
- **照片处理**：系统提取照片中的学习内容并纳入同一个候选，用户确认或更正后写入进度和状态库；
- **进度计算**：MEL 总进度按确认后的任务权重计算，所有正式任务达到 100% 时进入执行完成状态；
- **状态区分**：执行完成、结算和能力验收分别记录，100% 不直接代表掌握；
- **自由分享**：允许保存任务外学习内容，默认不计入正式进度，是否关联任务由用户决定；
- **界面**：只读显示总进度条、百分比、分任务进度和已学习主题，主要操作为“保存并分析汇报”，显示原文保存状态、重试和逐项确认，并在阶段完成时提供适度正向反馈；
- **日期**：2026-09-27，2026-10-01 用户决策修订，2026-11-21 原始事实/解释/投影分层修订。

### DR-020：长期内容进度与 MEL 进度分离

- **双层进度**：长期目标或教材的内容覆盖率与当前 MEL 执行率分别保存、分别计算、分别展示；
- **内容地图**：用户提交目录照片、文本或文件，系统提取章、节和主题，用户确认后成为进度和提问依据；
- **计算口径**：目录节点默认同层等权，明显不同时可以经用户确认调整，并始终显示计算口径；
- **语义边界**：长期百分比表示内容覆盖，MEL 百分比表示本轮执行，两者均不直接表示掌握；
- **提问范围**：默认只针对已确认学习过的内容节点，超范围诊断须说明原因；
- **界面分离**：目标与路线页面显示长期进度，当前 MEL 页面显示短期进度；
- **日期**：2026-09-27。

### DR-021：当前内容验收与历史内容抽查

- **进度更新**：只记录新学习内容，默认不立刻检测，也不与每次更新绑定测试；
- **本轮检测**：当前 MEL 的新内容在复盘或验收时检测；
- **历史抽查**：由保持调度器依据论文库、方法库、个人历史和当前状态选择以前学过的内容；
- **职责划分**：AI提出抽查内容和时间，程序执行频率、时段、提醒、版本和状态规则；
- **可调整性**：不写死统一遗忘曲线，用户可以推迟或关闭非关键抽查；
- **结果边界**：抽查更新保持状态和建议，不修改 MEL 完成百分比，不自动追加正式任务；
- **日期**：2026-09-27。

### DR-022：验收结果的三档表示

- **展示方式**：按知识点、主题或技能列出结果，不显示精细掌握百分比；
- **三档状态**：无需提示即可完成、提示后能够完成、提示后仍不能完成；
- **领域适配**：完成可以表示回忆、解释、应用或操作，具体标准由验收蓝图和领域规则确定；
- **反馈深度**：默认只显示状态、时间和简短说明，详细题目、回答及提示轨迹保留供展开和复核；
- **历史边界**：每次检测生成新记录，不覆盖历史，不改变长期内容覆盖率或 MEL 执行率；
- **日期**：2026-09-27。

### DR-023：视频和文章链接的可扩展摄入

- **输入方式**：用户提交链接，系统自动获取可访问的元数据、正文、字幕或转写，不要求用户下载视频；
- **处理结果**：一个来源可以拆分成多条独立贴士，自动写入贴士库并保留原链接和具体来源位置；
- **可信度**：采用个人经验、合理但缺少证据、与知识一致、存在冲突或风险四类状态；
- **边界**：贴士入库不等于转成方法、正式建议或任务，后续转化仍需评估和用户确认；
- **失败回退**：无法读取时请求用户粘贴字幕、正文或提交截图，不根据标题猜测；
- **扩展方式**：统一内容获取接口加可替换平台适配器，新增平台不修改贴士库核心逻辑；
- **存储**：默认不长期保存视频本体，只保存链接、必要文本、来源位置、指纹和提炼结果；
- **日期**：2026-09-27。

### DR-024：跨平台提醒核心与通知适配器

- **内部来源**：日历事件、提醒规则、Deadline、触发与补发状态保存在 Person OS 数据库中；
- **职责分离**：平台无关调度器决定何时提醒，操作系统适配器只负责显示；
- **v1 平台**：第一版实现 Windows 通知适配器，并提供应用内提醒回退；
- **未来扩展**：macOS 和 Linux 通过新增通知适配器及打包配置支持，不改写 MEL 和日历业务规则；
- **关闭期间**：v1 不要求后台驻留，下次启动时检查错过的提醒和逾期 MEL，并避免重复通知；
- **时间表示**：统一保存绝对时间及原始时区信息；
- **日期**：2026-09-27。

### DR-025：多模型 API 配置与安全凭据

- **多连接**：用户可以新增、编辑、测试、启用和选择多个模型 API 配置；DeepSeek 只是 v1 预设之一；
- **基础字段**：连接名称、适配器类型、基础地址、API Key、模型标识、能力及非敏感可选参数；多数 API 不要求普通用户名；
- **测试**：使用不含个人数据的最小请求检测网络、认证、模型和能力，正式使用前必须测试通过；
- **凭据存储**：Windows v1 使用系统凭据存储，SQLite 仅保存凭据引用和非敏感元数据；
- **能力路由**：文本、图片、向量或转写请求只发送给声明并验证支持相应能力的连接；
- **可扩展性**：通用兼容接口覆盖常见服务，其他协议通过新增 `AiProviderAdapter` 接入；
- **日期**：2026-09-27。

### DR-026：运行日志、永久审计与安全备份相互分离

- **日志**：运行日志用于诊断，经过脱敏并允许轮转清理；
- **审计**：重要业务变更使用追加式审计事件保存，不被普通修改覆盖；
- **备份范围**：包括 SQLite 一致性快照、受管理的论文与附件、非敏感配置及带校验值的清单；向量索引、缓存、临时文件和 API 凭据不进入普通备份；
- **触发方式**：支持手动备份、可配置的周期自动备份，以及升级、迁移和恢复前的自动安全备份；
- **用户控制**：用户选择备份位置，并可设置密码或加密；
- **安全恢复**：恢复前验证备份并保存当前状态，验证成功后才整体切换；失败时继续使用原数据；
- **一致性**：数据库和文件仓库使用同一备份编号，保证引用关系能够整体恢复；
- **日期**：2026-09-27。

### DR-027：知识不足时采用透明的外部 AI 降级

- **支持分级**：每次相关调用标记知识库支持充分、支持有限或无相关知识；
- **有限支持**：使用少量知识并由 AI 补充推理，明显警示知识库支持有限，区分知识依据与 AI 判断；
- **无支持**：允许外部 AI 独立回答，但明确警示未获得本地知识库支持，不得伪造引用或声称已经验证；
- **不降级的约束**：系统协议、必要用户状态、现实约束、结构检查、风险限制和重要操作确认仍然生效；
- **高影响事项**：依据不足时降低结论强度并加强警示，无法安全回答时请求补充可靠资料或建议寻求专业帮助；
- **可追溯性**：保存检索结果、支持状态、判断理由、知识引用、模型和协议版本；
- **日期**：2026-09-27。

### DR-028：知识支持程度采用多维判断与校准

- **判断维度**：综合相关性、关键问题覆盖度、资料可信度、情境适用性和重要冲突，不以检索数量或单一向量相似度决定；
- **问题拆解**：先拆分回答所需的关键子问题，再判断知识能否实质支持各部分；
- **冲突单列**：重要冲突作为独立标志，不与知识不足混为一类；
- **判断方式**：使用确定性规则与 AI 评估结合，并保存判断理由，不完全相信生成模型自报的置信度；
- **阈值策略**：第一版不设置跨领域统一阈值，后续使用人工确认的代表性问题集按领域和风险等级校准；
- **参考依据**：设计参考 ARES、RAGAS、CRAG、Self-RAG 及证据充分性与拒答校准相关研究；
- **日期**：2026-09-27。

### DR-029：五库采用共享知识骨架与专用业务表

- **总体结构**：五库是同一 SQLite 数据库中的逻辑业务划分，不建立五个数据库文件；
- **共享骨架**：论文、方案、方法、贴士和协议共享知识身份、版本、来源、分类、标签、关系、证据与文件结构；
- **专用结构**：各知识类型使用专用表，方案阶段和方法步骤独立保存，不采用包含大量空字段的万能表；
- **状态库**：目标、路线、MEL、进度事件、状态快照、复盘和验收使用独立业务表，不作为普通知识条目；
- **溯源关系**：支持、限制、冲突、派生、修订和替代等关系关联具体版本及证据片段，设计参考 W3C PROV；
- **SQLite 规则**：显式启用外键和必要索引，核心表优先使用 `STRICT`，JSON 只承担扩展属性，FTS5和向量索引均可重建；
- **历史保护**：方法、历史版本和关键证据禁止级联物理删除；
- **日期**：2026-09-27。

### DR-030：v1 SQLite 物理字段与旧库迁移策略

- **身份**：正式实体使用本地整数主键，主要实体另有全局唯一 `uid` 用于导入、导出和合并；
- **时间**：统一保存 UTC ISO 8601 时间及必要的原始时区；
- **版本**：知识正文采用不可变版本快照，当前项只保存当前版本引用；
- **结构**：共享知识、各类型专用结构、用户状态与执行数据、基础设施数据分表保存；
- **检索**：FTS5覆盖当前知识版本和主张，向量通过可重建索引文档关联；
- **事务**：知识导入、MEL确认、进度更新和结算均定义完整事务边界，并与审计事件一致提交；
- **旧项目**：保留现有迁移器、外键、WAL及Repository，不修改旧v1迁移；通过新增迁移和迁移报告转入新模型，验证前不删除旧表；
- **日期**：2026-09-27。

### DR-031：整体UI品质、信息架构与真实成就展示

- **总体目标**：Qt Quick / QML界面应精美、精致、现代、丰富且有秩序，不采用默认控件简单堆叠的原型风格；
- **设计系统**：统一管理主题、字体、间距、圆角、阴影、图标、动效和通用组件，支持浅色、深色和减少动画；
- **主要入口**：现在、目标、资料、历史四个一级入口 + 页脚设置；日历与提醒、验收与复盘、AI 助手、首页总览收进统一“高级模式”开关（2026-12-14 修订）；
- **进度边界**：长期覆盖、MEL执行和能力验收分开显示；
- **成就依据**：成就殿堂使用真实完成事件、里程碑和作品，不以虚假积分或压力机制代替业务成果；
- **用户控制**：允许关闭动画和成就提醒，不使用断签归零、排行榜、休息惩罚或完成后自动加码；
- **完整状态**：核心页面必须覆盖空、加载、离线、失败、AI等待、知识不足和证据冲突；
- **无障碍**：颜色不是唯一信号，满足基础对比度、键盘焦点和减少动效要求；
- **日期**：2026-09-27。

### DR-032：C++模块边界与调用接口

- **总体形态**：v1采用模块化单体，不引入微服务；在单一桌面进程内按领域模块隔离代码和依赖；
- **架构原则**：采用端口与适配器思想，依赖方向固定为“表现层 → 应用层 → 领域层”，基础设施层实现应用层或领域层定义的端口；
- **领域层约束**：领域层保存目标、路线、MEL、验收、知识与建议规则，不依赖QML、SQL、网络协议、模型厂商SDK或操作系统API；
- **界面边界**：QML只处理显示和输入，通过页面级ViewModel调用应用用例；列表和树形数据使用Qt Model/View接口，避免上下文属性和C++直接操纵QML对象；
- **应用接口**：用户动作以明确的Command、Query和Application Use Case表达；统一返回稳定结果或持久化任务编号，不向界面泄漏数据库及厂商错误；
- **外部端口**：AI、知识检索、文件、内容提取、通知、凭据、备份、时钟和事务均通过可替换接口接入；
- **事务与外部调用**：数据库事务不得跨越AI、网络、OCR或长时间文件处理；长任务先固化输入版本，再调用外部服务，回写前重新检查输入是否过期；
- **事件机制**：使用类型化领域事件解耦MEL、验收、复盘、知识迭代、通知和成就；一致性处理同步完成，通知、索引与AI任务在提交后异步执行；
- **并发规则**：GUI线程不执行阻塞任务；工作线程不得直接修改ViewModel；每个数据库工作线程持有自己的SQLite连接；取消采用协作式取消；
- **依赖装配**：在Composition Root中使用显式构造注入；现有ApplicationService只作为渐进迁移的兼容门面，不继续扩张为全局业务入口；
- **工程约束**：领域、应用、基础设施、表现和启动装配分别建立CMake目标，并通过依赖检查和替身测试持续验证边界；
- **主要依据**：Qt QML/C++集成、Qt Model/View、Qt线程与异步任务文档，Alistair Cockburn的Ports and Adapters，以及领域驱动设计的分层和领域事件资料；
- **日期**：2026-09-27。

### DR-033：MEL子系统首次正式交付必须完整

- **问题**：先交付只包含基础创建、进度和结算的最小MEL，再逐步补充其他能力，还是第一次正式交付即完成v1定义的完整MEL闭环；
- **决定**：MEL子系统第一次正式交付即完成v1范围内的完整闭环，不发布只有骨架、空接口或占位页面的简化MEL；
- **完整边界**：包括目标与路线依据、五库与全文/向量混合检索、AI知识校准与降级、逐任务方法、可配置周期、进度与内容地图、图片和链接内容摄入、日历提醒、提前及逾期结算、能力验收、保持抽查、复盘、子问题检测、下一轮生成、历史记录、真实成就、用户确认、审计、备份恢复及必要的异常状态；
- **实施方式**：允许按依赖关系分成多个内部提交和测试阶段，但这些中间阶段不可被标记为正式完成；只有完整验收通过后才能交付；
- **范围边界**：本决定不扩大 `scope-v1.md`；其中明确列为v1不实现的开发者批量脚手架、复杂知识图谱等内容仍不属于首次交付；
- **日期**：2026-09-27。

### DR-034：首次发布为当前需求基线的完整成品

- **问题**：当前已确认功能是否拆成最小版、第二阶段和后续补齐，还是首次正式发布即全部完成；
- **决定**：首次正式发布完成 `requirements.md`、`scope-v1.md` 和本设计文档已经确认且可验收的全部功能；内部允许分步开发和提交，但不以残缺中间版本作为正式成品；
- **工程交付物**：面向开发者的一千多篇文献批量处理脚手架随首次成品完成，复用正式产品的单文献处理核心，但不进入普通用户界面；
- **知识关系边界**：首次成品完整实现SQLite中的分类、标签、来源、证据和知识关系，以及全文/向量混合检索；不为追求“完整”而额外引入没有查询和性能依据的专业图数据库；
- **范围解释**：“全部”指当前基线中已定义的学习领域功能，不包含尚未完成需求分析的健康、饮食、睡眠、运动、多用户、移动端、穿戴设备和复杂跨领域决策；这些方向仍受领域中立和可扩展性原则保护；
- **交接要求**：文档必须让不了解项目的开发者或AI识别权威文件、唯一代码目录、当前基线、已完成项、下一实施项、禁止事项和验收门禁；
- **日期**：2026-09-27。

### DR-035：43个研究方向复用七种通用工作流程

- **问题**：43个研究方向是否分别建立独立业务系统，还是映射到少量可组合流程；
- **决定**：43个方向全部建立产品角色与流程映射，但不建立43套重复代码；系统采用目标与规划、周期执行与复盘、状态与趋势、习惯与行为改变、知识与建议、生活资源与事务协调、健康安全与专业转介七种通用流程；
- **多重映射**：一个方向可以有一条主流程和多条辅助流程；系统工程、可访问性和文化公平等横向方向可以作用于全部流程；
- **领域扩展**：使用可版本化 `domain_manifest` 描述数据、触发、知识过滤、安全、确认、保留和适配器要求；新增方向优先增加清单、知识和适配器，不改写公共核心；
- **内容边界**：流程定义系统怎样记录、检索、建议和反馈，具体学习、睡眠、饮食、运动等方法仍作为知识数据进入，不写死在代码中；
- **安全边界**：所有方向使用S1至S3分级；高影响和敏感方向执行最小收集、明确授权、风险提示、严格审计和专业转介限制；
- **详细映射**：以 `domain-workflow-mapping-v1.md` 为准；
- **日期**：2026-09-27。

### DR-036：状态采用基本层、十类拓展层与事件历史

- **问题**：状态库是否只保存学习进度，或把全部个人因素压成固定问卷和单一分数；
- **决定**：状态分为基本状态和十类拓展状态；复盘约每三天全面核对，周期内通过用户反馈、经授权的聊天候选和本地可观察事件实时追加；
- **时效**：每条状态保存来源和描述时间范围，查询区分当前、上次已知、过期和未知；未回答不等于无变化；
- **作用**：计划先由基本状态确定直接需求，再由拓展状态修正负荷、方法、节奏、提醒和休息；正式变化由用户确认；
- **校准**：分别保存执行完成、目标达成、能力验收、计划偏差和主观负荷，以预测—实际—反馈形成个人校准，不生成无法解释的总分；
- **日期**：2026-09-27。

### DR-037：产品采用纯本地运行并直接连接用户选择的第三方

- **问题**：Personal OS 是否需要项目自建服务器、远程数据库或账号中心承载业务；
- **决定**：所有核心业务、数据、知识、检索和个人状态在用户设备本地运行，基础知识以本地包交付，不建设 Personal OS 自有业务服务器；
- **网络边界**：仅在用户配置并触发外部 AI、链接摄入或联网检索时，本地适配器直接访问相应第三方；不得经项目中转服务器或秘密后台联网；
- **降级**：网络或外部 AI 不可用时，现有本地能力保持可用，AI相关任务依照持久化队列和透明降级规则处理；
- **日期**：2026-09-27。

其他具体技术方案尚待逐项确定。

---

## 8. 文档维护规则

本次补充对齐文档集v1.1：领域配置与参数决策以 `domain-configuration-design-v1.md` 为详细契约。采用共享本地能力、版本化配置、知识检索、AI候选、本地校验与用户确认；参数可为区间或未知，必须保留依据。聊天、独立状态记录和知识查阅不强制创建MEL。配置不能启用未实现能力或自行扩大专用领域范围。

**DR-038（2026-09-27，已确认）**：采用上述领域配置机制，本地JSON清单参照JSON Schema 2020-12验证；不引入完整DMN引擎、任意脚本或服务器。配置字段、调用职责、版本回退及DC-01至DC-09验收见详细契约；属于DD-001部分产出，尚未实现。

- 已确定内容标记为“已确认”；
- 尚待讨论的内容标记为“待设计”；
- 需要通过原型或实验判断的内容标记为“待验证”；
- 新设计不得改变 `scope-v1.md` 的基线范围；
- 如果设计发现需求冲突，应返回需求文档处理，不得自行改写用户需求；
- 设计变更应记录原因及影响范围。
