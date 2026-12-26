# DD-001 数据库详细设计

> 状态：冻结候选版 1.0  
> 日期：2026-09-27  
> 适用代码库：`PersonOS 主仓库`  
> 数据库：SQLite；迁移 v1、v2 永久保留且禁止修改

## 1. 设计规则

1. 新表从迁移 v3 开始建立，优先使用 `STRICT` 表；启动时检查 SQLite 版本，不满足要求则明确报错，不静默降级数据约束。
2. 主键统一为本地自增 `id INTEGER PRIMARY KEY`；跨表、导入导出和恢复使用 `uid TEXT NOT NULL UNIQUE`（UUID）。
3. 时间统一保存为 UTC ISO-8601 文本（带 `Z`），显示时使用用户 IANA 时区；计划另存 `timezone_id`。日期采用 `YYYY-MM-DD`。
4. 可修改聚合根包含 `revision INTEGER NOT NULL DEFAULT 1`，更新必须使用 `WHERE uid=? AND revision=?`，成功后递增；受影响行数为零即并发冲突。
5. 正式事实、状态、进度、审计和知识版本只追加，不原地覆盖；删除采用状态或撤销记录。论文、方法及其历史版本不得物理删除。
6. 金额、时长、比例和评分不使用含糊文本：时长为分钟整数，比例为 0–1 的 `REAL`，量表原始值与量表上下限同时保存。
7. JSON 仅用于可扩展的领域附加值，不能代替稳定字段；写入前按对应 JSON Schema 验证。
8. 所有外键开启 `PRAGMA foreign_keys=ON`；历史表默认 `ON DELETE RESTRICT`，纯关联表可 `CASCADE`。
9. 用户 API 密钥不得进入本数据库；仅保存系统凭据库中的引用。

## 2. 公共字段缩写

下文中：

- `ENTITY` = `id, uid, created_at, updated_at, revision`；
- `VERSION` = `id, uid, owner_id, version_no, status, valid_from, valid_to, created_at, created_by`；
- 所有枚举均用 `TEXT CHECK(...)`；
- 所有布尔值用 `INTEGER CHECK(value IN (0,1))`。

实现迁移时必须展开字段，不得在 SQL 中使用上述缩写。

## 3. v3：身份、协议、领域配置、目标与路线

### 3.1 用户与协议

| 表 | 核心字段与约束 |
|---|---|
| `user_profile_v3` | `ENTITY`; `display_name`; `timezone_id NOT NULL`; `locale NOT NULL`; `onboarding_status CHECK(new/in_progress/complete)`; `profile_json NOT NULL DEFAULT '{}'` |
| `user_preference_v3` | `ENTITY`; `user_id FK`; `key`; `value_json`; `source CHECK(explicit/inferred/default)`; `confidence REAL 0..1`; `UNIQUE(user_id,key)` |
| `user_constraint_v3` | `ENTITY`; `user_id FK`; `constraint_type`; `value_json`; `starts_at`; `ends_at`; `active`; `source`; `CHECK(ends_at IS NULL OR ends_at>starts_at)` |
| `protocol_v3` | `ENTITY`; `code UNIQUE`; `name`; `current_version_id NULL FK`; `status CHECK(draft/active/retired)` |
| `protocol_version_v3` | `VERSION`; `protocol_id FK`; `content_json`; `schema_version`; `change_summary`; `UNIQUE(protocol_id,version_no)` |
| `protocol_acceptance_v3` | `id`; `user_id FK`; `protocol_version_id FK`; `accepted_at`; `revoked_at`; `UNIQUE(user_id,protocol_version_id)` |

### 3.2 领域配置

| 表 | 核心字段与约束 |
|---|---|
| `domain_manifest_v3` | `ENTITY`; `domain_code UNIQUE`; `name`; `status CHECK(draft/active/retired)`; `current_version_id NULL FK` |
| `domain_manifest_version_v3` | `VERSION`; `manifest_id FK`; `schema_version`; `manifest_json`; `content_hash`; `UNIQUE(manifest_id,version_no)` |
| `domain_capability_v3` | `id`; `manifest_version_id FK`; `capability_code`; `required`; `config_json`; `UNIQUE(manifest_version_id,capability_code)` |
| `domain_state_binding_v3` | `id`; `manifest_version_id FK`; `state_definition_uid`; `role CHECK(input/output/guardrail/context)`; `weight NULL`; `config_json` |
| `domain_decision_point_v3` | `id`; `manifest_version_id FK`; `decision_code`; `sequence_no`; `input_schema`; `output_schema`; `policy_ref`; `UNIQUE(manifest_version_id,decision_code)` |

