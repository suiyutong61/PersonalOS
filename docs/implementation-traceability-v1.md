# Personal OS v1 实施追踪与变更门禁

> 文档状态：统一文档集基线 v1.3（首次完整成品；2026-12-14 初始化/四入口/快速记录修订）  
> 更新日期：2026-11-21（R3.2 进度语义修订，实现验证中）  
> 关联文档：`requirements.md`、`scope-v1.md`、`architecture-v1.md`

---

## 1. 实施基线

- **唯一代码主目录**：`PersonOS 主仓库`；
- **同步副本**：`GitHub 发布仓库` 只能由主目录同步，不得反向覆盖；
- **当前代码基线**：Git 分支 `v1.0`，提交 `3eae9a0`（设置页补编辑连接与设为默认，新增迁移 v8 is_default）；
- **已验证事实**：当前 Qt 6.11.2 / MinGW 13.10 环境重新构建成功，44 个 CTest 测试全部通过（构建目录 `build/v1_Desktop_Qt_6_11_2_MinGW_64_bit_Debug`）；
- **旧代码定位**：现有每日计划、任务、状态、复盘、AI 适配器、SQLite 迁移和测试是可复用基础设施，不是 v1 新架构的最终业务模型；
- **迁移纪律**：迁移 v1、v2 已发布，不修改；新结构从后续迁移版本追加，旧数据保持可读取并保留迁移报告。

## 2. 开发顺序

1. 文档基线与追踪门禁；
2. 模块边界：按领域、应用、基础设施、表现和启动装配拆分 CMake 目标，保留旧门面作为临时兼容层；
3. 完整数据底座：一次性完成目标、路线、MEL、五库、内容地图、验收、保持抽查、提醒、审计、成就和备份所需的正式数据模型与追加迁移；
4. 完整知识与 AI 能力：完成五库、文献转方法、全文与向量混合检索、知识支持程度、双通道响应、异步任务、知识不足降级和多模型网关；
5. 完整内容摄入：完成文本、PDF、图片/OCR、网页或视频链接的适配器流程、来源记录、用户确认、失败回退和版权边界；
6. 完整 MEL 闭环：初始化 → 目标与路线 → 用户确认 → MEL → 进度与内容地图 → 提醒 → 结算 → 验收与保持抽查 → 复盘与子问题检测 → 下一轮；
7. 完整用户体验：完成设计系统、长期目标与 MEL 双层进度、日历、历史、真实成就、AI 助手、知识库和设置页面及全部异常状态；
8. 完整质量保障：完成凭据安全、日志审计、备份恢复、离线与故障降级、性能基准，以及三个连续 MEL 的端到端验收。

以上编号表示内部开发和验证顺序，不表示允许交付残缺功能。MEL 子系统第一次正式交付必须满足 `requirements.md`、`scope-v1.md` 和 `architecture-v1.md` 中与完整闭环相关的全部要求；不得把向量检索、链接内容摄入、提醒、验收、保持抽查、复盘、历史成就或必要的安全与降级能力仅做成空接口后推迟实现。开发期间允许形成不可发布的中间提交，但对用户宣称“完成”前必须整体通过验收。

**补充项（2026-09-27 决定，已于 `11e6bd2` 完成）**：保持抽查/遗忘调度属于 R3 MEL 闭环，已作为 IMP-003 补充项实现（连同长期内容地图、复盘问卷与个人校准最小闭环），未推迟到 IMP-008/IMP-009。调度算法参数一律由调用方从论文库、方法库或领域配置解析传入并须带来源标识（basisSource），公共核心不写死曲线、间隔或统一周期。

## 3. 需求—设计—实施追踪

