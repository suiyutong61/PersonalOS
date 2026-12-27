#include "CalendarStore.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QSqlError>
#include <QSqlQuery>
#include <QVariant>

namespace {

QString nowUtcIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}

} // namespace

CalendarStore::CalendarStore(const QString &dbPath)
    : m_dbPath(dbPath)
    , m_connectionName(QStringLiteral("pose_calendar_%1")
                           .arg(reinterpret_cast<quintptr>(this), 0, 16))
{
}

CalendarStore::~CalendarStore()
{
    close();
    if (QSqlDatabase::contains(m_connectionName))
        QSqlDatabase::removeDatabase(m_connectionName);
}

bool CalendarStore::fail(const QString &message, QString *error)
{
    m_lastError = message;
    if (error)
        *error = message;
    return false;
}

bool CalendarStore::ensureSchema(QString *error)
{
    QSqlQuery query(m_db);
    // 所有重要时间节点同在一张表；不按年/月分表。日期存本地日历日 ISO 文本。
    // yearly 是 v0.9/v0.10 的旧列（0/1）；v0.12 起用 repeat_kind（0/1/2/3），yearly 同步写（1=每年，其余 0）兼容旧版本/旧库。
    if (!query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS important_dates ("
            " id INTEGER PRIMARY KEY AUTOINCREMENT,"
            " title TEXT NOT NULL,"
            " date TEXT NOT NULL,"
            " yearly INTEGER NOT NULL DEFAULT 0,"
            " created_at TEXT NOT NULL,"
            " repeat_kind INTEGER NOT NULL DEFAULT 0)"))) {
        return fail(QStringLiteral("初始化日历数据表失败：%1").arg(query.lastError().text()),
                    error);
    }
    // 旧库（v0.9/v0.10 建的表）没有 repeat_kind：原地加列，再把旧的 yearly=1 迁成“每年”（2/3 不可从旧数据推断）。
    bool hasRepeatKind = false;
    QSqlQuery info(m_db);
    if (info.exec(QStringLiteral("PRAGMA table_info(important_dates)"))) {
        while (info.next()) {
            if (info.value(1).toString() == QStringLiteral("repeat_kind"))
                hasRepeatKind = true;
        }
    }
    if (!hasRepeatKind) {
        QSqlQuery alter(m_db);
        if (!alter.exec(QStringLiteral(
                "ALTER TABLE important_dates ADD COLUMN repeat_kind INTEGER NOT NULL DEFAULT 0"))) {
            return fail(QStringLiteral("升级日历数据表失败：%1").arg(alter.lastError().text()), error);
        }
    }
    QSqlQuery migrate(m_db);
    if (!migrate.exec(QStringLiteral(
            "UPDATE important_dates SET repeat_kind = 1 WHERE yearly <> 0 AND repeat_kind = 0"))) {
        return fail(QStringLiteral("迁移日历重复设置失败：%1").arg(migrate.lastError().text()), error);
    }
    return true;
}

bool CalendarStore::open(QString *error)
{
    if (m_open)
        return true;
    if (m_dbPath != QStringLiteral(":memory:")) {
        const QFileInfo info(m_dbPath);
        if (!QDir().mkpath(info.absolutePath())) {
            return fail(QStringLiteral("无法创建数据目录：%1").arg(info.absolutePath()), error);
        }
    }
    if (!QSqlDatabase::contains(m_connectionName))
        m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    m_db.setDatabaseName(m_dbPath);
    if (!m_db.open()) {
        return fail(QStringLiteral("数据库打开失败：%1").arg(m_db.lastError().text()), error);
    }
    QSqlQuery pragma(m_db);
    pragma.exec(QStringLiteral("PRAGMA busy_timeout = 3000"));
    if (!ensureSchema(error)) {
        m_db.close();
        return false;
    }
    m_open = true;
    m_lastError.clear();
    return true;
}

void CalendarStore::close()
{
    if (m_db.isValid()) {
        if (m_db.isOpen())
            m_db.close();
        m_db = QSqlDatabase();
    }
    m_open = false;
}

