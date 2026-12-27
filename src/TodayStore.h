#pragma once

#include <QDate>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QString>
#include <QStringList>
#include <QVector>

// POSE v0.7 的本地持久层：一份「三日周期」= 当前三日里的全部任务，条数不限。
//
// 规则：
//  - 每个三日周期从 `start` 起算，依次为 1st / 2nd / 3rd 日；当前周期的起点存
//    meta.unit_anchor，唯一标识存 meta.cycle_key（旧库首次升级时 = 起点日期）。
//  - 任务条数不限；同一周期内不搬动任务。
//  - 周期只有两种结束方式（由 finishSettlement 完成，且必须先拿到 AI 日报）：
//      1) manual：本周期任务全部完成，用户点「结束本周期」；
//      2) overdue：过了第 3 天仍未结束，进入第 4 天及以后时强制结算。
//    结算 = 原子事务：保存 AI 日报 → 把本周期全部任务归档到 cycle_archive →
//    清空活跃任务 tasks（不带到新周期）→ 周期起点前移到今天（今天 = 1st 日）
//    并记录 last_closed_*。
//    日报必须先写成功才结算：AI 失败不结算（未配模型时由程序按任务清单生成简单日报再结算），
//    失败时任务留在库里，等重试。
//  - 历史任务只追加不删：所有已结束周期的任务都在同一张 cycle_archive 表里，
//    用 cycle_key 列区分周期（不按周期/日期分表，也没有日期→表映射）；
//    unit_logs 每个已结束周期保留一份 AI 日报。
//  - 点击「做完了」记录 done_day；小字 1st/2nd/3rd = 完成日在**该任务所属周期**
//    中的位置（tasks 里只有当前周期任务，用当前起点计算即可）。
struct PoseTask
{
    qint64 id = 0;
    QString title;
    bool done = false;
    int position = 0;
    QString day;        // YYYY-MM-DD，本地日期；当前归属日
    QString doneDay;    // YYYY-MM-DD，本地完成日；未完成时为空
    QString tag;        // "1st" / "2nd" / "3rd"；未完成或日期异常时为空
    QString createdAt;  // UTC ISO；归档/重排时保留原始创建时间
    QString source = QStringLiteral("manual"); // v0.14：manual 手写 / assistant AI 助手生成（任务行小字「助手生成」）
    QString purpose;   // v0.21（B3）：AI 简化出的「目的」；空=未总结（显示原 title）
    bool assistant() const { return source == QStringLiteral("assistant"); }
};

// 一份已生成的三日日报（按周期键存档）。
struct UnitLog
{
    QString content;
    QString modelLabel;   // 例如 "DeepSeek API · deepseek-flash"
    QString generatedAt;  // UTC ISO
    QString sourceSig;    // 结算时的任务签名（留作审计）
    QString startDate;    // v0.24：被结束周期的真实起点 YYYY-MM-DD
    QString endDate;      // v0.24：实际覆盖到的最后一天 YYYY-MM-DD（提前结束早于名义第 3 天）
    QString reason;       // v0.24："manual" / "overdue"（旧行可能为空）
    bool valid() const { return !content.isEmpty(); }
};

// 一次周期结算的快照：被结束周期的键、日期范围、结束原因、结算前的任务与计数。
struct CycleSettlement
{
    QString closedKey;
    QString closedRange;   // 实际覆盖范围标签，例如 "12/17 – 12/18"
    QString closedReason;  // "manual" / "overdue"
    QString startDate;     // v0.24：起点 ISO
    QString endDate;       // v0.24：实际覆盖末日 ISO = min(今天, 名义第 3 天)
    QVector<PoseTask> tasks;
    int total = 0;
    int done = 0;
};

// v0.14：只读「往期周期」摘要（供复盘页查看历史日报与归档任务）。
struct ClosedCycleSummary
{
    QString key;          // unit_logs.unit_key = cycle_archive.cycle_key
    QString content;      // 日报全文
    QString modelLabel;
    QString generatedAt;  // UTC ISO（unit_logs.generated_at）
    QString startDate;    // v0.24
    QString endDate;      // v0.24
    QString reason;       // v0.24：manual / overdue / 空
};

// v0.28.1：差分卡一次应用的批量操作（oldTitle 为空 = 纯新增；非空 = 优先改同名未完成的助手任务，找不到则当新增）。
struct DiffApplyOp
{
    QString oldTitle;
    QString newTitle;
};

