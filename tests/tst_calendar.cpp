#include <QtTest>
#include <QTemporaryDir>
#include <QDate>
#include <QFile>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QVariantMap>

#include "CalendarViewModel.h"
#include "TodayStore.h"

namespace {

QVariantList eventsOf(const CalendarViewModel &vm)
{
    return vm.events();
}

QStringList titlesOf(const CalendarViewModel &vm)
{
    QStringList out;
    for (const QVariant &v : vm.events())
        out << v.toMap().value(QStringLiteral("title")).toString();
    return out;
}

QString errorOf(const CalendarViewModel &vm)
{
    return vm.error();
}

QVariantMap cellOf(const QVariantList &cells, const QString &iso)
{
    for (const QVariant &v : cells) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("iso")).toString() == iso)
            return m;
    }
    return {};
}

int eventCountOn(const QVariantList &cells, const QString &iso)
{
    return cellOf(cells, iso).value(QStringLiteral("eventCount")).toInt();
}

int dateRowCount(const QString &dbPath)
{
    static int counter = 0;
    const QString conn = QStringLiteral("pose_calendar_check_%1").arg(++counter);
    int count = -1;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(dbPath);
        if (db.open()) {
            QSqlQuery q(db);
            if (q.exec(QStringLiteral("SELECT COUNT(*) FROM important_dates")) && q.next())
                count = q.value(0).toInt();
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    return count;
}

} // namespace

class CalendarTest : public QObject
{
    Q_OBJECT

private slots:
    void emptyStateHasNothing();
    void addOneOffAndNext();
    void countdownTodayTomorrow();
    void validationAndTrimming();
    void yearlyRecurrence();
    void pastOneOffStaysInListButNotOnHome();
    void deleteMovesNextAndMessages();
    void persistenceAcrossReopenAndCoexistsWithTasks();
    void corruptDatabaseIsHandledWithoutCrash();
    void monthGridAndCalendarLabels();
    void monthCellsMarkEventsOnMatchingDays();
    void monthlyRepeatSemantics();
    void weeklyRepeatSemantics();
    void legacyYearlyColumnMigrates();
    void editExistingMarkKeepsOthersAndValidates();
};

void CalendarTest::emptyStateHasNothing()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    CalendarViewModel vm(dir.filePath(QStringLiteral("pose.db")));
    vm.setTodayForTests(QDate(2026, 12, 18));
    QVERIFY(vm.events().isEmpty());
    QVERIFY(!vm.hasNext());
    QVERIFY(vm.nextTitle().isEmpty());
    QVERIFY(vm.nextDateText().isEmpty());
    QVERIFY(vm.nextCountdownText().isEmpty());
    QVERIFY2(vm.error().isEmpty(), qPrintable(vm.error()));
    QVERIFY(vm.notice().isEmpty());
}

void CalendarTest::addOneOffAndNext()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    CalendarViewModel vm(dir.filePath(QStringLiteral("pose.db")));
    vm.setTodayForTests(QDate(2026, 12, 20));

    // 今天是 12/20：12/22 冬至是 2 天后；12/25 考试 5 天后；2027-01-01 跨年显示年份。
    QVERIFY2(vm.addEvent(QStringLiteral("期末考试"), QStringLiteral("2026-12-25"), false),
             qPrintable(vm.error()));
    QVERIFY(vm.hasNext());
    QCOMPARE(vm.nextTitle(), QStringLiteral("期末考试"));
    QCOMPARE(vm.nextDateText(), QStringLiteral("12月25日"));
    QCOMPARE(vm.nextCountdownText(), QStringLiteral("还有 5 天"));
    QVERIFY(vm.error().isEmpty());
    QVERIFY(vm.notice().contains(QStringLiteral("期末考试")));

    QVERIFY2(vm.addEvent(QStringLiteral("冬至"), QStringLiteral("2026-12-22"), false),
             qPrintable(vm.error()));
    QCOMPARE(vm.events().size(), 2);
    QCOMPARE(titlesOf(vm), (QStringList{QStringLiteral("冬至"), QStringLiteral("期末考试")}));
    QCOMPARE(vm.nextTitle(), QStringLiteral("冬至"));
    QCOMPARE(vm.nextDateText(), QStringLiteral("12月22日"));
    QCOMPARE(vm.nextCountdownText(), QStringLiteral("还有 2 天"));
    const QVariantMap first = eventsOf(vm).at(0).toMap();
    QCOMPARE(first.value(QStringLiteral("weekdayText")).toString(), QStringLiteral("周二"));
    QCOMPARE(first.value(QStringLiteral("date")).toString(), QStringLiteral("2026-12-22"));
    QCOMPARE(first.value(QStringLiteral("daysUntil")).toInt(), 2);
    QVERIFY(first.value(QStringLiteral("isNext")).toBool());
    QVERIFY(!eventsOf(vm).at(1).toMap().value(QStringLiteral("isNext")).toBool());
    QVERIFY(!first.value(QStringLiteral("yearly")).toBool());

    QVERIFY2(vm.addEvent(QStringLiteral("元旦"), QStringLiteral("2027-01-01"), false),
             qPrintable(vm.error()));
    QCOMPARE(vm.events().size(), 3);
    QCOMPARE(titlesOf(vm).at(2), QStringLiteral("元旦"));
    const QVariantMap newYear = eventsOf(vm).at(2).toMap();
    QCOMPARE(newYear.value(QStringLiteral("dateText")).toString(), QStringLiteral("2027年1月1日"));
    QCOMPARE(newYear.value(QStringLiteral("daysUntil")).toInt(), 12);
    // 下一个仍是冬至
    QCOMPARE(vm.nextTitle(), QStringLiteral("冬至"));
}

void CalendarTest::countdownTodayTomorrow()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    CalendarViewModel vm(dir.filePath(QStringLiteral("pose.db")));
    vm.setTodayForTests(QDate(2026, 12, 18));

    QVERIFY2(vm.addEvent(QStringLiteral("今天的事"), QStringLiteral("2026-12-18"), false),
             qPrintable(vm.error()));
    QCOMPARE(vm.nextCountdownText(), QStringLiteral("今天"));
    QCOMPARE(eventsOf(vm).at(0).toMap().value(QStringLiteral("daysUntil")).toInt(), 0);

    QVERIFY2(vm.addEvent(QStringLiteral("明天的事"), QStringLiteral("2026-12-19"), false),
             qPrintable(vm.error()));
    // 今天仍排在明天前面
    QCOMPARE(titlesOf(vm), (QStringList{QStringLiteral("今天的事"), QStringLiteral("明天的事")}));
    QCOMPARE(vm.nextTitle(), QStringLiteral("今天的事"));
    QCOMPARE(eventsOf(vm).at(1).toMap().value(QStringLiteral("countdownText")).toString(),
             QStringLiteral("明天"));

    // 单独的库：只有明天时首页倒计时是「明天」
    QTemporaryDir dir2;
    QVERIFY(dir2.isValid());
    CalendarViewModel vm2(dir2.filePath(QStringLiteral("pose.db")));
    vm2.setTodayForTests(QDate(2026, 12, 18));
    QVERIFY2(vm2.addEvent(QStringLiteral("明天的事"), QStringLiteral("2026-12-19"), false),
             qPrintable(vm2.error()));
    QCOMPARE(vm2.nextCountdownText(), QStringLiteral("明天"));
    QCOMPARE(vm2.nextDateText(), QStringLiteral("12月19日"));
}