QVector<ImportantDate> CalendarStore::all(QString *error) const
{
    QVector<ImportantDate> result;
    if (!m_open) {
        const_cast<CalendarStore *>(this)->fail(QStringLiteral("数据库还没有打开。"), error);
        return result;
    }
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "SELECT id, title, date, yearly, repeat_kind, created_at FROM important_dates ORDER BY date, id"));
    if (!query.exec()) {
        const_cast<CalendarStore *>(this)->fail(
            QStringLiteral("读取日历失败：%1").arg(query.lastError().text()), error);
        return result;
    }
    while (query.next()) {
        ImportantDate item;
        item.id = query.value(0).toLongLong();
        item.title = query.value(1).toString();
        item.date = QDate::fromString(query.value(2).toString(), Qt::ISODate);
        int kind = query.value(4).toInt();
        if (kind == 0 && query.value(3).toInt() != 0)
            kind = 1; // 旧行兜底
        item.repeatKind = qBound(0, kind, 3);
        item.createdAt = query.value(5).toString();
        if (item.date.isValid() && !item.title.trimmed().isEmpty())
            result.push_back(item);
    }
    return result;
}

qint64 CalendarStore::add(const QString &title, const QDate &date, int repeatKind, QString *error)
{
    if (!m_open) {
        fail(QStringLiteral("数据库还没有打开。"), error);
        return -1;
    }
    const QString clean = title.trimmed();
    if (clean.isEmpty()) {
        fail(QStringLiteral("先写一下这是什么日子。"), error);
        return -1;
    }
    if (clean.size() > 60) {
        fail(QStringLiteral("名称有点长，最多 60 个字。"), error);
        return -1;
    }
    if (!date.isValid()) {
        fail(QStringLiteral("日期无效。"), error);
        return -1;
    }
    if (repeatKind < 0 || repeatKind > 3) {
        fail(QStringLiteral("重复方式无效。"), error);
        return -1;
    }
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "INSERT INTO important_dates(title, date, yearly, created_at, repeat_kind) VALUES(?, ?, ?, ?, ?)"));
    query.addBindValue(clean);
    query.addBindValue(date.toString(Qt::ISODate));
    query.addBindValue(repeatKind == 1 ? 1 : 0);
    query.addBindValue(nowUtcIso());
    query.addBindValue(repeatKind);
    if (!query.exec()) {
        fail(QStringLiteral("保存重要时间节点失败：%1").arg(query.lastError().text()), error);
        return -1;
    }
    const qint64 id = query.lastInsertId().toLongLong();
    m_lastError.clear();
    return id;
}

bool CalendarStore::update(qint64 id, const QString &title, const QDate &date, int repeatKind,
                           QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    const QString clean = title.trimmed();
    if (clean.isEmpty()) {
        fail(QStringLiteral("先写一下这是什么日子。"), error);
        return false;
    }
    if (clean.size() > 60) {
        fail(QStringLiteral("名称有点长，最多 60 个字。"), error);
        return false;
    }
    if (!date.isValid()) {
        fail(QStringLiteral("日期无效。"), error);
        return false;
    }
    if (repeatKind < 0 || repeatKind > 3) {
        fail(QStringLiteral("重复方式无效。"), error);
        return false;
    }
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "UPDATE important_dates SET title = ?, date = ?, yearly = ?, repeat_kind = ? WHERE id = ?"));
    query.addBindValue(clean);
    query.addBindValue(date.toString(Qt::ISODate));
    query.addBindValue(repeatKind == 1 ? 1 : 0);
    query.addBindValue(repeatKind);
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("修改重要时间节点失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0)
        return fail(QStringLiteral("这条时间节点已经不存在了。"), error);
    m_lastError.clear();
    return true;
}

bool CalendarStore::remove(qint64 id, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("DELETE FROM important_dates WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("删除重要时间节点失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0)
        return fail(QStringLiteral("这条时间节点已经不存在了。"), error);
    m_lastError.clear();
    return true;
}
