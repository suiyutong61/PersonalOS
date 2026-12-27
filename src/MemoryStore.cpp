#include "MemoryStore.h"

#include <QCryptographicHash>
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

QString memoryKindLabel(const QString &kind)
{
    if (kind == QStringLiteral("goal"))
        return QStringLiteral("目标");
    if (kind == QStringLiteral("decision"))
        return QStringLiteral("决定");
    if (kind == QStringLiteral("preference"))
        return QStringLiteral("偏好");
    if (kind == QStringLiteral("date"))
        return QStringLiteral("日期");
    if (kind == QStringLiteral("record"))
        return QStringLiteral("记录");
    return QStringLiteral("其他");
}

bool memoryKindIsKnown(const QString &kind)
{
    return kind == QStringLiteral("goal") || kind == QStringLiteral("decision")
            || kind == QStringLiteral("preference") || kind == QStringLiteral("date")
            || kind == QStringLiteral("record") || kind == QStringLiteral("note");
}

bool memoryKindIsManual(const QString &kind)
{
    // 用户手写：决定 / 偏好 / 日期 / 记录 / 其他。goal 只由到期归档产生。
    return kind == QStringLiteral("decision") || kind == QStringLiteral("preference")
            || kind == QStringLiteral("date") || kind == QStringLiteral("record")
            || kind == QStringLiteral("note");
}

QString memoryContentHash(const QString &title, const QString &content, const QString &happenedAt)
{
    QByteArray payload = title.toUtf8();
    payload.append('\x1f');
    payload.append(content.toUtf8());
    payload.append('\x1f');
    payload.append(happenedAt.toUtf8());
    return QString::fromLatin1(QCryptographicHash::hash(payload, QCryptographicHash::Sha1).toHex());
}

MemoryStore::MemoryStore(const QString &dbPath)
    : m_dbPath(dbPath)
    , m_connectionName(QStringLiteral("pose_memory_%1")
                           .arg(reinterpret_cast<quintptr>(this), 0, 16))
{
}

MemoryStore::~MemoryStore()
{
    close();
    if (QSqlDatabase::contains(m_connectionName))
        QSqlDatabase::removeDatabase(m_connectionName);
}

bool MemoryStore::fail(const QString &message, QString *error)
{
    m_lastError = message;
    if (error)
        *error = message;
    return false;
}

bool MemoryStore::ensureSchema(QString *error)
{
    QSqlQuery query(m_db);
    if (!query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS memories ("
            " id INTEGER PRIMARY KEY AUTOINCREMENT,"
            " kind TEXT NOT NULL,"
            " title TEXT NOT NULL,"
            " content TEXT NOT NULL DEFAULT '',"
            " source TEXT NOT NULL DEFAULT 'user',"
            " source_goal_id INTEGER NOT NULL DEFAULT 0,"
            " source_key TEXT NOT NULL DEFAULT '',"
            " happened_at TEXT NOT NULL DEFAULT '',"
            " created_at TEXT NOT NULL,"
            " updated_at TEXT NOT NULL)"))) {
        return fail(QStringLiteral("初始化长期记忆数据表失败：%1").arg(query.lastError().text()), error);
    }
    // 自动条目的去重键：只对非空 source_key 建唯一索引（用户手写的都是空串，不冲突）。
    QSqlQuery idx(m_db);
    if (!idx.exec(QStringLiteral(
            "CREATE UNIQUE INDEX IF NOT EXISTS idx_memories_source_key"
            " ON memories(source_key) WHERE source_key <> ''"))) {
        return fail(QStringLiteral("初始化长期记忆索引失败：%1").arg(idx.lastError().text()), error);
    }
    // v0.22（M1）：自动记忆的「已删除指纹」——删了同内容的自动条目后，后台同步不再把它补回来。
    QSqlQuery tomb(m_db);
    if (!tomb.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS memory_tombstones ("
            " source_key TEXT PRIMARY KEY,"
            " content_hash TEXT NOT NULL,"
            " deleted_at TEXT NOT NULL)"))) {
        return fail(QStringLiteral("初始化记忆指纹表失败：%1").arg(tomb.lastError().text()), error);
    }
    return true;
}

bool MemoryStore::open(QString *error)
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

void MemoryStore::close()
{
    if (m_db.isValid()) {
        if (m_db.isOpen())
            m_db.close();
        m_db = QSqlDatabase();
    }
    m_open = false;
}