void CalendarTest::validationAndTrimming()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    CalendarViewModel vm(dir.filePath(QStringLiteral("pose.db")));
    vm.setTodayForTests(QDate(2026, 12, 18));

    QVERIFY(!vm.addEvent(QStringLiteral("   "), QStringLiteral("2026-12-22"), false));
    QVERIFY(vm.error().contains(QStringLiteral("什么日子")));
    QCOMPARE(vm.events().size(), 0);

    QVERIFY(!vm.addEvent(QString(61, QChar(0x5B57)), QStringLiteral("2026-12-22"), false));
    QVERIFY(vm.error().contains(QStringLiteral("60")));
    QCOMPARE(vm.events().size(), 0);

    for (const QString &bad : {QStringLiteral("2026-13-01"), QStringLiteral("2026-02-30"),
                               QStringLiteral("12-22"), QStringLiteral("2026-12-22x"),
                               QStringLiteral(""), QStringLiteral("2026-1-2")}) {
        QVERIFY(!vm.addEvent(QStringLiteral("坏日期"), bad, false));
        QVERIFY2(vm.error().contains(QStringLiteral("日期格式不对")), qPrintable(bad + " -> " + vm.error()));
    }
    QVERIFY(vm.addEvent(QStringLiteral("每年重复的旧生日"), QStringLiteral("2005-05-01"), true));
    QVERIFY(vm.error().isEmpty());
    QCOMPARE(vm.nextDateText(), QStringLiteral("2027年5月1日"));

    // 一次性日期已经过去：拒绝（v0.11 界面已取消「每年重复」，错误提示不再引导勾选）
    QVERIFY(!vm.addEvent(QStringLiteral("过去的事"), QStringLiteral("2026-12-17"), false));
    QVERIFY2(vm.error().contains(QStringLiteral("已经过去")), qPrintable(vm.error()));
    QVERIFY(vm.error().contains(QStringLiteral("不能标记")));
    QVERIFY(!vm.error().contains(QStringLiteral("每年重复")));

    // 名称去首尾空白；斜杠/点写法归一回 ISO
    QVERIFY2(vm.addEvent(QStringLiteral("  冬至  "), QStringLiteral("2026/12/22"), false),
             qPrintable(vm.error()));
    QVERIFY(vm.error().isEmpty());
    bool found = false;
    for (const QVariant &v : vm.events()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("title")).toString() == QStringLiteral("冬至")) {
            found = true;
            QCOMPARE(m.value(QStringLiteral("date")).toString(), QStringLiteral("2026-12-22"));
        }
    }
    QVERIFY(found);
    QVERIFY(vm.addEvent(QStringLiteral("点号日期"), QStringLiteral("2026.12.24"), false));
    QVERIFY(vm.error().isEmpty());
    QVERIFY(!vm.addEvent(QStringLiteral("太远的旧日期"), QStringLiteral("1999-01-01"), false));
    QVERIFY(vm.error().contains(QStringLiteral("已经过去")));

    vm.clearMessages();
    QVERIFY(vm.error().isEmpty());
    QVERIFY(vm.notice().isEmpty());
}

void CalendarTest::yearlyRecurrence()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    CalendarViewModel vm(dir.filePath(QStringLiteral("pose.db")));
    vm.setTodayForTests(QDate(2026, 12, 18));

    // 12/22 冬至（每年）：今年还没到 → 2026-12-22；过了 12/22 → 2027-12-22
    QVERIFY2(vm.addEvent(QStringLiteral("冬至"), QStringLiteral("2026-12-22"), true),
             qPrintable(vm.error()));
    QCOMPARE(vm.nextTitle(), QStringLiteral("冬至"));
    QCOMPARE(vm.nextDateText(), QStringLiteral("12月22日"));
    QCOMPARE(vm.nextCountdownText(), QStringLiteral("还有 4 天"));
    QVERIFY(eventsOf(vm).at(0).toMap().value(QStringLiteral("yearly")).toBool());

    // 生日 05-01（每年）：今年已过 → 2027-05-01（跨年显示年份）
    QVERIFY2(vm.addEvent(QStringLiteral("生日"), QStringLiteral("2005-05-01"), true),
             qPrintable(vm.error()));
    QCOMPARE(titlesOf(vm), (QStringList{QStringLiteral("冬至"), QStringLiteral("生日")}));

    vm.setTodayForTests(QDate(2026, 12, 22));
    QCOMPARE(vm.nextTitle(), QStringLiteral("冬至"));
    QCOMPARE(vm.nextCountdownText(), QStringLiteral("今天"));

    vm.setTodayForTests(QDate(2026, 12, 23));
    // 冬至已过 → 2027-12-22；生日 2027-05-01 更早，成为下一个
    QCOMPARE(vm.nextTitle(), QStringLiteral("生日"));
    QCOMPARE(vm.nextDateText(), QStringLiteral("2027年5月1日"));
    for (const QVariant &v : vm.events()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("title")).toString() == QStringLiteral("冬至"))
            QCOMPARE(m.value(QStringLiteral("date")).toString(), QStringLiteral("2027-12-22"));
    }

    // 录入年份在未来的每年重复节点：不能提前到今年（从 max(今年, 录入年) 起算）
    QTemporaryDir dir2;
    QVERIFY(dir2.isValid());
    CalendarViewModel vm2(dir2.filePath(QStringLiteral("pose.db")));
    vm2.setTodayForTests(QDate(2026, 12, 18));
    QVERIFY2(vm2.addEvent(QStringLiteral("未来年重复"), QStringLiteral("2027-12-22"), true),
             qPrintable(vm2.error()));
    QCOMPARE(vm2.nextDateText(), QStringLiteral("2027年12月22日"));

    // 2 月 29 日每年重复：跳到下一个有 2/29 的年份
    QTemporaryDir dir3;
    QVERIFY(dir3.isValid());
    CalendarViewModel vm3(dir3.filePath(QStringLiteral("pose.db")));
    vm3.setTodayForTests(QDate(2026, 3, 1));
    QVERIFY2(vm3.addEvent(QStringLiteral("闰日"), QStringLiteral("2024-02-29"), true),
             qPrintable(vm3.error()));
    QCOMPARE(vm3.nextDateText(), QStringLiteral("2028年2月29日"));
    QCOMPARE(vm3.nextCountdownText().isEmpty(), false);
}

void CalendarTest::pastOneOffStaysInListButNotOnHome()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    CalendarViewModel vm(dir.filePath(QStringLiteral("pose.db")));
    vm.setTodayForTests(QDate(2026, 12, 18));

    QVERIFY2(vm.addEvent(QStringLiteral("当天"), QStringLiteral("2026-12-18"), false),
             qPrintable(vm.error()));
    QVERIFY2(vm.addEvent(QStringLiteral("未来"), QStringLiteral("2026-12-25"), false),
             qPrintable(vm.error()));
    QCOMPARE(titlesOf(vm), (QStringList{QStringLiteral("当天"), QStringLiteral("未来")}));
    QCOMPARE(vm.nextTitle(), QStringLiteral("当天"));

    // 到了 12/19：12/18 的一次性节点变成已过；仍留在日历列表，但首页下一个是 12/25
    vm.setTodayForTests(QDate(2026, 12, 19));
    QCOMPARE(vm.events().size(), 2);
    QCOMPARE(titlesOf(vm), (QStringList{QStringLiteral("未来"), QStringLiteral("当天")}));
    QCOMPARE(vm.nextTitle(), QStringLiteral("未来"));
    const QVariantMap past = eventsOf(vm).at(1).toMap();
    QVERIFY(!past.value(QStringLiteral("upcoming")).toBool());
    QCOMPARE(past.value(QStringLiteral("countdownText")).toString(), QStringLiteral("已过"));
    QVERIFY(past.value(QStringLiteral("daysUntil")).toInt() < 0);

    // 到了 12/26：全部已过 → 首页没有任何「下一个」（hasNext=false），列表仍在
    vm.setTodayForTests(QDate(2026, 12, 26));
    QVERIFY(!vm.hasNext());
    QVERIFY(vm.nextTitle().isEmpty());
    QVERIFY(vm.nextDateText().isEmpty());
    QVERIFY(vm.nextCountdownText().isEmpty());
    QCOMPARE(titlesOf(vm), (QStringList{QStringLiteral("未来"), QStringLiteral("当天")}));
    for (const QVariant &v : vm.events()) {
        QVERIFY(!v.toMap().value(QStringLiteral("upcoming")).toBool());
        QCOMPARE(v.toMap().value(QStringLiteral("countdownText")).toString(), QStringLiteral("已过"));
        QVERIFY(!v.toMap().value(QStringLiteral("isNext")).toBool());
    }
}