| 需求 | 设计依据 | 首要实施产物 | 验收与回归测试 | 当前状态 |
|---|---|---|---|---|
| R1 目标与路线 | 架构 4.3.1–4.3.3、DR-017/018、DD-001 §3/5/6 | Goal、Route、RouteNode 用例与仓储端口 | 目标拆分、依据、确认、调整测试 | 已实现（b72ecc4）：Goal/Route 用例与仓储（层级无环、候选确认、版本只追加、乐观并发）。AI 生成路线端到端接线已完成（cfa6129：知识校准→AI→契约/硬约束校验→候选→决策记录）并测试。**路线确认决策接线已补全（2026-09-30）**：`RouteUseCases::confirmRoute` 可选注入 DecisionStore（默认 nullptr 兼容历史调用点），确认后把该路线最新 Pending route_proposal 决策标记为 accepted 并写入 selected_json；无匹配记录跳过不阻断 |
| R1 概念层与主交互恢复 | requirements R1.1–R1.5、scope-v1 §4.2、架构 §4.3.1/DR-017 | 宏伟目标→科目拆解→依赖/并行路线→确认；内容地图退出规划主流程 | `tst_ai_planning` 科目语义、关系提示与持久化；QML smoke/ui-check | 已实现（2026-09-29）：目标页收敛为三步引导；删除主流程中的创建目录/添加节点/手工草案按钮；路线候选保存科目说明及 `start/after/parallel`、`depends_on`，并以科目顺序投影给用户 |
| R1 多层交互与用户介入 | requirements R1.1/R1.4/R1.5、10.8 | 大目标列表、详情、新建、路线、科目详情分层；用户意见进入路线候选上下文 | `tst_ai_planning` 用户意见注入；`tst_goal_route`；QML smoke/ui-check | 已实现第一阶段（2026-09-29）：五层导航和返回/刷新；新建目标保存说明；生成/重新生成路线均可带用户意见；科目资料绑定仍待独立数据设计，不冒充已完成 |
| R1 路线粒度控制 | requirements R1.4、架构 §4.3.1/4.3.3 | 3～5 个粗阶段；细内容内聚到阶段；最新候选投影 | `tst_domain_runtime` 阶段数硬校验；`tst_ai_planning` 粗阶段提示、关系与 `key_contents` 持久化 | 已实现（2026-09-29）：AI 提示与程序校验双门禁；旧候选保留但不在当前路线重复展示 |
| R1 路线关系可视化 | requirements R1.4/R1.5、架构 §4.3.1 | 依赖有向图、箭头、并行同层、节点详情入口 | QML smoke、ui-check | 已实现（2026-09-29）：从最新路线阶段 `depends_on` 动态计算图层和连线，不写死路线内容；旧卡片列表退出路线主展示 |
| R1 路线说明与干预 | requirements R1.4/R1.5、10.8 | 图后逐阶段说明；用户意见进入 AI 调整；新候选须用户确认 | QML smoke、ui-check | 已实现（2026-09-29）：页面顺序为关系图→文字说明→AI 对话调整；展示最近一次用户意见与处理结果，复用正式路线生成/审计管线 |
| R1 阶段详情 | requirements R1.4/R1.5、10.8；用户决策（2026-09-30）：资料=AI 推荐+逐条确认、详情整版确认版本只追加、离线只读+引导、本期不做阶段完成状态 | 迁移 v11 route_stage_detail_v11/route_stage_material_v11；RouteRepository 阶段详情端口；stage_detail_v1 契约；AI 生成/确认/资料用例；GoalRoutePage 第 4 层 | `tst_stage_detail`；`tst_ai_planning` 阶段管线；`tst_domain_runtime` 校验分支；QML smoke/ui-check | 已实现（2026-09-30，37229cd/f204a22/029c463/7656e8b+）：迁移 v11（版本只追加、资料 upsert 保持 accepted、无知识外键）；stage_detail_v1 契约与硬约束（数量门禁双写）；generateStageDetail 管线（路线确认门禁、资料子集同源校验、全成功才写、决策记录+审计）；确认/资料用例（markDecision 接线）；VM 阶段层与 QML 第 4 层（判断走 kind/retractable 角色、离线引导、路线未确认引导）；全量 49/49 + ui-check。阶段完成状态与 MEL/验收联动留待后续 |
| R2 子问题检测 | 架构 4.3.2–4.3.3 | 状态快照、问题检测与干预建议用例 | 多原因、用户纠正、无羞辱性反馈测试 | 状态时间线已实现（12aba40，16 项定义+事件 TTL）；已实现（07eee07）：四类检测规则、多原因假设与中性表述、状态事件落库、幂等去重；首页刷新触发（参数来自领域清单） |
| R3 MEL 闭环 | 架构 4.3.4–4.3.7、4.8、DR-019–022、DD-001 §4/10/13 | 完整MEL、任务方法、进度与内容地图、提醒、结算、验收、保持抽查、复盘、下一轮、历史和成就 | 三个连续 MEL、提前完成、逾期结算、验收、保持抽查、提醒、降级和历史展示测试 | MEL 状态机/进度事件/结算幂等（4f00a22）、复盘（12aba40）、三档验收（9aafe87）、提醒与历史成就（766e3ca）、保持抽查/遗忘调度（11e6bd2：参数带依据、到期候选、推迟不判降、关闭非关键抽查）、长期内容地图（11e6bd2：确认门禁、覆盖率口径、追加式事件+幂等）、九页 UI 与 MEL 页命令（5484e98）均已实现；逐任务方法建议端到端（cfa6129）与三个连续 MEL E2E（b00590a）已完成 |
| R3 AI 确认式进度更新 | requirements R3.2/变更记录 8、架构 4.3.4/DR-019、DD-001 §5.2 | 用户自然语言汇报；AI 候选含逐任务状态/比例、总进度、内容/耗时、下一步和完成建议；前后对比；确认/要求修改/放弃；单 Pending、修订失效、事务与幂等 | 契约缺字段/非法 task_uid；不确认不写入；确认原子落地；重复确认；陈旧候选；完成建议需确认；QML 无手工进度入口 | **已实现（2026-11-21 起按 v1.2 语义；工作树未提交，HEAD 6781292）**：原始汇报先本地存 `progress_events_v4`（`unit=report`），AI 失败可原样重试；`progress_interpretation_v1` 只输出准则 `met/not_met/unknown`、可空耗时与判断点，**不输出正式百分比或任务状态**——"实施产物"列原先的"AI 候选含逐任务比例/总进度"写法已被 v1.2 取代（requirements R3.2 与变更记录 8）；用户逐任务勾选后由程序在事务内按准则权重 × `planned_effort_min` 投影，未提及/未选任务不变，暂停态自动 `paused→active→execution_complete`；MEL 页展示原文、判断点、逐项证据与重试，手工百分比入口已移除；独立验收页接入 结算→出题→自评→确认→复盘。代码位置：`AiPlanningUseCases.cpp`（1494/1505）、`ContractValidator.cpp`（80/175）、`DecisionValidator.cpp`（171）。验证：`tst_ai_planning` 进度/解释/重启回归，全量 CTest 49/49（2026-11-27 构建） |
| R4 五库与协议 | 架构 4.5、DR-003–014、029/030、DD-001 §7/8、数据库设计 §5/6 | 五库共享骨架、专用表、版本、来源、方法转换与检索端口 | 导入、冲突、撤销、来源、检索、恢复、复合写入回滚测试 | 已实现五库共享骨架、不可变版本、never_delete、FTS5、受管文件、混合检索、知识不足三档、文献转方法；通用知识导入和版本追加已使用可嵌套事务，条目/来源/版本/指针/FTS/详情/步骤失败整体回滚，故障注入通过。**混合检索向量通道已接线（2026-09-29，61e9cc6）**：本地零成本——导入/加版本时经 EmbeddingPort（embedDocument passage 前缀）写入 embedding_records_v6（field_code="main"，同 owner 同模型只保留当前内容指纹一行），检索向量分支按注入模型隔离、排除 domain 行、按 eligibility（status/库类型/领域）过滤，词法 bm25 改 sigmoid 归一化到 (0,1) 后跨通道按 finalScore 重排；领域向量持久化到同表（owner_type="domain"，指纹一致时直接装载免每次启动重算，不一致自动重算重写）；向量不可用全程降级不阻断（DR-013）。**存量回填与重建入口（2732899）**：EmbeddingBackfill 增量回填（缺行断点续作、限量分批、失败跳过）、启动后台预热+回填、设置页「重建向量索引」（清空→全量回填→重种领域行）、AI 规划管线检索注入本地 provider 优先 |
| 开发者文献批量脚手架 | 架构 4.5.1、4.5.3、DR-004/005/009 | URL/本地文件批处理、断点续作、去重、提取、错误报告、抽查和知识包导出 | 代表性批次、失败恢复、重复输入、与单文献核心一致性测试 | 真实索引、跨方向抽样、多地址回退、下载报告/退避、Poppler/OCR、NCBI BioC、原件资产及 `--analyze` 已实现；报告含成功率、方向覆盖、格式/提取器、失败分类及 AI 分阶段摘要。43 方向、938 篇解析通过；真实批次 24 候选成功 15 篇/15 方向，5 PDF + 10 BioC，原件共 9,648,322 字节，断点通过。报告可复现能力已完成（QSaveFile 原子写入 + `.sha256` + `run_metadata`，写失败退出码 4；PMC10423495 真实冒烟 Get-FileHash 一致，44/44 CTest）。索引解析三处静默缺陷已修复（`### NN.M` 追加批次编号错位、URL 标签链接垃圾地址、href 空格截断），重复编号警告如实上报（07 号 10 条）；真实语料 11/11 测试断言 43 域 938 篇、03/04 编号连续、URL 全部干净。PubMed ID 官方全文回退已完成（elink PMID→PMCID + BioC/Europe PMC fullTextXML/渲染，`europe-pmc-fulltext-xml` 提取器与 `structured_xml` 分类；真实 PMID 冒烟成功与如实失败各一例）。真实 OCR、真实厂商模型和 AI 验收尚未完成 |
| 真实论文 AI 分析 | requirements R4.1/R4.4.1、架构 4.5.1 | 结构化论点、适用范围、局限、可信度、候选方法/贴士、证据片段、模型与提示词版本 | 契约缺字段重试、无证据拒绝、候选状态、来源关系、不可变版本、长文分块、撤销、事务回滚测试 | `paper_analysis_v1` 与 `PaperAnalysisUseCases` 已实现并接入 `corpus_scaffold --analyze`：长文分块/块级幂等/证据块定位，分析草稿、证据、候选及关系以单事务提交；可非破坏性撤销候选并保留草稿/证据审计；执行前强制模型门禁。**真实模型验收已完成（2026-09-28）**：deepseek-v4-pro 真实 API，15 篇文献 15/15 完成、0 失败，28/28 分块，218 证据片段+链接、60 候选方法+49 候选贴士、109 条 derived_from，模型/提示词版本与报告哈希齐备（real-ai-15-v4） |
| R5 主动建议 | 架构 4.3、4.8 | 触发策略、静默规则、用户反馈记录 | 触发频率、关闭、稍后处理和确认测试 | 已实现（07eee07/cfa6129）：检测事件触发待确认建议、安静窗口静默、上限、接受/拒绝/稍后处理；首页刷新触发 |
| R6 AI 决策与分配 | 架构 4.4、DR-015/016/027/028 | AI 网关、结构验证、知识支持标记、异步任务队列 | 缺字段、超时、知识不足、用户确认和降级测试 | 已实现（205c2f7/d95a864）：检索与三档规则（12313b4）、AI 网关、结构验证与重试、决策记录、内容摄入状态机、论文转方法；AI 端到端规划管线已实现（cfa6129：路线/MEL 候选、逐任务方法建议、咨询；本地 HTTP 契约测试） |
| 隐私、凭据、备份 | 架构 4.4.1、4.7、4.9、DR-025/026 | CredentialStore、审计、备份恢复接口 | 凭据不落库/日志、备份校验、恢复失败回退测试 | 凭据已实现（IMP-006a WindowsCredentialStore，SQLite 仅存引用）；备份恢复已实现（IMP-007 VACUUM INTO+SHA-256 校验、篡改可检出）；审计事件真实写入已实现（2126e6f）；安全审计（b00590a）；备份恢复切换已实现（0c353da：RestoreService+DatabaseManagerSwitch，tst_restore） |
| 模型连接测试门禁 | 架构 4.4.1、DR-025 | 认证、结构化输出、声明能力探针、持久化测试事实、启用门禁 | 成功/失败/embedding 必需、模型变化、QML 冒烟 | v7 追加 `ai_connection_tests_v7`；ModelConnectionTestService 测试文本 JSON 和可选 embedding；设置页提供测试按钮，只有当前模型最近整体通过才能启用；重复保存同服务商+模型返回稳定 Conflict 错误且不泄露数据库约束原文（f9fef2b）；真实厂商门禁已验收（2026-09-28，deepseek-v4-pro，13:32Z）；Provider 在 Windows 改用 WinHTTP 规避 CDN 风控误拦（ec9cb9d）；设置页全生命周期补齐编辑/设为默认/删除（3eae9a0，迁移 v8 is_default+部分唯一索引）；真实 AI 批量分析验收已完成（real-ai-15-v4，15/15） |
| UI 与可视化 | 架构 4.1、DR-031/032 | 页面 ViewModel、设计系统、目标/MEL双层进度和历史成就 | 核心任务、空/失败状态、键盘、对比度和减少动画测试 | 已实现（5484e98）：设计系统、九页与 9 个页面 ViewModel、双层进度分开展示、旧门面退役；tst_qml_smoke 离屏加载九页、ui-check 通过、对比度/焦点环/减少动效随设计令牌与组件落地 |
| 43方向领域映射 | `domain-workflow-mapping-v1.md`、DR-035 | 七种通用流程、领域清单、产品角色和S1–S3安全等级 | 43项覆盖检查、跨流程场景、安全边界和新增方向扩展测试 | 初始映射已完成；学习领域清单（domain_manifests/能力/决策点）已入库（b72ecc4）；领域配置运行时已实现（b611a2b：DomainRegistry 清单校验/能力白名单/参数解析、StateContextBuilder 时效三态、DecisionValidator 硬约束）；清单含检测/建议/周期参数规格 |
| 基本与拓展状态 | R4.3、架构4.3.3.1/4.5、DR-036、DD-001 §6、数据库设计 §4 | 状态事件、十类拓展状态、复盘问卷、状态快照、计划预测与个人校准 | 来源与时效、缺失值、聊天授权、三天复盘、周期内更新、计划影响和用户确认测试 | 已实现（12aba40）：状态定义种子（基本+十类共16项）与事件时间线；复盘问卷提交已实现（11e6bd2：问卷种子 16 项、可跳过/可修改、跳过不视为确认）；个人校准最小闭环已实现（11e6bd2）；计划预测写入已补全（c7f4aff：AI 生成 MEL 候选时写预测，校准闭环不再跳过）；聊天授权提取已实现（5f3c4eb：CaptureConversationState 授权开关/敏感确认/最小收集，tst_conversation_state） |
| 纯本地运行 | NFR 10.3.1、架构4.7、DR-037 | 本地数据库/文件/索引/知识包及直连第三方适配器 | 无自建服务器依赖、离线本地功能、未授权不联网和第三方直连测试 | 架构边界已确认 |