### 3.3 目标与路线

| 表 | 核心字段与约束 |
|---|---|
| `goal_v3` | `ENTITY`; `user_id FK`; `parent_goal_id NULL FK self`; `domain_manifest_id FK`; `title`; `description`; `goal_type`; `status CHECK(draft/active/paused/achieved/abandoned/archived)`; `priority INTEGER`; `target_at`; `desired_level_json`; `user_defined_level`; `sort_order` |
| `goal_version_v3` | `VERSION`; `goal_id FK`; `snapshot_json`; `reason`; `UNIQUE(goal_id,version_no)` |
| `goal_relation_v3` | `id`; `from_goal_id FK`; `to_goal_id FK`; `relation_type CHECK(depends_on/supports/conflicts_with/part_of)`; `strength REAL 0..1`; `UNIQUE(from_goal_id,to_goal_id,relation_type)` |
| `route_v3` | `ENTITY`; `goal_id FK`; `status CHECK(draft/proposed/confirmed/active/superseded/completed)`; `current_version_id NULL FK`; `created_by CHECK(user/ai/system)` |
| `route_version_v3` | `VERSION`; `route_id FK`; `rationale`; `evidence_summary`; `assumptions_json`; `user_confirmed_at`; `UNIQUE(route_id,version_no)` |
| `route_stage_v3` | `ENTITY`; `route_version_id FK`; `parent_stage_id NULL FK self`; `title`; `description`; `sequence_no`; `completion_rule_json`; `estimated_effort_min`; `status`; `UNIQUE(route_version_id,parent_stage_id,sequence_no)` |
| `route_stage_relation_v3` | `id`; `from_stage_id FK`; `to_stage_id FK`; `relation_type CHECK(precedes/blocks/supports)`; `UNIQUE(from_stage_id,to_stage_id,relation_type)` |
| `content_map_v3` | `ENTITY`; `goal_id FK`; `title`; `source_type CHECK(user_document/web/generated/manual)`; `source_ref`; `status` |
| `content_node_v3` | `ENTITY`; `content_map_id FK`; `parent_node_id NULL FK`; `title`; `node_type`; `sequence_no`; `weight REAL CHECK(weight>0)`; `locator_json`; `UNIQUE(content_map_id,parent_node_id,sequence_no)` |
| `content_progress_v3` | `id`; `content_node_id FK`; `user_id FK`; `state CHECK(not_started/in_progress/completed/skipped)`; `progress REAL 0..1`; `updated_at`; `source_event_uid`; `UNIQUE(content_node_id,user_id)` |

关键索引：`goal_v3(user_id,status,priority)`、`goal_v3(parent_goal_id)`、`route_v3(goal_id,status)`、所有阶段和内容节点的父键、`content_progress_v3(user_id,state)`。

## 4. v4：MEL、状态、进度、复盘和能力验收

### 4.1 MEL

| 表 | 核心字段与约束 |
|---|---|
| `mel_v4` | `ENTITY`; `user_id FK`; `goal_id FK`; `route_version_id NULL FK`; `manifest_version_id FK`; `title`; `state`; `planned_start_at`; `planned_end_at`; `timezone_id`; `settlement_mode CHECK(deadline/startup/manual)`; `capacity_min`; `reserve_min`; `rationale`; `knowledge_snapshot_uid`; `confirmed_at`; `activated_at`; `closed_at`; `CHECK(planned_end_at>planned_start_at)` |
| `mel_task_v4` | `ENTITY`; `mel_id FK`; `parent_task_id NULL FK`; `title`; `description`; `sequence_no`; `required`; `planned_effort_min`; `completion_rule_json`（可选 `criteria:[{criterion_id,description,weight}]`；旧 `{}` 使用稳定单条隐式准则，不回填伪造历史）; `state CHECK(pending/active/completed/skipped/cancelled)`; `progress REAL 0..1`（已确认执行投影）; `completed_at`; `UNIQUE(mel_id,parent_task_id,sequence_no)` |
| `mel_task_method_v4` | `id`; `mel_task_id FK`; `method_version_id FK`; `rank`; `reason`; `applicability_json`; `user_choice CHECK(pending/accepted/rejected/tried)`; `UNIQUE(mel_task_id,method_version_id)` |
| `mel_transition_v4` | `id`; `uid UNIQUE`; `mel_id FK`; `from_state`; `to_state`; `trigger`; `actor_type`; `actor_ref`; `reason`; `idempotency_key UNIQUE`; `occurred_at`; `mel_revision_after` |
| `mel_prediction_v4` | `id`; `uid UNIQUE`; `mel_id FK`; `predicted_completion REAL 0..1`; `predicted_effort_min`; `risk_level`; `basis_json`; `created_at`; `superseded_at` |

