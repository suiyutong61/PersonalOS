#include "TodayStore.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDir>
#include <QSet>
#include <QFileInfo>
#include <QPair>
#include <QSqlError>
#include <QSqlQuery>
#include <QStringList>
#include <QVariant>

namespace {

QString nowUtcIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}

QString localDateFromUtcIso(const QString &iso)
{
    QDateTime dt = QDateTime::fromString(iso, Qt::ISODate);
    if (!dt.isValid())
        dt = QDateTime::fromString(iso, Qt::ISODateWithMs);
    if (!dt.isValid())
        return QString();
    return dt.toLocalTime().date().toString(Qt::ISODate);
}

QString shortRangeLabel(const QDate &start, const QDate &end)
{
    if (!start.isValid() || !end.isValid())
        return QString();
    return QStringLiteral("%1/%2 – %3/%4")
            .arg(start.month()).arg(start.day())
            .arg(end.month()).arg(end.day());
}

bool sameTaskSet(const QVector<PoseTask> &a, const QVector<PoseTask> &b)
{
    if (a.size() != b.size())
        return false;
    for (int i = 0; i < a.size(); ++i) {
        const PoseTask &x = a.at(i);
        const PoseTask &y = b.at(i);
        if (x.id != y.id || x.title != y.title || x.done != y.done || x.position != y.position
            || x.day != y.day || x.doneDay != y.doneDay || x.tag != y.tag
            || x.createdAt != y.createdAt || x.purpose != y.purpose || x.source != y.source) {
            return false;
        }
    }
    return true;
}

} // namespace

TodayStore::TodayStore(const QString &dbPath)
    : m_dbPath(dbPath)
    , m_connectionName(QStringLiteral("pose_store_%1")
                           .arg(reinterpret_cast<quintptr>(this), 0, 16))
{
}

TodayStore::~TodayStore()
{
    close();
    if (QSqlDatabase::contains(m_connectionName))
        QSqlDatabase::removeDatabase(m_connectionName);
}

bool TodayStore::fail(const QString &message, QString *error)
{
    // v0.30.2：锁库冲突给用户一句人话（保留原始 SQL 错误片段便于排查），不把英文 locked 单独丢给用户。
    QString msg = message;
    if (msg.contains(QStringLiteral("database is locked"), Qt::CaseInsensitive)
        || msg.contains(QStringLiteral("database table is locked"), Qt::CaseInsensitive)) {
        msg = QStringLiteral("数据库正被占用（可能有另一个窗口在写入），请稍候再试。[%1]").arg(message);
    }
    m_lastError = msg;
    if (error)
        *error = msg;
    return false;
}

QString TodayStore::metaValue(const QString &key, bool *ok) const
{
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("SELECT value FROM meta WHERE key = ?"));
    query.addBindValue(key);
    if (!query.exec() || !query.next()) {
        if (ok)
            *ok = false;
        return QString();
    }
    if (ok)
        *ok = true;
    return query.value(0).toString();
}

bool TodayStore::writeMeta(const QString &key, const QString &value)
{
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("INSERT OR REPLACE INTO meta(key, value) VALUES(?, ?)"));
    query.addBindValue(key);
    query.addBindValue(value);
    if (!query.exec()) {
        m_lastError = QStringLiteral("写入元数据 %1 失败：%2")
                          .arg(key, query.lastError().text());
        return false;
    }
    return true;
}

bool TodayStore::open(QString *error)
{
    if (m_open)
        return true;

    if (m_dbPath != QStringLiteral(":memory:")) {
        const QFileInfo info(m_dbPath);
        if (!QDir().mkpath(info.absolutePath())) {
            fail(QStringLiteral("无法创建数据目录：%1").arg(info.absolutePath()), error);
            return false;
        }
    }

    if (!QSqlDatabase::contains(m_connectionName))
        m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    m_db.setDatabaseName(m_dbPath);
    if (!m_db.open()) {
        fail(QStringLiteral("数据库打开失败：%1").arg(m_db.lastError().text()), error);
        return false;
    }

    QSqlQuery pragma(m_db);
    // v0.30.2：写锁冲突最多等约 1.2 秒（事务内多次撞锁最坏几秒）就报中文提示，避免界面同步冻结 9 秒像卡死。
    // 本机正常写入毫秒级完成，1.2 秒余量充足。
    pragma.exec(QStringLiteral("PRAGMA busy_timeout = 1200"));

    if (!ensureSchema(error)) {
        m_db.close();
        return false;
    }
    if (!ensureCycleState(error)) {
        m_db.close();
        return false;
    }
    m_open = true;
    m_lastError.clear();
    return true;
}

void TodayStore::close()
{
    if (m_db.isValid()) {
        if (m_db.isOpen())
            m_db.close();
        m_db = QSqlDatabase();
    }
    m_open = false;
}