void CalendarTest::deleteMovesNextAndMessages()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    CalendarViewModel vm(dir.filePath(QStringLiteral("pose.db")));
    vm.setTodayForTests(QDate(2026, 12, 18));

    QVERIFY(vm.addEvent(QStringLiteral("A"), QStringLiteral("2026-12-22"), false));
    QVERIFY(vm.addEvent(QStringLiteral("B"), QStringLiteral("2026-12-25"), false));
    QVERIFY(vm.addEvent(QStringLiteral("C"), QStringLiteral("2026-12-30"), false));
    const int idA = eventsOf(vm).at(0).toMap().value(QStringLiteral("id")).toInt();
    const int idB = eventsOf(vm).at(1).toMap().value(QStringLiteral("id")).toInt();
    const int idC = eventsOf(vm).at(2).toMap().value(QStringLiteral("id")).toInt();
    QCOMPARE(vm.nextTitle(), QStringLiteral("A"));

    QVERIFY(vm.removeEvent(idA));
    QVERIFY(vm.error().isEmpty());
    QVERIFY(!vm.notice().isEmpty());
    QCOMPARE(titlesOf(vm), (QStringList{QStringLiteral("B"), QStringLiteral("C")}));
    QCOMPARE(vm.nextTitle(), QStringLiteral("B"));
    QVERIFY(eventsOf(vm).at(0).toMap().value(QStringLiteral("isNext")).toBool());

    QVERIFY(!vm.removeEvent(999999));
    QVERIFY(vm.error().contains(QStringLiteral("不存在")));
    QCOMPARE(vm.nextTitle(), QStringLiteral("B"));

    vm.clearMessages();
    QVERIFY(vm.error().isEmpty());
    QVERIFY(vm.notice().isEmpty());

    QVERIFY(vm.removeEvent(idB));
    QCOMPARE(vm.nextTitle(), QStringLiteral("C"));
    QVERIFY(vm.removeEvent(idC));
    QVERIFY(vm.events().isEmpty());
    QVERIFY(!vm.hasNext());
    QVERIFY(vm.nextTitle().isEmpty());
    QVERIFY(vm.nextCountdownText().isEmpty());
}

void CalendarTest::persistenceAcrossReopenAndCoexistsWithTasks()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));

    // 同一 pose.db 上先有一个正在使用的任务（由 TodayStore 写入）
    TodayStore tasks(dbPath);
    tasks.setTodayForTests(QDate(2026, 12, 18));
    QString error;
    QVERIFY2(tasks.open(&error), qPrintable(error));
    const qint64 taskId = tasks.addTask(QStringLiteral("原有任务"), &error);
    QVERIFY(taskId > 0);
    QCOMPARE(tasks.tasksForUnit(&error).size(), 1);

    {
        CalendarViewModel vm(dbPath);
        vm.setTodayForTests(QDate(2026, 12, 18));
        QVERIFY2(vm.addEvent(QStringLiteral("冬至"), QStringLiteral("2026-12-22"), true),
                 qPrintable(vm.error()));
        QVERIFY2(vm.addEvent(QStringLiteral("考试"), QStringLiteral("2026-12-25"), false),
                 qPrintable(vm.error()));
        QVERIFY2(vm.addEvent(QStringLiteral("元旦"), QStringLiteral("2027-01-01"), false),
                 qPrintable(vm.error()));
        // 加完后任务表不受影响
        QCOMPARE(tasks.tasksForUnit(&error).size(), 1);
        QCOMPARE(tasks.tasksForUnit(&error).at(0).title, QStringLiteral("原有任务"));
    }

    // 重新打开：日期还在、排序/首页下一个不变；重要节点表 3 条
    {
        CalendarViewModel vm2(dbPath);
        vm2.setTodayForTests(QDate(2026, 12, 18));
        QCOMPARE(vm2.events().size(), 3);
        QCOMPARE(titlesOf(vm2),
                 (QStringList{QStringLiteral("冬至"), QStringLiteral("考试"), QStringLiteral("元旦")}));
        QCOMPARE(vm2.nextTitle(), QStringLiteral("冬至"));
        QCOMPARE(vm2.nextCountdownText(), QStringLiteral("还有 4 天"));
        QVERIFY(vm2.error().isEmpty());
    }
    QCOMPARE(dateRowCount(dbPath), 3);

    // 通过第二个连接再读：yearly 落盘为 1/0，date 为 ISO 文本
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("pose_calendar_verify"));
        db.setDatabaseName(dbPath);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec(QStringLiteral("SELECT title, date, yearly FROM important_dates ORDER BY date, id")));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QStringLiteral("冬至"));
        QCOMPARE(q.value(1).toString(), QStringLiteral("2026-12-22"));
        QCOMPARE(q.value(2).toInt(), 1);
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QStringLiteral("考试"));
        QCOMPARE(q.value(2).toInt(), 0);
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("pose_calendar_verify"));

    // 任务仍在；重新打开任务存储也看得到
    QCOMPARE(tasks.tasksForUnit(&error).size(), 1);
    tasks.close();
    TodayStore tasks2(dbPath);
    tasks2.setTodayForTests(QDate(2026, 12, 18));
    QVERIFY2(tasks2.open(&error), qPrintable(error));
    QCOMPARE(tasks2.tasksForUnit(&error).size(), 1);
    QCOMPARE(tasks2.tasksForUnit(&error).at(0).title, QStringLiteral("原有任务"));
}

void CalendarTest::corruptDatabaseIsHandledWithoutCrash()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    {
        QFile f(dbPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QByteArray garbage;
        for (int i = 0; i < 4096; ++i)
            garbage.append(static_cast<char>((i * 37) % 251));
        f.write(garbage);
    }
    CalendarViewModel vm(dbPath);
    vm.setTodayForTests(QDate(2026, 12, 18));
    QVERIFY(vm.events().isEmpty());
    QVERIFY(!vm.hasNext());
    QVERIFY(!vm.error().isEmpty());
    QVERIFY(!vm.addEvent(QStringLiteral("冬至"), QStringLiteral("2026-12-22"), false));
    QVERIFY(!vm.error().isEmpty());
    QVERIFY(!vm.removeEvent(1));
    // 没有崩溃，坏文件也没被写大
    QCOMPARE(QFileInfo(dbPath).size(), qint64(4096));
}