### 4.2 进度与状态

| 表 | 核心字段与约束 |
|---|---|
| `progress_event_v4` | `id`; `uid UNIQUE`; `user_id FK`; `mel_id NULL FK`; `goal_id NULL FK`; `task_id NULL FK`; `event_type CHECK(started/incremented/completed/corrected/shared)`; `amount REAL NULL`; `unit`; `note`; `evidence_asset_uid`; `occurred_at`; `recorded_at`; `actor_type`; `idempotency_key UNIQUE`; `supersedes_uid NULL`。原始汇报复用本表：`event_type=shared`、`unit=report`、`task_id=NULL`、`amount=NULL`、`note=原文`，`idempotency_key='report:v1:'+uid` 标识契约版本，`evidence_asset_uid` 保存附件引用；AI 解释通过 `decision_record_v6.input_snapshot_json.report_event_uid` 关联，不改写原始事实。当前物理表没有 `basis_json`，不得按早期概念字段写 SQL。 |
| `state_definition_v4` | `ENTITY`; `code UNIQUE`; `category CHECK(basic/cognitive/emotion_pressure/motivation_recreation/body_health/environment/resources_social/behavior_method/system_experience/domain_specific)`; `value_type`; `scale_min`; `scale_max`; `unit`; `default_ttl_min`; `sensitivity`; `schema_json` |
| `state_event_v4` | `id`; `uid UNIQUE`; `user_id FK`; `definition_id FK`; `value_json`; `source CHECK(explicit/questionnaire/conversation/system_derived/imported)`; `confidence REAL 0..1`; `observed_at`; `valid_until`; `consent_scope`; `conversation_ref NULL`; `supersedes_uid NULL`; `recorded_at`; `idempotency_key UNIQUE` |
| `state_snapshot_v4` | `id`; `uid UNIQUE`; `user_id FK`; `as_of`; `basic_json`; `extended_json`; `source_event_max_id`; `builder_version`; `content_hash`; `created_at`; `UNIQUE(user_id,as_of,content_hash)` |
| `review_v4` | `ENTITY`; `mel_id FK`; `status CHECK(draft/collecting/assessing/decision/confirmed/closed)`; `started_at`; `completed_at`; `summary`; `user_comment`; `next_action`; `knowledge_snapshot_uid` |
| `questionnaire_v4` | `ENTITY`; `code`; `version_no`; `name`; `schema_json`; `status`; `UNIQUE(code,version_no)` |
| `questionnaire_response_v4` | `id`; `uid UNIQUE`; `review_id FK`; `questionnaire_id FK`; `responses_json`; `started_at`; `submitted_at`; `completion_ratio`; `UNIQUE(review_id,questionnaire_id)` |

### 4.3 能力与记忆验收

