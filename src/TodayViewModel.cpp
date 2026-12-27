#include "TodayViewModel.h"

#include <QStringList>
#include <QVariantMap>

namespace {

QString dateLabelFor(const QDate &date)
{
    static const QStringList weekdays = {
        QStringLiteral("周一"), QStringLiteral("周二"), QStringLiteral("周三"),
        QStringLiteral("周四"), QStringLiteral("周五"), QStringLiteral("周六"),
        QStringLiteral("周日")};
    const int index = qBound(0, date.dayOfWeek() - 1, 6);
    return QStringLiteral("%1月%2日 · %3")
        .arg(date.month())
        .arg(date.day())
        .arg(weekdays.at(index));
}

} // namespace

TodayViewModel::TodayViewModel(const QString &dbPath, QObject *parent)
    : QObject(parent)
    , m_store(dbPath)
{
    QString error;
    if (!m_store.open(&error)) {
        m_storageError = error;
    } else {
        m_ready = true;
        refresh();
    }

    // 跨午夜时刷新日期与任务列表；是否逾期由 ReviewViewModel 监听 changed 后触发结算。
    m_dayTimer.setInterval(30000);
    connect(&m_dayTimer, &QTimer::timeout, this, &TodayViewModel::refreshIfDayChanged);
    m_dayTimer.start();
}

void TodayViewModel::setError(const QString &message)
{
    if (m_error == message)
        return;
    m_error = message;
    emit errorChanged();
}

void TodayViewModel::clearError()
{
    setError(QString());
}

bool TodayViewModel::setTodayForTests(const QDate &date)
{
    if (!date.isValid())
        return false;
    m_store.setTodayForTests(date);
    if (m_ready) {
        m_store.reanchorIfFresh(date); // 全新库：注入的“今天”同时作为周期起点（--today 模拟用）
        refresh();
    }
    return true;
}

void TodayViewModel::refreshIfDayChanged()
{
    if (m_ready && m_store.today() != m_lastDate)
        refresh();
}

void TodayViewModel::refresh()
{
    if (!m_ready) {
        emit changed();
        return;
    }
    QString error;
    const QVector<PoseTask> rows = m_store.tasksForUnit(&error);
    if (!error.isEmpty())
        m_storageError = error;
    else
        m_storageError.clear();

    QVariantList list;
    bool foundCurrent = false;
    int unitDone = 0;
    for (const PoseTask &task : rows) {
        QVariantMap item;
        item.insert(QStringLiteral("id"), static_cast<int>(task.id));
        item.insert(QStringLiteral("title"), task.title);
        item.insert(QStringLiteral("done"), task.done);
        item.insert(QStringLiteral("tag"), task.tag); // "1st" / "2nd" / "3rd" 或空
        item.insert(QStringLiteral("source"), task.source); // v0.14：manual / assistant
        item.insert(QStringLiteral("assistant"),
                    task.source == QStringLiteral("assistant")); // TaskRow 小字「助手生成」
        item.insert(QStringLiteral("purpose"), task.purpose); // v0.21（B3）：AI 简化出的目的（空=未总结）
        const bool isCurrent = !task.done && !foundCurrent;
        if (isCurrent)
            foundCurrent = true;
        item.insert(QStringLiteral("current"), isCurrent);
        list.append(item);
        if (task.done)
            ++unitDone;
    }

    m_tasks = list;
    m_total = rows.size();
    m_done = unitDone;
    m_lastDate = m_store.today();
    m_dateLabel = dateLabelFor(m_lastDate);
    m_todayOrdinalText = m_store.ordinalLabelForDate(m_lastDate);
    m_unitRangeLabel = m_store.unitRangeLabel();
    m_unitKey = m_store.currentCycleKey();
    m_overdue = m_store.isOverdue();
    rebuildCarryOver();
    emit changed();
}

void TodayViewModel::rebuildCarryOver()
{
    m_hasCarryOver = false;
    m_carryOverCount = 0;
    m_carryOverRangeLabel.clear();
    m_carryOverPreview.clear();
    m_carryOverItems.clear();
    m_carryOverCollapsed = false;
    if (!m_ready)
        return;
    const QString lastKey = m_store.lastClosedKey();
    if (lastKey.isEmpty())
        return;
    if (m_carryOverNoticeKey != lastKey) {
        m_carryOverNotice.clear();
        m_carryOverNoticeKey.clear();
    }
    // v0.30：上一轮未认领的候选（已按归档行 id 划掉的不再显示；旧 handled_key 已处理过的轮不显示）。
    const QVector<PoseTask> items = m_store.carryOverItems();
    QStringList previews;
    QVariantList list;
    for (const PoseTask &t : items) {
        ++m_carryOverCount;
        const QString display = t.purpose.trimmed().isEmpty() ? t.title : t.purpose;
        if (previews.size() < 3)
            previews << display;
        QVariantMap item;
        item.insert(QStringLiteral("archiveId"), static_cast<qint64>(t.id));
        item.insert(QStringLiteral("id"), static_cast<qint64>(t.id));
        item.insert(QStringLiteral("title"), t.title);
        item.insert(QStringLiteral("purpose"), t.purpose);
        item.insert(QStringLiteral("displayTitle"), display);
        list.append(item);
    }
    if (m_carryOverCount <= 0)
        return;
    m_carryOverPreview = previews;
    m_carryOverItems = list;
    m_carryOverRangeLabel = m_store.lastClosedRange();
    m_carryOverCollapsed = m_store.carryOverCollapsed();
    m_hasCarryOver = true;
}