class TodayStore
{
public:
    explicit TodayStore(const QString &dbPath);
    ~TodayStore();

    TodayStore(const TodayStore &) = delete;
    TodayStore &operator=(const TodayStore &) = delete;

    bool open(QString *error = nullptr);
    void close();
    bool isOpen() const { return m_open; }
    QString dbPath() const { return m_dbPath; }
    QString lastError() const { return m_lastError; }

    // 测试/截图可注入“今天”；生产环境为空，使用本地日期。
    void setTodayForTests(const QDate &date) { m_todayOverride = date; }
    // 仅配合 setTodayForTests：全新库（还没有任务/归档/日报/已结束周期，周起点还是建库默认值）时，
    // 让注入的“今天”同时成为周期起点——否则 --today 模拟一个早于建库日的日期会出现“今天不在本周期内”。
    void reanchorIfFresh(const QDate &day);
    QDate today() const;
    QString todayKey() const;

    // 当前周期信息。
    QDate anchorDate() const { return m_anchor; } // 当前周期起点
    QDate unitStart() const;
    QDate unitEnd() const;
    int ordinalForDate(const QDate &date) const;          // 1 / 2 / 3；不在周期内为 0
    QString ordinalLabelForDate(const QDate &date) const; // "1st" / "2nd" / "3rd" / ""
    int todayOrdinal() const { return ordinalForDate(today()); }
    QString unitRangeLabel() const;                       // "12/17 – 12/19"
    QString currentCycleKey() const { return m_cycleKey; }
    bool isOverdue() const { return m_anchor.isValid() && today() > unitEnd(); }

    // 最近一次已结束周期的信息（没有则为空）。
    QString lastClosedKey() const { return m_lastClosedKey; }
    QString lastClosedRange() const { return m_lastClosedRange; }
    QString lastClosedReason() const { return m_lastClosedReason; }
    QString lastClosedAt() const { return m_lastClosedAt; }

    // 当前周期内全部任务（按归属日、位置、id 排序；已完成/未完成混合，不分组）。
    QVector<PoseTask> tasksForUnit(QString *error = nullptr) const;
    QVector<PoseTask> tasksForToday(QString *error = nullptr) const;
    int taskCountForToday(QString *error = nullptr) const;

    // 成功返回新行 id（>0）；失败返回 -1 并写入 error。
    qint64 addTask(const QString &title, QString *error = nullptr);
    // v0.14：批量加入「AI 助手生成」的任务（source=assistant，当前周期归属日 = 今天）。
    // 整体校验通过才在一个事务里写入：任一条非法（空/过长/全部重复）则整批不写入。
    // 返回成功写入的条数；失败返回 -1 并写入 error。
    int addAssistantTasks(const QStringList &titles, QString *error = nullptr);
    bool setDone(qint64 id, bool done, QString *error = nullptr);
    // v0.21（B3）：任务总结——只改 purpose（不改 title）；以及 B2 差分改量（改未完成任务的标题）。
    bool setPurpose(qint64 id, const QString &purpose, QString *error = nullptr);
    // v0.30：clearPurpose 默认 true（旧行为：改名清旧目的句）；传 false 时保留已有 purpose（界面行内改原句用）。
    bool renameTask(qint64 id, const QString &title, QString *error = nullptr, bool clearPurpose = true);
    // v0.28.1：差分卡整笔应用（一个事务完成改名/转新增/纯新增，任一步失败整笔回滚）。成功返回实际修改/新增条数，失败 -1。
    int applyDiffTasks(const QVector<DiffApplyOp> &ops, QString *error = nullptr);
    bool removeTask(qint64 id, QString *error = nullptr);

    // 只读快照：当前周期全部任务 + 周期键/范围/计数（不改库）。
    // ReviewViewModel 先取快照去调 AI；AI 成功后再 finishSettlement。
    bool currentCycleSnapshot(CycleSettlement *out, QString *error = nullptr) const;

    // 原子完成结算（必须在 AI 日报成功生成后调用）：
    //  - 保存日报到 unit_logs（键 = 快照里的旧周期键）；
    //  - 把本周期全部任务（完成 + 未完成）追加归档到 cycle_archive（单表，cycle_key 区分）；
    //  - 清空活跃任务 tasks（不带到新周期；历史看 cycle_archive）；
    //  - 周期起点改为今天、周期键 = 今天#序号、记录 last_closed_*。
    //  事务内任一步失败都回滚：不写报告、不归档、不删任务、周期不动。
    // snapshot 必须是当前周期的最新快照（周期键/任务数不一致会被拒绝，任务保持不动）。
    // v0.30：allowUnfinishedManual = true 时允许「手动提前结束（含未完成任务）」；默认 false 保持旧守卫。
    bool finishSettlement(const CycleSettlement &snapshot, const QString &reason,
                          const QString &logContent, const QString &modelLabel,
                          const QString &generatedAtUtcIso, QString *error = nullptr,
                          bool allowUnfinishedManual = false);

