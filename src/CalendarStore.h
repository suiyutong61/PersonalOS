#pragma once

#include <QDate>
#include <QSqlDatabase>
#include <QString>
#include <QVector>

// 「日历」的本地持久层：用户自己添加的重要时间节点（考试、截止日、生日、节气…）。
// 独立于周期任务：增删改不影响 tasks / meta / unit_logs / cycle_archive，也不参与结算。
// 重复：0=不重复，1=每年，2=每月，3=每周（v0.12 起；yearly 列保留用于旧数据/旧版本兼容）。
struct ImportantDate
{
    qint64 id = 0;
    QString title;
    QDate date;        // 用户录入的日期（YYYY-MM-DD）；重复时作为起始日期
    int repeatKind = 0; // 0 不重复 / 1 每年 / 2 每月 / 3 每周
    QString createdAt; // UTC ISO
};

class CalendarStore
{
public:
    explicit CalendarStore(const QString &dbPath);
    ~CalendarStore();

    CalendarStore(const CalendarStore &) = delete;
    CalendarStore &operator=(const CalendarStore &) = delete;

    bool open(QString *error = nullptr);
    void close();
    bool isOpen() const { return m_open; }
    QString lastError() const { return m_lastError; }

    QVector<ImportantDate> all(QString *error = nullptr) const;
    qint64 add(const QString &title, const QDate &date, int repeatKind, QString *error = nullptr);
    // v0.20：修改已有标记（标题 / 起始日期 / 重复方式）。id 不存在 → 返回 false。
    bool update(qint64 id, const QString &title, const QDate &date, int repeatKind,
                QString *error = nullptr);
    bool remove(qint64 id, QString *error = nullptr);

private:
    bool ensureSchema(QString *error);
    bool fail(const QString &message, QString *error);

    QString m_dbPath;
    QString m_connectionName;
    QSqlDatabase m_db;
    bool m_open = false;
    QString m_lastError;
};
