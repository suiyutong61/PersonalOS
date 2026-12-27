#include "AchievementViewModel.h"

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

#include <algorithm>

namespace {

QString rangeLabelForDates(const QDate &start, const QDate &end)
{
    if (!start.isValid() || !end.isValid())
        return QString();
    return QStringLiteral("%1月%2日-%3月%4日")
            .arg(start.month()).arg(start.day()).arg(end.month()).arg(end.day());
}

QString completedLabelOf(const QString &utcIso)
{
    if (utcIso.isEmpty())
        return QString();
    const QDateTime dt = QDateTime::fromString(utcIso, Qt::ISODate);
    if (!dt.isValid())
        return utcIso;
    const QDateTime local = dt.toLocalTime();
    if (local.date().year() == QDate::currentDate().year())
        return local.toString(QStringLiteral("M月d日 HH:mm"));
    return local.toString(QStringLiteral("yyyy年M月d日 HH:mm"));
}

} // namespace

AchievementViewModel::AchievementViewModel(const QString &dbPath, QObject *parent)
    : QObject(parent)
    , m_dbPath(dbPath)
{
    m_connName = QStringLiteral("pose_achievements_%1").arg(reinterpret_cast<quintptr>(this), 0, 16);
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connName);
        db.setDatabaseName(dbPath);
        m_ready = db.open();
        if (m_ready) {
            QSqlQuery pragma(db);
            pragma.exec(QStringLiteral("PRAGMA busy_timeout=3000"));
        } else {
            m_error = QStringLiteral("打开成就数据失败：") + db.lastError().text();
        }
    }
    refresh();
}

AchievementViewModel::~AchievementViewModel()
{
    {
        QSqlDatabase db = QSqlDatabase::database(m_connName, false);
        if (db.isOpen())
            db.close();
    }
    QSqlDatabase::removeDatabase(m_connName);
}

void AchievementViewModel::refresh()
{
    m_cycles.clear();
    m_completedGoals.clear();
    m_completedTaskCount = 0;
    m_achievedGoalCount = 0;
    m_error.clear();
    if (!m_ready) {
        emit changed();
        return;
    }
    QSqlDatabase db = QSqlDatabase::database(m_connName, false);

    // 只读已结算周期（上一个及更早）；当前正在进行的周期不统计，等结算后才进成就。
    // 已结算周期来自 cycle_archive ∪ unit_logs 的 cycle_key，按开始日倒序。
    QSet<QString> keys;
    {
        QSqlQuery q(db);
        if (q.exec(QStringLiteral("SELECT DISTINCT cycle_key FROM cycle_archive")))
            while (q.next())
                keys.insert(q.value(0).toString());
        if (q.exec(QStringLiteral("SELECT unit_key FROM unit_logs")))
            while (q.next())
                keys.insert(q.value(0).toString());
    }
    QStringList sortedKeys = keys.values();
    std::sort(sortedKeys.begin(), sortedKeys.end(), [](const QString &a, const QString &b) {
        const QDate da = QDate::fromString(a.left(10), Qt::ISODate);
        const QDate db2 = QDate::fromString(b.left(10), Qt::ISODate);
        if (da != db2)
            return da > db2;
        return a > b;
    });
    for (const QString &key : sortedKeys) {
        QVariantList tasks;
        int done = 0;
        QSqlQuery q(db);
        q.prepare(QStringLiteral(
            "SELECT title, done, tag, source, purpose FROM cycle_archive WHERE cycle_key = ? "
            "ORDER BY day, position, id"));
        q.addBindValue(key);
        if (q.exec()) {
            while (q.next()) {
                const bool d = q.value(1).toInt() != 0;
                if (d)
                    ++done;
                const QString title = q.value(0).toString();
                const QString purpose = q.value(4).toString();
                QVariantMap t;
                t.insert(QStringLiteral("title"), title);
                t.insert(QStringLiteral("purpose"), purpose);
                t.insert(QStringLiteral("displayTitle"), purpose.trimmed().isEmpty() ? title : purpose);
                t.insert(QStringLiteral("done"), d);
                t.insert(QStringLiteral("tag"), q.value(2).toString());
                t.insert(QStringLiteral("assistant"), q.value(3).toString() == QStringLiteral("assistant"));
                tasks.append(t);
            }
        }
        m_completedTaskCount += done;
        // v0.22 修复：已结算但一条都没完成的周期（例如 9 条 · 完成 0）不进成就；
        // 完成了一部分的周期保留（完成的那几条是真实成就），展开仍可看完整日志（○ 未完成 + 日报）。
        if (done <= 0)
            continue;
        QString report;
        QString startText;
        QString endText;
        {
            QSqlQuery lq(db);
            lq.prepare(QStringLiteral("SELECT content, start_date, end_date FROM unit_logs WHERE unit_key = ?"));
            lq.addBindValue(key);
            if (lq.exec() && lq.next()) {
                report = lq.value(0).toString();
                startText = lq.value(1).toString();
                endText = lq.value(2).toString();
            }
        }
        QDate start = QDate::fromString(startText, Qt::ISODate);
        if (!start.isValid())
            start = QDate::fromString(key.left(10), Qt::ISODate);
        QDate end = QDate::fromString(endText, Qt::ISODate);
        if (!end.isValid() || (start.isValid() && end < start))
            end = start.addDays(2);
        QVariantMap cyc;
        cyc.insert(QStringLiteral("key"), key);
        cyc.insert(QStringLiteral("rangeLabel"), rangeLabelForDates(start, end));
        cyc.insert(QStringLiteral("doneCount"), done);
        cyc.insert(QStringLiteral("totalCount"), tasks.size());
        cyc.insert(QStringLiteral("tasks"), tasks);
        cyc.insert(QStringLiteral("report"), report);
        m_cycles.append(cyc);
    }

    // ── 达成的目标：已完成（completed_at 非空）的阶段目标，含已归档的；按完成时间倒序 ──
    {
        QSqlQuery q(db);
        if (q.exec(QStringLiteral(
                "SELECT id, title, content, completed_at FROM goal_documents "
                "WHERE kind = 0 AND completed_at <> '' ORDER BY completed_at DESC, id DESC"))) {
            while (q.next()) {
                QVariantMap g;
                g.insert(QStringLiteral("id"), q.value(0).toInt());
                g.insert(QStringLiteral("title"), q.value(1).toString());
                g.insert(QStringLiteral("content"), q.value(2).toString());
                g.insert(QStringLiteral("completedLabel"), completedLabelOf(q.value(3).toString()));
                m_completedGoals.append(g);
            }
        }
    }
    m_achievedGoalCount = m_completedGoals.size();
    emit changed();
}