## 4. 变更门禁

本次补充对齐文档集v1.1：领域配置与参数决策以 `domain-configuration-design-v1.md` 为详细契约。采用共享本地能力、版本化配置、知识检索、AI候选、本地校验与用户确认；参数可为区间或未知，必须保留依据。聊天、独立状态记录和知识查阅不强制创建MEL。配置不能启用未实现能力或自行扩大专用领域范围。

新增追踪：DR-038 → DomainRegistry、状态上下文、检索协调、决策校验、配置导入回退与个人校准 → DC-01至DC-09。物理字段与C++接口边界已由DD-001冻结；v3–v6 迁移与学习领域清单已实现（IMP-001/002），DomainRegistry 等领域配置运行时已实现（b611a2b，见追踪表 43方向行）。

DD-001详细设计追踪：`dd-001-detailed-design-v1.md`定义代码边界、MEL状态机、用例/端口、事务、异步任务、调用链和E2E-01至E2E-18；`dd-001-database-schema-v1.md`定义v3–v6字段、约束、索引、迁移恢复和DB-01至DB-09。实现不得遗漏或用占位接口替代。

每个代码变更必须在提交说明或对应工作记录中回答：

1. 关联哪个需求编号、范围章节和架构决策；
2. 是否新增或修改数据库迁移；若是，是否保持旧数据与旧迁移不变；
3. 是否影响 AI 外发数据、用户确认、审计、隐私或跨线程访问；
4. 新增或更新了哪些自动化测试；
5. 是否引入了具体课程、考试、平台、模型或固定周期等不应写死的业务内容。

没有上述答案的变更不得视为完成。

## 5. 给后续开发者和 AI 的执行规则

- 先读三份基线文档和本文件，再改代码；
- 不推倒重写；优先保留经过测试的 Qt、SQLite、迁移、Provider Adapter 与测试基础设施；
- 不把旧的 `daily plan` 直接扩张为 MEL；应通过新模型、新用例和新增迁移完成替换；
- `ApplicationService` 只能作为渐进迁移兼容门面，不再添加新的核心业务职责；
- 不修改已发布迁移，不删除旧方法、旧知识版本、历史状态或审计记录；
- AI 可以分析和生成候选内容，但不能绕过结构验证、知识来源标记和用户确认直接改变正式数据；
- 当需求、设计和旧代码冲突时，以最新需求与架构决策为准，并先更新本追踪文件说明迁移方式。
- 当前首次成品范围内不存在“留空接口以后再实现”的交付方式；内部可以分步开发，但全部追踪项通过验收前不得宣布成品完成。

**2026-10-01 R3/UI 复查补充**：MEL 闭环新增候选草稿确认、执行完成/逾期回显、按当前 MEL 隔离进度建议、用户归属与执行状态门禁、仅 Pending 可采用、AI 成功后再清空输入及防并发；提醒新增 UTC 绝对时刻比较和投递前规则/MEL 资格重检；激活/关闭状态与事实时间戳合并为单次乐观锁更新。验证覆盖 `tst_ai_planning`、`tst_operations`、`tst_mel`、`tst_e2e_three_mels`、QML smoke 与 ui-check；全量 49/49。

## 6. 2026-11-21 R3.2 进度语义修订（实现验证中）

| 需求 | 设计依据 | 实施产物 | 验收与回归测试 | 当前状态 |
|---|---|---|---|---|
| R3.2 原始汇报与 AI 解释分层 | requirements R3.2；scope §4.6；架构 §4.3.4、DR-016/019；DD §5.2.1 | `progress_event_v4(unit=report)` 原文追加、`recordProgressReport/reviewSavedProgress`、`progress_interpretation_v1`、逐项确认、程序按准则与计划工作量加权投影；旧 v2 独立兼容 | AI 失败原文保留/重启恢复/重试不重复、unknown/null minutes、非原文证据与 AI 权威字段拒绝、多任务计划权重、未提及任务不变、同报告二次采用拒绝、旧基线保留、全选做拒绝、暂停态自动恢复后完成、QML smoke/ui-check | **实现与当前工作树验证通过（2026-11-22）**：全量 CTest 49/49、ui-check 退出码 0；无新迁移，latest 12。真实模型在线解释未验证；候选中的 `method_suggestions` 仅在页面展示，不自动绑定。 |
| 外部数据回放（辅助） | OULAD 官方 CC BY 4.0；fixture README；DD §5.2.1 | 100 学生/6 assessment/494 提交固定样本（24 条未通过）；真实权重映射计划分钟；缺失 Exam 保留 unknown | `openDatasetOuladProjection` 24/24 + `openDatasetOuladAssessmentLifecycle`（6/6 item 确认、Exam=not_applicable）；全量 49/49；ui-check 0 | **通过（2026-11-23）**。仅验证真实分数与权重下的确定性投影，不验证自然语言 AI 解释；未使用 VLE click 伪造实际分钟。 |
| R3.4 独立能力验收闭环 | requirements R3.4；架构 DR-022；DD §5.2.2 | `submitted_at` 边界、逐题全量覆盖/重复/跨卷/未提交拒绝、结果 `item_id` 回读、Review 页本地模板出题→隐藏参考作答→三档自评→确认→复盘，显式“不验收”分支 | `tst_assessment` 生命周期与四类非法评分、评分乐观锁冲突事务回滚、确认后 item UID 对齐；QML smoke 真实 user/MEL/review 数据加载 + ReviewViewModel 创建/重复创建/作答/三档评分/确认/跳过/关闭守卫命令链；全量 CTest 49/49、ui-check | **实现与自动验证通过（2026-11-22）**：create/submit/score/confirm 事务化，create 即发布；复盘绑定当前 MEL，collecting/待验收禁止关闭，历史半成功可重开；MEL 候选+预测+决策同事务。页面仍未人工点击走通；AI 出题未实现，页面如实标为本地模板；问卷转 StateEvent 未接线。 |

---

## 7. 2026-12-14 首次初始化第一阶段（方向来自讨论稿，尚未进入正式基线）