namespace {

MemoryEntry rowToEntry(const QSqlQuery &q)
{
    MemoryEntry e;
    e.id = q.value(0).toLongLong();
    e.kind = q.value(1).toString();
    e.title = q.value(2).toString();
    e.content = q.value(3).toString();
    e.source = q.value(4).toString();
    e.sourceGoalId = q.value(5).toLongLong();
    e.sourceKey = q.value(6).toString();
    e.happenedAt = q.value(7).toString();
    e.createdAt = q.value(8).toString();
    e.updatedAt = q.value(9).toString();
    return e;
}

const QString kSelectColumns = QStringLiteral(
    "SELECT id, kind, title, content, source, source_goal_id, source_key, happened_at, created_at, updated_at FROM memories ");

} // namespace

QVector<MemoryEntry> MemoryStore::all(QString *error) const
{
    QVector<MemoryEntry> result;
    if (!m_open) {
        const_cast<MemoryStore *>(this)->fail(QStringLiteral("数据库还没有打开。"), error);
        return result;
    }
    QSqlQuery query(m_db);
    // 最新的在前（同一秒内按 id 倒序）。
    if (!query.exec(kSelectColumns + QStringLiteral("ORDER BY created_at DESC, id DESC"))) {
        const_cast<MemoryStore *>(this)->fail(
            QStringLiteral("读取长期记忆失败：%1").arg(query.lastError().text()), error);
        return result;
    }
    while (query.next())
        result.push_back(rowToEntry(query));
    return result;
}

bool MemoryStore::get(qint64 id, MemoryEntry *out, QString *error) const
{
    if (!m_open) {
        const_cast<MemoryStore *>(this)->fail(QStringLiteral("数据库还没有打开。"), error);
        return false;
    }
    QSqlQuery query(m_db);
    query.prepare(kSelectColumns + QStringLiteral("WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        const_cast<MemoryStore *>(this)->fail(
            QStringLiteral("读取长期记忆失败：%1").arg(query.lastError().text()), error);
        return false;
    }
    if (!query.next()) {
        const_cast<MemoryStore *>(this)->fail(QStringLiteral("这条记忆已经不存在了。"), error);
        return false;
    }
    if (out)
        *out = rowToEntry(query);
    return true;
}

qint64 MemoryStore::create(const MemoryEntry &entry, QString *error)
{
    if (!m_open) {
        fail(QStringLiteral("数据库还没有打开。"), error);
        return -1;
    }
    const QString now = nowUtcIso();
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "INSERT INTO memories(kind, title, content, source, source_goal_id, source_key,"
        " happened_at, created_at, updated_at) VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    query.addBindValue(entry.kind);
    query.addBindValue(entry.title);
    query.addBindValue(entry.content);
    query.addBindValue(entry.source.isEmpty() ? QStringLiteral("user") : entry.source);
    query.addBindValue(entry.sourceGoalId);
    // 空串要绑成 "" 而不是 NULL（Qt 的默认构造 QString 是 null，会撞 NOT NULL）。
    query.addBindValue(entry.sourceKey.isNull() ? QStringLiteral("") : entry.sourceKey);
    query.addBindValue(entry.happenedAt.isNull() ? QStringLiteral("") : entry.happenedAt);
    query.addBindValue(now);
    query.addBindValue(now);
    if (!query.exec()) {
        fail(QStringLiteral("保存记忆失败：%1").arg(query.lastError().text()), error);
        return -1;
    }
    m_lastError.clear();
    return query.lastInsertId().toLongLong();
}

bool MemoryStore::update(qint64 id, const QString &kind, const QString &title,
                         const QString &content, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "UPDATE memories SET kind = ?, title = ?, content = ?, updated_at = ? WHERE id = ?"));
    query.addBindValue(kind);
    query.addBindValue(title);
    query.addBindValue(content);
    query.addBindValue(nowUtcIso());
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("保存记忆失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0)
        return fail(QStringLiteral("这条记忆已经不存在了。"), error);
    m_lastError.clear();
    return true;
}

bool MemoryStore::remove(qint64 id, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("DELETE FROM memories WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("删除记忆失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0)
        return fail(QStringLiteral("这条记忆已经不存在了。"), error);
    m_lastError.clear();
    return true;
}