bool TodayStore::ensureSchema(QString *error)
{
    QSqlQuery query(m_db);
    if (!query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS tasks ("
            " id INTEGER PRIMARY KEY AUTOINCREMENT,"
            " day TEXT NOT NULL,"
            " title TEXT NOT NULL,"
            " position INTEGER NOT NULL DEFAULT 0,"
            " done_at TEXT,"
            " done_day TEXT,"
            " source TEXT NOT NULL DEFAULT 'manual',"
            " purpose TEXT NOT NULL DEFAULT '',"
            " created_at TEXT NOT NULL)"))) {
        return fail(QStringLiteral("初始化数据表失败：%1").arg(query.lastError().text()), error);
    }
    if (!query.exec(QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_tasks_day ON tasks(day, position, id)"))) {
        return fail(QStringLiteral("初始化索引失败：%1").arg(query.lastError().text()), error);
    }

    // v0.1 -> v0.2：老库没有 done_day 列；补列并用 done_at 的本地日期回填。
    QStringList columns;
    if (!query.exec(QStringLiteral("PRAGMA table_info(tasks)"))) {
        return fail(QStringLiteral("读取表结构失败：%1").arg(query.lastError().text()), error);
    }
    while (query.next())
        columns << query.value(1).toString();
    query.finish();
    if (!columns.contains(QStringLiteral("done_day"))) {
        if (!query.exec(QStringLiteral("ALTER TABLE tasks ADD COLUMN done_day TEXT"))) {
            return fail(QStringLiteral("升级数据表失败：%1").arg(query.lastError().text()), error);
        }
    }
    // v0.14：老库没有 source 列（manual / assistant）；默认 manual，旧任务全部保留。
    if (!columns.contains(QStringLiteral("source"))) {
        if (!query.exec(QStringLiteral(
                "ALTER TABLE tasks ADD COLUMN source TEXT NOT NULL DEFAULT 'manual'"))) {
            return fail(QStringLiteral("升级数据表失败：%1").arg(query.lastError().text()), error);
        }
    }
    // v0.21（B3）：老库没有 purpose 列（AI 简化出的任务目的）；默认空 = 未总结。
    if (!columns.contains(QStringLiteral("purpose"))) {
        if (!query.exec(QStringLiteral(
                "ALTER TABLE tasks ADD COLUMN purpose TEXT NOT NULL DEFAULT ''"))) {
            return fail(QStringLiteral("升级数据表失败：%1").arg(query.lastError().text()), error);
        }
    }

    QSqlQuery oldRows(m_db);
    if (!oldRows.exec(QStringLiteral(
            "SELECT id, done_at, day FROM tasks "
            "WHERE done_at IS NOT NULL AND (done_day IS NULL OR done_day = '')"))) {
        return fail(QStringLiteral("读取待回填任务失败：%1").arg(oldRows.lastError().text()), error);
    }
    QVector<QPair<qint64, QString>> backfill;
    while (oldRows.next()) {
        const qint64 id = oldRows.value(0).toLongLong();
        QString localDay = localDateFromUtcIso(oldRows.value(1).toString());
        if (localDay.isEmpty())
            localDay = oldRows.value(2).toString();
        if (!localDay.isEmpty())
            backfill.append({id, localDay});
    }
    oldRows.finish();
    if (!backfill.isEmpty()) {
        if (!m_db.transaction())
            return fail(QStringLiteral("开始回填事务失败：%1").arg(m_db.lastError().text()), error);
        QSqlQuery update(m_db);
        update.prepare(QStringLiteral("UPDATE tasks SET done_day = ? WHERE id = ?"));
        for (const auto &entry : backfill) {
            update.bindValue(0, entry.second);
            update.bindValue(1, entry.first);
            if (!update.exec()) {
                m_db.rollback();
                return fail(QStringLiteral("回填完成日失败：%1").arg(update.lastError().text()),
                            error);
            }
        }
        if (!m_db.commit()) {
            m_db.rollback();
            return fail(QStringLiteral("保存回填结果失败：%1").arg(m_db.lastError().text()), error);
        }
    }

    if (!query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value TEXT NOT NULL)"))) {
        return fail(QStringLiteral("初始化元数据表失败：%1").arg(query.lastError().text()), error);
    }

    // 三日日报存档：每个已结束周期一份。
    if (!query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS unit_logs ("
            " unit_key TEXT PRIMARY KEY,"
            " content TEXT NOT NULL,"
            " model_label TEXT NOT NULL DEFAULT '',"
            " generated_at TEXT NOT NULL,"
            " source_sig TEXT NOT NULL DEFAULT '')"))) {
        return fail(QStringLiteral("初始化日报表失败：%1").arg(query.lastError().text()), error);
    }
    // v0.24：unit_logs 记真实起点/实际覆盖末日/结束方式，往期与成就范围与日期搜索都按真实区间算。
    // 旧行原地补列并从 unit_key + generated_at 回填（end 夹在 [start, start+2] 内，兼容旧日期搜索口径）。
    {
        QStringList logCols;
        if (!query.exec(QStringLiteral("PRAGMA table_info(unit_logs)")))
            return fail(QStringLiteral("读取日报表结构失败：%1").arg(query.lastError().text()), error);
        while (query.next())
            logCols << query.value(1).toString();
        query.finish();
        const QStringList newCols = {QStringLiteral("start_date"), QStringLiteral("end_date"),
                                     QStringLiteral("reason")};
        for (const QString &col : newCols) {
            if (!logCols.contains(col)) {
                if (!query.exec(QStringLiteral("ALTER TABLE unit_logs ADD COLUMN %1 TEXT NOT NULL DEFAULT ''").arg(col)))
                    return fail(QStringLiteral("升级日报表失败：%1").arg(query.lastError().text()), error);
            }
        }
        if (!query.exec(QStringLiteral(
                "SELECT unit_key, generated_at FROM unit_logs WHERE start_date = ''")))
            return fail(QStringLiteral("读取待回填日报失败：%1").arg(query.lastError().text()), error);
        struct BackfillRow { QString key; QString start; QString end; };
        QVector<BackfillRow> rows;
        while (query.next()) {
            const QString key = query.value(0).toString();
            const QDate start = QDate::fromString(key.left(10), Qt::ISODate);
            if (!start.isValid())
                continue;
            QDate end = start.addDays(2);
            const QDate genDay = QDate::fromString(localDateFromUtcIso(query.value(1).toString()), Qt::ISODate);
            if (genDay.isValid() && genDay >= start && genDay <= end)
                end = genDay;
            rows.append({key, start.toString(Qt::ISODate), end.toString(Qt::ISODate)});
        }
        query.finish();
        if (!rows.isEmpty()) {
            if (!m_db.transaction())
                return fail(QStringLiteral("开始日报回填事务失败：%1").arg(m_db.lastError().text()), error);
            QSqlQuery upd(m_db);
            upd.prepare(QStringLiteral("UPDATE unit_logs SET start_date = ?, end_date = ? WHERE unit_key = ?"));
            for (const BackfillRow &r : rows) {
                upd.addBindValue(r.start);
                upd.addBindValue(r.end);
                upd.addBindValue(r.key);
                if (!upd.exec()) {
                    const QString msg = upd.lastError().text();
                    m_db.rollback();
                    return fail(QStringLiteral("回填日报日期失败：%1").arg(msg), error);
                }
            }
            if (!m_db.commit())
                return fail(QStringLiteral("提交日报回填失败：%1").arg(m_db.lastError().text()), error);
        }
    }

    // 历史任务归档：所有已结束周期的任务都在这同一张表里，用 cycle_key 列区分；
    // 单表 + 索引，不按周期/日期建表（v0.8 起结算时追加写入，历史只增不删）。
    if (!query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS cycle_archive ("
            " id INTEGER PRIMARY KEY AUTOINCREMENT,"
            " cycle_key TEXT NOT NULL,"
            " title TEXT NOT NULL,"
            " day TEXT NOT NULL,"
            " position INTEGER NOT NULL DEFAULT 0,"
            " done INTEGER NOT NULL DEFAULT 0,"
            " done_day TEXT,"
            " tag TEXT NOT NULL DEFAULT '',"
            " created_at TEXT NOT NULL DEFAULT '',"
            " archived_at TEXT NOT NULL DEFAULT '')"))) {
        return fail(QStringLiteral("初始化周期归档表失败：%1").arg(query.lastError().text()), error);
    }
    if (!query.exec(QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_archive_key ON cycle_archive(cycle_key)"))) {
        return fail(QStringLiteral("初始化归档索引失败：%1").arg(query.lastError().text()), error);
    }
    // v0.20：归档行也记来源（manual / assistant）——往期日报里能看到哪些是「助手生成」。
    // v0.23：归档行也记 purpose（AI 总结采用的目的句）——日报/往期与任务行显示一致。
    // 旧库原地加列，旧行默认空串（旧数据没有记录来源/目的，不假装知道）。
    {
        bool hasSource = false;
        bool hasPurpose = false;
        QSqlQuery info(m_db);
        if (!info.exec(QStringLiteral("PRAGMA table_info(cycle_archive)")))
            return fail(QStringLiteral("读取周期归档表结构失败：%1").arg(info.lastError().text()), error);
        while (info.next()) {
            const QString col = info.value(1).toString();
            if (col == QStringLiteral("source"))
                hasSource = true;
            if (col == QStringLiteral("purpose"))
                hasPurpose = true;
        }
        info.finish();
        if (!hasSource) {
            QSqlQuery alter(m_db);
            if (!alter.exec(QStringLiteral(
                    "ALTER TABLE cycle_archive ADD COLUMN source TEXT NOT NULL DEFAULT ''"))) {
                return fail(QStringLiteral("升级周期归档表失败：%1").arg(alter.lastError().text()), error);
            }
        }
        if (!hasPurpose) {
            QSqlQuery alter(m_db);
            if (!alter.exec(QStringLiteral(
                    "ALTER TABLE cycle_archive ADD COLUMN purpose TEXT NOT NULL DEFAULT ''"))) {
                return fail(QStringLiteral("升级周期归档表失败：%1").arg(alter.lastError().text()), error);
            }
        }
    }
    return true;
}

bool TodayStore::ensureCycleState(QString *error)
{
    bool ok = false;
    const QString anchorStr = metaValue(QStringLiteral("unit_anchor"), &ok);
    QDate anchor;
    if (ok)
        anchor = QDate::fromString(anchorStr, Qt::ISODate);

    if (!anchor.isValid()) {
        // 第一次使用：以当天为当前周期起点；老库有任务但无锚点时用最早的归属日。
        QSqlQuery earliest(m_db);
        if (earliest.exec(QStringLiteral("SELECT MIN(day) FROM tasks")) && earliest.next()) {
            const QDate d = QDate::fromString(earliest.value(0).toString(), Qt::ISODate);
            if (d.isValid())
                anchor = d;
        }
        if (!anchor.isValid())
            anchor = today();
        if (!writeMeta(QStringLiteral("unit_anchor"), anchor.toString(Qt::ISODate))) {
            return fail(QStringLiteral("写入周期起点失败：%1").arg(m_lastError), error);
        }
    }
    // QDate 内部儒略日允许超过 9999 年（如 9999-12-31.addDays(2) = 10000-01-02），但库内按 10 位 ISO 字符串比较日期，
    // 5 位年份会破坏字典序比较与解析；起点或终点不是标准 10 位 ISO 时按今天重锚。
    if (!anchor.isValid() || anchor.toString(Qt::ISODate).size() != 10
        || !anchor.addDays(2).isValid() || anchor.addDays(2).toString(Qt::ISODate).size() != 10) {
        anchor = today();
        if (!writeMeta(QStringLiteral("unit_anchor"), anchor.toString(Qt::ISODate))) {
            return fail(QStringLiteral("写入周期起点失败：%1").arg(m_lastError), error);
        }
    }
    m_anchor = anchor;

    QString key = metaValue(QStringLiteral("cycle_key"), &ok);
    if (!ok || key.trimmed().isEmpty()) {
        // 旧库升级：第一份周期键就用起点日期，与旧的 unit_logs 键兼容。
        key = anchor.toString(Qt::ISODate);
        if (!writeMeta(QStringLiteral("cycle_key"), key))
            return fail(QStringLiteral("写入周期键失败。"), error);
    }
    m_cycleKey = key;

    const QString seqStr = metaValue(QStringLiteral("cycle_seq"), &ok);
    bool converted = false;
    int seq = seqStr.toInt(&converted);
    if (!ok || !converted || seq < 0)
        seq = 0;
    m_cycleSeq = seq;

    m_lastClosedKey = metaValue(QStringLiteral("last_closed_key"));
    m_lastClosedRange = metaValue(QStringLiteral("last_closed_range"));
    m_lastClosedReason = metaValue(QStringLiteral("last_closed_reason"));
    m_lastClosedAt = metaValue(QStringLiteral("last_closed_at"));

    // v0.24：旧库最近一次结束方式只在 meta 里，顺手补进对应 unit_logs.reason（只补空行，幂等）。
    if (!m_lastClosedKey.isEmpty() && !m_lastClosedReason.isEmpty()) {
        QSqlQuery fillReason(m_db);
        fillReason.prepare(QStringLiteral(
            "UPDATE unit_logs SET reason = ? WHERE unit_key = ? AND reason = ''"));
        fillReason.addBindValue(m_lastClosedReason);
        fillReason.addBindValue(m_lastClosedKey);
        fillReason.exec();
    }
    return true;
}