void CalendarTest::monthGridAndCalendarLabels()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    CalendarViewModel vm(dir.filePath(QStringLiteral("pose.db")));
    vm.setTodayForTests(QDate(2026, 12, 18));

    // 2026 年 12 月：周一开头；1 日是周二，所以第一格是 11/30（周一），最后一格是 2027-01-10（周日）。
    const QVariantList cells = vm.monthCells(2026, 12);
    QCOMPARE(cells.size(), 42);
    QCOMPARE(cells.first().toMap().value(QStringLiteral("iso")).toString(), QStringLiteral("2026-11-30"));
    QCOMPARE(cells.last().toMap().value(QStringLiteral("iso")).toString(), QStringLiteral("2027-01-10"));
    int inMonth = 0;
    int todayCount = 0;
    for (const QVariant &v : cells) {
        const QVariantMap c = v.toMap();
        if (c.value(QStringLiteral("inMonth")).toBool())
            ++inMonth;
        if (c.value(QStringLiteral("isToday")).toBool()) {
            ++todayCount;
            QCOMPARE(c.value(QStringLiteral("iso")).toString(), QStringLiteral("2026-12-18"));
        }
    }
    QCOMPARE(inMonth, 31);
    QCOMPARE(todayCount, 1);

    // 小字：节日/节气优先，其次农历初一显示月名（冬月/腊月/闰六月），其余显示农历日。
    struct LabelCheck { const char *iso; const char *label; const char *kind; };
    const LabelCheck checks[] = {
        {"2026-11-30", "廿二", "lunar"},
        {"2026-12-07", "大雪", "term"},
        {"2026-12-08", "三十", "lunar"},
        {"2026-12-09", "冬月", "lunar"},
        {"2026-12-13", "初五", "lunar"},
        {"2026-12-18", "初十", "lunar"},
        {"2026-12-22", "冬至", "term"},
        {"2026-12-24", "平安夜", "festival"},
        {"2026-12-25", "圣诞节", "festival"},
        {"2027-01-01", "元旦", "festival"},
        {"2027-01-05", "小寒", "term"},
        {"2027-01-10", "初三", "lunar"},
    };
    for (const LabelCheck &c : checks) {
        const QVariantMap cell = cellOf(cells, QString::fromUtf8(c.iso));
        QVERIFY2(!cell.isEmpty(), c.iso);
        QCOMPARE(cell.value(QStringLiteral("label")).toString(), QString::fromUtf8(c.label));
        QCOMPARE(cell.value(QStringLiteral("labelKind")).toString(), QString::fromUtf8(c.kind));
    }
    // 跨年灰色日期：不在本月但保留自己的真实农历小字
    QVERIFY(!cellOf(cells, QStringLiteral("2027-01-01")).value(QStringLiteral("inMonth")).toBool());
    QVERIFY(cellOf(cells, QStringLiteral("2026-12-18")).value(QStringLiteral("inMonth")).toBool());

    // 选中日期面板信息：公历日期/周几/农历/节气/节日/detail
    QVariantMap info = vm.dayInfo(2026, 12, 22);
    QCOMPARE(info.value(QStringLiteral("dateText")).toString(), QStringLiteral("12月22日"));
    QCOMPARE(info.value(QStringLiteral("weekdayText")).toString(), QStringLiteral("周二"));
    QCOMPARE(info.value(QStringLiteral("solarTerm")).toString(), QStringLiteral("冬至"));
    QCOMPARE(info.value(QStringLiteral("lunarText")).toString(), QStringLiteral("农历冬月十四"));
    QCOMPARE(info.value(QStringLiteral("label")).toString(), QStringLiteral("冬至"));
    QCOMPARE(info.value(QStringLiteral("detail")).toString(), QStringLiteral("冬至 · 农历冬月十四"));
    QVERIFY(!info.value(QStringLiteral("isToday")).toBool());
    QVERIFY(!info.value(QStringLiteral("isPast")).toBool());

    info = vm.dayInfo(2026, 12, 18);
    QCOMPARE(info.value(QStringLiteral("detail")).toString(), QStringLiteral("农历冬月初十"));
    QCOMPARE(info.value(QStringLiteral("label")).toString(), QStringLiteral("初十"));
    QVERIFY(info.value(QStringLiteral("isToday")).toBool());
    QVERIFY(!info.value(QStringLiteral("isPast")).toBool());

    info = vm.dayInfo(2026, 12, 25);
    QCOMPARE(info.value(QStringLiteral("festival")).toString(), QStringLiteral("圣诞节"));
    QCOMPARE(info.value(QStringLiteral("detail")).toString(),
             QStringLiteral("圣诞节 · 农历冬月十七"));
    QVERIFY(info.value(QStringLiteral("isPast")).toBool() == false);

    info = vm.dayInfo(2026, 12, 9);
    QCOMPARE(info.value(QStringLiteral("label")).toString(), QStringLiteral("冬月"));
    QCOMPARE(info.value(QStringLiteral("lunarText")).toString(), QStringLiteral("农历冬月初一"));
    QCOMPARE(info.value(QStringLiteral("detail")).toString(), QStringLiteral("农历冬月初一"));

    info = vm.dayInfo(2026, 12, 8);
    QCOMPARE(info.value(QStringLiteral("label")).toString(), QStringLiteral("三十"));
    QCOMPARE(info.value(QStringLiteral("lunarText")).toString(), QStringLiteral("农历十月三十"));

    info = vm.dayInfo(2027, 1, 1);
    QCOMPARE(info.value(QStringLiteral("festival")).toString(), QStringLiteral("元旦"));
    QCOMPARE(info.value(QStringLiteral("lunarText")).toString(), QStringLiteral("农历冬月廿四"));
    QCOMPARE(info.value(QStringLiteral("detail")).toString(),
             QStringLiteral("元旦 · 农历冬月廿四"));
    QCOMPARE(info.value(QStringLiteral("weekdayText")).toString(), QStringLiteral("周五"));

    // 另一月：2027-01 也是 1 日周五 → 第一格 2026-12-28（周一）；1/1 元旦、1/5 小寒
    const QVariantList jan = vm.monthCells(2027, 1);
    QCOMPARE(jan.size(), 42);
    QCOMPARE(jan.first().toMap().value(QStringLiteral("iso")).toString(), QStringLiteral("2026-12-28"));
    QCOMPARE(jan.last().toMap().value(QStringLiteral("iso")).toString(), QStringLiteral("2027-02-07"));
    QCOMPARE(cellOf(jan, QStringLiteral("2027-01-01")).value(QStringLiteral("label")).toString(),
             QStringLiteral("元旦"));
    QCOMPARE(cellOf(jan, QStringLiteral("2027-01-05")).value(QStringLiteral("label")).toString(),
             QStringLiteral("小寒"));
    QCOMPARE(cellOf(jan, QStringLiteral("2027-01-01")).value(QStringLiteral("inMonth")).toBool(), true);
    QCOMPARE(cellOf(jan, QStringLiteral("2026-12-28")).value(QStringLiteral("inMonth")).toBool(), false);

    // 节气/节气附近的日期：2026 雨水实际在 2/18 23:44（公式法会错算成 2/19）→ 必须显示 2/18。
    const QVariantList feb = vm.monthCells(2026, 2);
    QCOMPARE(cellOf(feb, QStringLiteral("2026-02-18")).value(QStringLiteral("label")).toString(),
             QStringLiteral("雨水"));
    QCOMPARE(cellOf(feb, QStringLiteral("2026-02-17")).value(QStringLiteral("label")).toString(),
             QStringLiteral("春节"));
    QCOMPARE(cellOf(feb, QStringLiteral("2026-02-16")).value(QStringLiteral("label")).toString(),
             QStringLiteral("除夕"));

    // 农历闰月、春节/元宵/端午/中秋/重阳/除夕：闰六月显示“闰六月”，初一显示月名。
    info = vm.dayInfo(2025, 7, 25);
    QCOMPARE(info.value(QStringLiteral("lunarText")).toString(), QStringLiteral("农历闰六月初一"));
    QCOMPARE(info.value(QStringLiteral("label")).toString(), QStringLiteral("闰六月"));
    // 2025-08-23 是七月初一但恰逢处暑（节气优先于月名）；八月初一 9/22 没有节气/节日才显示“八月”。
    QCOMPARE(vm.dayInfo(2025, 8, 23).value(QStringLiteral("lunarText")).toString(),
             QStringLiteral("农历七月初一"));
    QCOMPARE(vm.dayInfo(2025, 8, 23).value(QStringLiteral("label")).toString(), QStringLiteral("处暑"));
    QCOMPARE(vm.dayInfo(2025, 9, 22).value(QStringLiteral("label")).toString(), QStringLiteral("八月"));
    QCOMPARE(vm.dayInfo(2027, 1, 8).value(QStringLiteral("label")).toString(), QStringLiteral("腊月"));
    QCOMPARE(vm.dayInfo(2024, 2, 9).value(QStringLiteral("label")).toString(), QStringLiteral("除夕"));
    QCOMPARE(vm.dayInfo(2024, 2, 10).value(QStringLiteral("label")).toString(), QStringLiteral("春节"));
    QCOMPARE(vm.dayInfo(2025, 1, 29).value(QStringLiteral("label")).toString(), QStringLiteral("春节"));
    QCOMPARE(vm.dayInfo(2025, 10, 6).value(QStringLiteral("label")).toString(), QStringLiteral("中秋节"));
    QCOMPARE(vm.dayInfo(2025, 10, 29).value(QStringLiteral("label")).toString(), QStringLiteral("重阳节"));
    QCOMPARE(vm.dayInfo(2026, 6, 19).value(QStringLiteral("label")).toString(), QStringLiteral("端午节"));
    QCOMPARE(vm.dayInfo(2026, 3, 3).value(QStringLiteral("label")).toString(), QStringLiteral("元宵节"));
    QCOMPARE(vm.dayInfo(2026, 10, 18).value(QStringLiteral("label")).toString(), QStringLiteral("重阳节"));

    // 超出数据范围（2041+）不崩：农历为空，但公历节日仍在
    info = vm.dayInfo(2045, 12, 25);
    QCOMPARE(info.value(QStringLiteral("festival")).toString(), QStringLiteral("圣诞节"));
    QVERIFY(info.value(QStringLiteral("lunarText")).toString().isEmpty());
    // 非法日期返回空 map
    QVERIFY(vm.dayInfo(2026, 2, 30).isEmpty());
    QVERIFY(vm.monthCells(2026, 13).isEmpty());
}