int TodayViewModel::adoptCarryOver()
{
    if (!m_ready)
        return 0;
    refreshIfDayChanged();
    if (m_settling) {
        setError(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候。"));
        return 0;
    }
    if (m_store.isOverdue()) {
        refresh();
        setError(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"));
        return 0;
    }
    QString error;
    const int added = m_store.adoptUnfinishedFromLastClosed(&error);
    if (added < 0) {
        setError(error);
        return 0;
    }
    clearError();
    refresh();
    return added;
}

void TodayViewModel::dismissCarryOver()
{
    if (!m_ready || m_settling)
        return;
    QString error;
    if (!m_store.dismissCarryOver(&error)) {
        setError(error);
        return;
    }
    refresh();
}

bool TodayViewModel::snapshotCurrentCycle(CycleSettlement *out)
{
    if (!m_ready)
        return false;
    refreshIfDayChanged();
    QString error;
    if (!m_store.currentCycleSnapshot(out, &error)) {
        setError(error);
        return false;
    }
    return true;
}

bool TodayViewModel::finishSettlement(const CycleSettlement &snapshot, const QString &reason,
                                      const QString &content, const QString &modelLabel,
                                      const QString &generatedAtUtcIso, bool allowUnfinishedManual)
{
    if (!m_ready)
        return false;
    QString error;
    if (!m_store.finishSettlement(snapshot, reason, content, modelLabel, generatedAtUtcIso,
                                  &error, allowUnfinishedManual)) {
        setError(error);
        m_settling = false;
        // 结算被拒（例如任务在生成期间变了）后必须重新读库：否则 m_tasks/m_done/m_overdue
        // 仍是旧缓存，Review 会拿着过期的 allDone 允许 manual 重试，甚至按“全部完成”结算。
        refresh();
        return false;
    }
    clearError();
    m_settling = false;
    refresh();
    return true;
}

bool TodayViewModel::rolloverEmptyOverdueCycle()
{
    if (!m_ready)
        return false;
    refreshIfDayChanged();
    QString error;
    if (!m_store.rolloverEmptyOverdueCycle(&error)) {
        setError(error);
        return false;
    }
    clearError();
    refresh();
    return true;
}

// v0.21（B3）：任务总结采用/撤销 → 写/清 tasks.purpose（title 原句保留）。
// v0.23：与 addTask/toggleTask/removeTask 一样受 settling / 逾期 / 时钟回拨约束。
bool TodayViewModel::setTaskPurpose(int id, const QString &purpose)
{
    if (!m_ready)
        return false;
    refreshIfDayChanged();
    if (m_settling) {
        setError(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候。"));
        return false;
    }
    if (m_store.isOverdue()) {
        refresh();
        setError(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"));
        return false;
    }
    QString error;
    if (!m_store.setPurpose(id, purpose, &error)) {
        setError(error);
        return false;
    }
    clearError();
    refresh();
    return true;
}

bool TodayViewModel::clearTaskPurpose(int id)
{
    return setTaskPurpose(id, QString());
}

// v0.21（B2）：差分「改量/替换」→ 改未完成任务的标题（保留换行，清旧 purpose）。
bool TodayViewModel::renameTask(int id, const QString &title)
{
    if (!m_ready)
        return false;
    refreshIfDayChanged();
    if (m_settling) {
        setError(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候。"));
        return false;
    }
    if (m_store.isOverdue()) {
        refresh();
        setError(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"));
        return false;
    }
    const QString t = title.trimmed();
    if (t.isEmpty() || t.size() > 120) {
        setError(QStringLiteral("任务标题无效（1–120 字）。"));
        return false;
    }
    QString error;
    if (!m_store.renameTask(id, t, &error)) {
        setError(error);
        return false;
    }
    clearError();
    refresh();
    return true;
}

void TodayViewModel::setSettling(bool on)
{
    if (m_settling == on)
        return;
    m_settling = on;
    emit changed();
}

UnitLog TodayViewModel::unitLog(const QString &unitKey) const
{
    return m_store.unitLog(unitKey);
}

QVector<ClosedCycleSummary> TodayViewModel::closedCycleLogs() const
{
    return m_store.closedCycleLogs();
}

QVector<PoseTask> TodayViewModel::archivedTasksForKey(const QString &cycleKey) const
{
    return m_store.archivedTasksForKey(cycleKey);
}

bool TodayViewModel::addTask(const QString &title)
{
    if (!m_ready) {
        setError(m_storageError.isEmpty() ? QStringLiteral("数据暂时不可用。") : m_storageError);
        return false;
    }
    refreshIfDayChanged();
    if (m_settling) {
        setError(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候。"));
        return false;
    }
    if (m_store.isOverdue()) {
        refresh();
        setError(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"));
        return false;
    }
    QString error;
    const qint64 id = m_store.addTask(title, &error);
    if (id <= 0) {
        refresh();
        setError(error.isEmpty() ? QStringLiteral("暂时没能添加，请再试一次。") : error);
        return false;
    }
    clearError();
    refresh();
    return true;
}

int TodayViewModel::addAssistantTasks(const QStringList &titles)
{
    if (!m_ready) {
        setError(m_storageError.isEmpty() ? QStringLiteral("数据暂时不可用。") : m_storageError);
        return 0;
    }
    refreshIfDayChanged();
    if (m_settling) {
        setError(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候。"));
        return 0;
    }
    if (m_store.isOverdue()) {
        refresh();
        setError(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"));
        return 0;
    }
    QString error;
    const int added = m_store.addAssistantTasks(titles, &error);
    if (added <= 0) {
        refresh();
        setError(error.isEmpty() ? QStringLiteral("暂时没能加入任务，请再试一次。") : error);
        return 0;
    }
    clearError();
    refresh();
    return added;
}

int TodayViewModel::applyDiffTasks(const QVector<DiffApplyOp> &ops)
{
    if (!m_ready) {
        setError(m_storageError.isEmpty() ? QStringLiteral("数据暂时不可用。") : m_storageError);
        return -1;
    }
    refreshIfDayChanged();
    if (m_settling) {
        setError(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候。"));
        return -1;
    }
    if (m_store.isOverdue()) {
        refresh();
        setError(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"));
        return -1;
    }
    QString error;
    const int changed = m_store.applyDiffTasks(ops, &error);
    if (changed < 0) {
        refresh();
        setError(error.isEmpty() ? QStringLiteral("保存任务调整失败，请再试一次。") : error);
        return -1;
    }
    clearError();
    refresh();
    return changed;
}

bool TodayViewModel::renameTaskKeepPurpose(int id, const QString &title)
{
    if (!m_ready) {
        setError(m_storageError.isEmpty() ? QStringLiteral("数据暂时不可用。") : m_storageError);
        return false;
    }
    refreshIfDayChanged();
    if (m_settling) {
        setError(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候。"));
        return false;
    }
    if (m_store.isOverdue()) {
        refresh();
        setError(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"));
        return false;
    }
    const QString t = title.trimmed();
    if (t.isEmpty() || t.size() > 120) {
        setError(QStringLiteral("任务标题无效（1–120 字）。"));
        return false;
    }
    QString error;
    if (!m_store.renameTask(id, t, &error, false)) {
        setError(error);
        return false;
    }
    clearError();
    refresh();
    return true;
}

bool TodayViewModel::moveTaskOrder(int id, int offset)
{
    if (!m_ready) {
        setError(m_storageError.isEmpty() ? QStringLiteral("数据暂时不可用。") : m_storageError);
        return false;
    }
    refreshIfDayChanged();
    if (m_settling) {
        setError(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候。"));
        return false;
    }
    if (m_store.isOverdue()) {
        refresh();
        setError(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"));
        return false;
    }
    QString error;
    if (!m_store.moveTaskOrder(id, offset, &error)) {
        setError(error.isEmpty() ? QStringLiteral("调整顺序失败，请再试一次。") : error);
        return false;
    }
    clearError();
    refresh();
    return true;
}

bool TodayViewModel::promoteTaskNext(int id)
{
    if (!m_ready) {
        setError(m_storageError.isEmpty() ? QStringLiteral("数据暂时不可用。") : m_storageError);
        return false;
    }
    refreshIfDayChanged();
    if (m_settling) {
        setError(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候。"));
        return false;
    }
    if (m_store.isOverdue()) {
        refresh();
        setError(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"));
        return false;
    }
    QString error;
    if (!m_store.promoteTaskNext(id, &error)) {
        setError(error.isEmpty() ? QStringLiteral("设为下一步失败，请再试一次。") : error);
        return false;
    }
    clearError();
    refresh();
    return true;
}

QVariantMap TodayViewModel::claimCarryOverItems(const QVariantList &archiveIds)
{
    QVector<qint64> ids;
    for (const QVariant &v : archiveIds) {
        bool ok = false;
        const qint64 id = v.toLongLong(&ok);
        if (ok && id > 0)
            ids.push_back(id);
    }
    return claimCarryOverCore(ids, false);
}

QVariantMap TodayViewModel::claimCarryOverCore(const QVector<qint64> &ids, bool allRemaining)
{
    QVariantMap out;
    out.insert(QStringLiteral("ok"), false);
    out.insert(QStringLiteral("added"), 0);
    out.insert(QStringLiteral("skipped"), 0);
    auto reject = [this, &out](const QString &msg) {
        out.insert(QStringLiteral("message"), msg);
        setError(msg);
        return out;
    };
    if (!m_ready)
        return reject(m_storageError.isEmpty() ? QStringLiteral("数据暂时不可用。") : m_storageError);
    refreshIfDayChanged();
    if (m_settling)
        return reject(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候。"));
    if (m_store.today() < m_store.unitStart())
        return reject(QStringLiteral("今天的日期早于本周期起点（可能系统时间被改过），请检查日期后再试。"));
    if (m_store.isOverdue()) {
        refresh();
        return reject(QStringLiteral("当前周期已逾期，请先在复盘页完成日报结算后再认领。"));
    }
    if (!allRemaining && ids.isEmpty()) {
        // 底层 m_store.claimCarryOver 把空 QVector 解释为「认领全部剩余」，绝不能从空选择/全非法 id 传空进去。
        return reject(QStringLiteral("没有选中有效的条目，没有添加任务。"));
    }
    const TodayStore::CarryOverClaimResult res = m_store.claimCarryOver(ids);
    if (!res.ok) {
        refresh();
        return reject(res.error.isEmpty() ? QStringLiteral("认领失败，请再试一次。") : res.error);
    }
    clearError();
    refresh();
    QString msg;
    if (res.added == 0)
        msg = QStringLiteral("这些在清单里都已经有了，没有重复添加。");
    else if (res.skipped > 0)
        msg = QStringLiteral("已把 %1 条放进清单末尾，%2 条清单里已有同名、没有重复加。")
                  .arg(res.added).arg(res.skipped);
    else
        msg = QStringLiteral("已把 %1 条放进清单末尾。").arg(res.added);
    m_carryOverNoticeKey = m_store.lastClosedKey();
    m_carryOverNotice = msg;
    out.insert(QStringLiteral("ok"), true);
    out.insert(QStringLiteral("added"), res.added);
    out.insert(QStringLiteral("skipped"), res.skipped);
    out.insert(QStringLiteral("message"), msg);
    emit changed();
    return out;
}

QVariantMap TodayViewModel::claimAllCarryOver()
{
    return claimCarryOverCore(QVector<qint64>(), true);
}

void TodayViewModel::setCarryOverCollapsed(bool collapsed)
{
    if (!m_ready)
        return;
    QString error;
    if (!m_store.setCarryOverCollapsed(collapsed, &error)) {
        setError(error.isEmpty() ? QStringLiteral("操作失败，请再试一次。") : error);
        return;
    }
    clearError();
    refresh();
}

bool TodayViewModel::toggleTask(int id)
{
    if (!m_ready)
        return false;
    refreshIfDayChanged();
    if (m_settling) {
        setError(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候。"));
        return false;
    }
    if (m_store.isOverdue()) {
        refresh();
        setError(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"));
        return false;
    }

    bool wasDone = false;
    bool found = false;
    for (const QVariant &entry : m_tasks) {
        const QVariantMap item = entry.toMap();
        if (item.value(QStringLiteral("id")).toInt() == id) {
            wasDone = item.value(QStringLiteral("done")).toBool();
            found = true;
            break;
        }
    }
    if (!found) {
        setError(QStringLiteral("这条任务已经不存在了。"));
        return false;
    }
    QString error;
    if (!m_store.setDone(id, !wasDone, &error)) {
        setError(error);
        return false;
    }
    clearError();
    refresh();
    return true;
}

bool TodayViewModel::removeTask(int id)
{
    if (!m_ready)
        return false;
    refreshIfDayChanged();
    if (m_settling) {
        setError(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候。"));
        return false;
    }
    if (m_store.isOverdue()) {
        refresh();
        setError(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"));
        return false;
    }
    for (const QVariant &v : m_tasks) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toInt() == id && m.value(QStringLiteral("done")).toBool()) {
            setError(QStringLiteral("已完成的任务不能删除；如需移除，请先撤销完成（点左侧 ✓）后再删。"));
            return false;
        }
    }
    QString error;
    if (!m_store.removeTask(id, &error)) {
        setError(error);
        return false;
    }
    clearError();
    refresh();
    return true;
}
