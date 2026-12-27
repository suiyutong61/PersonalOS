#pragma once

#include <QSqlDatabase>
#include <QString>
#include <QVector>

// v0.20：长期记忆库的持久层（pose.db 的 memories 表）。
// 一条记忆 = 用户自己写下的 / 由用户给过的信息派生的事实：
//   kind: goal（到期归档的目标）/ decision（决定）/ preference（偏好）/ date（日期）/ record（记录）/ note（其他）
//   source: user（用户手写）/ goal_archive（到期归档）/ goal_complete（标记完成）/ goal_answers（完成判定问答）
// 自动记忆的 sourceKey 唯一（goal:<id>:archived / goal:<id>:completed / goal:<id>:answers），重复同步只更新不新增。
// 只收用户实际给过的内容：AI 不生成记忆条目（自动条目只是把用户写过的目标/回答原样整理）。
struct MemoryEntry
{
    qint64 id = 0;
    QString kind;          // goal / decision / preference / date / record / note
    QString title;
    QString content;
    QString source = QStringLiteral("user");
    qint64 sourceGoalId = 0;
    QString sourceKey;     // 自动条目去重键；用户手写为空
    QString happenedAt;    // 事情发生的日期 ISO（可空 = 用创建日期）
    QString createdAt;     // UTC ISO
    QString updatedAt;     // UTC ISO
};

QString memoryKindLabel(const QString &kind);
bool memoryKindIsKnown(const QString &kind);
bool memoryKindIsManual(const QString &kind);
// v0.22（M1）：自动记忆的内容指纹（tombstone 用）。sha1(title \x1f content \x1f happenedAt) hex。
QString memoryContentHash(const QString &title, const QString &content, const QString &happenedAt);

class MemoryStore
{
public:
    explicit MemoryStore(const QString &dbPath);
    ~MemoryStore();

    MemoryStore(const MemoryStore &) = delete;
    MemoryStore &operator=(const MemoryStore &) = delete;

    bool open(QString *error = nullptr);
    void close();
    bool isOpen() const { return m_open; }
    QString lastError() const { return m_lastError; }

    QVector<MemoryEntry> all(QString *error = nullptr) const;
    bool get(qint64 id, MemoryEntry *out, QString *error = nullptr) const;
    qint64 create(const MemoryEntry &entry, QString *error = nullptr);
    bool update(qint64 id, const QString &kind, const QString &title, const QString &content,
                QString *error = nullptr);
    bool remove(qint64 id, QString *error = nullptr);
    // 自动条目：按 sourceKey 有则更新、无则新增；sourceKey 为空时失败。
    qint64 upsertAuto(const MemoryEntry &entry, QString *error = nullptr);
    bool removeBySourceKey(const QString &sourceKey, QString *error = nullptr);
    // v0.22（复核 P2-2）：删记忆 +（自动条目）写指纹 —— 同一事务，要么都成、要么都不成。
    bool removeWithTombstone(qint64 id, const QString &sourceKey, const QString &contentHash,
                             QString *error = nullptr);

private:
    bool ensureSchema(QString *error);
    bool fail(const QString &message, QString *error);

    QString m_dbPath;
    QString m_connectionName;
    QSqlDatabase m_db;
    bool m_open = false;
    QString m_lastError;
};