void CalendarTest::monthCellsMarkEventsOnMatchingDays()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    CalendarViewModel vm(dir.filePath(QStringLiteral("pose.db")));
    vm.setTodayForTests(QDate(2026, 12, 18));

    QVERIFY2(vm.addEvent(QStringLiteral("今天的事"), QStringLiteral("2026-12-18"), false),
             qPrintable(vm.error()));
    QVERIFY2(vm.addEvent(QStringLiteral("冬至"), QStringLiteral("2026-12-22"), true),
             qPrintable(vm.error()));
    QVERIFY2(vm.addEvent(QStringLiteral("期末考试"), QStringLiteral("2026-12-25"), false),
             qPrintable(vm.error()));
    QVERIFY2(vm.addEvent(QStringLiteral("买礼物"), QStringLiteral("2026-12-25"), false),
             qPrintable(vm.error()));
    QVERIFY2(vm.addEvent(QStringLiteral("生日"), QStringLiteral("2005-05-01"), true),
             qPrintable(vm.error()));
    QVERIFY(vm.notice().contains(QStringLiteral("生日")));
    QVERIFY(vm.error().isEmpty());

    // 月视图圆点：当天有几个标记就 eventCount=几；没有标记的日期为 0
    const QVariantList dec = vm.monthCells(2026, 12);
    QCOMPARE(eventCountOn(dec, QStringLiteral("2026-12-18")), 1); // 今天的事
    QCOMPARE(eventCountOn(dec, QStringLiteral("2026-12-22")), 1); // 冬至
    QCOMPARE(eventCountOn(dec, QStringLiteral("2026-12-25")), 2); // 期末考试 + 买礼物
    QCOMPARE(eventCountOn(dec, QStringLiteral("2026-12-21")), 0);
    QCOMPARE(eventCountOn(dec, QStringLiteral("2026-12-24")), 0);
    QCOMPARE(eventCountOn(dec, QStringLiteral("2027-01-01")), 0);
    QCOMPARE(eventCountOn(vm.monthCells(2026, 5), QStringLiteral("2026-05-01")), 1); // 生日（每年）

    // 某一天的标记（按 id 升序）：12/25 两个
    QVariantList on25 = vm.eventsOn(2026, 12, 25);
    QCOMPARE(on25.size(), 2);
    QCOMPARE(on25.at(0).toMap().value(QStringLiteral("title")).toString(), QStringLiteral("期末考试"));
    QCOMPARE(on25.at(1).toMap().value(QStringLiteral("title")).toString(), QStringLiteral("买礼物"));
    QVERIFY(!on25.at(0).toMap().value(QStringLiteral("yearly")).toBool());
    QCOMPARE(on25.at(0).toMap().value(QStringLiteral("countdownText")).toString(),
             QStringLiteral("还有 7 天"));
    QCOMPARE(on25.at(0).toMap().value(QStringLiteral("weekdayText")).toString(), QStringLiteral("周五"));

    // 每年重复：以后每一年的同月同日都算；早于录入年份的不算
    QVariantList on22 = vm.eventsOn(2026, 12, 22);
    QCOMPARE(on22.size(), 1);
    QCOMPARE(on22.at(0).toMap().value(QStringLiteral("title")).toString(), QStringLiteral("冬至"));
    QVERIFY(on22.at(0).toMap().value(QStringLiteral("yearly")).toBool());
    QCOMPARE(on22.at(0).toMap().value(QStringLiteral("countdownText")).toString(),
             QStringLiteral("还有 4 天"));
    const QVariantList nextYear = vm.eventsOn(2027, 12, 22);
    QCOMPARE(nextYear.size(), 1);
    QCOMPARE(nextYear.at(0).toMap().value(QStringLiteral("date")).toString(), QStringLiteral("2027-12-22"));
    QCOMPARE(nextYear.at(0).toMap().value(QStringLiteral("countdownText")).toString(),
             QStringLiteral("还有 369 天"));
    QCOMPARE(eventCountOn(vm.monthCells(2027, 12), QStringLiteral("2027-12-22")), 1);
    // 生日 2005-05-01：2026-05-01 已过（今天 12/18）→ 仍出现在那天的列表，倒计时“已过”；2004 年不算
    const QVariantList birthday2026 = vm.eventsOn(2026, 5, 1);
    QCOMPARE(birthday2026.size(), 1);
    QCOMPARE(birthday2026.at(0).toMap().value(QStringLiteral("title")).toString(), QStringLiteral("生日"));
    QVERIFY(birthday2026.at(0).toMap().value(QStringLiteral("yearly")).toBool());
    QVERIFY(!birthday2026.at(0).toMap().value(QStringLiteral("upcoming")).toBool());
    QCOMPARE(birthday2026.at(0).toMap().value(QStringLiteral("countdownText")).toString(),
             QStringLiteral("已过"));
    QVERIFY(vm.eventsOn(2004, 5, 1).isEmpty());
    QVERIFY(!vm.eventsOn(2025, 5, 1).isEmpty());

    // 一次性节点过了之后，那天的圆点与列表仍在（标“已过”），但不进首页 hasNext
    vm.setTodayForTests(QDate(2026, 12, 19));
    QCOMPARE(eventCountOn(vm.monthCells(2026, 12), QStringLiteral("2026-12-18")), 1);
    const QVariantList todayPast = vm.eventsOn(2026, 12, 18);
    QCOMPARE(todayPast.size(), 1);
    QCOMPARE(todayPast.at(0).toMap().value(QStringLiteral("countdownText")).toString(),
             QStringLiteral("已过"));
    QCOMPARE(vm.nextTitle(), QStringLiteral("冬至"));

    // 删除其中一个标记：圆点数量与列表同步减少
    const int giftId = on25.at(1).toMap().value(QStringLiteral("id")).toInt();
    QVERIFY(vm.removeEvent(giftId));
    QCOMPARE(vm.eventsOn(2026, 12, 25).size(), 1);
    QCOMPARE(eventCountOn(vm.monthCells(2026, 12), QStringLiteral("2026-12-25")), 1);
    QVERIFY(vm.notice().contains(QStringLiteral("已删除")));
    QVERIFY(vm.notice().contains(QStringLiteral("礼物")));

    // 新标记落在选中的任意日期：addEvent(iso) 后 eventsOn 立刻出现，倒计时/圆点正确
    vm.setTodayForTests(QDate(2026, 12, 18));
    QVERIFY2(vm.addEvent(QStringLiteral("跨年夜"), QStringLiteral("2026-12-31"), false),
             qPrintable(vm.error()));
    const QVariantList dec31 = vm.eventsOn(2026, 12, 31);
    QCOMPARE(dec31.size(), 1);
    QCOMPARE(dec31.at(0).toMap().value(QStringLiteral("title")).toString(), QStringLiteral("跨年夜"));
    QCOMPARE(dec31.at(0).toMap().value(QStringLiteral("countdownText")).toString(),
             QStringLiteral("还有 13 天"));
    QCOMPARE(eventCountOn(vm.monthCells(2026, 12), QStringLiteral("2026-12-31")), 1);
    QVERIFY(vm.notice().contains(QStringLiteral("已标记")));
    QVERIFY(vm.notice().contains(QStringLiteral("跨年夜")));

    // eventsOn 非法日期返回空
    QVERIFY(vm.eventsOn(2026, 2, 30).isEmpty());
    QVERIFY(vm.eventsOn(2026, 13, 1).isEmpty());
}

