# PersonOS 文档索引

> 对应仓库基线：`main`（2026-12-21 同步自 PersonOS 开发线 v1.8.7 + 未发布修复）
> 说明：发布仓库只保留对理解、构建、维护和验证长期有效的文档；内部会话记录、临时交接、本机路径配置不属于发布内容。

## 入门与维护

| 文档 | 适用场景 |
| --- | --- |
| [项目 README](../README.md) | 产品定位、核心流程、能力、快速开始 |
| [构建与测试](BUILDING.md) | 配置 Qt / MinGW、构建、运行测试、诊断参数 |
| [架构概览](ARCHITECTURE.md) | 分层、聚合、数据流与关键不变量 |
| [隐私与数据边界](PRIVACY.md) | 本地数据、第三方模型请求、凭据与发布前检查 |
| [贡献指南](../CONTRIBUTING.md) | 代码修改、迁移与提交要求 |
| [安全策略](../SECURITY.md) | 漏洞报告与敏感信息处理 |
| [变更记录](../CHANGELOG.md) | 自 v1.00 以来的主要变化 |

## 测试

| 文档 | 内容 |
| --- | --- |
| [TESTING.md](TESTING.md) | 测试体系、命令、四套样例入口与当前结果 |
| [TEST-CASES-20261221.md](TEST-CASES-20261221.md) | 2026-12-21 全流程模拟 + 破坏性测试样例与发现的 bug 记录 |

## 正式基线（v1.3，2026-12-14 修订）

四份基线文档共同定义 PersonOS v1 的需求、范围、架构与追踪门禁：

| 文档 | 作用 |
| --- | --- |
| [requirements.md](requirements.md) | 需求基线（R1–R6、交互、非功能、验收口径） |
| [scope-v1.md](scope-v1.md) | 首次成品范围与边界 |
| [architecture-v1.md](architecture-v1.md) | 架构决策、模块、数据与 AI 边界 |
| [implementation-traceability-v1.md](implementation-traceability-v1.md) | 需求 → 设计 → 实施 → 验证的追踪与变更门禁 |

配套设计文档：

| 文档 | 作用 |
| --- | --- |
| [dd-001-detailed-design-v1.md](dd-001-detailed-design-v1.md) | 模块、接口、MEL 状态机、事务、异步任务、端到端验收 |
| [dd-001-database-schema-v1.md](dd-001-database-schema-v1.md) | 数据库表结构、约束、索引、迁移与恢复规则 |
| [domain-configuration-design-v1.md](domain-configuration-design-v1.md) | 领域配置、参数求值与扩展契约 |
| [domain-workflow-mapping-v1.md](domain-workflow-mapping-v1.md) | 43 个研究方向与七种流程、角色、安全等级映射 |

> 基线文档写于 v1.3（2026-12-14）；v1.4–v1.8.7 及 2026-12-17–21 的修复以代码、测试和 `CHANGELOG.md` 为准。文档与实现冲突时，先核对代码、测试与迁移，再修正文档；不要通过改写已发布迁移迁就文档。
