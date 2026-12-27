#pragma once

#include <QDate>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>

#include "TodayStore.h"

// POSE v0.7 的任务视图模型：
//  - 当前三日周期（从当前起点起算 1st/2nd/3rd 日）的全部任务，一页扁平显示；
//  - 完成时标 1st/2nd/3rd（完成日在当前周期里的位置）；
//  - 任务条数不限；周期结束（全部完成后手动结束 / 逾期强制结算）由
//    ReviewViewModel 先取快照调 AI，成功后才 finishSettlement；生成期间 settling 锁住增删改。
class TodayViewModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList tasks READ tasks NOTIFY changed)
    Q_PROPERTY(int total READ total NOTIFY changed)             // 当前周期任务总数
    Q_PROPERTY(int done READ done NOTIFY changed)               // 当前周期已完成数
    Q_PROPERTY(QString dateLabel READ dateLabel NOTIFY changed) // 12月17日 · 周四
    Q_PROPERTY(QString todayOrdinalText READ todayOrdinalText NOTIFY changed) // 1st/2nd/3rd（逾期时为空）
    Q_PROPERTY(QString unitRangeLabel READ unitRangeLabel NOTIFY changed)     // 12/17 – 12/19
    Q_PROPERTY(QString unitKey READ unitKey NOTIFY changed)                   // 当前周期唯一键
    Q_PROPERTY(bool overdue READ overdue NOTIFY changed)                      // 今天已超过周期第 3 天
    Q_PROPERTY(bool settling READ settling NOTIFY changed)                    // 正在生成 AI 日报并结算
    Q_PROPERTY(QString error READ error NOTIFY errorChanged)
    Q_PROPERTY(QString storageError READ storageError NOTIFY changed)
    // v0.24：上一轮已结算后有未完成任务 → 提供「一键挑回这一轮 / 忽略」卡（绝不自动带入）。
    Q_PROPERTY(bool hasCarryOver READ hasCarryOver NOTIFY changed)
    Q_PROPERTY(int carryOverCount READ carryOverCount NOTIFY changed)
    Q_PROPERTY(QString carryOverRangeLabel READ carryOverRangeLabel NOTIFY changed)
    Q_PROPERTY(QStringList carryOverPreview READ carryOverPreview NOTIFY changed)
    // v0.30：承接区——可收起、按归档行 id 认领、显示原句；carryOverNotice 为最近一次认领提示。
    Q_PROPERTY(bool carryOverCollapsed READ carryOverCollapsed NOTIFY changed)
    Q_PROPERTY(QVariantList carryOverItems READ carryOverItems NOTIFY changed)
    Q_PROPERTY(QString carryOverNotice READ carryOverNotice NOTIFY changed)

