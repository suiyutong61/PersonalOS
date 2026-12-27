#pragma once

#include <QDate>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include "CalendarStore.h"

// 「日历」视图模型：用户自己添加的重要时间节点 + 月视图/农历/节气/节日展示。
//  - events：按“下一个 occurrence”排序的即将到来/已过节点；首页只关心最近的 upcoming 一个：
//    hasNext / nextTitle / nextDateText / nextCountdownText（没有任何 upcoming 时 hasNext=false，首页不显示）；
//  - monthCells(year, month)：月视图 42 格（周一开头），每格含日期/是否本月/是否今天/农历或节日小字/当天标记数；
//  - eventsOn(year, month, day)：某一天的所有标记（按重复方式展开：每年同月同日 / 每月同日 / 每周同一天）；
//  - dayInfo(year, month, day)：选中日期的标题信息（日期/周几/农历/节气/节日/detail 小字）；
//  - 重复（v0.12 起）：0 不重复 / 1 每年 / 2 每月 / 3 每周；
//    每年：同年月日（2/29 落到下一个有 2/29 的年份）；每月：同一天（31 号跳过没有 31 号的月份、29/30 跳过二月）；
//    每周：从起始日期起每 7 天；重复节点的“下一次”永远 >= 今天且 >= 起始日期；
//  - today 可用 --today / setTodayForTests 注入；普通启动用系统本地日期。
class CalendarViewModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList events READ events NOTIFY changed)
    Q_PROPERTY(bool hasNext READ hasNext NOTIFY changed)
    Q_PROPERTY(QString nextTitle READ nextTitle NOTIFY changed)
    Q_PROPERTY(QString nextDateText READ nextDateText NOTIFY changed)
    Q_PROPERTY(QString nextCountdownText READ nextCountdownText NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString notice READ notice NOTIFY changed)
    Q_PROPERTY(int todayYear READ todayYear NOTIFY changed)
    Q_PROPERTY(int todayMonth READ todayMonth NOTIFY changed)
    Q_PROPERTY(int todayDay READ todayDay NOTIFY changed)
    Q_PROPERTY(QString todayIso READ todayIso NOTIFY changed)
    // 事件/今天变化时自增，供 QML 的 monthCells/eventsOn/dayInfo 绑定刷新。
    Q_PROPERTY(int revision READ revision NOTIFY changed)

public:
    enum RepeatKind {
        NoRepeat = 0,
        Yearly = 1,
        Monthly = 2,
        Weekly = 3
    };
    Q_ENUM(RepeatKind)

    explicit CalendarViewModel(const QString &dbPath, QObject *parent = nullptr);

    QVariantList events() const { return m_events; }
    bool hasNext() const { return m_hasNext; }
    QString nextTitle() const { return m_nextTitle; }
    QString nextDateText() const { return m_nextDateText; }
    QString nextCountdownText() const { return m_nextCountdownText; }
    QString error() const { return m_error.isEmpty() ? m_storageError : m_error; }
    QString notice() const { return m_notice; }
    int todayYear() const { return today().year(); }
    int todayMonth() const { return today().month(); }
    int todayDay() const { return today().day(); }
    QString todayIso() const { return today().toString(Qt::ISODate); }
    int revision() const { return m_revision; }

    // repeatKind: 0 不重复 / 1 每年 / 2 每月 / 3 每周（传 bool 时 true=每年、false=不重复，兼容旧调用）。
    Q_INVOKABLE bool addEvent(const QString &title, const QString &dateText, int repeatKind = 0);
    // v0.20：修改已有标记（标题 / 起始日期 / 重复方式）。只改用户自己的标记，AI 流程仍然只增不删。
    Q_INVOKABLE bool updateEvent(int id, const QString &title, const QString &dateText,
                                 int repeatKind = 0);
    Q_INVOKABLE bool removeEvent(int id);
    Q_INVOKABLE void clearMessages();
    Q_INVOKABLE void refresh();

    // 月视图格子的日期按“周一开头”的 42 格排列（6 行 × 7 列）；包含相邻月的灰色日期。
    Q_INVOKABLE QVariantList monthCells(int year, int month) const;
    // 某一天的全部标记（同一日期多次点击/多个事件都返回；按 id 升序）。
    Q_INVOKABLE QVariantList eventsOn(int year, int month, int day) const;
    // 选中日期的展示信息：dateText / weekdayText / festival / solarTerm / lunarText / label / detail / isToday / isPast。
    Q_INVOKABLE QVariantMap dayInfo(int year, int month, int day) const;

    // 仅开发/截图/测试：注入“今天”。
    void setTodayForTests(const QDate &date);

signals:
    void changed();

private:
    QDate today() const;
    static QDate parseInputDate(const QString &text);
    // 下一次 occurrence（>= today 且 >= 起始日期）；不重复且已过期时返回起始日期本身（由调用方标 upcoming=false）。
    static QDate nextOccurrence(const ImportantDate &item, const QDate &todayDate);
    static QString weekdayLabel(const QDate &date);
    static QString dateLabel(const QDate &date, const QDate &today);
    static QString countdownLabel(const QDate &date, const QDate &today);
    static QString repeatText(int repeatKind);

    CalendarStore m_store;
    QDate m_todayOverride;
    QVariantList m_events;
    QVector<ImportantDate> m_rows;
    bool m_hasNext = false;
    QString m_nextTitle;
    QString m_nextDateText;
    QString m_nextCountdownText;
    QString m_error;
    QString m_notice;
    QString m_storageError;
    int m_revision = 0;
};