QDate TodayStore::today() const
{
    return m_todayOverride.isValid() ? m_todayOverride : QDate::currentDate();
}

void TodayStore::reanchorIfFresh(const QDate &day)
{
    if (!m_open || !day.isValid())
        return;
    // 只在“建库默认周期起点（=真实今天）且库里没有任何周期记录”时改；已有数据的库不动。
    if (m_reanchorTried || m_anchor != QDate::currentDate())
        return;
    m_reanchorTried = true;
    auto countOf = [this](const QString &table) -> int {
        QSqlQuery q(m_db);
        if (!q.exec(QStringLiteral("SELECT COUNT(*) FROM %1").arg(table)) || !q.next())
            return -1;
        return q.value(0).toInt();
    };
    if (countOf(QStringLiteral("tasks")) != 0 || countOf(QStringLiteral("cycle_archive")) != 0
        || countOf(QStringLiteral("unit_logs")) != 0)
        return;
    if (!m_lastClosedKey.isEmpty())
        return;
    if (!writeMeta(QStringLiteral("unit_anchor"), day.toString(Qt::ISODate)))
        return;
    if (!writeMeta(QStringLiteral("cycle_key"), day.toString(Qt::ISODate)))
        return;
    if (!writeMeta(QStringLiteral("cycle_seq"), QStringLiteral("0")))
        return;
    m_anchor = day;
    m_cycleKey = day.toString(Qt::ISODate);
    m_cycleSeq = 0;
}

QString TodayStore::todayKey() const
{
    return today().toString(Qt::ISODate);
}

QDate TodayStore::unitStart() const
{
    return m_anchor;
}

QDate TodayStore::unitEnd() const
{
    return m_anchor.isValid() ? m_anchor.addDays(2) : QDate();
}

int TodayStore::ordinalForDate(const QDate &date) const
{
    if (!m_anchor.isValid() || !date.isValid())
        return 0;
    const qint64 days = m_anchor.daysTo(date);
    if (days < 0 || days > 2)
        return 0;
    return static_cast<int>(days) + 1;
}

QString TodayStore::ordinalLabelForDate(const QDate &date) const
{
    switch (ordinalForDate(date)) {
    case 1:
        return QStringLiteral("1st");
    case 2:
        return QStringLiteral("2nd");
    case 3:
        return QStringLiteral("3rd");
    default:
        return QString();
    }
}

QString TodayStore::unitRangeLabel() const
{
    const QDate start = unitStart();
    const QDate end = unitEnd();
    if (!start.isValid() || !end.isValid())
        return QString();
    return QStringLiteral("%1/%2 – %3/%4")
        .arg(start.month())
        .arg(start.day())
        .arg(end.month())
        .arg(end.day());
}

PoseTask TodayStore::taskFromQuery(const QSqlQuery &query) const
{
    PoseTask task;
    task.id = query.value(0).toLongLong();
    task.title = query.value(1).toString();
    task.done = !query.value(2).isNull();
    task.position = query.value(3).toInt();
    task.day = query.value(4).toString();
    task.doneDay = query.value(5).toString();
    task.createdAt = query.value(6).toString();
    task.source = query.value(7).toString();
    task.purpose = query.value(8).toString();
    if (task.source.isEmpty())
        task.source = QStringLiteral("manual");
    if (task.done) {
        if (task.doneDay.isEmpty()) {
            task.doneDay = localDateFromUtcIso(query.value(2).toString());
            if (task.doneDay.isEmpty())
                task.doneDay = task.day;
        }
        task.tag = ordinalLabelForDate(QDate::fromString(task.doneDay, Qt::ISODate));
    }
    return task;
}

int TodayStore::taskCountForToday(QString *error) const
{
    if (!m_open) {
        const_cast<TodayStore *>(this)->fail(QStringLiteral("数据库还没有打开。"), error);
        return 0;
    }
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("SELECT COUNT(*) FROM tasks WHERE day = ?"));
    query.addBindValue(todayKey());
    if (!query.exec() || !query.next()) {
        const_cast<TodayStore *>(this)->fail(
            QStringLiteral("读取今天清单失败：%1").arg(query.lastError().text()), error);
        return 0;
    }
    return query.value(0).toInt();
}

QVector<PoseTask> TodayStore::tasksForToday(QString *error) const
{
    QVector<PoseTask> result;
    if (!m_open) {
        const_cast<TodayStore *>(this)->fail(QStringLiteral("数据库还没有打开。"), error);
        return result;
    }
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "SELECT id, title, done_at, position, day, done_day, created_at, source, purpose FROM tasks "
        "WHERE day = ? ORDER BY position, id"));
    query.addBindValue(todayKey());
    if (!query.exec()) {
        const_cast<TodayStore *>(this)->fail(
            QStringLiteral("读取今天清单失败：%1").arg(query.lastError().text()), error);
        return result;
    }
    while (query.next())
        result.push_back(taskFromQuery(query));
    return result;
}

QVector<PoseTask> TodayStore::tasksForUnit(QString *error) const
{
    QVector<PoseTask> result;
    if (!m_open) {
        const_cast<TodayStore *>(this)->fail(QStringLiteral("数据库还没有打开。"), error);
        return result;
    }
    const QDate start = unitStart();
    const QDate end = unitEnd();
    if (!start.isValid() || !end.isValid()) {
        const_cast<TodayStore *>(this)->fail(QStringLiteral("当前周期日期无效。"), error);
        return result;
    }
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "SELECT id, title, done_at, position, day, done_day, created_at, source, purpose FROM tasks "
        "WHERE day >= ? AND day <= ? ORDER BY day, position, id"));
    query.addBindValue(start.toString(Qt::ISODate));
    query.addBindValue(end.toString(Qt::ISODate));
    if (!query.exec()) {
        const_cast<TodayStore *>(this)->fail(
            QStringLiteral("读取当前周期清单失败：%1").arg(query.lastError().text()), error);
        return result;
    }
    while (query.next())
        result.push_back(taskFromQuery(query));
    // v0.30：当前周期有手动排序（meta.unit_manual_order_v030 且 key == 当前 cycle_key）→ 按记录的 id 顺序返回；
    // 还没登记的新 id 排在末尾（保持默认 day, position, id 相对顺序），已删 id 自动忽略。
    const QVector<qint64> manual = manualOrderIds();
    if (!manual.isEmpty()) {
        QVector<PoseTask> ordered;
        ordered.reserve(result.size());
        QSet<qint64> used;
        for (const qint64 id : manual) {
            for (const PoseTask &t : result) {
                if (t.id == id && !used.contains(id)) {
                    ordered.push_back(t);
                    used.insert(id);
                    break;
                }
            }
        }
        for (const PoseTask &t : result) {
            if (!used.contains(t.id))
                ordered.push_back(t);
        }
        result = ordered;
    }
    return result;
}

qint64 TodayStore::addTask(const QString &title, QString *error)
{
    if (!m_open) {
        fail(QStringLiteral("数据库还没有打开。"), error);
        return -1;
    }
    // 系统日期回退到周期起点之前（改时钟/时区西移）：若照常插入，day 会落在
    // tasksForUnit 的 [anchor, anchor+2] 窗口外，任务“保存成功却永久看不见”。直接拦下。
    if (today() < unitStart()) {
        fail(QStringLiteral("今天的日期早于本周期起点（可能系统时间被改过），请检查日期后再试。"), error);
        return -1;
    }
    const QString clean = title.trimmed();
    if (clean.isEmpty()) {
        fail(QStringLiteral("先写下要做什么。"), error);
        return -1;
    }
    if (clean.size() > 120) {
        fail(QStringLiteral("有点长，最多 120 个字。"), error);
        return -1;
    }
    if (!m_db.transaction()) {
        fail(QStringLiteral("开始保存事务失败：%1").arg(m_db.lastError().text()), error);
        return -1;
    }
    // 条数不限：position 只用于决定当天内的显示顺序。
    const int count = taskCountForToday(error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "INSERT INTO tasks(day, title, position, created_at) VALUES(?, ?, ?, ?)"));
    query.addBindValue(todayKey());
    query.addBindValue(clean);
    query.addBindValue(count);
    query.addBindValue(nowUtcIso());
    if (!query.exec()) {
        m_db.rollback();
        fail(QStringLiteral("保存任务失败：%1").arg(query.lastError().text()), error);
        return -1;
    }
    const qint64 id = query.lastInsertId().toLongLong();
    if (!m_db.commit()) {
        m_db.rollback();
        fail(QStringLiteral("保存任务失败：%1").arg(m_db.lastError().text()), error);
        return -1;
    }
    m_lastError.clear();
    return id;
}