> 状态：实现并自动验证通过，工作树未提交；**正式基线 requirements/scope/architecture 未改**。方向来自 `onboarding-core-interaction-design-v1.md` A03/A13.4 与用户 2026-12-14 指示；进入正式基线前的冲突清单见 `onboarding-phase1-implementation-notes.md`。

| 需求（待编号） | 设计依据 | 实施产物 | 验收与回归 | 当前状态 |
|---|---|---|---|---|
| 首次初始化 A 段访谈 | onboarding 讨论稿 A03.3、A13.4-1/2 | 迁移 v13 三表；`OnboardingUseCases`（Q01–Q10 目录/校验/跳过语义）；`SqlOnboardingRepository`；`OnboardingViewModel`；`OnboardingPage.qml` | `tst_onboarding`：目录与必答、跳过不伪造事实、逐题保存与退出续答、老用户不强制 | **已实现（未提交）** |
| 个人基线与推测反馈 | A03.4 / A03.8 / A10.5 | `deriveBaseline`（明确/推测/未知三分）；`baseline_feedback_v13` | 反馈落库并覆盖同一条、无效 verdict 拒绝、重载后保留 | **已实现** |
| 首个小行动与“先开始” | A03.4、A04.10、A13.4-3 | 3 个确定性草案（换一个行动可循环并保存）；`confirmStart` 创建 active `goals_v3` + active `mels_v4` + 1 个 required 任务；重复确认幂等 | `tst_onboarding`：确认前 0 目标 0 计划、确认后各 1、重复确认不增加、已有数据老用户分支 | **已实现** |
| 轻量首页 | A07.3 | `LightHomePage.qml` + VM `light*` 属性；无九页导航，仅保留完整工作台入口 | `appPersonOS --ui-check` 三态临时库退出码 0；`tst_qml_smoke` | **部分实现**：只读展示；快速记录/休息/阻碍属第二阶段 |
| B 段深入访谈 | A03.6、A13.4-2 | `bQuestions` Q11–Q29（19 题，全选答）；迁移 v14（`phase`/`b_step`/`b_completed_at`）；VM `startDeepInterview`/`returnToBaseline`/`finishDeepInterview`；基线 v0.2 `deepFacts` | `tst_onboarding`：19 题目录、从保存题号续答、中途返回保留答案、完成升 v0.2、Q13 决定任务粒度（15 分钟） | **已实现（未提交）** |

验证：`tst_onboarding` **12/12**；全量 CTest **50/50**；ui-check 退出码 0（wizard / baseline / lightHome / B 段 wizard 均为临时 `PERSONOS_DB_PATH`）。未触碰真实用户库。未提交。

---

## 8. 2026-12-14 第二阶段：四入口导航与快速记录（实现先行，正式基线待同步）

> 状态：实现并自动验证通过，工作树未提交。`requirements 10.8` / `architecture 4.1.2` / `DR-031` 的九入口表述与 `requirements R3.2` 的“仅 AI 解释”表述**尚未同步修订**；偏离记录见 `now-page-and-quick-record-notes.md`。

| 需求（待编号） | 设计依据 | 实施产物 | 验收与回归 | 当前状态 |
|---|---|---|---|---|
| 四入口导航 | A07.1、A13.3 主导航 | `Main.qml`：现在/目标/资料/历史 + 页脚设置；高级模式（QSettings）展开日历/验收/AI/首页 | `tst_qml_smoke`；`--ui-check` 已有数据库 exit 0 | **已实现（未提交）** |
| “现在”下一步 | A07.3 | `NowViewModel` + `NowPage.qml`：active MEL 首个未完成任务、完成准则、预计分钟、当前进度、任务列表；全部必做完成 → `completeExecution`；执行完成/逾期/待验收/待复盘 → 结算入口卡片 | `tst_now`：下一步选择、任务列表、确认执行完成进入待结算、无活跃计划空态 | **已实现** |
| 快速记录（勾选准则/分钟） | A05.2–A05.3、C3 方向 | `recordTask`：`MelUseCases::recordProgress` 1.0 + `unit=minutes` 事件；只记分钟不改进度 | `tst_now`：完成写 progress+minutes、只记分钟保持 0.0 | **已实现** |
| 休息 / 阻碍 / 无进展 | A05.4 | 迁移 v15 `daily_facts_v15`；`SqlDailyFactRepository`；`NowPage` 三类弹窗 | `tst_now`：三类事实各一行、不改变任务进度、按日计数 | **已实现** |

验证：`tst_now` **9/9**；全量 CTest **51/51**；`--ui-check` 在“已有数据（四入口壳）/ 空库（初始化）”两种临时库 exit 0。未触碰真实用户库。未提交。

---

## 9. 2026-12-14 第三阶段起步：待决定区

| 需求（待编号） | 设计依据 | 实施产物 | 验收与回归 | 当前状态 |
|---|---|---|---|---|
| 待决定区 | A04.7、A06.6 候选隔离 | 迁移 v16 `pending_items_v16`；`SqlPendingItemRepository`；`PendingViewModel` + `PendingPage.qml`；现在页显示条数并跳转；候选任务接受后加入 active MEL（非必做，默认 20 分钟） | `tst_pending`：空态、空标题拒绝、想法类不建任务、候选任务进入计划、丢掉、处理后不再出现 | **已实现（未提交）** |

补充：`PendingViewModel::addCandidate` 作为 AI/复盘/导入候选的统一入区入口（同标题 pending 去重）；**2026-12-14 续：`SqlAiRepository::insertDecision` 在写 mel_proposal / route_proposal / stage_detail 决策后自动插入 pending_items_v16（source=ai，title 取 candidate.title，同标题 pending 去重）**。验证：`tst_pending` **7/7**；全量 CTest **53/53**；`--ui-check` 已有数据临时库 exit 0。

---

## 10. 2026-12-14 第三阶段：短复盘

| 需求（待编号） | 设计依据 | 实施产物 | 验收与回归 | 当前状态 |
|---|---|---|---|---|
| 短复盘 | A05.10、A07.10 | 迁移 v17 `short_reviews_v17`；`ShortReviewViewModel` + `ShortReviewPage.qml`；现在页「短复盘」入口（stack index 11） | `tst_short_review`：空内容/非法下一步拒绝、保存并重载摘要、DB 值正确 | **已实现（未提交）** |

验证：`tst_short_review` 3/3；全量 CTest **53/53**；`--ui-check` exit 0。短复盘尚未与 MEL 结算/下一轮自动联动。

---

## 11. 2026-12-14 文档集基线 v1.3

- requirements 10.8、architecture 4.1.2、DR-031：主导航改为四入口（现在/目标/资料/历史）+ 页脚设置 + 高级模式展开；九页能力不删除。
- requirements R3.2：增补“用户明确陈述的事实（勾选完成准则、实际分钟）可直接记录，由本地程序确定性计算执行投影；AI 解释为可选路径”，保留禁止手工百分比/总进度的限制。
- scope-v1 / requirements / architecture / 本文件头部统一标为 v1.3；`README.md` 同步。
- 对应实现：§7–§10（初始化、四入口/快速记录、待决定区、短复盘）。此前冲突清单 C3/C4 关闭。

---

## 12. 2026-12-14 第四阶段起步：资料收件箱 + 当前在用（仅后端）

| 交付 | 内容 | 验收 |
|---|---|---|
| 迁移 v18 | `in_use_items_v18`（user_id, item_uid, added_at），不复制原件 | `tst_shelf` |
| `ShelfViewModel` | inbox=candidate 知识条目（只读）；inUse=当前在用集合；addToInUse 幂等/校验；removeFromInUse | `tst_shelf` 3/3：计数、加入去重移除、条目状态不变 |

验证：全量 CTest **54/54**。**2026-12-14 续**：新增 `ShelfPage.qml` 接入“资料”入口（stack 12），收件箱候选可加入当前在用、当前在用可移除，底部可回完整知识库（index 7）；`--ui-check` exit 0。**2026-12-14 续**：候选检索隔离——`SqlKnowledgeRetrieval.cpp` 两处资格过滤改为 `status IN ('active','warned')`，`candidate` 不再进入默认召回与支持度计算；全量 CTest 54/54。**2026-12-14 续**：收件箱候选确认/拒绝——`ShelfViewModel::acceptCandidate`（candidate→active）/`dismissCandidate`（candidate→archived），带状态守卫；ShelfPage 每候选加「接受」「拒绝」；`tst_shelf` 通过。**2026-12-14 续**：acceptCandidate 同步把当前版本 status（draft/active/warned）→ active；dismissCandidate 把当前版本（非 superseded）→ archived；`tst_shelf` 断言版本 draft→active。未做：集合/标签。

