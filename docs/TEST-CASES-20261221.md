# PersonOS 测试样例：全流程模拟 + 破坏性测试（2026-12-21）

> 执行者：PersonOS 窗口（lead）｜环境：从 12-21 15:47 版本（缺陷清零批次）基础上继续
> 测试对象：**只使用临时/副本数据库**（QtTest 进程各自 `QDir::temp` 下的临时库，或 `_scratch/defix-20261221.db` 副本）；
> **真实库 `%LOCALAPPDATA%\PersonalOS\PersonalOS\personos.db` 全程未动**（执行后 mtime 仍 2026-12-19 02:07:50）。
> 方式：QtTest 自动测试（ViewModel/用例层 + QML 离屏 loaded）；未做人工点击/未抢焦点。

---

## 0. 测试套件总览

| 套件 | 定位 | 命令（build 目录内） | 结果 |
|---|---|---|---:|
| S1 全流程模拟 | 新用户→交付主链的端到端样例（8 个测试） | `ctest -R "^(tst_e2e_three_mels|tst_quickstart|tst_onboarding|tst_start_retry|tst_orphan_goal|tst_next_round|tst_quick_actions|tst_now)$"` | **8/8 通过** |
| S2 主链/核心模块 | 目标→MEL→验收→复盘→资料/知识/提醒/保留抽查（10 个测试） | `ctest -R "^(tst_mel|tst_review_state|tst_assessment|tst_short_review|tst_questionnaire_calibration|tst_operations|tst_knowledge|tst_collections|tst_shelf|tst_retention)$"` | **10/10 通过** |
| S3 破坏性 | 只读/权限恢复、删除级联、重复触发、损坏库文件（4 样例，新增） | `ctest -R "^tst_destructive_20261221$"` | **4/4 通过（修复后）** |
| S4 缺陷回归 | 本轮修复项的回归断言 + QML 加载 + 连接测试 + 备份恢复 | `ctest -R "^(tst_fix_defects_20261221|tst_qml_smoke|tst_model_connection|tst_restore)$"` | **4/4 通过** |
| 全量 | 以上 + 其余全部 | `ctest --test-dir build -j 4` | **65/65 通过** |

> 说明：S1/S2 测试各自使用临时数据库并在单个测试进程内自建夹具；不会读到真实库。S3 的只读测试会把临时库文件权限改成只读再恢复（仅临时文件）。

---

## 1. S1 全流程模拟（样例明细）

| 编号 | 样例 | 模拟步骤/断言 | 结果 |
|---|---|---|---|
| FLOW-01 | 三轮端到端 | `tst_e2e_three_mels`：连续 3 个 MEL → 执行/完成/结算/验收/复盘/关闭/下一轮，状态与历史事实不被覆盖 | 通过 |
| FLOW-02 | 新用户零访谈快速开始 | `tst_quickstart`：Q03/Q07/Q10 三题路径 → 基线 → 先开始 → 目标/MEL 就绪 | 通过 |
| FLOW-03 | A 段完整访谈 | `tst_onboarding`：作答→基线→修改回答→先开始 | 通过 |
| FLOW-04 | 先开始失败重试/幂等 | `tst_start_retry`：目标已建但 MEL 失败 → 再点先开始 → 只建 1 个 MEL，不重复建目标 | 通过 |
| FLOW-05 | 孤儿目标认领 | `tst_orphan_goal`：会话无 goal_uid + 存在无引用草稿 → 复用并激活，仍 1 个目标 | 通过 |
| FLOW-06 | 收尾→下一轮预填 | `tst_next_round`：上一轮关闭→下一动作预填→改分钟→开始下一轮；本轮回归新增「重复调用」见 BUG-01 | 通过 |
| FLOW-07 | 极简一键记录 | `tst_quick_actions`：做完了不伪造实际分钟；只记分钟不改完成度 | 通过 |
| FLOW-08 | 现在页全量命令 | `tst_now`：下一步/分钟记录/事实追加/低能量聚焦/完成执行/模式持久化/空态 | 通过 |

---

## 2. S2 主链/核心模块（样例明细）

| 编号 | 测试 | 覆盖 |
|---|---|---|
| CORE-01 | tst_mel | MEL 创建/确认/进度/完成/结算状态机与幂等 |
| CORE-02 | tst_review_state | 复盘状态、绑定当前 MEL、确认/关闭/恢复态 |
| CORE-03 | tst_assessment | 验收出题/提交/三档评分/确认/跳过与事务 |
| CORE-04 | tst_short_review | 短复盘三问+下一步，暂停/继续/结束联动 |
| CORE-05 | tst_questionnaire_calibration | 16 项状态问卷、分步、个人校准 |
| CORE-06 | tst_operations | 提醒规则/备份/操作历史 |
| CORE-07 | tst_knowledge | 知识条目导入/版本/检索/删除约束 |
| CORE-08 | tst_collections | 集合/标签关联（本轮新增重复标签提示、移除提示、清空消息断言） |
| CORE-09 | tst_shelf | 资料收件箱/在用/候选隔离 |
| CORE-10 | tst_retention | 保持抽查调度：到期候选/三档结果驱动间隔/推迟/并发 |