int TodayStore::addAssistantTasks(const QStringList &titles, QString *error)
{
    if (!m_open) {
        fail(QStringLiteral("数据库还没有打开。"), error);
        return -1;
    }
    if (today() < unitStart()) {
        fail(QStringLiteral("今天的日期早于本周期起点（可能系统时间被改过），请检查日期后再试。"), error);
        return -1;
    }
    if (titles.isEmpty()) {
        fail(QStringLiteral("没有要加入的任务。"), error);
        return -1;
    }
    // 先整体清洗校验：任一条非法 → 整批拒绝（不做部分写入）。
    QStringList clean;
    for (const QString &raw : titles) {
        const QString t = raw.trimmed();
        if (t.isEmpty()) {
            fail(QStringLiteral("AI 生成的任务里有空条目，未加入任何任务。"), error);
            return -1;
        }
        if (t.size() > 120) {
            fail(QStringLiteral("AI 生成的任务里有一条超过 120 个字，未加入任何任务。"), error);
            return -1;
        }
        if (!clean.contains(t))
            clean << t;
    }
    if (clean.isEmpty()) {
        fail(QStringLiteral("没有要加入的任务。"), error);
        return -1;
    }

    if (!m_db.transaction()) {
        fail(QStringLiteral("开始保存事务失败：%1").arg(m_db.lastError().text()), error);
        return -1;
    }
    // taskCountForToday 失败时返回 0 但会写 lastError；这里用局部错误指针（不依赖调用方是否传 error），
    // 失败必须回滚——否则会把「一行都没写」当成功返回 clean.size()。
    QString countError;
    int count = taskCountForToday(&countError);
    if (!countError.isEmpty()) {
        m_db.rollback();
        fail(countError, error);
        return -1;
    }
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "INSERT INTO tasks(day, title, position, created_at, source) VALUES(?, ?, ?, ?, 'assistant')"));
    const QString created = nowUtcIso();
    for (const QString &t : clean) {
        query.addBindValue(todayKey());
        query.addBindValue(t);
        query.addBindValue(count);
        query.addBindValue(created);
        if (!query.exec()) {
            const QString msg = query.lastError().text();
            m_db.rollback();
            fail(QStringLiteral("保存助手任务失败：%1").arg(msg), error);
            return -1;
        }
        ++count;
    }
    if (!m_db.commit()) {
        m_db.rollback();
        fail(QStringLiteral("保存助手任务失败：%1").arg(m_db.lastError().text()), error);
        return -1;
    }
    m_lastError.clear();
    return clean.size();
}

bool TodayStore::setDone(qint64 id, bool done, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    if (today() < unitStart())
        return fail(QStringLiteral("今天的日期早于本周期起点（可能系统时间被改过），请检查日期后再试。"), error);

    QSqlQuery exists(m_db);
    exists.prepare(QStringLiteral("SELECT 1 FROM tasks WHERE id = ?"));
    exists.addBindValue(id);
    if (!exists.exec() || !exists.next())
        return fail(QStringLiteral("这条任务已经不存在了。"), error);
    exists.finish();

    QSqlQuery update(m_db);
    if (done) {
        // 完成日 = 本地“今天”；同一天重复点/重复恢复后重新完成，保留首次完成日。
        update.prepare(QStringLiteral(
            "UPDATE tasks SET done_at = COALESCE(done_at, ?), done_day = COALESCE(done_day, ?) "
            "WHERE id = ?"));
        update.addBindValue(nowUtcIso());
        update.addBindValue(todayKey());
        update.addBindValue(id);
    } else {
        update.prepare(QStringLiteral(
            "UPDATE tasks SET done_at = NULL, done_day = NULL WHERE id = ?"));
        update.addBindValue(id);
    }
    if (!update.exec())
        return fail(QStringLiteral("更新任务状态失败：%1").arg(update.lastError().text()), error);
    m_lastError.clear();
    return true;
}