void CalendarTest::monthlyRepeatSemantics()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    CalendarViewModel vm(dir.filePath(QStringLiteral("pose.db")));
    vm.setTodayForTests(QDate(2026, 12, 19));

    // 每月重复（25 号）：这个月还没到 → 2026-12-25；之后每个月 25 号都算
    QVERIFY2(vm.addEvent(QStringLiteral("还信用卡"), QStringLiteral("2026-12-25"),
                         CalendarViewModel::Monthly),
             qPrintable(vm.error()));
    QVERIFY(vm.error().isEmpty());
    QCOMPARE(vm.nextTitle(), QStringLiteral("还信用卡"));
    QCOMPARE(vm.nextDateText(), QStringLiteral("12月25日"));
    QCOMPARE(vm.nextCountdownText(), QStringLiteral("还有 6 天"));
    QVERIFY(vm.notice().contains(QStringLiteral("还信用卡")));
    QVariantMap on25 = vm.eventsOn(2026, 12, 25).at(0).toMap();
    QCOMPARE(on25.value(QStringLiteral("repeatKind")).toInt(), 2);
    QCOMPARE(on25.value(QStringLiteral("repeatText")).toString(), QStringLiteral("每月"));
    QVERIFY(!on25.value(QStringLiteral("yearly")).toBool());
    QCOMPARE(on25.value(QStringLiteral("countdownText")).toString(), QStringLiteral("还有 6 天"));

    const QVariantList nextMonth = vm.eventsOn(2027, 1, 25);
    QCOMPARE(nextMonth.size(), 1);
    QCOMPARE(nextMonth.at(0).toMap().value(QStringLiteral("date")).toString(),
             QStringLiteral("2027-01-25"));
    QCOMPARE(nextMonth.at(0).toMap().value(QStringLiteral("dateText")).toString(),
             QStringLiteral("2027年1月25日"));
    QCOMPARE(nextMonth.at(0).toMap().value(QStringLiteral("weekdayText")).toString(),
             QStringLiteral("周一"));
    QCOMPARE(nextMonth.at(0).toMap().value(QStringLiteral("countdownText")).toString(),
             QStringLiteral("还有 37 天"));
    QCOMPARE(eventCountOn(vm.monthCells(2027, 1), QStringLiteral("2027-01-25")), 1);
    QCOMPARE(eventCountOn(vm.monthCells(2027, 2), QStringLiteral("2027-02-25")), 1);
    QVERIFY(vm.eventsOn(2026, 11, 25).isEmpty()); // 早于起始日期不算
    QVERIFY(vm.eventsOn(2026, 12, 24).isEmpty());
    QVERIFY(vm.eventsOn(2027, 1, 26).isEmpty());

    // 每月 31 号：跳过没有 31 号的月份（2 月没有；4/6/9/11 也没有）
    QVERIFY2(vm.addEvent(QStringLiteral("月底总结"), QStringLiteral("2026-12-31"),
                         CalendarViewModel::Monthly),
             qPrintable(vm.error()));
    QCOMPARE(vm.nextTitle(), QStringLiteral("还信用卡")); // 12/25 比 12/31 早
    vm.setTodayForTests(QDate(2026, 12, 26)); // 12/25 过了 → 下一个是 12/31
    QCOMPARE(vm.nextTitle(), QStringLiteral("月底总结"));
    QCOMPARE(vm.nextDateText(), QStringLiteral("12月31日"));
    QCOMPARE(vm.nextCountdownText(), QStringLiteral("还有 5 天"));
    QCOMPARE(eventCountOn(vm.monthCells(2027, 1), QStringLiteral("2027-01-31")), 1);
    // 2027 年 2 月没有 31 号：2/28 不是标记；3/31 才是下一次
    QVERIFY(vm.eventsOn(2027, 2, 28).isEmpty());
    QCOMPARE(eventCountOn(vm.monthCells(2027, 2), QStringLiteral("2027-02-28")), 0);
    QCOMPARE(vm.eventsOn(2027, 3, 31).size(), 1);
    QCOMPARE(eventCountOn(vm.monthCells(2027, 3), QStringLiteral("2027-03-31")), 1);
    QVERIFY(vm.eventsOn(2027, 4, 30).isEmpty()); // 4 月没有 31 号
    QCOMPARE(vm.eventsOn(2027, 5, 31).size(), 1);

    // 到了 2027-02-01：25 号 → 2027-02-25（24 天后）；31 号 → 2027-03-31
    vm.setTodayForTests(QDate(2027, 2, 1));
    QCOMPARE(vm.nextTitle(), QStringLiteral("还信用卡"));
    QCOMPARE(vm.nextDateText(), QStringLiteral("2月25日")); // 今天已是 2027 → 同年不显示年份
    QCOMPARE(vm.nextCountdownText(), QStringLiteral("还有 24 天"));
    QCOMPARE(vm.eventsOn(2026, 12, 25).at(0).toMap().value(QStringLiteral("countdownText")).toString(),
             QStringLiteral("已过"));

    // 非法重复方式（只接受 0..3）
    const int before = vm.events().size();
    QVERIFY(!vm.addEvent(QStringLiteral("坏重复"), QStringLiteral("2026-12-25"), 4));
    QVERIFY(vm.error().contains(QStringLiteral("重复方式无效")));
    QVERIFY(!vm.addEvent(QStringLiteral("坏重复"), QStringLiteral("2026-12-25"), -1));
    QVERIFY(vm.error().contains(QStringLiteral("重复方式无效")));
    QCOMPARE(vm.events().size(), before);

    // 重复节点允许从过去的起始日期开始（下一次自动落到今天之后）；不重复仍拒绝过去日期
    QVERIFY2(vm.addEvent(QStringLiteral("旧账单"), QStringLiteral("2025-01-15"),
                         CalendarViewModel::Monthly),
             qPrintable(vm.error()));
    QCOMPARE(vm.nextTitle(), QStringLiteral("旧账单"));
    QCOMPARE(vm.nextDateText(), QStringLiteral("2月15日"));
    QVERIFY(vm.eventsOn(2026, 1, 15).size() == 1); // 过去的那次也能在日历里看到（已过）
    QCOMPARE(vm.eventsOn(2026, 1, 15).at(0).toMap().value(QStringLiteral("countdownText")).toString(),
             QStringLiteral("已过"));
    QVERIFY(!vm.addEvent(QStringLiteral("过去一次"), QStringLiteral("2027-01-01"), 0));
    QVERIFY(vm.error().contains(QStringLiteral("不能标记")));
}