public:
    explicit TodayViewModel(const QString &dbPath, QObject *parent = nullptr);

    QVariantList tasks() const { return m_tasks; }
    int total() const { return m_total; }
    int done() const { return m_done; }
    QString dateLabel() const { return m_dateLabel; }
    QString todayOrdinalText() const { return m_todayOrdinalText; }
    QString unitRangeLabel() const { return m_unitRangeLabel; }
    QString unitKey() const { return m_unitKey; }
    bool overdue() const { return m_overdue; }
    bool settling() const { return m_settling; }
    QString error() const { return m_error; }
    QString storageError() const { return m_storageError; }
    bool hasCarryOver() const { return m_hasCarryOver; }
    int carryOverCount() const { return m_carryOverCount; }
    QString carryOverRangeLabel() const { return m_carryOverRangeLabel; }
    QStringList carryOverPreview() const { return m_carryOverPreview; }
    bool carryOverCollapsed() const { return m_carryOverCollapsed; }
    QVariantList carryOverItems() const { return m_carryOverItems; }
    QString carryOverNotice() const { return m_carryOverNotice; }

    QString lastClosedKey() const { return m_store.lastClosedKey(); }
    QString lastClosedRange() const { return m_store.lastClosedRange(); }
    QString lastClosedReason() const { return m_store.lastClosedReason(); }
    QString lastClosedAt() const { return m_store.lastClosedAt(); }
    QDate unitStart() const { return m_store.unitStart(); }
    QDate unitEnd() const { return m_store.unitEnd(); }
    QDate today() const { return m_store.today(); } // v0.20：供目标到期归档等按“今天”判断（可用 --today 注入）
    QString lastStoreError() const { return m_store.lastError(); }

    // 仅开发/截图使用：--today=YYYY-MM-DD 注入“今天”。生产环境不调用。
    bool setTodayForTests(const QDate &date);

    Q_INVOKABLE bool addTask(const QString &title);
    // v0.14：把 AI 助手生成的任务写入当前周期（任务页会显示「助手生成」小字）。
    // 整体校验；返回实际写入条数（>0 成功；0 失败/空）。
    Q_INVOKABLE int addAssistantTasks(const QStringList &titles);
    Q_INVOKABLE bool toggleTask(int id);
    Q_INVOKABLE bool removeTask(int id);
    // v0.21（B3）：AI 简化目的 → 写/清 tasks.purpose（title 原句不动）。
    Q_INVOKABLE bool setTaskPurpose(int id, const QString &purpose);
    Q_INVOKABLE bool clearTaskPurpose(int id);
    // v0.21（B2）：差分「改量/替换」→ 改未完成任务的标题（默认清旧 purpose，旧流程行为不变）。
    Q_INVOKABLE bool renameTask(int id, const QString &title);
    // v0.30：界面行内改原句——保留已有目的句（purpose 不动）。
    Q_INVOKABLE bool renameTaskKeepPurpose(int id, const QString &title);
    // v0.30：当前周期手动顺序（界面上看到的这一份平铺顺序；不改 day）+ 设为下一步。
    Q_INVOKABLE bool moveTaskOrder(int id, int offset);
    Q_INVOKABLE bool promoteTaskNext(int id);
    Q_INVOKABLE void clearError();
    Q_INVOKABLE void refreshIfDayChanged();
    Q_INVOKABLE void refresh();
    Q_INVOKABLE int adoptCarryOver();
    Q_INVOKABLE void dismissCarryOver();
    // v0.30：承接区新交互——按归档行 id 认领（只认非空有效 id；空/全非法列表不加任务，全量认领走 claimAllCarryOver）；
    // 返回 {ok, added, skipped, message}。
    Q_INVOKABLE QVariantMap claimCarryOverItems(const QVariantList &archiveIds);
    Q_INVOKABLE QVariantMap claimAllCarryOver();
    Q_INVOKABLE void setCarryOverCollapsed(bool collapsed);

    // 差分卡整笔应用（C++ 调用）：一个事务完成全部改名与新增，失败返回 -1 且不改任何任务。
    int applyDiffTasks(const QVector<DiffApplyOp> &ops);

    // 给「复盘」的日报用（C++ 调用，不暴露给 QML）：
    //  - snapshotCurrentCycle：只读取当前周期快照（先拿去调 AI）；
    //  - finishSettlement：AI 或本地简单日报成功后原子写入日报 + 清空任务 + 周期前移；
    //  - rolloverEmptyOverdueCycle：逾期但空单时静默滚动，不调 AI、不出报告；
    //  - setSettling：生成期间锁住任务增删改；
    //  - unitLog：读取指定周期的 AI 日报。
    bool snapshotCurrentCycle(CycleSettlement *out);
    bool finishSettlement(const CycleSettlement &snapshot, const QString &reason,
                          const QString &content, const QString &modelLabel,
                          const QString &generatedAtUtcIso, bool allowUnfinishedManual = false);
    bool rolloverEmptyOverdueCycle();
    void setSettling(bool on);
    UnitLog unitLog(const QString &unitKey) const;
    // v0.14：往期周期（复盘页「往期日报」只读列表）与归档任务查询。
    QVector<ClosedCycleSummary> closedCycleLogs() const;
    QVector<PoseTask> archivedTasksForKey(const QString &cycleKey) const;

signals:
    void changed();
    void errorChanged();

private:
    void setError(const QString &message);
    void rebuildCarryOver();
    QVariantMap claimCarryOverCore(const QVector<qint64> &ids, bool allRemaining);

    TodayStore m_store;
    QTimer m_dayTimer;
    QVariantList m_tasks;
    int m_total = 0;
    int m_done = 0;
    QString m_dateLabel;
    QString m_todayOrdinalText;
    QString m_unitRangeLabel;
    QString m_unitKey;
    bool m_overdue = false;
    bool m_settling = false;
    bool m_hasCarryOver = false;
    int m_carryOverCount = 0;
    QString m_carryOverRangeLabel;
    QStringList m_carryOverPreview;
    QVariantList m_carryOverItems;
    bool m_carryOverCollapsed = false;
    QString m_carryOverNotice;
    QString m_carryOverNoticeKey;
    QString m_error;
    QString m_storageError;
    QDate m_lastDate;
    bool m_ready = false;
};