// v0.21（B3）：任务总结采用 → 只写 purpose（title 原句保留）；撤销 → 清空。
// v0.23：补齐与 setDone/addTask 一致的时钟/逾期守卫，并限定只能改当前周期窗口内的任务。
bool TodayStore::setPurpose(qint64 id, const QString &purpose, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    if (today() < unitStart())
        return fail(QStringLiteral("今天的日期早于本周期起点（可能系统时间被改过），请检查日期后再试。"), error);
    if (isOverdue())
        return fail(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"), error);
    const QString clean = purpose.isNull() ? QStringLiteral("") : purpose.trimmed();
    if (clean.size() > 60)
        return fail(QStringLiteral("任务目的有点长，最多 60 个字。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "UPDATE tasks SET purpose = ? WHERE id = ? AND day >= ? AND day <= ?"));
    query.addBindValue(clean);
    query.addBindValue(id);
    query.addBindValue(unitStart().toString(Qt::ISODate));
    query.addBindValue(unitEnd().toString(Qt::ISODate));
    if (!query.exec())
        return fail(QStringLiteral("保存任务目的失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0)
        return fail(QStringLiteral("这条任务不在当前周期里，或已经不存在了。"), error);
    m_lastError.clear();
    return true;
}

// v0.21（B2）：差分「改量/替换」→ 只改当前周期里未完成任务的标题（已完成的旧任务不动）。
// v0.23：补齐时钟/逾期/周期窗口守卫；保留多行换行（只 trim 首尾）；改名后清旧 purpose 防旧目的盖住新句。
bool TodayStore::renameTask(qint64 id, const QString &title, QString *error, bool clearPurpose)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    if (today() < unitStart())
        return fail(QStringLiteral("今天的日期早于本周期起点（可能系统时间被改过），请检查日期后再试。"), error);
    if (isOverdue())
        return fail(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"), error);
    const QString clean = title.trimmed();
    if (clean.isEmpty() || clean.size() > 120)
        return fail(QStringLiteral("任务标题无效（1–120 字）。"), error);
    QSqlQuery query(m_db);
    if (clearPurpose) {
        query.prepare(QStringLiteral(
            "UPDATE tasks SET title = ?, purpose = '' WHERE id = ? AND done_at IS NULL "
            "AND day >= ? AND day <= ?"));
    } else {
        // v0.30：行内改原句保留已有目的句（purpose 不动）。
        query.prepare(QStringLiteral(
            "UPDATE tasks SET title = ? WHERE id = ? AND done_at IS NULL "
            "AND day >= ? AND day <= ?"));
    }
    query.addBindValue(clean);
    query.addBindValue(id);
    query.addBindValue(unitStart().toString(Qt::ISODate));
    query.addBindValue(unitEnd().toString(Qt::ISODate));
    if (!query.exec())
        return fail(QStringLiteral("修改任务失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0)
        return fail(QStringLiteral("这条任务已经完成、不在当前周期里或不存在，不能修改。"), error);
    m_lastError.clear();
    return true;
}

int TodayStore::applyDiffTasks(const QVector<DiffApplyOp> &ops, QString *error)
{
    if (!m_open) {
        fail(QStringLiteral("数据库还没有打开。"), error);
        return -1;
    }
    if (today() < unitStart()) {
        fail(QStringLiteral("今天的日期早于本周期起点（可能系统时间被改过），请检查日期后再试。"), error);
        return -1;
    }
    if (isOverdue()) {
        fail(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"), error);
        return -1;
    }
    for (const DiffApplyOp &op : ops) {
        const QString clean = op.newTitle.trimmed();
        if (clean.isEmpty() || clean.size() > 120) {
            fail(QStringLiteral("任务标题无效（1–120 字），本次调整未写入任何任务。"), error);
            return -1;
        }
    }

    if (!m_db.transaction()) {
        fail(QStringLiteral("开始差分保存事务失败：%1").arg(m_db.lastError().text()), error);
        return -1;
    }

    QString localErr;
    const QVector<PoseTask> current = tasksForUnit(&localErr);
    if (!localErr.isEmpty()) {
        m_db.rollback();
        fail(localErr, error);
        return -1;
    }
    int pos = taskCountForToday(&localErr);
    if (!localErr.isEmpty()) {
        m_db.rollback();
        fail(localErr, error);
        return -1;
    }

    const QString startIso = unitStart().toString(Qt::ISODate);
    const QString endIso = unitEnd().toString(Qt::ISODate);
    const QString todayStr = todayKey();
    const QString nowIso = nowUtcIso();
    QSet<qint64> usedIds;
    QSet<QString> addedTitles;
    int changedCount = 0;

    for (const DiffApplyOp &op : ops) {
        const QString cleanNew = op.newTitle.trimmed();
        bool renamed = false;
        if (!op.oldTitle.isEmpty()) {
            for (const PoseTask &t : current) {
                if (t.done || t.source != QStringLiteral("assistant")
                    || usedIds.contains(t.id) || t.title != op.oldTitle)
                    continue;
                QSqlQuery upd(m_db);
                upd.prepare(QStringLiteral(
                    "UPDATE tasks SET title = ?, purpose = '' WHERE id = ? AND done_at IS NULL "
                    "AND day >= ? AND day <= ?"));
                upd.addBindValue(cleanNew);
                upd.addBindValue(t.id);
                upd.addBindValue(startIso);
                upd.addBindValue(endIso);
                if (!upd.exec() || upd.numRowsAffected() <= 0) {
                    const QString msg = upd.lastError().text();
                    m_db.rollback();
                    fail(msg.isEmpty() ? QStringLiteral("修改任务失败：目标行已变化。")
                                       : QStringLiteral("修改任务失败：") + msg, error);
                    return -1;
                }
                usedIds.insert(t.id);
                ++changedCount;
                renamed = true;
                break;
            }
        }
        if (renamed)
            continue;

        // 找不到同名未完成的助手任务（已完成/已删除/被改走）按既有规则当新增；与 addAssistantTasks 一样批内同名去重。
        if (addedTitles.contains(cleanNew))
            continue;
        addedTitles.insert(cleanNew);
        QSqlQuery ins(m_db);
        ins.prepare(QStringLiteral(
            "INSERT INTO tasks(day, title, position, created_at, source) VALUES(?, ?, ?, ?, 'assistant')"));
        ins.addBindValue(todayStr);
        ins.addBindValue(cleanNew);
        ins.addBindValue(pos++);
        ins.addBindValue(nowIso);
        if (!ins.exec()) {
            const QString msg = ins.lastError().text();
            m_db.rollback();
            fail(QStringLiteral("新增任务失败：") + msg, error);
            return -1;
        }
        ++changedCount;
    }

    if (!m_db.commit()) {
        const QString msg = m_db.lastError().text();
        m_db.rollback();
        fail(QStringLiteral("保存差分调整失败：%1").arg(msg), error);
        return -1;
    }
    m_lastError.clear();
    return changedCount;
}

void TodayStore::compactPositions(const QString &day)
{
    QSqlQuery list(m_db);
    list.prepare(QStringLiteral("SELECT id FROM tasks WHERE day = ? ORDER BY position, id"));
    list.addBindValue(day);
    if (!list.exec())
        return;
    QVector<qint64> ids;
    while (list.next())
        ids.push_back(list.value(0).toLongLong());
    list.finish();
    QSqlQuery update(m_db);
    update.prepare(QStringLiteral("UPDATE tasks SET position = ? WHERE id = ?"));
    for (int i = 0; i < ids.size(); ++i) {
        update.bindValue(0, i);
        update.bindValue(1, ids.at(i));
        update.exec();
    }
}

bool TodayStore::removeTask(qint64 id, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    if (today() < unitStart())
        return fail(QStringLiteral("今天的日期早于本周期起点（可能系统时间被改过），请检查日期后再试。"), error);

    QSqlQuery find(m_db);
    find.prepare(QStringLiteral("SELECT day, done_at FROM tasks WHERE id = ?"));
    find.addBindValue(id);
    if (!find.exec() || !find.next())
        return fail(QStringLiteral("这条任务已经不存在了。"), error);
    const QString day = find.value(0).toString();
    const bool isDone = !find.value(1).isNull();
    find.finish();
    // v0.26（用户拍板）：已经完成的任务不能执行删除；如需移除必须先撤销完成再删。
    // 注意：周期结算 finishSettlement 归档后清活跃任务走自己的 SQL DELETE，不受此限。
    if (isDone)
        return fail(QStringLiteral("已完成的任务不能删除；如需移除，请先撤销完成（点左侧 ✓）后再删。"), error);

    if (!m_db.transaction())
        return fail(QStringLiteral("开始移除事务失败：%1").arg(m_db.lastError().text()), error);
    QSqlQuery remove(m_db);
    remove.prepare(QStringLiteral("DELETE FROM tasks WHERE id = ?"));
    remove.addBindValue(id);
    if (!remove.exec()) {
        m_db.rollback();
        return fail(QStringLiteral("移除任务失败：%1").arg(remove.lastError().text()), error);
    }
    compactPositions(day);
    if (!m_db.commit()) {
        m_db.rollback();
        return fail(QStringLiteral("保存移除结果失败：%1").arg(m_db.lastError().text()), error);
    }
    m_lastError.clear();
    return true;
}

bool TodayStore::currentCycleSnapshot(CycleSettlement *out, QString *error) const
{
    if (!m_open) {
        const_cast<TodayStore *>(this)->fail(QStringLiteral("数据库还没有打开。"), error);
        return false;
    }
    if (!out) {
        const_cast<TodayStore *>(this)->fail(QStringLiteral("内部错误：缺少周期快照输出。"), error);
        return false;
    }
    const QDate start = unitStart();
    const QDate end = unitEnd();
    if (!start.isValid() || !end.isValid()) {
        const_cast<TodayStore *>(this)->fail(QStringLiteral("当前周期日期无效。"), error);
        return false;
    }
    QString localError;
    const QVector<PoseTask> snapshot = tasksForUnit(&localError);
    if (!localError.isEmpty()) {
        const_cast<TodayStore *>(this)->fail(localError, error);
        return false;
    }
    const QDate todayDay = today();
    const QDate closeEnd = todayDay < end ? todayDay : end; // 提前结束记到结束当天；逾期结算仍记原第 3 天
    CycleSettlement result;
    result.closedKey = m_cycleKey;
    result.closedRange = shortRangeLabel(start, closeEnd);
    result.startDate = start.toString(Qt::ISODate);
    result.endDate = closeEnd.toString(Qt::ISODate);
    result.tasks = snapshot;
    result.total = snapshot.size();
    for (const PoseTask &task : snapshot) {
        if (task.done)
            ++result.done;
    }
    result.closedReason.clear(); // 由调用方按 manual / overdue 填写
    *out = result;
    const_cast<TodayStore *>(this)->m_lastError.clear();
    return true;
}

bool TodayStore::finishSettlement(const CycleSettlement &snapshot, const QString &reason,
                                  const QString &logContent, const QString &modelLabel,
                                  const QString &generatedAtUtcIso, QString *error,
                                  bool allowUnfinishedManual)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    // 生成期间系统日期被回拨到周期起点之前：若照常结算会把新周期 anchor 设到更早日期；
    // 与 addTask/setDone/removeTask 一样直接拒绝，任务保留，日期恢复后可重试。
    if (today() < unitStart())
        return fail(QStringLiteral("今天的日期早于本周期起点（可能系统时间被改过），未结算；请检查日期后再试。"), error);
    if (reason != QStringLiteral("manual") && reason != QStringLiteral("overdue"))
        return fail(QStringLiteral("未知的周期结束原因。"), error);
    if (snapshot.closedKey.isEmpty() || snapshot.closedKey != m_cycleKey)
        return fail(QStringLiteral("周期状态已经变化，请重新结束本周期。"), error);
    if (snapshot.total != snapshot.tasks.size())
        return fail(QStringLiteral("周期快照不完整，未结算；请重试。"), error);
    const QString content = logContent.trimmed();
    if (content.isEmpty())
        return fail(QStringLiteral("日报内容为空，未结算；任务已保留，可重试。"), error);
    if (reason == QStringLiteral("manual") && snapshot.done != snapshot.total && !allowUnfinishedManual)
        return fail(QStringLiteral("本周期还有未完成的任务，不能按全部完成结束。"), error);

    const QDate start = unitStart();
    const QDate end = unitEnd();
    if (!start.isValid() || !end.isValid())
        return fail(QStringLiteral("当前周期日期无效。"), error);

    if (!m_db.transaction())
        return fail(QStringLiteral("开始结算事务失败：%1").arg(m_db.lastError().text()), error);

    // 0) 事务内核对完整快照（不只是条数）：id/标题/done/done_day/tag/day/position/created_at
    //    全部一致才允许结算。单实例内生成期间有 settling 锁；这里再防同条数改状态、外部写入或双实例。
    QString checkError;
    const QVector<PoseTask> currentTasks = tasksForUnit(&checkError);
    if (!checkError.isEmpty()) {
        m_db.rollback();
        return fail(checkError, error);
    }
    if (!sameTaskSet(snapshot.tasks, currentTasks)) {
        m_db.rollback();
        return fail(QStringLiteral("本周期任务在生成日报期间发生了变化，未结算；请重试。"), error);
    }

    const QDate closeEnd = today() < end ? today() : end;
    const QString closedStartIso = start.toString(Qt::ISODate);
    const QString closedEndIso = closeEnd.toString(Qt::ISODate);
    const QString actualRangeLabel = shortRangeLabel(start, closeEnd);

    // 1) 保存日报（键 = 被结束周期的 cycle_key；带真实起止日与结束方式）
    QSqlQuery log(m_db);
    log.prepare(QStringLiteral(
        "INSERT INTO unit_logs(unit_key, content, model_label, generated_at, source_sig, "
        "start_date, end_date, reason) VALUES(?, ?, ?, ?, '', ?, ?, ?) "
        "ON CONFLICT(unit_key) DO UPDATE SET content = excluded.content, "
        "model_label = excluded.model_label, generated_at = excluded.generated_at, "
        "source_sig = excluded.source_sig, start_date = excluded.start_date, "
        "end_date = excluded.end_date, reason = excluded.reason"));
    log.addBindValue(snapshot.closedKey);
    log.addBindValue(content);
    log.addBindValue(modelLabel);
    log.addBindValue(generatedAtUtcIso);
    log.addBindValue(closedStartIso);
    log.addBindValue(closedEndIso);
    log.addBindValue(reason);
    if (!log.exec()) {
        m_db.rollback();
        return fail(QStringLiteral("保存日报失败：%1").arg(log.lastError().text()), error);
    }

    // 2) 归档本周期全部任务（完成 + 未完成）到 cycle_archive（单表，cycle_key 列区分周期）。
    //    历史只追加、不删除；同一个周期的多行共享同一个 cycle_key，不是一周期一张表。
    QSqlQuery archive(m_db);
    archive.prepare(QStringLiteral(
        "INSERT INTO cycle_archive(cycle_key, title, day, position, done, done_day, tag, "
        "created_at, archived_at, source, purpose) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    const QString archivedAt = nowUtcIso();
    for (const PoseTask &task : snapshot.tasks) {
        archive.addBindValue(snapshot.closedKey);
        archive.addBindValue(task.title);
        archive.addBindValue(task.day);
        archive.addBindValue(task.position);
        archive.addBindValue(task.done ? 1 : 0);
        archive.addBindValue(task.doneDay.isEmpty() ? QVariant(QMetaType(QMetaType::QString))
                                                    : QVariant(task.doneDay));
        archive.addBindValue(task.tag.isEmpty() ? QStringLiteral("") : task.tag);
        archive.addBindValue(task.createdAt);
        archive.addBindValue(archivedAt);
        archive.addBindValue(task.source.isEmpty() ? QStringLiteral("") : task.source);
        archive.addBindValue(task.purpose.isEmpty() ? QStringLiteral("") : task.purpose);
        if (!archive.exec()) {
            m_db.rollback();
            return fail(QStringLiteral("归档周期任务失败：%1").arg(archive.lastError().text()),
                        error);
        }
    }

    // 3) 只按快照里的任务 id 清活跃任务：本周期完成/未完成都从 tasks 删除（不带到新周期）。
    //    不 DELETE 全表——日期窗口外的遗留行不删、不归档，避免静默丢数据；正常使用下 tasks 即清空。
    QSqlQuery removeTask(m_db);
    removeTask.prepare(QStringLiteral("DELETE FROM tasks WHERE id = ?"));
    for (const PoseTask &task : snapshot.tasks) {
        removeTask.addBindValue(task.id);
        if (!removeTask.exec()) {
            m_db.rollback();
            return fail(QStringLiteral("清理任务数据失败：%1").arg(removeTask.lastError().text()),
                        error);
        }
    }

    // 4) 新周期从今天起算；周期键保持唯一（同一天提前结束时追加序号）
    const QString oldKey = m_cycleKey;
    const QString todayKeyValue = todayKey();
    const int newSeq = m_cycleSeq + 1;
    const QString newKey = todayKeyValue + QLatin1Char('#') + QString::number(newSeq);
    const QString nowIso = nowUtcIso();
    const bool metaOk = writeMeta(QStringLiteral("unit_anchor"), todayKeyValue)
            && writeMeta(QStringLiteral("cycle_key"), newKey)
            && writeMeta(QStringLiteral("cycle_seq"), QString::number(newSeq))
            && writeMeta(QStringLiteral("last_closed_key"), oldKey)
            && writeMeta(QStringLiteral("last_closed_range"), actualRangeLabel)
            && writeMeta(QStringLiteral("last_closed_reason"), reason)
            && writeMeta(QStringLiteral("last_closed_at"), nowIso);
    if (!metaOk) {
        m_db.rollback();
        return fail(QStringLiteral("写入周期状态失败：%1").arg(m_lastError), error);
    }
    if (!m_db.commit()) {
        m_db.rollback();
        return fail(QStringLiteral("保存周期结算失败：%1").arg(m_db.lastError().text()), error);
    }

    m_anchor = today();
    m_cycleKey = newKey;
    m_cycleSeq = newSeq;
    m_lastClosedKey = oldKey;
    m_lastClosedRange = actualRangeLabel;
    m_lastClosedReason = reason;
    m_lastClosedAt = nowIso;
    m_lastError.clear();
    return true;
}

bool TodayStore::rolloverEmptyOverdueCycle(QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    if (!isOverdue())
        return fail(QStringLiteral("当前周期没有逾期，无需滚动周期。"), error);
    QString localError;
    const QVector<PoseTask> rows = tasksForUnit(&localError);
    if (!localError.isEmpty())
        return fail(localError, error);
    if (!rows.isEmpty())
        return fail(QStringLiteral("本周期还有任务，不能静默滚动周期。"), error);

    const QString todayKeyValue = todayKey();
    const int newSeq = m_cycleSeq + 1;
    const QString newKey = todayKeyValue + QLatin1Char('#') + QString::number(newSeq);
    if (!m_db.transaction())
        return fail(QStringLiteral("开始滚动周期事务失败：%1").arg(m_db.lastError().text()), error);
    const bool metaOk = writeMeta(QStringLiteral("unit_anchor"), todayKeyValue)
            && writeMeta(QStringLiteral("cycle_key"), newKey)
            && writeMeta(QStringLiteral("cycle_seq"), QString::number(newSeq));
    if (!metaOk) {
        m_db.rollback();
        return fail(QStringLiteral("写入周期状态失败：%1").arg(m_lastError), error);
    }
    if (!m_db.commit()) {
        m_db.rollback();
        return fail(QStringLiteral("保存周期状态失败：%1").arg(m_db.lastError().text()), error);
    }
    m_anchor = today();
    m_cycleKey = newKey;
    m_cycleSeq = newSeq;
    m_lastError.clear();
    return true;
}

UnitLog TodayStore::unitLog(const QString &unitKey, QString *error) const
{
    UnitLog log;
    if (!m_open) {
        const_cast<TodayStore *>(this)->fail(QStringLiteral("数据库还没有打开。"), error);
        return log;
    }
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "SELECT content, model_label, generated_at, source_sig, start_date, end_date, reason "
        "FROM unit_logs WHERE unit_key = ?"));
    query.addBindValue(unitKey);
    if (!query.exec()) {
        const_cast<TodayStore *>(this)->fail(
            QStringLiteral("读取日报失败：%1").arg(query.lastError().text()), error);
        return log;
    }
    if (query.next()) {
        log.content = query.value(0).toString();
        log.modelLabel = query.value(1).toString();
        log.generatedAt = query.value(2).toString();
        log.sourceSig = query.value(3).toString();
        log.startDate = query.value(4).toString();
        log.endDate = query.value(5).toString();
        log.reason = query.value(6).toString();
    }
    return log;
}

QVector<ClosedCycleSummary> TodayStore::closedCycleLogs(QString *error) const
{
    QVector<ClosedCycleSummary> result;
    if (!m_open) {
        const_cast<TodayStore *>(this)->fail(QStringLiteral("数据库还没有打开。"), error);
        return result;
    }
    QSqlQuery query(m_db);
    if (!query.exec(QStringLiteral(
            "SELECT unit_key, content, model_label, generated_at, start_date, end_date, reason FROM unit_logs "
            "WHERE content <> '' ORDER BY generated_at DESC, unit_key DESC"))) {
        const_cast<TodayStore *>(this)->fail(
            QStringLiteral("读取往期日报失败：%1").arg(query.lastError().text()), error);
        return result;
    }
    while (query.next()) {
        ClosedCycleSummary s;
        s.key = query.value(0).toString();
        s.content = query.value(1).toString();
        s.modelLabel = query.value(2).toString();
        s.generatedAt = query.value(3).toString();
        s.startDate = query.value(4).toString();
        s.endDate = query.value(5).toString();
        s.reason = query.value(6).toString();
        if (!s.key.isEmpty() && !s.content.trimmed().isEmpty())
            result.push_back(s);
    }
    return result;
}

QVector<PoseTask> TodayStore::archivedTasksForKey(const QString &cycleKey, QString *error) const
{
    QVector<PoseTask> result;
    if (!m_open) {
        const_cast<TodayStore *>(this)->fail(QStringLiteral("数据库还没有打开。"), error);
        return result;
    }
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "SELECT title, day, position, done, done_day, tag, created_at, source, purpose FROM cycle_archive "
        "WHERE cycle_key = ? ORDER BY day, position, id"));
    query.addBindValue(cycleKey);
    if (!query.exec()) {
        const_cast<TodayStore *>(this)->fail(
            QStringLiteral("读取归档任务失败：%1").arg(query.lastError().text()), error);
        return result;
    }
    while (query.next()) {
        PoseTask t;
        t.id = 0; // 归档行没有活跃 id
        t.title = query.value(0).toString();
        t.day = query.value(1).toString();
        t.position = query.value(2).toInt();
        t.done = query.value(3).toInt() != 0;
        t.doneDay = query.value(4).toString();
        t.tag = query.value(5).toString();
        t.createdAt = query.value(6).toString();
        t.source = query.value(7).toString();
        t.purpose = query.value(8).toString();
        result.push_back(t);
    }
    return result;
}

QVector<PoseTask> TodayStore::archivedTasksWithIdsForKey(const QString &cycleKey, QString *error) const
{
    QVector<PoseTask> result;
    if (!m_open) {
        const_cast<TodayStore *>(this)->fail(QStringLiteral("数据库还没有打开。"), error);
        return result;
    }
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "SELECT id, title, day, position, done, done_day, tag, created_at, source, purpose FROM cycle_archive "
        "WHERE cycle_key = ? ORDER BY day, position, id"));
    query.addBindValue(cycleKey);
    if (!query.exec()) {
        const_cast<TodayStore *>(this)->fail(
            QStringLiteral("读取归档任务失败：%1").arg(query.lastError().text()), error);
        return result;
    }
    while (query.next()) {
        PoseTask t;
        t.id = query.value(0).toLongLong();
        t.title = query.value(1).toString();
        t.day = query.value(2).toString();
        t.position = query.value(3).toInt();
        t.done = query.value(4).toInt() != 0;
        t.doneDay = query.value(5).toString();
        t.tag = query.value(6).toString();
        t.createdAt = query.value(7).toString();
        t.source = query.value(8).toString();
        t.purpose = query.value(9).toString();
        result.push_back(t);
    }
    return result;
}

// ---- v0.30：当前周期手动顺序（meta） ----
QVector<qint64> TodayStore::manualOrderIds() const
{
    QVector<qint64> out;
    if (!m_open || m_cycleKey.isEmpty())
        return out;
    const QString raw = metaValue(QStringLiteral("unit_manual_order_v030"));
    if (raw.trimmed().isEmpty())
        return out;
    const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8());
    if (!doc.isObject())
        return out;
    const QJsonObject obj = doc.object();
    if (obj.value(QStringLiteral("key")).toString() != m_cycleKey)
        return out;
    for (const QJsonValue &v : obj.value(QStringLiteral("ids")).toArray()) {
        const qint64 id = static_cast<qint64>(v.toDouble());
        if (id > 0 && !out.contains(id))
            out.push_back(id);
    }
    return out;
}

bool TodayStore::writeManualOrder(const QVector<qint64> &ids, QString *error)
{
    QJsonArray arr;
    for (const qint64 id : ids)
        arr.append(static_cast<double>(id));
    QJsonObject obj;
    obj.insert(QStringLiteral("key"), m_cycleKey);
    obj.insert(QStringLiteral("ids"), arr);
    if (!writeMeta(QStringLiteral("unit_manual_order_v030"),
                   QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact))))
        return fail(m_lastError, error);
    return true;
}