void CalendarTest::weeklyRepeatSemantics()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    CalendarViewModel vm(dir.filePath(QStringLiteral("pose.db")));
    vm.setTodayForTests(QDate(2026, 12, 19)); // 周六

    // 今天开始每周：下一次就是今天；之后每 7 天
    QVERIFY2(vm.addEvent(QStringLiteral("周会"), QStringLiteral("2026-12-19"),
                         CalendarViewModel::Weekly),
             qPrintable(vm.error()));
    QCOMPARE(vm.nextTitle(), QStringLiteral("周会"));
    QCOMPARE(vm.nextDateText(), QStringLiteral("12月19日"));
    QCOMPARE(vm.nextCountdownText(), QStringLiteral("今天"));
    QVariantMap today = vm.eventsOn(2026, 12, 19).at(0).toMap();
    QCOMPARE(today.value(QStringLiteral("repeatKind")).toInt(), 3);
    QCOMPARE(today.value(QStringLiteral("repeatText")).toString(), QStringLiteral("每周"));
    QVERIFY(!today.value(QStringLiteral("yearly")).toBool());
    QCOMPARE(today.value(QStringLiteral("weekdayText")).toString(), QStringLiteral("周六"));

    // 从过去的 12/15（周二）开始每周：下一次 12/22（周二），不是 12/15
    QVERIFY2(vm.addEvent(QStringLiteral("健身"), QStringLiteral("2026-12-15"),
                         CalendarViewModel::Weekly),
             qPrintable(vm.error()));
    QCOMPARE(vm.nextTitle(), QStringLiteral("周会")); // 12/19 今天仍最早
    vm.setTodayForTests(QDate(2026, 12, 20)); // 周会 → 12/26（还有 6 天）；健身 → 12/22（还有 2 天）
    QCOMPARE(vm.nextTitle(), QStringLiteral("健身"));
    QCOMPARE(vm.nextDateText(), QStringLiteral("12月22日"));
    QCOMPARE(vm.nextCountdownText(), QStringLiteral("还有 2 天"));
    const QVariantList futureFitness = vm.eventsOn(2026, 12, 22);
    QCOMPARE(futureFitness.size(), 1);
    QCOMPARE(futureFitness.at(0).toMap().value(QStringLiteral("title")).toString(), QStringLiteral("健身"));
    QCOMPARE(futureFitness.at(0).toMap().value(QStringLiteral("repeatKind")).toInt(), 3);
    QCOMPARE(futureFitness.at(0).toMap().value(QStringLiteral("countdownText")).toString(),
             QStringLiteral("还有 2 天"));
    // 过去的那一次（12/15）仍能在日历里看到，标已过
    const QVariantList pastFitness = vm.eventsOn(2026, 12, 15);
    QCOMPARE(pastFitness.size(), 1);
    QCOMPARE(pastFitness.at(0).toMap().value(QStringLiteral("countdownText")).toString(),
             QStringLiteral("已过"));

    // 月视图圆点：健身 12/15、12/22、12/29；周会 12/19、12/26；12/20 没有
    const QVariantList dec = vm.monthCells(2026, 12);
    QCOMPARE(eventCountOn(dec, QStringLiteral("2026-12-15")), 1);
    QCOMPARE(eventCountOn(dec, QStringLiteral("2026-12-19")), 1);
    QCOMPARE(eventCountOn(dec, QStringLiteral("2026-12-20")), 0);
    QCOMPARE(eventCountOn(dec, QStringLiteral("2026-12-22")), 1);
    QCOMPARE(eventCountOn(dec, QStringLiteral("2026-12-26")), 1);
    QCOMPARE(eventCountOn(dec, QStringLiteral("2026-12-29")), 1);
    QCOMPARE(eventCountOn(dec, QStringLiteral("2026-12-25")), 0);
    QVERIFY(vm.eventsOn(2026, 12, 21).isEmpty());
    QVERIFY(vm.eventsOn(2026, 12, 27).isEmpty());

    // 跨年：2027-01 的 周二(健身: 5/12/19/26) 与 周六(周会: 2/9/16/23/30)
    const QVariantList jan = vm.monthCells(2027, 1);
    QCOMPARE(eventCountOn(jan, QStringLiteral("2027-01-02")), 1);
    QCOMPARE(eventCountOn(jan, QStringLiteral("2027-01-05")), 1);
    QCOMPARE(eventCountOn(jan, QStringLiteral("2027-01-09")), 1);
    QCOMPARE(eventCountOn(jan, QStringLiteral("2027-01-12")), 1);
    QCOMPARE(eventCountOn(jan, QStringLiteral("2027-01-19")), 1);
    QCOMPARE(eventCountOn(jan, QStringLiteral("2027-01-30")), 1);
    QCOMPARE(eventCountOn(jan, QStringLiteral("2027-01-01")), 0); // 周会周六=1/2，健身周二=1/5 → 元旦这天没有用户标记

    vm.setTodayForTests(QDate(2027, 1, 3));
    QCOMPARE(vm.nextTitle(), QStringLiteral("健身")); // 1/5 比周会 1/9 早
    QCOMPARE(vm.nextDateText(), QStringLiteral("1月5日"));
    QCOMPARE(vm.nextCountdownText(), QStringLiteral("还有 2 天"));

    vm.setTodayForTests(QDate(2027, 1, 1));
    QCOMPARE(vm.nextTitle(), QStringLiteral("周会")); // 1/2 明天
    QCOMPARE(vm.nextCountdownText(), QStringLiteral("明天"));

    // 起始日期在未来：不提前；下一次就是起始日期
    QVERIFY2(vm.addEvent(QStringLiteral("以后开始"), QStringLiteral("2027-01-10"),
                         CalendarViewModel::Weekly),
             qPrintable(vm.error()));
    QCOMPARE(vm.nextTitle(), QStringLiteral("周会")); // 1/2 仍最早
    QVERIFY(vm.eventsOn(2027, 1, 3).isEmpty());
    QCOMPARE(vm.eventsOn(2027, 1, 10).size(), 1);
    QCOMPARE(eventCountOn(vm.monthCells(2027, 1), QStringLiteral("2027-01-10")), 1);
}

void CalendarTest::legacyYearlyColumnMigrates()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));

    // 手工建 v0.10 旧表（只有 yearly 列，没有 repeat_kind），写入旧数据
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("pose_legacy_setup"));
        db.setDatabaseName(dbPath);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec(QStringLiteral(
            "CREATE TABLE important_dates ("
            " id INTEGER PRIMARY KEY AUTOINCREMENT, title TEXT NOT NULL, date TEXT NOT NULL,"
            " yearly INTEGER NOT NULL DEFAULT 0, created_at TEXT NOT NULL)")));
        QVERIFY(q.exec(QStringLiteral(
            "INSERT INTO important_dates(title, date, yearly, created_at) VALUES"
            " ('旧每年', '2026-12-22', 1, '2026-12-18T00:00:00Z'),"
            " ('旧一次', '2026-12-25', 0, '2026-12-18T00:00:00Z')")));
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("pose_legacy_setup"));

    {
        CalendarViewModel vm(dbPath);
        vm.setTodayForTests(QDate(2026, 12, 19));
        QCOMPARE(vm.events().size(), 2);
        QVERIFY(vm.error().isEmpty());
        QCOMPARE(vm.nextTitle(), QStringLiteral("旧每年"));
        QCOMPARE(vm.nextDateText(), QStringLiteral("12月22日"));
        // 旧 yearly=1 → 每年重复（以后每年 12/22 都算）；旧 yearly=0 → 不重复
        const QVariantList annual2027 = vm.eventsOn(2027, 12, 22);
        QCOMPARE(annual2027.size(), 1);
        QCOMPARE(annual2027.at(0).toMap().value(QStringLiteral("title")).toString(), QStringLiteral("旧每年"));
        QCOMPARE(annual2027.at(0).toMap().value(QStringLiteral("repeatKind")).toInt(), 1);
        QCOMPARE(annual2027.at(0).toMap().value(QStringLiteral("repeatText")).toString(), QStringLiteral("每年"));
        QVERIFY(vm.eventsOn(2027, 12, 25).isEmpty());
        QVERIFY(vm.eventsOn(2026, 12, 25).size() == 1); // 旧一次仍在那一天

        // 迁移后可以正常加每月/每周
        QVERIFY2(vm.addEvent(QStringLiteral("新每月"), QStringLiteral("2026-12-20"),
                             CalendarViewModel::Monthly),
                 qPrintable(vm.error()));
        QCOMPARE(vm.nextTitle(), QStringLiteral("新每月"));
        QCOMPARE(vm.eventsOn(2027, 1, 20).size(), 1);
        QVERIFY(vm.addEvent(QStringLiteral("新每周"), QStringLiteral("2026-12-19"),
                            CalendarViewModel::Weekly));
        QCOMPARE(vm.eventsOn(2026, 12, 19).size(), 1);
    }

    // 直接查库：repeat_kind 列存在；旧每年 yearly=1→repeat_kind=1，旧一次 0→0；新每月 repeat_kind=2/yearly=0；新每周 3/0
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("pose_legacy_verify"));
        db.setDatabaseName(dbPath);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec(QStringLiteral("SELECT title, yearly, repeat_kind FROM important_dates ORDER BY id")));
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QStringLiteral("旧每年"));
        QCOMPARE(q.value(1).toInt(), 1);
        QCOMPARE(q.value(2).toInt(), 1);
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QStringLiteral("旧一次"));
        QCOMPARE(q.value(1).toInt(), 0);
        QCOMPARE(q.value(2).toInt(), 0);
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QStringLiteral("新每月"));
        QCOMPARE(q.value(1).toInt(), 0);
        QCOMPARE(q.value(2).toInt(), 2);
        QVERIFY(q.next());
        QCOMPARE(q.value(0).toString(), QStringLiteral("新每周"));
        QCOMPARE(q.value(1).toInt(), 0);
        QCOMPARE(q.value(2).toInt(), 3);
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("pose_legacy_verify"));

    // 再开一次（迁移幂等）：旧每年仍是每年，新每月/每周保持各自类型
    {
        CalendarViewModel vm2(dbPath);
        vm2.setTodayForTests(QDate(2026, 12, 19));
        QCOMPARE(vm2.events().size(), 4);
        QCOMPARE(vm2.eventsOn(2027, 12, 22).at(0).toMap().value(QStringLiteral("repeatKind")).toInt(), 1);
        QCOMPARE(vm2.eventsOn(2027, 1, 20).at(0).toMap().value(QStringLiteral("repeatKind")).toInt(), 2);
        QCOMPARE(vm2.eventsOn(2027, 1, 2).at(0).toMap().value(QStringLiteral("repeatKind")).toInt(), 3);
    }
}