---

## 13. 2026-12-14 晚：集合与标签（迁移 v19）+ 真实库迁移

| 交付 | 内容 | 验收 |
|---|---|---|
| 迁移 v19 | collections_v19 / collection_items_v19 / item_tags_v19 | tst_collections |
| CollectionsViewModel + CollectionsPage.qml | 新建/选择/删除集合；加入/移出资料；加/去标签；ShelfPage「集合与标签 →」(index 13) | tst_collections 3/3；--ui-check exit 0 |
| 真实用户库迁移 | 备份 _db-backup-20261214/personos-before-v19.db → 临时副本验证 schema 19 → 真实库 --db-check exit 0、schema 19、integrity ok、原行数不变 | 命令输出见 current-development-state 1.28 |

验证：全量 CTest **55/55**。未做：短复盘与 MEL 联动、B 段偏好接入规则、人工点击验收（步骤留给用户）。
---

## 14. 2026-12-14 深夜：短复盘↔MEL 联动 + B 段偏好接入

| 项 | 实现 | 测试 |
|---|---|---|
| 短复盘联动 | submit 时按 next_choice 调 MelUseCases：pause→paused、continue→active、end→cancelled；adjust 不改；状态不允许则只记复盘 | tst_short_review 4/4 |
| Q21 静默时段 | onboardingQuietHoursJson + ReminderService::setGlobalQuietHours + inReminderQuietHours，main.cpp 注入 | tst_preferences 5/5 |
| Q27 AI 授权 | applyBOnboardingPreferences → StateUseCases::setChatExtractionEnabled | tst_preferences |
| Q25 验收偏好 | onboardingPrefersNoAssessment → ReviewViewModel settle 后自动跳过验收 | tst_preferences（helper） |
| Q26 抽查偏好 | **未接入**（无自动创建抽查的触发点） | — |

验证：全量 CTest **56/56**；ui-check exit 0；db-check exit 0（schema 19）。git 未提交。

- **已知缺口（不阻塞）**：Q26 抽查偏好未接入运行规则——现有代码无自动创建抽查的触发点，不硬造；后续有触发点再消费 `onboarding_answers_v13` 的 Q26 答案。人工验收待用户执行（步骤见 state 1.29）。

---

## 15. 2026-12-14 22:1x git 提交与 tag（用户批准）

- commit `8b2ba2c82f644fe7eb0aa425711b39f1e436f2fa`（106 项；提交前 CTest 56/56 通过）
- annotated tag `v1.1.0-20261214`（tag object `8fdcd3e1f308ac35395364a935775306fdfb0e4a`）
- 主仓无 remote，未推送；PersonOSUpload 未同步；回滚点 6781292。

---

## 16. 2026-12-14 深夜：零访谈 / 快速开始（用户批准试验）

- 设计：`quick-start-design-v1.md`；实现：`OnboardingViewModel::startQuickStart()` + `quickMode` 分支（Q03→Q07→Q10→baseline）；QML 欢迎页「快速开始（只答 3 题）」。
- 测试：`tst_quickstart` 3/3（三题直达基线、只有 3 行 answered、未知不伪造、confirmStart→lightHome、重载仍 lightHome）；全量 CTest **57/57**；`--ui-check` 空库 exit 0。
- 提交 `609d564b1d5e849775c25ae68ade66937d747542`；tag `v1.1.1-20261214-quickstart`（`c49fee9e1274f4440113555580c83cd3b9f2d76e`）。前序：`8b2ba2c` / `v1.1.0-20261214`（`8fdcd3e1f308ac35395364a935775306fdfb0e4a`）。

---

## 17. 2026-12-15：学习证据周报 + 导航瘦身 + 文档收敛

- 导航：Main.qml advanced 导航移除「首页总览」；旧 Dashboard 页面保留（不在导航）。
- 学习证据周报：`EvidenceReportViewModel` + `EvidenceReportPage.qml`（NowPage 底部入口，stack index 14）；近 7 天只读聚合 progress_events(unit=minutes/completed)、daily_facts_v15、short_reviews_v17、active mels；导出 Markdown；未记录如实写“未记录不等于没有发生”。测试 `tst_evidence_report` 4/4。
- 文档：notes 合并为 `实施备忘-2026-12-15.md`；旧 notes 与旧状态全文归档 `_archive-20261215/`；current-development-state 精简为 v1.33（含最新人工验收清单）。
- 验证：CTest **58/58**；ui-check（既有/空库）exit 0；db-check exit 0 schema 19。
- git：commit `0b22066800c9a2f4305042892113a734f0025810`；tag `v1.1.2-20261215`（object `bf52f7cddf805f756f22c5c0839b643fb46df53a`）。

---

## 18. 2026-12-15 第二段：AI 使用收据

- `AiReceiptsViewModel` + `AiReceiptsPage.qml`（NowPage 底部入口，stack index 15）：只读 ai_calls_v6 / ai_jobs_v6（provider 只取 display_name/model）：目的/状态/tokens/延迟/时间 + 小计；不展示提示词/响应/哈希/凭据。
- 测试：`tst_ai_receipts` 3/3（空态、聚合与平均延迟、最新在前、不泄露凭据/提示词）；全量 CTest **59/59**；ui-check exit 0；db-check exit 0。
- git：commit `31cb75afe784a556194fc676c25ae1b048582980`；tag `v1.1.3-20261215`（object `35b74c64781037fa71ac6f2d9452ad7a899e0dc6`）。

---

## 19. 2026-12-15 第三段：低能量「今天只做一件事」恢复卡

- NowViewModel：`oneThingActive/oneThingTask*` + `oneThingOptionsModel`；`startOneThing/endOneThing/selectOneThingTask/finishOneThing/logOneThingMinutes`；QSettings `now/oneThingEnabled|Date|TaskUid`，本地日自动失效；不覆写 nextTask*，不判失败、不改计划。
- NowPage：聚焦卡（完成/只记分钟/换成未完成必做/退出）+ 正常内容 `visible: !oneThingActive`；入口在底部按钮行。tst_now 10/10（新增恢复卡用例，QSettings 测试隔离 IniFormat+临时目录）。
- 独立评审：子代理 recovery-reviewer（team task-1，只读）；采纳核心边界建议。
- 验证：CTest **59/59**；ui-check exit 0；db-check exit 0 schema 19。commit `b0275dacf8322e723a495efca1a7f761726caeb9`；tag `v1.1.4-20261215`（object `89c6116ee30c226e01d88efaa562eb4c465c82b3`）。
- 跨窗口讨论：已与 RSI（t-5c50eebe081b）与科研台账（t-acb33955d01c）互鉴“程序判定/语境判断/过程收据三列分列”；智能网课机翻（t-923dc82ece20）问题已排队待回。

---

## 20. 2026-12-15 第四段：验收辅助 + 周报导出 + 底部 Flow

- 一页版人工验收清单 `人工验收清单-20261215.md`（v1.1.4+ 适用；未做=未闭合，不标 done）。
- `EvidenceReportViewModel::exportToDefault()` → `文档/PersonOS/学习证据周报-YYYY-MM-DD.md`；EvidenceReportPage「导出到文件」按钮 + notice；`tst_evidence_report` 5/5（QStandardPaths 测试模式）。
- NowPage 底部入口 Flow 换行。CTest **59/59**；ui-check 既有/空库 exit 0；db-check exit 0。
- commit `4574c45801cb3f03ee5918ce6530e178bb8a6442`；tag `v1.1.5-20261215`（object `1a12806dff8af83ad899dc4bb5f61c627a4c5fc9`）。

---

## 21. 2026-12-15 验收准备：演示库 + 清单消歧 + 验收前修复

- `_acceptance-demo/`：演示库（真实库副本 + 一轮 MEL 改回 active）、`启动验收.cmd`、备份 `personos-real-before-acceptance.db`、`说明.md`；`--ui-check` exit 0。
- 修复：现在页「只记分钟」弹窗误用准则默认勾选 → 按 `completedOnly` 在 `onOpened` 同步并禁用勾选框；只记分钟不改变完成状态。CTest 59/59；ui-check exit 0。
- 清单 `人工验收清单-20261215.md` 更新：验收环境/演示库范围、§2 弹窗、§3 换成、§4 回现在页观察、§7 导出路径。
- commit `77dbb64e5c9685b538ea6be42b1642aff00768ee`；tag `v1.1.6-20261215`（object `ecd8343432e5b91c4c16349b59ef1ca7b9a229e4`）。