bool TodayStore::moveTaskOrder(qint64 id, int offset, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    if (offset != -1 && offset != 1)
        return fail(QStringLiteral("只能上移一格或下移一格。"), error);
    if (today() < unitStart())
        return fail(QStringLiteral("今天的日期早于本周期起点（可能系统时间被改过），请检查日期后再试。"), error);
    if (isOverdue())
        return fail(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"), error);
    QString localErr;
    const QVector<PoseTask> rows = tasksForUnit(&localErr);
    if (!localErr.isEmpty())
        return fail(localErr, error);
    QVector<qint64> ids;
    for (const PoseTask &t : rows)
        ids.push_back(t.id);
    const int idx = ids.indexOf(id);
    if (idx < 0)
        return fail(QStringLiteral("这条任务已经不存在了。"), error);
    const int target = idx + offset;
    if (target < 0 || target >= ids.size()) {
        m_lastError.clear();
        return true; // 已在首/尾：顺序不变
    }
    const qint64 tmp = ids.at(idx);
    ids[idx] = ids.at(target);
    ids[target] = tmp;
    if (!m_db.transaction()) {
        return fail(QStringLiteral("开始调整顺序事务失败：%1").arg(m_db.lastError().text()), error);
    }
    if (!writeManualOrder(ids, error)) {
        m_db.rollback();
        if (error)
            *error = m_lastError;
        return false;
    }
    if (!m_db.commit()) {
        const QString msg = m_db.lastError().text();
        m_db.rollback();
        return fail(QStringLiteral("保存任务顺序失败：%1").arg(msg), error);
    }
    m_lastError.clear();
    return true;
}

bool TodayStore::promoteTaskNext(qint64 id, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    if (today() < unitStart())
        return fail(QStringLiteral("今天的日期早于本周期起点（可能系统时间被改过），请检查日期后再试。"), error);
    if (isOverdue())
        return fail(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"), error);
    QString localErr;
    const QVector<PoseTask> rows = tasksForUnit(&localErr);
    if (!localErr.isEmpty())
        return fail(localErr, error);
    QVector<qint64> ids;
    int idx = -1;
    for (int i = 0; i < rows.size(); ++i) {
        ids.push_back(rows.at(i).id);
        if (rows.at(i).id == id)
            idx = i;
    }
    if (idx < 0)
        return fail(QStringLiteral("这条任务已经不存在了。"), error);
    if (rows.at(idx).done)
        return fail(QStringLiteral("已完成的任务不能设为下一步；请先撤销完成。"), error);
    int firstUndone = -1;
    for (int i = 0; i < rows.size(); ++i) {
        if (!rows.at(i).done) {
            firstUndone = i;
            break;
        }
    }
    if (firstUndone < 0 || firstUndone == idx) {
        m_lastError.clear();
        return true; // 已经是下一步：顺序不变
    }
    const qint64 moved = ids.at(idx);
    ids.removeAt(idx);
    ids.insert(firstUndone, moved);
    if (!m_db.transaction()) {
        return fail(QStringLiteral("开始调整顺序事务失败：%1").arg(m_db.lastError().text()), error);
    }
    if (!writeManualOrder(ids, error)) {
        m_db.rollback();
        if (error)
            *error = m_lastError;
        return false;
    }
    if (!m_db.commit()) {
        const QString msg = m_db.lastError().text();
        m_db.rollback();
        return fail(QStringLiteral("保存任务顺序失败：%1").arg(msg), error);
    }
    m_lastError.clear();
    return true;
}

// ---- v0.30：上一轮承接（meta 持久化） ----
QVector<qint64> TodayStore::carryOverClaimedIds() const
{
    QVector<qint64> out;
    if (!m_open || m_lastClosedKey.isEmpty())
        return out;
    const QString raw = metaValue(QStringLiteral("carry_over_claimed_v030"));
    if (raw.trimmed().isEmpty())
        return out;
    const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8());
    if (!doc.isObject())
        return out;
    const QJsonObject obj = doc.object();
    if (obj.value(QStringLiteral("key")).toString() != m_lastClosedKey)
        return out;
    for (const QJsonValue &v : obj.value(QStringLiteral("ids")).toArray()) {
        const qint64 id = static_cast<qint64>(v.toDouble());
        if (id > 0 && !out.contains(id))
            out.push_back(id);
    }
    return out;
}

bool TodayStore::writeCarryOverClaimed(const QVector<qint64> &ids, QString *error)
{
    QJsonArray arr;
    for (const qint64 id : ids)
        arr.append(static_cast<double>(id));
    QJsonObject obj;
    obj.insert(QStringLiteral("key"), m_lastClosedKey);
    obj.insert(QStringLiteral("ids"), arr);
    if (!writeMeta(QStringLiteral("carry_over_claimed_v030"),
                   QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact))))
        return fail(m_lastError, error);
    return true;
}