    // 逾期但本周期没有任何任务：不调用 AI、不生成报告，只把周期起点滚到今天。
    bool rolloverEmptyOverdueCycle(QString *error = nullptr);

    // 三日日报存档（表 unit_logs）。
    UnitLog unitLog(const QString &unitKey, QString *error = nullptr) const;
    // v0.14：往期周期（所有在 unit_logs 里有 AI 日报的已结束周期），按生成时间倒序。
    QVector<ClosedCycleSummary> closedCycleLogs(QString *error = nullptr) const;
    // v0.14：某个已结束周期的归档任务（cycle_archive 里同一 cycle_key 的行；按 day, position, id 排序）。
    QVector<PoseTask> archivedTasksForKey(const QString &cycleKey, QString *error = nullptr) const;
    // v0.30：同上，但 PoseTask.id = cycle_archive 行 id（承接区按归档行 id 认领；顺序仍 day, position, id）。
    QVector<PoseTask> archivedTasksWithIdsForKey(const QString &cycleKey, QString *error = nullptr) const;

    // v0.30：任务顺序手动调整（当前周期；用 meta.unit_manual_order_v030 记录 id 顺序，不改 day / position）。
    bool moveTaskOrder(qint64 id, int offset, QString *error = nullptr);
    bool promoteTaskNext(qint64 id, QString *error = nullptr);

    // v0.30：上一轮承接区——按归档行 id 认领 / 收起（只用 meta：carry_over_claimed_v030 / carry_over_collapsed_v030；
    // 兼容旧 carry_over_handled_key：已处理过的旧轮不再显示）。
    struct CarryOverClaimResult
    {
        bool ok = false;
        int added = 0;
        int skipped = 0;
        QString error;
    };
    QVector<PoseTask> carryOverItems(QString *error = nullptr) const;
    CarryOverClaimResult claimCarryOver(const QVector<qint64> &archiveIds);
    bool carryOverCollapsed() const;
    bool setCarryOverCollapsed(bool collapsed, QString *error = nullptr);

    // v0.24：新周期承接上一轮未完成（绝不自动带入，只有用户点按钮才调用）：
    // 把 lastClosedKey 周期里未完成的任务挑回当前周期（保留 title/source/purpose；已在当前清单同名的不重复加），
    // 并在同一事务里记下 carry_over_handled_key = lastClosedKey（卡片随之关闭、重开不再出现）。
    // 返回实际新增条数（>=0；已全部在清单里也会记 handled 并返回 0）；失败返回 -1。
    int adoptUnfinishedFromLastClosed(QString *error = nullptr);
    bool dismissCarryOver(QString *error = nullptr);
    QString carryOverHandledKey() const;

private:
    bool ensureSchema(QString *error);
    bool ensureCycleState(QString *error);
    QString metaValue(const QString &key, bool *ok = nullptr) const;
    bool writeMeta(const QString &key, const QString &value);
    PoseTask taskFromQuery(const QSqlQuery &query) const;
    void compactPositions(const QString &day);
    QVector<qint64> manualOrderIds() const;
    bool writeManualOrder(const QVector<qint64> &ids, QString *error);
    QVector<qint64> carryOverClaimedIds() const;
    bool writeCarryOverClaimed(const QVector<qint64> &ids, QString *error);
    bool fail(const QString &message, QString *error);

    QString m_dbPath;
    QString m_connectionName;
    QSqlDatabase m_db;
    QDate m_todayOverride;
    bool m_reanchorTried = false; // reanchorIfFresh 每次打开只尝试一次（后续再注入“今天”不再挪周期起点）
    QDate m_anchor;          // 当前周期起点
    QString m_cycleKey;      // 当前周期唯一键
    int m_cycleSeq = 0;
    QString m_lastClosedKey;
    QString m_lastClosedRange;
    QString m_lastClosedReason;
    QString m_lastClosedAt;
    mutable QString m_lastError;
    bool m_open = false;
};