---

## 22. 2026-12-16 极简记录/复盘第一刀（v1.2.0，用户回答后）

- 用户五问回答：成功先 A 再 B；不做实验直接开发；旧停因=太麻烦/填太多/界面不顺手；核心痛点=记录/复盘太累；成功现象 5 项（见 `极简记录复盘-方向-20261216.md`）。冻结解除。
- 实现：`NowViewModel::quickComplete/quickLogMinutes`；NowPage 一键「做完了 ✓（按预计 X 分钟）」「只记 15/30 分钟」，原弹窗降为「详细记录…」「其他分钟…」；短复盘文字可选（只选下一步即可保存）、页面重排。
- 测试：新增 `tst_quick_actions` 3/3；`tst_short_review` 4/4；`tst_now` 10/10；全量 **CTest 60/60**；ui-check 演示库/空库 exit 0；db-check exit 0 schema 19。
- commit `522816b0fd1118583d0681a955a740386b8c011d`；tag `v1.2.0-20261216`（object `9111c3c6305ed6a58b76a4480787acca7bf8fcd5`）。

---

## 23. 2026-12-16 17:38 用户改选 B：验收 + 3 天实验；v1.2.1 修复

- 口径 `B实验-3天使用实验口径-20261216.md`；实验库 `_acceptance-demo/personos-experiment-20261216.db`（全新）+ `启动实验.cmd`；`启动验收.cmd` 仍指演示库。
- v1.2.1：`quickComplete` 只记完成、不伪造实际分钟（预计≠实际）；NowPage「做完了 ✓」+ 提示 + 底部「本轮计划 →」→ MelPage；`tst_quick_actions` 3/3；全量 CTest **60/60**；ui-check 演示库/实验库 exit 0；db-check exit 0。
- commit `7d1c9e25ed6f731d4d30572c056c1dd80b1241c3`；tag `v1.2.1-20261216`（object `b550a2ae23ca8a33e100e85030cc7e6b8a38cade`）。
- 用户 17:2x 纠正（复盘/预计/坚持/规划都重要）→ 实验期不新增功能；点选式三问复盘、实际用时轻确认、预计/规划可改、坚持链路列实验通过后第一批。

---

## 24. 2026-12-16 18:0x 欢迎页（每次打开）+ 题量说明

- 用户问「只有 10 个题吗？」→ A 10 + B 19（可选深入）+ 基线反馈；B 段入口在基线页「继续深入访谈」。
- `Main.qml`：`welcomeOpen` / `decideWelcome()` / `dismissWelcome()` + 全屏欢迎覆盖层（欢迎回来、日期、下一步、继续→现在）；`existing`/`lightHome` 启动显示，`wizard`/`baseline` 不叠加。
- 验证：CTest 60/60；ui-check 演示库与全新库 exit 0、无 QML 报错；commit `6d20fe048c5e9cbf63481c6fface87b366ccd925`；tag `v1.3.0-20261216`（object `19d4dbc300c96b2cf6bfe44194c695dcc4c9cafc`）；exe 18:07:04。
- 用户 18:04 在真实库开始初始化（a_in_progress，Q01 skipped）→ B 实验以真实库为准；实验库备用；演示库仅验收。

---

## 25. 2026-12-16 18:1x Q08 改多选 + 问题页面总览

- Q08 `single`→`multi`；deriveBaseline obstacle 用 joinSelected；旧 text 答案兼容；多选补充框占位通用；tst_onboarding 覆盖两项；CTest **60/60**；ui-check 真实库副本 exit 0。
- `初始化问题页面总览-20261216.md`（29 题逐页文案 + 基线 + 快速开始 + 欢迎页）。
- commit `27a15f9464864f1c105685d0cb263c4be3d5652a`；tag `v1.3.1-20261216`（object `438bceaa743f8b8116d6acaa4fa6eadc1479e050`）；exe 18:14:41。

---

## 26. 2026-12-16 18:2x 「先开始」报错修复（v1.3.2）

- 现象：真实库 A 段答完点「先开始」→ `mel insert failed (database is locked 无法获取行)`；goal 已插入 draft，MEL 未建。
- 修复：`friendlyError` 增数据库忙/存储失败中文映射（不暴露英文原文）；`confirmStart` 读语句 `finish()` 收尾、忙时 400ms 重试（最多 4 轮）、建 MEL 后立刻记 mel_uid、重试时复用并激活 draft 目标 / 续推 draft·awaiting_confirmation 的 MEL、失败提示以「先开始」没有成功：… 开头；`markCompleted` 失败改中文。
- 测试 `tst_start_retry` 4/4；全量 **CTest 61/61**；ui-check 真实库副本（baseline）exit 0；commit `6b8c7f4fa1e6e09bcaf0969f8650b8e6a1ef8224`；tag `v1.3.2-20261216`（object `6b47bd9029de654a3b587388b9135d0c1e6f2192`）；exe 18:24:16。

---

## 27. 2026-12-16 18:2x 访谈页响应式宽度 + 宽屏两列选项（v1.3.3）

- `OnboardingPage.qml`：column 取消 780 上限 → 随 availableWidth 铺开（与现在页一致）；选项 GridLayout 宽屏两列（column.width≥1000 且选项>1），窄屏一行一个；A 段、B 段、基线页共用该 column。
- 验证：CTest **61/61**；ui-check 真实库副本（Q16）/演示库 exit 0；exe 18:29:00。
- commit `65735e191f3f2d910666b501b2c8393fe5105fb8`；tag `v1.3.3-20261216`（object `ec788b6b0bc1dc7dc53010f1a994967f51d16dad`）。

---

## 28. 2026-12-16 18:3x 访谈/基线 UI 重做（v1.4.0）

- `OnboardingPage.qml`：宽屏两栏（272 进度 rail + 860 主内容居中；窄屏 780 单栏）；选项自绘选择行（左文字+右 radio/check，hover/选中态）；Wizard 底部操作栏固定于 ScrollView 下方；宽屏隐藏顶部品牌行；基线页共用。
- `Main.qml`：默认窗口 1180×820；诊断参数 `--ui-width/--ui-height`。
- 验证：CTest **61/61**；ui-check 宽屏（真实库副本 Q16）与窄屏 exit 0 无 QML 警告；exe 18:39:59；tag `v1.4.0-20261216`；commit 见 git log 对应提交。

---

## 29. 2026-12-16 18:4x 接入 Qt 自带 FluentWinUI3（v1.5.0，用户选 B）

- 全局风格：`QQuickStyle::setStyle("FluentWinUI3")`（Qt 6.11.2 内置）；CMake 增 QuickControls2 组件与链接；Light palette + Microsoft YaHei UI 字体；Main.qml 显式 ApplicationWindow palette。
- 22 个 QML 的 `QtQuick.Controls.Basic` → `QtQuick.Controls`；AppButton 改原生 Fluent Button 薄封装；OnboardingPage 回滚为单栏居中 860 + 原生 TextField/TextArea + RadioDelegate/CheckDelegate；ThemeTokens 对齐 Fluent 色板与 4/8/8 圆角、24/16/14/12 字号。
- 诊断：`--ui-width/--ui-height/--ui-page/--ui-shot`（离屏截图，main.cpp；offscreen 无 CJK 字体，中文显示为豆腐块属平台限制）。
- 验证：CTest **61/61**；ui-check 真实库副本/demo exit 0；db-check exit 0；exe 18:55:25；commit `96dfc7f4d98b01cb4e49e47034e4dc726082e302`；tag `v1.5.0-20261216`（object `9df37d7fa9da82cd46e4c0fd63f07fb96b1f4c93`）。

---

## 30. 2026-12-16 19:0x 整体等比放大（v1.6.0，用户选定口径）

- `Main.qml`：uiScale=clamp(max(w/1100,h/740),1,1.7)；Toast/RowLayout/flowLoader/welcomeOverlay 包入 uiCanvas（逻辑尺寸=window/uiScale，scale=uiScale，TopLeft）；背景不缩放。默认 1040×790≈1.07×，1600×1000≈1.45×。
- `OnboardingPage.qml`：column 垂直居中 y=max(24,(availableHeight-implicitHeight)/2)。
- 验证：CTest 61/61；ui-check 1600×1000（真实库副本 Q16 + demo）exit 0；db-check exit 0；离屏截图 1600×1000/1040×790/now 页确认铺满。
- commit `77d3387c04a2f378c96bdb07c7aaa2e1b6cfda30`；tag `v1.6.0-20261216`（object `f33f174e052b8a7381037782a3983a5207cb81ff`）；exe 19:03:23。