QVector<PoseTask> TodayStore::carryOverItems(QString *error) const
{
    QVector<PoseTask> out;
    if (!m_open || m_lastClosedKey.isEmpty())
        return out;
    // 兼容旧版：用户以前在承接连点过「不用」处理过这一轮 → 尊重历史选择，不再弹出。
    if (metaValue(QStringLiteral("carry_over_handled_key")) == m_lastClosedKey)
        return out;
    QString localErr;
    const QVector<PoseTask> archived = archivedTasksWithIdsForKey(m_lastClosedKey, &localErr);
    if (!localErr.isEmpty()) {
        const_cast<TodayStore *>(this)->fail(localErr, error);
        return out;
    }
    const QVector<qint64> claimed = carryOverClaimedIds();
    for (const PoseTask &t : archived) {
        const QString clean = t.title.trimmed();
        if (t.done || clean.isEmpty() || clean.size() > 120 || claimed.contains(t.id))
            continue;
        out.push_back(t);
    }
    return out;
}

bool TodayStore::carryOverCollapsed() const
{
    if (!m_open || m_lastClosedKey.isEmpty())
        return false;
    const QString raw = metaValue(QStringLiteral("carry_over_collapsed_v030"));
    if (raw.trimmed().isEmpty())
        return false;
    const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8());
    if (!doc.isObject())
        return false;
    const QJsonObject obj = doc.object();
    return obj.value(QStringLiteral("key")).toString() == m_lastClosedKey
            && obj.value(QStringLiteral("collapsed")).toInt(0) != 0;
}

