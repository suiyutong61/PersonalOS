#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

#include "MemoryStore.h"

// v0.20：「长期记忆库」视图模型。
//  - 用户手写的记忆：决定 / 偏好 / 日期 / 记录 / 其他（addMemory / updateMemory / removeMemory）；
//  - 由目标自动归档 / 完成 / 问答派生的记忆：只由 GoalViewModel 通过 upsertAuto / removeAuto 写入
//    （sourceKey 去重：goal:<id>:archived / goal:<id>:completed / goal:<id>:answers）；在 UI 里只读（可删）。
//  - buildAiDigest()：给 AI 提示词附带的「长期记忆」摘要（只用用户实际给过的信息；没有就返回空串）。
class MemoryViewModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList memories READ memories NOTIFY changed)
    Q_PROPERTY(int memoryCount READ memoryCount NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString notice READ notice NOTIFY changed)

public:
    explicit MemoryViewModel(const QString &dbPath, QObject *parent = nullptr);

    QVariantList memories() const { return m_rowsVariant; }
    int memoryCount() const { return m_rows.size(); }
    QString error() const { return m_error.isEmpty() ? m_storageError : m_error; }
    QString notice() const { return m_notice; }

    Q_INVOKABLE bool addMemory(const QString &kind, const QString &title, const QString &content);
    Q_INVOKABLE bool updateMemory(int id, const QString &kind, const QString &title, const QString &content);
    Q_INVOKABLE bool removeMemory(int id);
    Q_INVOKABLE void clearMessages();
    Q_INVOKABLE void refresh();

    // ── C++（GoalViewModel 用）──
    int upsertAuto(const QString &kind, const QString &title, const QString &content,
                   const QString &source, qint64 sourceGoalId, const QString &sourceKey,
                   const QString &happenedAt = QString());
    bool removeAuto(const QString &sourceKey);
    bool hasAuto(const QString &sourceKey) const;
    QVector<MemoryEntry> entries() const { return m_rows; }
    // 给 AI 的摘要（无条目时为空串）。每条只取标题 + 内容前 ~90 字，按最新在前，总量有上限。
    // excludeDates=true：跳过 kind=date 的条目（v0.21 A3：日期由 GoalViewModel 单独从 memories 取未到的）。
    QString buildAiDigest(int maxEntries = 10, int maxChars = 1500, bool excludeDates = false,
                          QList<qint64> *includedIds = nullptr) const;

signals:
    void changed();

private:
    static QVariantMap rowMap(const MemoryEntry &e);
    static QString formatDayLabel(const QString &isoOrUtc);
    static QString formatLocalTime(const QString &utcIso);
    static QString truncate(const QString &text, int maxLen);
    void rebuild();

    MemoryStore m_store;
    QVector<MemoryEntry> m_rows;
    QVariantList m_rowsVariant;
    QString m_error;
    QString m_notice;
    QString m_storageError;
};