---

## 31. 2026-12-16 19:1x 孤儿初始化目标认领复用（v1.6.1）

- 根因：首次「先开始」失败时 goal 已插入，但 `saveFirstPlan(goal_uid)` 亦遇忙且被忽略 → 会话 goal_uid 空 → 重试另建一个目标 → 两个同名目标（draft 孤儿 + active）。
- 清理：备份 `_acceptance-demo\personos-real-before-dup-cleanup-20261216.db`；删 goal1（0 引用）；现库 1 active 目标 + 1 active MEL；integrity ok。
- 修复：`OnboardingViewModel::confirmStart` 在 goal_uid 空时先认领「初始化标记 + Draft/Active + 无 MEL」的孤儿目标；saveFirstPlan 失败重试 3 次；新增 `tst_orphan_goal` 3/3；全量 **CTest 62/62**；ui-check（真实库副本+demo）与 db-check exit 0；exe 19:14:18。
- commit `e4411c176b4aa3aa91aafc90407ed33629a0d575`；tag `v1.6.1-20261216`（object `91000dbd941431f4b01c86488abc1cbc4b9934b5`）。

---

## 32. 2026-12-16 19:2x 首用 3 步引导 + 3 分钟上手文档（v1.7.0）

- 触发：用户「自己都不知道该怎么用」。实查真实库有 1 条 19:15:38 的 started/0 分钟事件（详细记录未勾完成直接保存）。
- `NowViewModel`：Q_PROPERTY showGuide（QSettings now/guideDismissed；m_hasActiveMel||m_planOpen 时可见）+ Q_INVOKABLE dismissGuide/reopenGuide；`NowPage` 顶部引导 Card + 底部「怎么用」按钮。
- 文档：`docs2/PersonOS-3分钟上手-20261216.md`。
- 验证：CTest 62/62；ui-check 真实库副本（1600×1000 Now 引导卡截图目检）与 demo exit 0；db-check exit 0；exe 19:19:58。
- commit `2db8fb06efb8274e36231b08accb7ed1f3e6c226`；tag `v1.7.0-20261216`（object `5fbd57ebfb224c4ca55b3ef76639712f007016bd`）。

---

## 33. 2026-12-16 19:3x 作者 CUA 真机自验收 → 下一轮闭环等修复（v1.7.1）

- cua 真机走查（见 docs2/自验收报告-20261216.md，截图 `_acceptance-demo/self-acceptance-20261216/01–07`）。
- 修复：NowViewModel canStartNextRound/startNextRound（克隆上一轮任务）；NowPage 空态 CTA；ReviewPage onTextChanged、按钮「结束本轮并关闭复盘」+提示；GoalRouteViewModel active 徽标「进行中」；去重短复盘；tst_next_round 3/3。
- 验证：CTest 63/63；ui-check/ db-check exit 0；真实 GUI 第 2 遍全流程通过（复盘文本落库；第 1 轮 closed；现在→开始下一轮→第 2 轮 active）。备份：before-self-acceptance / after-self-acceptance。
- commit `cd8536774ff1e64ffc032f1285ee65e1db642c1d`；tag `v1.7.1-20261216`（object `feef9d60c90e5effd90806bab5ae0e72c2c5153f`）；exe 19:32:56。

---

## 34. 2026-12-16 19:5x 收尾→下一轮联动 + 复盘简化 + 可编辑下一轮（v1.7.2）

- NowViewModel：nextRoundTitle/nextRoundMinutes（读写）、refresh 预填最近 review.next_action、startNextRound 用编辑值建任务/准则；NowPage 空态表单（TextField + SpinBox + 开始下一轮）。
- ReviewPage：默认收起状态问卷、副标题改“收尾本轮”、结束本轮后 emit goNowRequested（条件 pendingMelState !== "reviewing"）；Main 跳转 index 9。
- 验证：CTest 63/63；ui-check/db-check exit 0；cua 在真实库副本跑通 第2轮收尾→自动回现在→预填→改标题15分钟→开始下一轮→第3轮任务与准则/DB 校验；再走第3轮收尾→自动回现在预填（截图 08–13）。
- 真实库：round2 execution_complete（用户做的），应用已开停在现在待用户走收尾。commit `be4d6a65cabbd41a9fd40031ee9622dafc82e9b7`；tag `v1.7.2-20261216`（object `7203a0514c87e64a477b3d6dd772d2b2ead00954`）；exe 19:46:10。

---

## 35. 2026-12-16 19:5x 全功能点检 → 7 个 bug 修复（v1.7.3）

- cua 真机全页点检（见 `全功能点检-20261216.md`；截图 `_acceptance-demo/self-acceptance-20261216/sweep/`）；先记录后统一修复。
- 修复：高级模式 onClicked 改属性赋值；ThemeTokens::setDarkMode 同步 Fluent colorScheme；StateViews invalid 状态+SettingsViewModel 7 处；MelPage 本地化截止时间/去 MEL 术语；EvidenceReportPage MarkdownText；GoalRoutePage 按钮改名；NowPage factDialog onOpened 重置。
- 验证：CTest 63/63；ui-check/db-check exit 0；修复后逐项真机复查（高级三页可达、深色可读、校验无前缀、截止时间 2026-12-17 19:34、周报渲染、按钮改名、备注重置）。
- commit `52d169c8aa4c848c55eed51c12bd842742e5143e`；tag `v1.7.3-20261216`（object `60fee1ac27bcfc4ecdf24afb71d0f697ccb76d92`）；exe 19:54:37。

---

## 36. 2026-12-16 20:0x 验收与复盘落页重构（v1.7.4）

- 起因：用户直觉落页不对（独立能力验收卡里是结算本轮；当前验收：尚未创建下挂上一轮 recall 旧卷；历史验收未分开）。
- 修复：ReviewPage needsSettle 先结算卡、验收卡 visible: hasPending && !needsSettle、副标题 ①结算→②验收(可选)→③复盘→下一轮、无待收尾时仅历史+说明；ReviewViewModel assessmentsModel 按 pendingMelUid 过滤 + 新增 recentAssessmentsModel 供历史验收。
- 验证：CTest 63/63；ui-check/db-check exit 0；实拍 s12/s13/s14；点结算本轮 → 第2轮 awaiting_assessment，应用停在验收与复盘待验收页。
- commit `a1157ad98f71cd831407848fae9796d41d6de1c7`；tag `v1.7.4-20261216`（object `4cfa4d97ddea8e8e3d4a8062b70931f0096f0823`）；exe 20:02:29。

---

## 37. 2026-12-16 20:1x 全流程走查（v1.7.5）

- 用户不再体验，要求替走完整一轮；从用户空复盘收尾后的状态开始：第3轮 开始→做完→确认→结算→不验收→复盘（空提交被拦）→填总结+下一动作→提交→关闭→回现在→开始第4轮。
- 修：ReviewViewModel 空复盘校验 + tst_qml_smoke 断言；NowPage SpinBox 初始化夹 5 修复；NowViewModel::refresh emit changed；empty 分支清 notice；ReviewPage invalid 显示 + 提示。
- 验：CTest 63/63；ui-check/db-check exit 0；实拍 s15–s20；MEL 1–3 closed（第3轮复盘完整）、MEL 4 active。
- commit `ad5d7b8dac213f59fe3e19be70edce94c452683d`；tag `v1.7.5-20261216`（object `e7722e80b309abec8b5c6e9af356e186b7b23664`）；exe 20:17:56。

---

## 38. 2026-12-16 21:2x 全量点击复查（v1.7.6）

- 用户截图「数据冲突」复发 → 审计 7 VM conflict→invalid（46 处，保留 2 处真冲突），5 页面 invalid 可见；tst_qml_smoke 断言同步。
- 全量点击修复：错误后空黄条（setError 复位+refresh）；验收徽标不同步（成功后 refresh）；问卷空卷校验+SpinBox 自绑定；历史验收排除本轮；备份行重叠；新建提醒空选静默。
- 验：CTest 63/63；ui-check/db-check exit 0；截图 s21–s37；第4轮闭环→开始第5轮（MEL5 active）。
- commit `5a084087afb4c299450f1251cbf4dcede1a9bfdd`；tag `v1.7.6-20261216`（object `05a4421d39eab73d62385652b788b496db7afc54`）；exe 21:30:40。