bool TodayStore::setCarryOverCollapsed(bool collapsed, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    if (m_lastClosedKey.isEmpty()) {
        m_lastError.clear();
        return true;
    }
    QJsonObject obj;
    obj.insert(QStringLiteral("key"), m_lastClosedKey);
    obj.insert(QStringLiteral("collapsed"), collapsed ? 1 : 0);
    if (!writeMeta(QStringLiteral("carry_over_collapsed_v030"),
                   QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact))))
        return fail(m_lastError, error);
    m_lastError.clear();
    return true;
}

TodayStore::CarryOverClaimResult TodayStore::claimCarryOver(const QVector<qint64> &archiveIds)
{
    CarryOverClaimResult res;
    if (!m_open) {
        res.error = QStringLiteral("数据库还没有打开。");
        return res;
    }
    if (today() < unitStart()) {
        res.error = QStringLiteral("今天的日期早于本周期起点（可能系统时间被改过），请检查日期后再试。");
        return res;
    }
    if (isOverdue()) {
        res.error = QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。");
        return res;
    }
    if (m_lastClosedKey.isEmpty()) {
        res.error = QStringLiteral("还没有已结束的上一轮，没有可承接的任务。");
        return res;
    }
    QString localErr;
    const QVector<PoseTask> all = carryOverItems(&localErr);
    if (!localErr.isEmpty()) {
        res.error = localErr;
        return res;
    }
    QVector<PoseTask> chosen;
    QSet<qint64> chosenSeen;
    if (archiveIds.isEmpty()) {
        for (const PoseTask &t : all) {
            if (!chosenSeen.contains(t.id)) {
                chosenSeen.insert(t.id);
                chosen.push_back(t);
            }
        }
    } else {
        for (const qint64 aid : archiveIds) {
            if (chosenSeen.contains(aid))
                continue;
            for (const PoseTask &t : all) {
                if (t.id == aid) {
                    chosenSeen.insert(aid);
                    chosen.push_back(t);
                    break;
                }
            }
        }
    }
    // 本次处理的有效候选 id（含同名跳过、一条没加进去的）都记入已认领，界面上直接划掉。
    QVector<qint64> claimed = carryOverClaimedIds();
    for (const PoseTask &t : chosen) {
        if (!claimed.contains(t.id))
            claimed.push_back(t.id);
    }

    if (!m_db.transaction()) {
        res.error = QStringLiteral("开始承接事务失败：%1").arg(m_db.lastError().text());
        return res;
    }
    const QVector<PoseTask> existing = tasksForUnit(&localErr);
    QSet<QString> seen;
    if (!localErr.isEmpty()) {
        m_db.rollback();
        res.error = localErr;
        m_lastError = localErr;
        return res;
    }
    for (const PoseTask &t : existing)
        seen.insert(t.title.trimmed());
    int pos = 0;
    {
        QString countErr;
        pos = taskCountForToday(&countErr);
        if (!countErr.isEmpty())
            localErr = countErr;
    }
    int added = 0;
    int skipped = 0;
    QSqlQuery ins(m_db);
    ins.prepare(QStringLiteral(
        "INSERT INTO tasks(day, title, position, created_at, source, purpose) "
        "VALUES(?, ?, ?, ?, ?, ?)"));
    const QString todayStr = todayKey();
    const QString nowIso = nowUtcIso();
    for (const PoseTask &t : chosen) {
        if (!localErr.isEmpty())
            break;
        const QString clean = t.title.trimmed();
        if (seen.contains(clean)) {
            ++skipped;
            continue;
        }
        seen.insert(clean);
        ins.addBindValue(todayStr);
        ins.addBindValue(clean);
        ins.addBindValue(pos++);
        ins.addBindValue(nowIso);
        ins.addBindValue(t.source == QStringLiteral("assistant")
                             ? QStringLiteral("assistant") : QStringLiteral("manual"));
        ins.addBindValue(t.purpose.isNull() ? QStringLiteral("") : t.purpose);
        if (!ins.exec()) {
            localErr = QStringLiteral("承接任务写入失败：%1").arg(ins.lastError().text());
            break;
        }
        ++added;
    }
    if (localErr.isEmpty() && !writeCarryOverClaimed(claimed, &localErr)) {
        // writeCarryOverClaimed 已写 m_lastError
    }
    if (localErr.isEmpty()) {
        int remaining = 0;
        for (const PoseTask &t : all) {
            if (!claimed.contains(t.id))
                ++remaining;
        }
        if (remaining <= 0
            && !writeMeta(QStringLiteral("carry_over_handled_key"), m_lastClosedKey))
            localErr = m_lastError;
    }
    if (!localErr.isEmpty()) {
        m_db.rollback();
        res.error = localErr;
        m_lastError = localErr;
        return res;
    }
    if (!m_db.commit()) {
        const QString msg = m_db.lastError().text();
        m_db.rollback();
        res.error = QStringLiteral("保存承接结果失败：%1").arg(msg);
        m_lastError = res.error;
        return res;
    }
    m_lastError.clear();
    res.ok = true;
    res.added = added;
    res.skipped = skipped;
    return res;
}

QString TodayStore::carryOverHandledKey() const
{
    if (!m_open)
        return QString();
    return metaValue(QStringLiteral("carry_over_handled_key"));
}

bool TodayStore::dismissCarryOver(QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    if (m_lastClosedKey.isEmpty())
        return true;
    if (!writeMeta(QStringLiteral("carry_over_handled_key"), m_lastClosedKey))
        return fail(m_lastError, error);
    m_lastError.clear();
    return true;
}

int TodayStore::adoptUnfinishedFromLastClosed(QString *error)
{
    if (!m_open) {
        fail(QStringLiteral("数据库还没有打开。"), error);
        return -1;
    }
    if (today() < unitStart()) {
        fail(QStringLiteral("今天的日期早于本周期起点（可能系统时间被改过），请检查日期后再试。"), error);
        return -1;
    }
    if (isOverdue()) {
        fail(QStringLiteral("本周期已逾期，需先生成 AI 日报并结束本周期。"), error);
        return -1;
    }
    if (m_lastClosedKey.isEmpty()) {
        fail(QStringLiteral("还没有已结束的上一轮，没有可承接的任务。"), error);
        return -1;
    }
    QString localErr;
    const QVector<PoseTask> archived = archivedTasksForKey(m_lastClosedKey, &localErr);
    if (!localErr.isEmpty()) {
        fail(localErr, error);
        return -1;
    }
    QVector<PoseTask> candidates;
    for (const PoseTask &t : archived) {
        const QString clean = t.title.trimmed();
        if (!t.done && !clean.isEmpty() && clean.size() <= 120)
            candidates.push_back(t);
    }

    if (!m_db.transaction()) {
        fail(QStringLiteral("开始承接事务失败：%1").arg(m_db.lastError().text()), error);
        return -1;
    }
    QString failMsg;
    QSet<QString> seen;
    const QVector<PoseTask> existing = tasksForUnit(&localErr);
    if (!localErr.isEmpty())
        failMsg = localErr;
    for (const PoseTask &t : existing)
        seen.insert(t.title.trimmed());

    QString countErr;
    int pos = 0;
    if (failMsg.isEmpty()) {
        pos = taskCountForToday(&countErr);
        if (!countErr.isEmpty())
            failMsg = countErr;
    }

    int added = 0;
    QSqlQuery ins(m_db);
    ins.prepare(QStringLiteral(
        "INSERT INTO tasks(day, title, position, created_at, source, purpose) "
        "VALUES(?, ?, ?, ?, ?, ?)"));
    const QString todayStr = todayKey();
    const QString nowIso = nowUtcIso();
    for (const PoseTask &t : candidates) {
        if (!failMsg.isEmpty())
            break;
        const QString clean = t.title.trimmed();
        if (seen.contains(clean))
            continue;
        seen.insert(clean);
        ins.addBindValue(todayStr);
        ins.addBindValue(clean);
        ins.addBindValue(pos++);
        ins.addBindValue(nowIso);
        ins.addBindValue(t.source == QStringLiteral("assistant")
                             ? QStringLiteral("assistant") : QStringLiteral("manual"));
        ins.addBindValue(t.purpose.isNull() ? QStringLiteral("") : t.purpose);
        if (!ins.exec()) {
            failMsg = QStringLiteral("承接任务写入失败：%1").arg(ins.lastError().text());
            break;
        }
        ++added;
    }
    if (failMsg.isEmpty() && !writeMeta(QStringLiteral("carry_over_handled_key"), m_lastClosedKey))
        failMsg = m_lastError;

    if (!failMsg.isEmpty()) {
        m_db.rollback();
        fail(failMsg, error);
        return -1;
    }
    if (!m_db.commit()) {
        m_db.rollback();
        fail(QStringLiteral("保存承接结果失败：%1").arg(m_db.lastError().text()), error);
        return -1;
    }
    m_lastError.clear();
    return added;
}