| 表 | 核心字段与约束 |
|---|---|
| `assessment_v4` | `ENTITY`; `user_id FK`; `mel_id NULL FK`; `goal_id FK`; `assessment_type CHECK(recall/explanation/mind_map/exercise/project/operation/self_report/external)`; `status CHECK(draft/ready/in_progress/scored/cancelled)`; `scope_json`; `rubric_json`; `generated_by`; `knowledge_snapshot_uid` |
| `assessment_item_v4` | `ENTITY`; `assessment_id FK`; `item_type`; `prompt`; `reference_answer`; `rubric_json`; `source_refs_json`; `sequence_no`; `difficulty`; `UNIQUE(assessment_id,sequence_no)` |
| `assessment_attempt_v4` | `id`; `uid UNIQUE`; `assessment_id FK`; `started_at`; `submitted_at`; `answer_json`; `evidence_asset_uid`; `self_rating`; `idempotency_key UNIQUE` |
| `assessment_result_v4` | `id`; `uid UNIQUE`; `attempt_id FK`; `item_id NULL FK`; `mastery CHECK(fluent/prompted/not_recalled/not_applicable)`; `score NULL`; `feedback`; `scorer CHECK(user/ai/rule/external)`; `confidence`; `created_at`; `confirmed_by_user`; `UNIQUE(attempt_id,item_id,scorer)` |
| `retention_schedule_v4` | `ENTITY`; `user_id FK`; `content_node_id NULL FK`; `assessment_item_id NULL FK`; `next_due_at`; `interval_min`; `stability NULL`; `difficulty NULL`; `algorithm_code`; `algorithm_version`; `last_result_uid`; `active`; `CHECK(content_node_id IS NOT NULL OR assessment_item_id IS NOT NULL)` |
| `calibration_record_v4` | `id`; `uid UNIQUE`; `user_id FK`; `domain_manifest_id NULL FK`; `parameter_code`; `old_value_json`; `new_value_json`; `evidence_json`; `effective_from`; `created_at`; `decision_uid` |

关键索引：`mel_v4(user_id,state,planned_end_at)`、`mel_task_v4(mel_id,state)`、`progress_event_v4(mel_id,occurred_at)`、`state_event_v4(user_id,definition_id,observed_at DESC)`、`retention_schedule_v4(user_id,active,next_due_at)`、`review_v4(mel_id,status)`。

## 5. v5：五库、来源、版本和关系

### 5.1 共享骨架

| 表 | 核心字段与约束 |
|---|---|
| `knowledge_item_v5` | `ENTITY`; `library_type CHECK(paper/plan/state/method/tip)`; `title`; `domain_code`; `status CHECK(candidate/active/warned/superseded/archived)`; `current_version_id NULL FK`; `owner_scope CHECK(system/user)`; `created_by`; `never_delete INTEGER`; `CHECK(library_type!='paper' OR never_delete=1)` |
| `knowledge_version_v5` | `VERSION`; `knowledge_item_id FK`; `summary`; `claims_json`; `applicability_json`; `limitations_json`; `warning_json`; `content_hash`; `language`; `extraction_model`; `extraction_prompt_version`; `UNIQUE(knowledge_item_id,version_no)` |
| `source_record_v5` | `ENTITY`; `source_type CHECK(file/url/doi/manual/conversation/generated)`; `canonical_uri`; `title`; `publisher`; `published_at`; `accessed_at`; `metadata_json`; `content_hash`; `trust_tier`; `UNIQUE(source_type,canonical_uri,content_hash)` |
| `file_asset_v5` | `ENTITY`; `source_id NULL FK`; `relative_path UNIQUE`; `mime_type`; `byte_size`; `sha256 UNIQUE`; `original_name`; `storage_state`; `imported_at` |
| `evidence_fragment_v5` | `id`; `uid UNIQUE`; `source_id FK`; `asset_id NULL FK`; `locator_json`; `text`; `fragment_hash`; `created_at`; `UNIQUE(source_id,fragment_hash)` |
| `evidence_link_v5` | `id`; `knowledge_version_id FK`; `fragment_id FK`; `relation CHECK(supports/qualifies/contradicts/derived_from)`; `strength REAL 0..1`; `note`; `UNIQUE(knowledge_version_id,fragment_id,relation)` |
| `knowledge_relation_v5` | `id`; `from_item_id FK`; `to_item_id FK`; `relation CHECK(derived_from/supports/qualifies/contradicts/similar_to/supersedes/combined_with)`; `confidence`; `created_at`; `decision_uid`; `UNIQUE(from_item_id,to_item_id,relation)` |
| `category_v5` | `id`; `uid UNIQUE`; `parent_id NULL FK`; `code UNIQUE`; `name`; `sort_order` |
| `tag_v5` | `id`; `uid UNIQUE`; `code UNIQUE`; `name`; `tag_type` |
| `knowledge_category_v5` | `knowledge_item_id FK`; `category_id FK`; `is_primary`; `PRIMARY KEY(knowledge_item_id,category_id)` |
| `knowledge_tag_v5` | `knowledge_item_id FK`; `tag_id FK`; `source`; `confidence`; `PRIMARY KEY(knowledge_item_id,tag_id)` |