---

## 39. 2026-12-16 21:5x 文案手术（v1.7.7，只改文案）

- 用户拍板「作品/实验。只改文案。无」→ 不改结构/功能；VmSupport 状态标签 + QML/VM 可见文案 15 文件 117/116 行：状态词去行话（本轮做完了/待自测/写复盘/未提交/已保存/待回答/已自评/已结束），recall→回忆题；验收→自测（可选）、结算→收尾、验收与复盘→收尾与复盘；MEL 退场（让 AI 排本轮任务/选择哪一轮/本轮计划）；AI 使用收据→AI 调用记录。
- 验：CTest 63/63；ui-check/db-check exit 0；截图 s38–s42；MEL5 awaiting_assessment，app 停在现在。
- commit `f659d3f954b8c895b77a6122862c621290219854`；tag `v1.7.7-20261216`（object `7f406a6998dadd730f61665ade38611df26916a1`）；exe 21:53:13。

---

## 40. 2026-12-16 22:0x 引导卡每次打开弹出修复（v1.7.8）

- 用户反馈「怎么用·每天只做 3 步」每次打开都弹；根因：默认 dismissed=false + 点「怎么用」reopenGuide 写回 false。
- 修复：NowViewModel m_guideForced 会话内标志；默认不显示；「怎么用」toggle；「知道了，收起」；tst_next_round 新增 guideOnlyShownWhenAsked。
- 验：CTest 63/63、ui-check/db-check exit 0；真机：重启隐藏，怎么用显示，展开状态直接关软件再开仍隐藏（s43/s44）。
- commit `adba80b7f8b81a0e4a9ec75c6364e38fd651d342`；tag `v1.7.8-20261216`（object `bcbac59e2d6b06b6a3e652bb34da3b6ff4805fe0`）；exe 22:01:00。

---

## 41. 2026-12-16 22:0x 往轮自测行修正（v1.7.9）

- ReviewViewModel 往轮自测 rows：title 加「第 N 轮 · 回忆题」；detail generatedBy user→本地生成 / ai→AI 生成；VmSupport awaiting_assessment 徽标 待自测→待收尾。
- 验：CTest 63/63；ui-check/db-check exit 0；截图 s45；commit `733258fa06dd16303f7a13132c55c056c7fa9cb3`；tag `v1.7.9-20261216`（object `a0cc2985322c729e80fa9155768dfc9f537283d3`）；exe 22:08:00。

---

## 42. 2026-12-16 22:1x 新增「操作手册」栏目（v1.8.0）

- 新文件 `qml/pages/ManualPage.qml`（静态说明：一句话/5步/栏目地图/小词典/FAQ/底部跳转）；Main navPrimary + 欢迎页按钮 + pages[16]；CMake 注册；NowPage 脚注。
- 验：CTest 63/63；ui-check(page16)/db-check exit 0；真机滚动全页截图 s46–s51。
- commit `e613c9238719e52ead881f8ef7d8da4f23ff0e26`；tag `v1.8.0-20261216`（object `c86902a7328882a8f0423f3f9898d2c98e99bdca`）；exe 22:18:20。

---

## 43. 2026-12-16 22:2x 高级模式按钮改「收起」（v1.8.1）

- Main.qml 一处：advancedMode 时按钮文案「退出高级模式」→「收起」；真机验证 s52；CTest 63/63；commit `602170b17e0f6be103f7d1026a04bd42f0af342d`；tag `v1.8.1-20261216`（object `92821740035bc75dbe4f70847ca3cabb9ea8a3ca`）；exe 22:25:22。

---

## 44. 2026-12-16 22:3x 「高级模式」→「更多」（v1.8.2）

- Main.qml：折叠按钮与展开分组标题均改「更多」；ManualPage 文案同步；行为不变。真机 s53/s54；CTest 63/63；exe 22:30:12；tag `v1.8.2-20261216`。

---

## 45. 2026-12-16 22:3x 历史栏目并入收尾与复盘（v1.8.3）

- 侧栏移除历史；ReviewViewModel historyReviewsModel（closed 非当前 MEL）；ReviewPage 底部「往轮复盘（只读）」；成就空卡不再展示；ManualPage 同步。
- 验：CTest 63/63；ui-check(page4)/db-check exit 0；真机 s55–s57；应用停在现在。
- commit `0f88b1f5ea882f4df5796c2e7d0d9f7695902664`；tag `v1.8.3-20261216`（object `be12564b3d4a5ea4a201a34a88124a65e09d2c10`）；exe 22:36:10。

---

## 46. 2026-12-16 22:4x 撤掉往轮展示（数据保留）（v1.8.4）

- 用户「去掉形式化展示，数据保留」→ ReviewPage 去往轮自测/往轮复盘卡片及空态往轮说明；ReviewViewModel 去 recentAssessmentsModel/historyReviewsModel；ManualPage 同步；DB 仍 reviews4/assessments2/facts1/short1。
- 验：CTest 63/63；ui-check(page4)/db-check exit 0；截图 s58/s58b；应用停在收尾与复盘（更多已收起）。
- commit `67e292e1f700c3dfce3908cf5f9f6dfff332ba73`；tag `v1.8.4-20261216`（object `e70f3cfbe078830be07150611c709a971780d997`）；exe 22:41:34。

---

## 47. 2026-12-16 22:4x 整体放大倍数 ×0.9（v1.8.5）

- Main.qml uiScale：基准 1100×740→1222×822，上限 1.7→1.53（下限 1.0）。
- 验：CTest 63/63；真机默认 1.0×、最大化约 1.40×（s59–s61）正常；应用停现在默认窗口。
- commit `be6665d582f8c94292978b9639a05f42dffdb542`；tag `v1.8.5-20261216`（object `2a88b6e0629483327a24a43ff2fd47bb66b2cdfc`）；exe 22:47:57。

---

## 48. 2026-12-16 23:0x 全部改动记录（docs）

- 新增 `docs2/全部改动记录-20261216.md`：v1.1.0→v1.8.5 全量 33 版本台账、主题汇总、24 项已修问题、数据/备份/文档索引、未做与撤销清单。

---

## 49. 2026-12-16 23:0x–23:5x 边界测试轮（v1.8.6）

- 沙箱 + 空库逐项走查；修 14 处（分钟未入账/database is locked、手动加知识、暂停态、Overlay 弹窗、首启刷新、记录弹窗、UTC、周报内部表名、领域弹窗溢出、知识内部键、提醒排序、接受提示、问卷项数）。
- 验：CTest 63/63；ui-check 4/7/8/9/16、db-check exit0；截图 s62–s81；真实库未改；报告 `边界测试与修复-20261216.md`。
- commit `6658a15b4f17896b578845b44c8a2853053b0e26`；tag `v1.8.6-20261216`（object `f30d9f37109af320b33bfae321a47d4305624a4b`）；exe 23:46:16。

---

## 50. 2026-12-17 00:0x v1.8.6 快照存档 + 问题总结

- 快照：`_acceptance-demo\release-v1.8.6-20261217-0007\`（source zip/exe/真实库备份/docs2/sweep/evidence/SHA256SUMS/MANIFEST）。
- 问题总结：`docs2\v1.8.6-问题总结-20261217.md`（已修 B1–B14 + open O1–O10 + 未验按钮 + 层面归类）。
- state v1.70 §42；应用停现在（第 6 轮 active）；下一步 v1.8.7 方案 D 分步问卷。

---

## 51. 2026-12-17 00:3x 方案 D：状态问卷分步视图（v1.8.7）

- 用户拍板 D；`ReviewPage.qml` 4步×4项+汇总（无嵌套滚动）；`ReviewViewModel` +分页/进度/直选 API；`tst_qml_smoke` 扩展；ManualPage FAQ。
- 验：CTest 63/63；ui-check 4/9/16、db-check exit0；沙箱真机 16/16→提交（completion_ratio=1.0；answers15/no_change1）→已保存提示；返回不提交不落库；跳过/改跳页/回显；截图 s87–s94；真实库未动（第6轮 active）。
- commit `7e3546f9577668fdaecec66979d97f2386a138e2`；tag `v1.8.7-20261217`；exe 00:28:43；文档 `方案D-分步问卷-20261217.md`。