// v0.20：已有标记可「修改 / 删除」——改标题/起始日期/重复方式；失败不改库；其余标记不受影响。
void CalendarTest::editExistingMarkKeepsOthersAndValidates()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    CalendarViewModel vm(dbPath);
    vm.setTodayForTests(QDate(2026, 12, 19));
    QVERIFY2(vm.addEvent(QStringLiteral("四级考试"), QStringLiteral("2026-12-20"), 0), qPrintable(vm.error()));
    QVERIFY2(vm.addEvent(QStringLiteral("每周复盘"), QStringLiteral("2026-12-21"), 3), qPrintable(vm.error()));
    QVERIFY2(vm.addEvent(QStringLiteral("生日"), QStringLiteral("2004-05-01"), 1), qPrintable(vm.error()));
    QCOMPARE(vm.events().size(), 3);

    int idExam = 0, idWeekly = 0, idBirthday = 0;
    for (const QVariant &v : vm.events()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("title")).toString() == QStringLiteral("四级考试"))
            idExam = m.value(QStringLiteral("id")).toInt();
        else if (m.value(QStringLiteral("title")).toString() == QStringLiteral("每周复盘"))
            idWeekly = m.value(QStringLiteral("id")).toInt();
        else if (m.value(QStringLiteral("title")).toString() == QStringLiteral("生日"))
            idBirthday = m.value(QStringLiteral("id")).toInt();
    }
    QVERIFY(idExam > 0 && idWeekly > 0 && idBirthday > 0);

    // 列表与某天展开的行都带 startDate（改日期时回填的是用户录的起始日期，不是展开后的 occurrence）。
    QCOMPARE(vm.eventsOn(2026, 12, 20).at(0).toMap().value(QStringLiteral("startDate")).toString(),
             QStringLiteral("2026-12-20"));
    QCOMPARE(vm.eventsOn(2026, 12, 28).at(0).toMap().value(QStringLiteral("startDate")).toString(),
             QStringLiteral("2026-12-21"));
    QCOMPARE(vm.eventsOn(2026, 12, 28).at(0).toMap().value(QStringLiteral("title")).toString(),
             QStringLiteral("每周复盘"));

    // 改标题 + 日期 + 重复：一次性 12/20 → 12/21
    QVERIFY2(vm.updateEvent(idExam, QStringLiteral("四级考试（准考证）"),
                            QStringLiteral("2026-12-21"), 0),
             qPrintable(vm.error()));
    QCOMPARE(vm.notice(), QStringLiteral("已修改「四级考试（准考证）」。"));
    QVERIFY(vm.error().isEmpty());
    QVERIFY(vm.eventsOn(2026, 12, 20).isEmpty());
    QCOMPARE(vm.eventsOn(2026, 12, 21).size(), 2); // 改后的四级考试 + 每周复盘
    QCOMPARE(dateRowCount(dbPath), 3);             // 改而不是新增

    // 每周 → 每月（起始 12/25）：12/21 不再有每周复盘；2027-01-25 有每月复盘
    QVERIFY2(vm.updateEvent(idWeekly, QStringLiteral("每月复盘"), QStringLiteral("2026-12-25"), 2),
             qPrintable(vm.error()));
    QVERIFY(vm.eventsOn(2026, 12, 21).size() == 1);
    QCOMPARE(vm.eventsOn(2027, 1, 25).size(), 1);
    QCOMPARE(vm.eventsOn(2027, 1, 25).at(0).toMap().value(QStringLiteral("title")).toString(),
             QStringLiteral("每月复盘"));
    QCOMPARE(vm.eventsOn(2027, 1, 25).at(0).toMap().value(QStringLiteral("repeatKind")).toInt(), 2);
    QVERIFY(vm.eventsOn(2026, 12, 28).isEmpty());

    // 每年：起始 2004-05-01 → 改成 2026-06-01，下一次变成 2027-06-01
    QVERIFY2(vm.updateEvent(idBirthday, QStringLiteral("生日"), QStringLiteral("2026-06-01"), 1),
             qPrintable(vm.error()));
    QCOMPARE(vm.eventsOn(2027, 6, 1).size(), 1);
    QVERIFY(vm.eventsOn(2027, 5, 1).isEmpty());

    // 校验：空标题 / 超长 / 坏日期 / 非法重复 / 不存在 → 报错且不改任何东西
    QVERIFY(!vm.updateEvent(idExam, QStringLiteral("   "), QStringLiteral("2026-12-21"), 0));
    QVERIFY(vm.error().contains(QStringLiteral("先写")));
    QVERIFY(vm.notice().isEmpty());
    QVERIFY(!vm.updateEvent(idExam, QString(61, QLatin1Char('a')), QStringLiteral("2026-12-21"), 0));
    QVERIFY(vm.error().contains(QStringLiteral("最多 60")));
    QVERIFY(!vm.updateEvent(idExam, QStringLiteral("好"), QStringLiteral("2026-13-40"), 0));
    QVERIFY(vm.error().contains(QStringLiteral("日期格式")));
    QVERIFY(!vm.updateEvent(idExam, QStringLiteral("好"), QStringLiteral("2026-12-21"), 9));
    QVERIFY(vm.error().contains(QStringLiteral("重复")));
    QVERIFY(!vm.updateEvent(999999, QStringLiteral("好"), QStringLiteral("2026-12-21"), 0));
    QVERIFY(vm.error().contains(QStringLiteral("不存在")));
    QCOMPARE(vm.eventsOn(2026, 12, 21).at(0).toMap().value(QStringLiteral("title")).toString(),
             QStringLiteral("四级考试（准考证）"));
    QCOMPARE(dateRowCount(dbPath), 3);

    // 修改已有标记允许把日期改到过去（已有事实可改）；不重复的“新增”仍禁止过去日期。
    QVERIFY2(vm.updateEvent(idExam, QStringLiteral("四级考试（已过）"), QStringLiteral("2026-12-18"), 0),
             qPrintable(vm.error()));
    QCOMPARE(vm.eventsOn(2026, 12, 18).size(), 1);
    QVERIFY(!vm.addEvent(QStringLiteral("不能加"), QStringLiteral("2026-12-18"), 0));
    QVERIFY(vm.error().contains(QStringLiteral("已经过去")));

    // 重开：修改已落库
    {
        CalendarViewModel vm2(dbPath);
        vm2.setTodayForTests(QDate(2026, 12, 19));
        QCOMPARE(vm2.events().size(), 3);
        QCOMPARE(vm2.eventsOn(2026, 12, 18).at(0).toMap().value(QStringLiteral("title")).toString(),
                 QStringLiteral("四级考试（已过）"));
        QCOMPARE(vm2.eventsOn(2027, 1, 25).size(), 1);
    }

    // 删除：提示带名称；再删同一条报「不存在」；其余标记还在
    QVERIFY(vm.removeEvent(idExam));
    QCOMPARE(vm.notice(), QStringLiteral("已删除「四级考试（已过）」。"));
    QVERIFY(vm.eventsOn(2026, 12, 18).isEmpty());
    QVERIFY(!vm.removeEvent(idExam));
    QVERIFY(vm.error().contains(QStringLiteral("不存在")));
    QCOMPARE(vm.events().size(), 2);
    QCOMPARE(dateRowCount(dbPath), 2);
}

QTEST_GUILESS_MAIN(CalendarTest)
#include "tst_calendar.moc"