### 5.2 类型专用表

| 表 | 核心字段与约束 |
|---|---|
| `paper_v5` | `knowledge_item_id PK/FK`; `doi`; `study_type`; `quality_json`; `population_json`; `publication_json` |
| `paper_author_v5` | `paper_id FK`; `sequence_no`; `name`; `identifier`; `PRIMARY KEY(paper_id,sequence_no)` |
| `paper_claim_v5` | `id`; `paper_version_id FK`; `claim_text`; `claim_type`; `applicability_json`; `limitation_json`; `importance`; `embedding_required`; `UNIQUE(paper_version_id,claim_text)` |
| `plan_template_v5` | `knowledge_item_id PK/FK`; `target_profile_json`; `entry_conditions_json`; `exit_conditions_json` |
| `plan_stage_v5` | `id`; `plan_version_id FK`; `parent_id NULL FK`; `sequence_no`; `name`; `action_json`; `completion_json`; `UNIQUE(plan_version_id,parent_id,sequence_no)` |
| `method_v5` | `knowledge_item_id PK/FK`; `method_type`; `risk_level`; `evidence_grade`; `trial_recommended`; `measurement_json` |
| `method_step_v5` | `id`; `method_version_id FK`; `sequence_no`; `instruction`; `duration_min`; `config_json`; `UNIQUE(method_version_id,sequence_no)` |
| `method_applicability_v5` | `id`; `method_version_id FK`; `condition_type CHECK(applies/does_not_apply/caution)`; `condition_json`; `explanation` |
| `tip_v5` | `knowledge_item_id PK/FK`; `capture_type`; `original_uri`; `verification_status`; `risk_level`; `use_scenario_json` |
| `tip_claim_v5` | `id`; `tip_version_id FK`; `claim_text`; `credibility`; `verification_note`; `source_refs_json` |

论文、方案、方法和贴士都可向量化，但只向量化标题、主旨、核心论点、适用范围、限制和分类摘要；不默认向量化原始实验表格等低价值内容。状态库只向量化经用户授权且确有语义检索价值的文字摘要。

## 6. v6：检索、摄入、AI、提醒、成就与运维

