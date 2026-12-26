# 隐私与数据边界

## 本地数据

- PersonOS 的核心数据保存在本机 SQLite 数据库。默认路径：`%LOCALAPPDATA%\PersonalOS\PersonalOS\personos.db`（Qt `AppLocalDataLocation` 下的 `personos.db`）。
- 备份、导入资料、PDF 提取文本、本地 embedding 模型与向量索引都在用户本机；模型权重（`embedding/model.onnx`、tokenizer）位于构建/运行目录，不随仓库提交。
- 可以通过环境变量 `PERSONOS_DB_PATH` 指定另一个数据库文件（仅用于测试/副本预览）。**不要拿含真实数据的库做破坏性测试**；测试/预览请复制副本。

## 模型请求与 AI 外发

PersonOS 不提供自有云后端。用户在设置中配置 OpenAI-compatible 模型连接并主动触发 AI 功能时，应用会把完成该任务需要的上下文直接发送给用户配置的第三方服务，例如：当前问题或进度汇报、相关目标/路线/MEL 任务、本地知识检索的摘要或候选标识、结构化输出契约说明。第三方如何处理请求由服务商条款与用户配置决定；未配置或未使用 AI 功能时核心本地流程不依赖外网。

## 凭据

- API Key 存入 Windows Credential Manager，SQLite 只存引用（`credential_ref`），不存明文密钥。
- 编辑连接时留空 Key 表示保持原值；删除连接时同时清理对应系统凭据。
- 仓库、日志、截图、错误信息中不得出现完整 Key、Authorization Header 或私有端点。`ai_config.json` 等本地配置文件已在 `.gitignore` 中排除。

## 日志、审计与导出

- 应用记录必要的本地审计事实和错误信息（如 MEL 状态转移、进度事件、备份恢复）；不记录 API Key、Authorization Header 或完整敏感响应。
- 「AI 调用记录」页只展示目的/模型连接/状态/tokens/延迟/时间等元数据，不展示提示词或响应正文。
- 「学习证据周报」导出到用户文档目录，或由用户选择路径；仓库不包含用户导出物、数据库、备份或附件。
- 分享日志/截图前请自行删除用户文本、本机文件路径与服务端标识。

## 发布前检查清单

- [x] 不包含 `personos.db`、`*.db-wal`、`*.db-shm`、备份包、导出包。
- [x] 不包含 API key、token、凭据导出、私有端点。
- [x] 不包含用户知识库/论文/附件、模型权重（`*.onnx` 等）、索引缓存。
- [x] 不包含构建产物（`build*/`、`*.exe`、`*.dll`、`*.o`）与 IDE 用户配置（`.qtcreator/`）。
- [x] 文档中的本机绝对路径已替换为通用路径 / 仓库相对路径（公共构建说明里的 `<Qt>` 占位符除外）。
- 上传前仍建议运行一次：`git status --ignored`、`git ls-files` 搜索 `*.db` / `*.onnx` / `ai_config.json` / 常见 Key 前缀。