qint64 MemoryStore::upsertAuto(const MemoryEntry &entry, QString *error)
{
    if (!m_open) {
        fail(QStringLiteral("数据库还没有打开。"), error);
        return -1;
    }
    if (entry.sourceKey.trimmed().isEmpty()) {
        fail(QStringLiteral("自动记忆缺少去重键。"), error);
        return -1;
    }
    // v0.22（M1）：已删除指纹——同内容不补回；源头内容变了（hash 不同）→ 清指纹、按新内容重记。
    const QString hash = memoryContentHash(entry.title, entry.content,
                                           entry.happenedAt.isNull() ? QStringLiteral("") : entry.happenedAt);
    {
        QSqlQuery tomb(m_db);
        tomb.prepare(QStringLiteral("SELECT content_hash FROM memory_tombstones WHERE source_key = ?"));
        tomb.addBindValue(entry.sourceKey);
        if (!tomb.exec()) {
            fail(QStringLiteral("读取记忆指纹失败：%1").arg(tomb.lastError().text()), error);
            return -1;
        }
        if (tomb.next()) {
            if (tomb.value(0).toString() == hash) {
                m_lastError.clear();
                return 0; // 用户删过的同一内容 → 不补回、不报错
            }
            QSqlQuery del(m_db);
            del.prepare(QStringLiteral("DELETE FROM memory_tombstones WHERE source_key = ?"));
            del.addBindValue(entry.sourceKey);
            if (!del.exec()) {
                fail(QStringLiteral("清理记忆指纹失败：%1").arg(del.lastError().text()), error);
                return -1;
            }
        }
    }
    QSqlQuery find(m_db);
    find.prepare(QStringLiteral("SELECT id FROM memories WHERE source_key = ?"));
    find.addBindValue(entry.sourceKey);
    if (!find.exec()) {
        fail(QStringLiteral("保存记忆失败：%1").arg(find.lastError().text()), error);
        return -1;
    }
    const qint64 existing = find.next() ? find.value(0).toLongLong() : 0;
    if (existing > 0) {
        QSqlQuery up(m_db);
        up.prepare(QStringLiteral(
            "UPDATE memories SET kind = ?, title = ?, content = ?, source = ?, source_goal_id = ?,"
            " happened_at = ?, updated_at = ? WHERE id = ?"));
        up.addBindValue(entry.kind);
        up.addBindValue(entry.title);
        up.addBindValue(entry.content);
        up.addBindValue(entry.source);
        up.addBindValue(entry.sourceGoalId);
        up.addBindValue(entry.happenedAt.isNull() ? QStringLiteral("") : entry.happenedAt);
        up.addBindValue(nowUtcIso());
        up.addBindValue(existing);
        if (!up.exec()) {
            fail(QStringLiteral("保存记忆失败：%1").arg(up.lastError().text()), error);
            return -1;
        }
        m_lastError.clear();
        return existing;
    }
    return create(entry, error);
}

bool MemoryStore::removeBySourceKey(const QString &sourceKey, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    if (sourceKey.trimmed().isEmpty())
        return true;
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("DELETE FROM memories WHERE source_key = ?"));
    query.addBindValue(sourceKey);
    if (!query.exec())
        return fail(QStringLiteral("删除记忆失败：%1").arg(query.lastError().text()), error);
    // v0.22（M1）：源头没了（日历标记删了 / 目标删了 / 取消归档去掉归档记忆）→ 指纹也忘掉；
    // 以后同一 key 再出现，就是新内容、应重新记。
    QSqlQuery tomb(m_db);
    tomb.prepare(QStringLiteral("DELETE FROM memory_tombstones WHERE source_key = ?"));
    tomb.addBindValue(sourceKey);
    if (!tomb.exec())
        return fail(QStringLiteral("清理记忆指纹失败：%1").arg(tomb.lastError().text()), error);
    m_lastError.clear();
    return true;
}

bool MemoryStore::removeWithTombstone(qint64 id, const QString &sourceKey, const QString &contentHash,
                                      QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    if (!m_db.transaction())
        return fail(QStringLiteral("删除记忆失败：%1").arg(m_db.lastError().text()), error);
    QSqlQuery del(m_db);
    del.prepare(QStringLiteral("DELETE FROM memories WHERE id = ?"));
    del.addBindValue(id);
    if (!del.exec()) {
        m_db.rollback();
        return fail(QStringLiteral("删除记忆失败：%1").arg(del.lastError().text()), error);
    }
    if (del.numRowsAffected() <= 0) {
        m_db.rollback();
        return fail(QStringLiteral("这条记忆已经不存在了。"), error);
    }
    if (!sourceKey.isEmpty()) {
        QSqlQuery tomb(m_db);
        tomb.prepare(QStringLiteral(
            "INSERT OR REPLACE INTO memory_tombstones(source_key, content_hash, deleted_at) VALUES(?, ?, ?)"));
        tomb.addBindValue(sourceKey);
        tomb.addBindValue(contentHash);
        tomb.addBindValue(nowUtcIso());
        if (!tomb.exec()) {
            const QString msg = QStringLiteral("记录记忆指纹失败：%1").arg(tomb.lastError().text());
            m_db.rollback();
            return fail(msg, error);
        }
    }
    if (!m_db.commit()) {
        const QString msg = QStringLiteral("删除记忆失败：%1").arg(m_db.lastError().text());
        m_db.rollback();
        return fail(msg, error);
    }
    m_lastError.clear();
    return true;
}