---

## 3. S3 破坏性测试（新增 `tests/tst_destructive_20261221.cpp`）

| 编号 | 破坏手法 | 预期判据 | 结果 |
|---|---|---|---|
| DEST-01 | 把临时库文件去掉写权限 → `DatabaseManager::open()` 只读打开 → 写 SQL | 写必须失败（不是假成功）；恢复写权限后**不重启、同会话**下一次取连接自动重开并写入成功 | 通过 |
| DEST-02 | 通过真实 `KnowledgeViewModel::addItem` 手动添加贴士 → 加集合/标签关联 → `removeGeneratedItem(uid)` 删除 | 删除成功；`knowledge_items_v5 / collection_items_v19 / item_tags_v19` 中该 uid 关联清零（O9/D-019） | 通过 |
| DEST-03 | 模拟连点/脚本重放：一轮关闭后 `NowViewModel::startNextRound()` **连续调用两次** | 第一次成功 active=1；第二次必须拒绝，`active` 仍 1、总 MEL 仍 2 | **第一次跑：失败（见 BUG-01）→ 修复后通过** |
| DEST-04 | 把 `PERSONOS_DB_PATH` 指向一个非 SQLite 的垃圾文本文件，调 `DatabaseManager::open()` | 必须返回 false、`lastError()` 非空、不崩溃；不把它当库 | 通过 |

---

## 4. 本轮发现并修复的 bug

### BUG-20261221-01：重复调用「开始下一轮」会出现两个 active 轮（严重度：中高 / 数据一致性）

- **发现**：DEST-03。构造：active 目标；一轮已 `closed`；`NowViewModel vm; vm.refresh(); vm.canStartNextRound()==true`；调用 `vm.startNextRound()` 成功后立刻再调用一次。
- **期望**：第二次应被拒绝，active 轮仍只有 1 个。
- **实际（修复前）**：`activeAfterSecond = 2`，`totalMels = 3`——第二次把刚建的新轮当"上一轮"克隆，再建并激活了一轮。
- **根因**：`NowViewModel::startNextRound()` 没有先检查「当前是否已有 active MEL」；只依赖 UI 层 `canStartNextRound` 控制按钮可见性。一旦连点/重放/旧页面残留调用，就会绕开 UI 守卫。
- **修复**：在 `NowViewModel::startNextRound()` 取到仓库后先 `melRepo.findActive(*userUid,1)`；非空 → `refresh()`、`m_error="当前已有一轮进行中，不能重复开始下一轮。"`、`emit changed(); return false;`。不新建、不修改状态。
- **复测**：`tst_destructive_20261221::doubleStartNextRoundMustNotCreateTwoActiveRounds` 通过（active=1、total=2）；全量 65/65 通过。
- **说明**：常规单线程 UI 下双击时，第一次 `refresh()` 会让按钮消失，因此正常点击不一定触发；但这是防御性漏洞（脚本重放/旧属性/慢渲染双击），已按破坏性测试要求补上守卫。

> 另：本轮测试首批还发现 D-007 的 `.then` 无 context 线程告警（在上一个 QA 轮内已定位修复并复测无 QWARN），不在本条 bug 编号内。

---

## 5. 复核与现场

- 最终构建：`appPersonOS.exe` 2026-12-21 **16:18:55**，36,016,462 B，SHA256 `E10821F1D2B1DF49AB9896BFF072A0F1CD74A6C9FA2949CA9AD72D3E7CA7A1EB`
- CTest 全量：**65/65 passed**（-j4，13.55s）；4 套件分别 8/8、10/10、4/4、4/4。
- `--ui-check`（`_scratch/defix-20261221.db` 真实库副本）：exit 0，stderr 0 字节。
- 真实库未动：mtime 仍 `2026-12-19 02:07:50`；测试临时库都在 `%TEMP%`，副本在 `_scratch/`。
- 修复/新增文件：`src/presentation/viewmodels/NowViewModel.cpp`（startNextRound 守卫）；新增 `tests/tst_destructive_20261221.cpp`；`CMakeLists.txt` 注册 `tst_destructive_20261221`（并为其 moc 补列 KnowledgeViewModel/ListItemModel/NowViewModel 源）。
- 工作树仍**未提交**（未 commit/tag/push）。