| 表 | 核心字段与约束 |
|---|---|
| `embedding_record_v6` | `id`; `owner_type`; `owner_uid`; `field_code`; `model_id`; `dimension`; `vector_blob`; `content_hash`; `created_at`; `UNIQUE(owner_type,owner_uid,field_code,model_id,content_hash)` |
| `retrieval_run_v6` | `id`; `uid UNIQUE`; `purpose`; `query_text`; `filters_json`; `strategy_version`; `knowledge_snapshot_uid`; `started_at`; `completed_at`; `status` |
| `retrieval_hit_v6` | `run_id FK`; `owner_type`; `owner_uid`; `lexical_score`; `vector_score`; `final_score`; `rank`; `reason_json`; `PRIMARY KEY(run_id,owner_type,owner_uid)` |
| `knowledge_snapshot_v6` | `id`; `uid UNIQUE`; `created_at`; `purpose`; `manifest_versions_json`; `knowledge_versions_json`; `state_snapshot_uid`; `retrieval_run_uid`; `content_hash UNIQUE` |
| `content_import_job_v6` | `ENTITY`; `source_type`; `source_uri`; `status`; `stage`; `error_code`; `error_detail`; `idempotency_key UNIQUE`; `requested_by`; `started_at`; `completed_at` |
| `content_import_artifact_v6` | `id`; `job_id FK`; `stage`; `asset_uid`; `content_hash`; `metadata_json`; `created_at`; `UNIQUE(job_id,stage,content_hash)` |
| `ai_provider_config_v6` | `ENTITY`; `provider_code`; `display_name`; `endpoint`; `model`; `credential_ref`; `capabilities_json`; `enabled`; `UNIQUE(provider_code,model)` |
| `ai_job_v6` | `ENTITY`; `job_type`; `status`; `priority`; `request_json`; `result_json`; `schema_version`; `idempotency_key UNIQUE`; `attempt_count`; `max_attempts`; `next_attempt_at`; `error_json`; `created_at`; `started_at`; `completed_at` |
| `ai_call_v6` | `id`; `uid UNIQUE`; `job_id FK`; `provider_config_id FK`; `request_hash`; `context_hash`; `response_hash`; `usage_json`; `latency_ms`; `status`; `created_at` |
| `ai_context_item_v6` | `call_id FK`; `context_type`; `context_uid`; `version_uid`; `rank`; `reason`; `PRIMARY KEY(call_id,context_type,context_uid,version_uid)` |
| `decision_record_v6` | `id`; `uid UNIQUE`; `decision_type`; `aggregate_type`; `aggregate_uid`; `input_snapshot_json`; `candidate_json`; `selected_json`; `rationale`; `source_mode CHECK(knowledge_grounded/partially_grounded/ungrounded)`; `warning_json`; `user_status CHECK(not_required/pending/accepted/modified/rejected)`; `created_at`; `confirmed_at` |
| `calendar_event_v6` | `ENTITY`; `owner_type`; `owner_uid`; `starts_at`; `ends_at`; `timezone_id`; `status`; `external_ref`; `CHECK(ends_at>starts_at)` |
| `reminder_rule_v6` | `ENTITY`; `event_id NULL FK`; `owner_type`; `owner_uid`; `offset_min`; `channel`; `enabled`; `quiet_hours_json`; `snooze_policy_json` |
| `reminder_delivery_v6` | `id`; `uid UNIQUE`; `rule_id FK`; `scheduled_at`; `delivered_at`; `status`; `error`; `idempotency_key UNIQUE` |
| `achievement_v6` | `ENTITY`; `user_id FK`; `achievement_type`; `title`; `description`; `earned_at`; `source_type`; `source_uid`; `evidence_json`; `UNIQUE(user_id,achievement_type,source_type,source_uid)` |
| `audit_event_v6` | `id`; `uid UNIQUE`; `actor_type`; `actor_ref`; `action`; `aggregate_type`; `aggregate_uid`; `before_hash`; `after_hash`; `detail_json`; `occurred_at`; `correlation_uid` |
| `outbox_event_v6` | `id`; `uid UNIQUE`; `event_type`; `aggregate_type`; `aggregate_uid`; `payload_json`; `occurred_at`; `published_at`; `attempts`; `last_error` |
| `backup_record_v6` | `id`; `uid UNIQUE`; `started_at`; `completed_at`; `status`; `relative_path`; `sha256`; `db_schema_version`; `asset_manifest_json`; `error_json` |
| `legacy_migration_run_v6` | `id`; `uid UNIQUE`; `source_schema`; `target_schema`; `status`; `cursor_json`; `counts_json`; `started_at`; `completed_at`; `error_json` |
| `legacy_id_map_v6` | `source_table`; `source_id`; `target_table`; `target_uid`; `run_id FK`; `PRIMARY KEY(source_table,source_id,target_table)` |

全文检索使用 FTS5 外部内容表，至少覆盖知识版本摘要、论点、适用范围、限制、方法步骤和贴士论点。同步由数据库触发器或唯一的索引服务负责，二者只能选一种；本项目选择索引服务并提供全量重建与一致性检查，避免双写规则分散。

## 6.1 v11：路线阶段详情

回答"如何真正完成这一阶段"：可验证结果、少量内部任务及顺序、项目/练习、完成标准、资料与用户—AI 调整。AI 生成的是候选版本，只有用户确认（`user_confirmed_at` 非空）才正式采用；详情版本只追加（`version_no` 递增），旧版本永久保留；资料绑定在阶段上（跨详情版本存续），用户逐条接受/拒绝。

| 表 | 核心字段与约束 |
|---|---|
| `route_stage_detail_v11` | `id`; `uid UNIQUE`; `stage_id FK route_stage_v3 ON DELETE CASCADE`; `version_no>0`; `outcomes_json/tasks_json/projects_json/criteria_json` 均 `json_valid`（空串非法，仓储默认 `'[]'`）; `rationale`; `created_by CHECK(ai/user/system)`; `user_confirmed_at`; `revision>0`; `UNIQUE(stage_id,version_no)` |
| `route_stage_material_v11` | `id`; `stage_id FK route_stage_v3 ON DELETE CASCADE`; `knowledge_item_uid`（**非外键**：AI 候选条目可物理删除，级联会吞掉用户决定；读取侧 LEFT JOIN 容错显示"资料已归档"）; `knowledge_version_uid`; `rank>=0`; `reason`; `user_choice CHECK(pending/accepted/rejected)`; `created_by CHECK(ai/user/system)`; `UNIQUE(stage_id,knowledge_item_uid)` |

关键索引：`route_stage_detail_v11(stage_id,version_no DESC)`、`route_stage_material_v11(stage_id,rank)`。

资料重建议语义：同 `(stage, item)` 再建议时更新建议内容与版本；已 `accepted` 的用户决定保持不动，`pending/rejected` 重置为 `pending`（用户决定不物理删除）。

### 6.2 v12：提醒投递重试计数

`reminder_delivery_v6` 追加 `attempt_count INTEGER NOT NULL DEFAULT 0`：投递每次尝试（成功或失败）计数 +1；`pending` 已到期与 `failed` 且 `attempt_count < 3` 的行可重选重试，达到上限后终态失败不再重选（失败只记录，不改变业务状态；DR-024）。

## 7. 迁移和恢复顺序

1. **启动前备份**：关闭写事务，执行 SQLite 在线备份 API，生成数据库文件和受管文件清单；校验 SHA-256。
2. **结构迁移**：依次执行 v3–v11；每个版本一个独立事务，更新 `PRAGMA user_version` 仅在该版本完全成功后进行。v1–v10 已发布，只允许追加新版本，不得修改。
3. **兼容运行**：旧 v1/v2 表不删除、不改名；新功能只写新表。旧界面在迁移期可读取适配器投影。
4. **数据搬迁**：结构完成后启动可续跑的 `legacy_migration_run_v6`。每批写入映射表并提交；重复执行由映射主键保证幂等。
5. **核对**：比较旧表行数、有效对象数、外键、关键字段和内容哈希；生成迁移报告。通过前旧表保持只读兼容。
6. **失败处理**：结构事务失败自动回滚；数据搬迁失败记录游标，下次从已提交批次继续。不得清空目标表重来。
7. **回退**：应用版本回退时使用迁移前备份；不得编写破坏性 down migration 去猜测恢复历史。

旧模型映射原则：`goals -> goal_v3`；`plans/tasks -> route/MEL` 必须通过迁移适配规则区分，不把每日计划直接冒充正式 MEL；旧 `state_snapshots` 转为带 `source=imported` 的状态事件和快照；无法可靠解释的字段进入迁移报告，不凭空推断。

## 8. 数据完整性与维护任务

- 每次启动：`PRAGMA foreign_key_check`、迁移状态检查、未完成 outbox/job/逾期 MEL 扫描。
- 每周或用户触发：FTS 与向量索引一致性检查、孤立受管文件检查。
- 备份必须包含数据库、受管文件、配置清单，不包含明文 API Key。
- 恢复先在临时位置验证数据库完整性、schema version 和文件哈希，再原子切换；失败保留当前数据。
- 用户删除个人内容时创建可审计的删除/撤销记录；系统论文与方法历史遵守“不可物理删除”。

## 9. 数据库验收

| 编号 | 验收 |
|---|---|
| DB-01 | 空库依次执行 v1–v11 后，外键检查为零错误，重复启动不产生变化。 |
| DB-02 | 现有 v2 数据库升级后旧表与旧行完整保留。 |
| DB-03 | 任一迁移中途注入失败，该版本无半成品且 `user_version` 不前移。 |
| DB-04 | legacy 搬迁中断后续跑，不重复生成目标对象。 |
| DB-05 | 并发 revision 更新只有一方成功，另一方收到明确冲突。 |
| DB-06 | 同一 idempotency key 的进度、转移、提醒和 AI 任务只产生一次正式结果。 |
| DB-07 | 知识旧版本、合并历史、来源链和撤销能力可完整追溯。 |
| DB-08 | FTS/向量索引损坏或丢失后可由正式表全量重建。 |
| DB-09 | 备份恢复后数据库、文件哈希、迁移版本与关键计数一致。 |

## 10. 技术依据

- Qt `QSqlDatabase`：连接只能由创建它的线程使用；工作线程必须各自持有独立命名连接。<https://doc.qt.io/qt-6/qsqldatabase.html>
- SQLite STRICT Tables：新表采用更严格的类型约束。<https://www.sqlite.org/stricttables.html>
- SQLite FTS5：全文索引及外部内容表的一致性要求。<https://www.sqlite.org/fts5.html>
- SQLite Online Backup API：本地运行中的一致备份。<https://www.sqlite.org/backup.html>

