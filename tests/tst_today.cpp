#include <QtTest>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QDateTime>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>

#include "TodayStore.h"
#include "TodayViewModel.h"

namespace {

int archiveRowCount(const QString &dbPath)
{
    static int counter = 0;
    const QString conn = QStringLiteral("pose_archive_check_%1").arg(++counter);
    int count = -1;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(dbPath);
        if (db.open()) {
            QSqlQuery q(db);
            if (q.exec(QStringLiteral("SELECT COUNT(*) FROM cycle_archive")) && q.next())
                count = q.value(0).toInt();
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    return count;
}

QString archiveField(const QString &dbPath, const QString &title, const QString &column)
{
    static int counter = 0;
    const QString conn = QStringLiteral("pose_archive_field_%1").arg(++counter);
    QString value;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(dbPath);
        if (db.open()) {
            QSqlQuery q(db);
            q.prepare(QStringLiteral("SELECT %1 FROM cycle_archive WHERE title = ?").arg(column));
            q.addBindValue(title);
            if (q.exec() && q.next())
                value = q.value(0).toString();
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    return value;
}

bool execRaw(const QString &dbPath, const QString &sql)
{
    static int counter = 0;
    const QString conn = QStringLiteral("pose_raw_sql_%1").arg(++counter);
    bool ok = false;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(dbPath);
        if (db.open()) {
            QSqlQuery q(db);
            ok = q.exec(sql);
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    return ok;
}

int scalarCount(const QString &dbPath, const QString &sql)
{
    static int counter = 0;
    const QString conn = QStringLiteral("pose_scalar_count_%1").arg(++counter);
    int count = -1;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(dbPath);
        if (db.open()) {
            QSqlQuery q(db);
            if (q.exec(sql) && q.next())
                count = q.value(0).toInt();
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    return count;
}

int taskRowCount(const QString &dbPath)
{
    static int counter = 0;
    const QString conn = QStringLiteral("pose_task_count_%1").arg(++counter);
    int count = -1;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(dbPath);
        if (db.open()) {
            QSqlQuery q(db);
            if (q.exec(QStringLiteral("SELECT COUNT(*) FROM tasks")) && q.next())
                count = q.value(0).toInt();
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    return count;
}

} // namespace

class TodayStoreTest : public QObject
{
    Q_OBJECT

private slots:
    void addUnlimited();
    void completeUndoAndRemove();
    void ordinalsAndOverdue();
    void manualSettlementClearsTasksAndSavesLog();
    void settleOnFirstDayKeepsKeysUnique();
    void overdueSettlementClearsAllTasks();
    void finishSettlementRejectsStaleSnapshotAndEmptyLog();
    void finishSettlementRejectsSameCountStateChange();
    void finishSettlementKeepsOutOfWindowTasks();
    void finishSettlementRollsBackOnMetaFailure();
    void finishSettlementRejectsManualWithUnfinishedTasks();
    void dateBeforeAnchorBlocksMutations();
    void persistenceAcrossReopen();
    void migrationFromV01();
    void viewModelFlow();
    void purposeAndRenameGuardsAndSnapshot();
    void carryOverAndLegacyReasonBackfill();
    void doneTaskCannotBeDeletedUntilUndone();
    void renameKeepPurposeAndInlineGuards();
    void manualReorderAcrossDaysAndPromoteNext();
    void carryOverClaimCollapsePersistence();
    void externalLockBusyTimeoutAndCorruptMeta();
    void carryOverInvalidIdsAndExtremeAnchorGuard();
};

void TodayStoreTest::addUnlimited()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    TodayStore store(dbPath);
    store.setTodayForTests(QDate(2026, 12, 17));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    QCOMPARE(store.addTask(QStringLiteral("   "), &error), qint64(-1));
    QVERIFY(!error.isEmpty());
    QCOMPARE(store.tasksForUnit().size(), 0);

    // 标题上限与界面/文档一致：120 字（121 字拒绝）
    error.clear();
    QCOMPARE(store.addTask(QString(121, QChar(0x5B57)), &error), qint64(-1));
    QVERIFY2(error.contains(QStringLiteral("120")), qPrintable(error));
    QCOMPARE(store.taskCountForToday(), 0);

    for (int i = 0; i < 8; ++i) {
        const qint64 id = store.addTask(QStringLiteral("  任务 %1  ").arg(i), &error);
        QVERIFY2(id > 0, qPrintable(error));
    }
    QVector<PoseTask> tasks = store.tasksForUnit(&error);
    QCOMPARE(tasks.size(), 8);
    for (int i = 0; i < tasks.size(); ++i) {
        QCOMPARE(tasks.at(i).title, QStringLiteral("任务 %1").arg(i));
        QCOMPARE(tasks.at(i).position, i);
        QVERIFY(!tasks.at(i).done);
        QVERIFY(tasks.at(i).tag.isEmpty());
    }
    QCOMPARE(store.taskCountForToday(), 8);

    for (int i = 0; i < 4; ++i)
        QVERIFY(store.setDone(tasks.at(i).id, true, &error));
    QVERIFY(store.addTask(QStringLiteral("任务 8"), &error) > 0);
    for (int i = 4; i < 8; ++i)
        QVERIFY(store.setDone(tasks.at(i).id, true, &error));
    QVERIFY(store.addTask(QStringLiteral("任务 9"), &error) > 0);
    tasks = store.tasksForToday(&error);
    QCOMPARE(tasks.size(), 10);
    QCOMPARE(tasks.last().title, QStringLiteral("任务 9"));
    QCOMPARE(tasks.last().position, 9);
    QVERIFY(!tasks.last().done);

    // 任务条数不限，且当前周期内新增属于当前周期
    QCOMPARE(store.tasksForUnit(&error).size(), 10);
    QCOMPARE(store.unitStart(), QDate(2026, 12, 17));
    QCOMPARE(store.unitEnd(), QDate(2026, 12, 19));
}

void TodayStoreTest::completeUndoAndRemove()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    TodayStore store(dir.filePath(QStringLiteral("pose.db")));
    store.setTodayForTests(QDate(2026, 12, 17));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const qint64 a = store.addTask(QStringLiteral("A"), &error);
    const qint64 b = store.addTask(QStringLiteral("B"), &error);
    const qint64 c = store.addTask(QStringLiteral("C"), &error);
    QVERIFY(a > 0 && b > 0 && c > 0);

    QVERIFY(store.setDone(a, true, &error));
    QVector<PoseTask> tasks = store.tasksForToday();
    QVERIFY(tasks.at(0).done);
    QVERIFY(!tasks.at(1).done);
    QCOMPARE(tasks.at(0).tag, QStringLiteral("1st"));
    QCOMPARE(tasks.at(0).doneDay, QStringLiteral("2026-12-17"));

    // 撤销：完成日与标记一起清掉
    QVERIFY(store.setDone(a, false, &error));
    tasks = store.tasksForToday();
    QVERIFY(!tasks.at(0).done);
    QVERIFY(tasks.at(0).tag.isEmpty());
    QVERIFY(tasks.at(0).doneDay.isEmpty());

    error.clear();
    QVERIFY(!store.setDone(999999, true, &error));
    QVERIFY(!error.isEmpty());

    // v0.26：已完成的任务 Store 层拒绝删除；撤销完成后才能删（删除后位置压紧）。
    QVERIFY(store.setDone(b, true, &error));
    error.clear();
    QVERIFY(!store.removeTask(b, &error));
    QVERIFY(error.contains(QStringLiteral("已完成")));
    QCOMPARE(store.tasksForToday().size(), 3);
    QVERIFY(store.setDone(b, false, &error));
    error.clear();
    QVERIFY(store.removeTask(b, &error));
    tasks = store.tasksForToday();
    QCOMPARE(tasks.size(), 2);
    QCOMPARE(tasks.at(0).title, QStringLiteral("A"));
    QCOMPARE(tasks.at(0).position, 0);
    QCOMPARE(tasks.at(1).title, QStringLiteral("C"));
    QCOMPARE(tasks.at(1).position, 1);

    const qint64 d = store.addTask(QStringLiteral("D"), &error);
    QVERIFY2(d > 0, qPrintable(error));
    tasks = store.tasksForToday();
    QCOMPARE(tasks.size(), 3);
    QCOMPARE(tasks.at(2).title, QStringLiteral("D"));
    QCOMPARE(tasks.at(2).position, 2);
}

void TodayStoreTest::ordinalsAndOverdue()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("pose.db"));
    {
        TodayStore store(path);
        store.setTodayForTests(QDate(2026, 12, 17));
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        QCOMPARE(store.anchorDate(), QDate(2026, 12, 17));
        QCOMPARE(store.unitStart(), QDate(2026, 12, 17));
        QCOMPARE(store.unitEnd(), QDate(2026, 12, 19));
        QCOMPARE(store.unitRangeLabel(), QStringLiteral("12/17 – 12/19"));
        QCOMPARE(store.currentCycleKey(), QStringLiteral("2026-12-17"));
        QCOMPARE(store.ordinalLabelForDate(QDate(2026, 12, 17)), QStringLiteral("1st"));
        QCOMPARE(store.ordinalLabelForDate(QDate(2026, 12, 18)), QStringLiteral("2nd"));
        QCOMPARE(store.ordinalLabelForDate(QDate(2026, 12, 19)), QStringLiteral("3rd"));
        QVERIFY(store.ordinalLabelForDate(QDate(2026, 12, 20)).isEmpty());
        QVERIFY(store.ordinalLabelForDate(QDate(2026, 12, 16)).isEmpty());
        QCOMPARE(store.todayOrdinal(), 1);
        QVERIFY(!store.isOverdue());

        store.setTodayForTests(QDate(2026, 12, 18));
        QCOMPARE(store.todayOrdinal(), 2);
        QVERIFY(!store.isOverdue());
        store.setTodayForTests(QDate(2026, 12, 19));
        QCOMPARE(store.todayOrdinal(), 3);
        QVERIFY(!store.isOverdue());
        store.setTodayForTests(QDate(2026, 12, 20));
        QCOMPARE(store.todayOrdinal(), 0); // 第 4 天：已不在 1st-3rd 内
        QVERIFY(store.isOverdue());
        QVERIFY(store.ordinalLabelForDate(QDate(2026, 12, 20)).isEmpty());
        QCOMPARE(store.unitStart(), QDate(2026, 12, 17)); // 未结算前仍是旧周期
    }
    // 周期键（初始 = 起点日期）持久化
    {
        TodayStore store(path);
        store.setTodayForTests(QDate(2026, 12, 19));
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        QCOMPARE(store.currentCycleKey(), QStringLiteral("2026-12-17"));
        QCOMPARE(store.anchorDate(), QDate(2026, 12, 17));
    }
}

void TodayStoreTest::manualSettlementClearsTasksAndSavesLog()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("pose.db"));
    TodayStore store(path);
    store.setTodayForTests(QDate(2026, 12, 17));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const qint64 a = store.addTask(QStringLiteral("A"), &error);
    const qint64 b = store.addTask(QStringLiteral("B"), &error);
    const qint64 c = store.addTask(QStringLiteral("C"), &error);
    QVERIFY(a > 0 && b > 0 && c > 0);
    QCOMPARE(taskRowCount(path), 3); // 写下来就落库（后台持久化）
    QVERIFY(store.setDone(a, true, &error)); // 1st 完成

    // 第二天完成 B、C（2nd），全部完成 → 先取快照去调 AI；成功后再 finishSettlement
    store.setTodayForTests(QDate(2026, 12, 18));
    QVERIFY(store.setDone(b, true, &error));
    QVERIFY(store.setDone(c, true, &error));
    const QString oldRange = store.unitRangeLabel();
    QCOMPARE(oldRange, QStringLiteral("12/17 – 12/19"));

    CycleSettlement out;
    QVERIFY2(store.currentCycleSnapshot(&out, &error), qPrintable(error));
    QCOMPARE(out.closedKey, QStringLiteral("2026-12-17"));
    // v0.24：第 2 天（12/18）提前结束，实际覆盖到 12/18，不再虚报 12/19。
    QCOMPARE(out.closedRange, QStringLiteral("12/17 – 12/18"));
    QCOMPARE(out.startDate, QStringLiteral("2026-12-17"));
    QCOMPARE(out.endDate, QStringLiteral("2026-12-18"));
    QCOMPARE(out.total, 3);
    QCOMPARE(out.done, 3);
    QCOMPARE(out.tasks.size(), 3);
    QCOMPARE(out.tasks.at(0).tag, QStringLiteral("1st"));
    QCOMPARE(out.tasks.at(1).tag, QStringLiteral("2nd"));
    QCOMPARE(out.tasks.at(2).tag, QStringLiteral("2nd"));
    QVERIFY(out.closedReason.isEmpty()); // 原因由调用方填
    // 快照只读：此时任务还在库里
    QCOMPARE(taskRowCount(path), 3);
    QCOMPARE(archiveRowCount(path), 0);

    const QString report = QStringLiteral("这三天把 A、B、C 都做完了，没有未完成的任务。");
    QVERIFY2(store.finishSettlement(out, QStringLiteral("manual"), report,
                                    QStringLiteral("DeepSeek API · demo-model"),
                                    QDateTime::currentDateTimeUtc().toString(Qt::ISODate), &error),
             qPrintable(error));

    // 结算后：活跃任务全部清除；3 条全部归档在同一张 cycle_archive（按 cycle_key 区分）；只留下 AI 日报
    QCOMPARE(taskRowCount(path), 0);
    QCOMPARE(archiveRowCount(path), 3);
    QCOMPARE(archiveField(path, QStringLiteral("A"), QStringLiteral("tag")), QStringLiteral("1st"));
    QCOMPARE(archiveField(path, QStringLiteral("B"), QStringLiteral("tag")), QStringLiteral("2nd"));
    QCOMPARE(archiveField(path, QStringLiteral("C"), QStringLiteral("tag")), QStringLiteral("2nd"));
    QCOMPARE(archiveField(path, QStringLiteral("A"), QStringLiteral("cycle_key")), QStringLiteral("2026-12-17"));
    QCOMPARE(archiveField(path, QStringLiteral("B"), QStringLiteral("done")), QStringLiteral("1"));
    QCOMPARE(store.tasksForUnit(&error).size(), 0);
    const UnitLog log = store.unitLog(QStringLiteral("2026-12-17"), &error);
    QVERIFY(log.valid());
    QCOMPARE(log.content, report);
    QCOMPARE(log.modelLabel, QStringLiteral("DeepSeek API · demo-model"));
    QVERIFY(!log.generatedAt.isEmpty());

    // 新周期从今天（12/18）起算，今天为 1st
    QCOMPARE(store.unitStart(), QDate(2026, 12, 18));
    QCOMPARE(store.unitEnd(), QDate(2026, 12, 20));
    QCOMPARE(store.unitRangeLabel(), QStringLiteral("12/18 – 12/20"));
    QCOMPARE(store.todayOrdinal(), 1);
    QVERIFY(!store.isOverdue());
    QVERIFY(store.currentCycleKey() != QStringLiteral("2026-12-17"));
    QVERIFY(store.currentCycleKey().startsWith(QStringLiteral("2026-12-18#")));
    QCOMPARE(store.lastClosedKey(), QStringLiteral("2026-12-17"));
    QCOMPARE(store.lastClosedRange(), QStringLiteral("12/17 – 12/18"));
    QCOMPARE(store.lastClosedReason(), QStringLiteral("manual"));
    QCOMPARE(log.startDate, QStringLiteral("2026-12-17"));
    QCOMPARE(log.endDate, QStringLiteral("2026-12-18"));
    QCOMPARE(log.reason, QStringLiteral("manual"));
    QVERIFY(!store.lastClosedAt().isEmpty());

    // 新周期可以正常加任务；完成标 1st（相对新起点）；旧日报不受影响
    const qint64 d = store.addTask(QStringLiteral("D"), &error);
    QVERIFY(d > 0);
    QVERIFY(store.setDone(d, true, &error));
    QVector<PoseTask> unit = store.tasksForUnit(&error);
    QCOMPARE(unit.size(), 1);
    QCOMPARE(unit.at(0).title, QStringLiteral("D"));
    QCOMPARE(unit.at(0).tag, QStringLiteral("1st"));
    QCOMPARE(unit.at(0).doneDay, QStringLiteral("2026-12-18"));
    QCOMPARE(archiveRowCount(path), 3); // 新周期未结束的 D 不进归档，旧归档不受影响
    QVERIFY(store.unitLog(QStringLiteral("2026-12-17"), &error).valid());
}

void TodayStoreTest::settleOnFirstDayKeepsKeysUnique()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("pose.db"));
    TodayStore store(path);
    store.setTodayForTests(QDate(2026, 12, 17));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString firstKey = store.currentCycleKey();
    QCOMPARE(firstKey, QStringLiteral("2026-12-17"));
    const qint64 a = store.addTask(QStringLiteral("A"), &error);
    QVERIFY(a > 0);
    QVERIFY(store.setDone(a, true, &error));

    // 第 1 天就全部完成并结束：新周期也从今天起算，但键必须唯一
    CycleSettlement out1;
    QVERIFY2(store.currentCycleSnapshot(&out1, &error), qPrintable(error));
    QVERIFY2(store.finishSettlement(out1, QStringLiteral("manual"), QStringLiteral("第一份日报"),
                                    QStringLiteral("DeepSeek API · demo-model"),
                                    QDateTime::currentDateTimeUtc().toString(Qt::ISODate), &error),
             qPrintable(error));
    QCOMPARE(out1.closedKey, firstKey);
    QCOMPARE(store.unitStart(), QDate(2026, 12, 17));
    QCOMPARE(store.todayOrdinal(), 1);
    QVERIFY(store.currentCycleKey() != firstKey);
    const QString secondKey = store.currentCycleKey();
    QCOMPARE(secondKey, QStringLiteral("2026-12-17#1"));
    QCOMPARE(archiveRowCount(path), 1);
    QCOMPARE(archiveField(path, QStringLiteral("A"), QStringLiteral("cycle_key")), firstKey);
    QVERIFY(store.unitLog(firstKey, &error).valid());

    // 同一天再次全部完成并结束 → 键继续递增，不覆盖旧报告
    const qint64 b = store.addTask(QStringLiteral("B"), &error);
    QVERIFY(b > 0);
    QVERIFY(store.setDone(b, true, &error));
    CycleSettlement out2;
    QVERIFY2(store.currentCycleSnapshot(&out2, &error), qPrintable(error));
    QVERIFY2(store.finishSettlement(out2, QStringLiteral("manual"), QStringLiteral("第二份日报"),
                                    QStringLiteral("DeepSeek API · demo-model"),
                                    QDateTime::currentDateTimeUtc().toString(Qt::ISODate), &error),
             qPrintable(error));
    QCOMPARE(out2.closedKey, secondKey);
    QCOMPARE(out2.done, 1);
    QVERIFY(store.currentCycleKey() != secondKey);
    QCOMPARE(store.currentCycleKey(), QStringLiteral("2026-12-17#2"));
    QCOMPARE(archiveRowCount(path), 2); // 两个周期各归档 1 条，同一张表靠 cycle_key 区分
    QCOMPARE(archiveField(path, QStringLiteral("A"), QStringLiteral("cycle_key")), firstKey);
    QCOMPARE(archiveField(path, QStringLiteral("B"), QStringLiteral("cycle_key")), secondKey);
    QCOMPARE(store.lastClosedKey(), secondKey);
    QVERIFY(store.unitLog(firstKey, &error).valid());
    QCOMPARE(store.unitLog(secondKey, &error).content, QStringLiteral("第二份日报"));
}

void TodayStoreTest::overdueSettlementClearsAllTasks()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("pose.db"));
    TodayStore store(path);
    store.setTodayForTests(QDate(2026, 12, 17));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const qint64 a = store.addTask(QStringLiteral("A"), &error);
    const qint64 b = store.addTask(QStringLiteral("B"), &error);
    const qint64 c = store.addTask(QStringLiteral("C"), &error);
    QVERIFY(a > 0 && b > 0 && c > 0);
    QVERIFY(store.setDone(a, true, &error)); // 第 1 天完成 A

    // 第 4 天（12/20）打开：逾期
    store.setTodayForTests(QDate(2026, 12, 20));
    QVERIFY(store.isOverdue());
    QCOMPARE(store.tasksForUnit(&error).size(), 3); // 结算前仍是旧周期任务

    CycleSettlement out;
    QVERIFY2(store.currentCycleSnapshot(&out, &error), qPrintable(error));
    QCOMPARE(out.closedKey, QStringLiteral("2026-12-17"));
    QCOMPARE(out.closedRange, QStringLiteral("12/17 – 12/19"));
    QCOMPARE(out.total, 3);
    QCOMPARE(out.done, 1);
    QCOMPARE(out.tasks.size(), 3);
    QCOMPARE(out.tasks.at(0).title, QStringLiteral("A"));
    QVERIFY(out.tasks.at(0).done);
    QVERIFY(!out.tasks.at(1).done);
    QCOMPARE(out.tasks.at(1).title, QStringLiteral("B"));
    QVERIFY(!out.tasks.at(2).done);
    QCOMPARE(out.tasks.at(2).title, QStringLiteral("C"));

    QVERIFY2(store.finishSettlement(out, QStringLiteral("overdue"),
                                    QStringLiteral("只完成了 A；B 和 C 没做完。"),
                                    QStringLiteral("DeepSeek API · demo-model"),
                                    QDateTime::currentDateTimeUtc().toString(Qt::ISODate), &error),
             qPrintable(error));

    // 逾期结算后：活跃任务全部清除（B、C 不带到新周期），但 3 条全部归档在 cycle_archive；只留 AI 日报
    QCOMPARE(taskRowCount(path), 0);
    QCOMPARE(archiveRowCount(path), 3);
    QCOMPARE(archiveField(path, QStringLiteral("A"), QStringLiteral("tag")), QStringLiteral("1st"));
    QVERIFY(archiveField(path, QStringLiteral("B"), QStringLiteral("tag")).isEmpty());
    QVERIFY(archiveField(path, QStringLiteral("C"), QStringLiteral("tag")).isEmpty());
    QCOMPARE(archiveField(path, QStringLiteral("B"), QStringLiteral("cycle_key")), QStringLiteral("2026-12-17"));
    QCOMPARE(archiveField(path, QStringLiteral("B"), QStringLiteral("done")), QStringLiteral("0"));
    QCOMPARE(store.tasksForUnit(&error).size(), 0);
    const UnitLog log = store.unitLog(QStringLiteral("2026-12-17"), &error);
    QVERIFY(log.valid());
    QVERIFY(log.content.contains(QStringLiteral("B 和 C 没做完")));

    // 新周期从今天（第 4 天）起算；今天是 1st 日
    QCOMPARE(store.unitStart(), QDate(2026, 12, 20));
    QCOMPARE(store.unitEnd(), QDate(2026, 12, 22));
    QCOMPARE(store.todayOrdinal(), 1);
    QVERIFY(!store.isOverdue());
    QVERIFY(store.currentCycleKey().startsWith(QStringLiteral("2026-12-20#")));
    QCOMPARE(store.lastClosedKey(), QStringLiteral("2026-12-17"));
    QCOMPARE(store.lastClosedReason(), QStringLiteral("overdue"));

    // 新周期从空单开始，可以正常加任务、标 1st
    const qint64 d = store.addTask(QStringLiteral("D"), &error);
    QVERIFY(d > 0);
    QVERIFY(store.setDone(d, true, &error));
    QVector<PoseTask> unit = store.tasksForUnit(&error);
    QCOMPARE(unit.size(), 1);
    QCOMPARE(unit.at(0).title, QStringLiteral("D"));
    QCOMPARE(unit.at(0).tag, QStringLiteral("1st"));
    QCOMPARE(unit.at(0).doneDay, QStringLiteral("2026-12-20"));
    QCOMPARE(archiveRowCount(path), 3); // 新周期未结束，不新增归档
}

// AI 还没成功就不能结算：空报告 / 过期快照（生成期间任务被改了）都要被拒绝，任务保持不动。
void TodayStoreTest::finishSettlementRejectsStaleSnapshotAndEmptyLog()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("pose.db"));
    TodayStore store(path);
    store.setTodayForTests(QDate(2026, 12, 17));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const qint64 a = store.addTask(QStringLiteral("A"), &error);
    QVERIFY(a > 0);
    QVERIFY(store.setDone(a, true, &error));
    const QString oldKey = store.currentCycleKey();

    CycleSettlement snap;
    QVERIFY2(store.currentCycleSnapshot(&snap, &error), qPrintable(error));
    const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);

    // 空内容（AI 没返回 / 本地汇总已被去掉）：拒绝，不结算、不写报告
    QVERIFY(!store.finishSettlement(snap, QStringLiteral("manual"), QStringLiteral("   "),
                                    QStringLiteral("DeepSeek API · demo-model"), now, &error));
    QVERIFY(error.contains(QStringLiteral("内容为空")));
    QCOMPARE(taskRowCount(path), 1);
    QVERIFY(!store.unitLog(oldKey, &error).valid());
    QCOMPARE(store.unitStart(), QDate(2026, 12, 17));
    QVERIFY(store.currentCycleKey() == oldKey);

    // 快照之后任务被改了（这里多了一条）：过期快照被拒绝，不结算、不改周期
    const qint64 b = store.addTask(QStringLiteral("B"), &error);
    QVERIFY(b > 0);
    error.clear();
    QVERIFY(!store.finishSettlement(snap, QStringLiteral("manual"), QStringLiteral("AI 报告"),
                                    QStringLiteral("DeepSeek API · demo-model"), now, &error));
    QVERIFY(error.contains(QStringLiteral("发生了变化")));
    QCOMPARE(taskRowCount(path), 2);
    QCOMPARE(archiveRowCount(path), 0);
    QVERIFY(!store.unitLog(oldKey, &error).valid());
    QCOMPARE(store.unitStart(), QDate(2026, 12, 17));
    QVERIFY(store.currentCycleKey() == oldKey);

    // 把 B 也做完（manual 要求全部完成），重新取最新快照后成功：报告写入、任务清空、周期前移
    QVERIFY(store.setDone(b, true, &error));
    CycleSettlement fresh;
    QVERIFY2(store.currentCycleSnapshot(&fresh, &error), qPrintable(error));
    QCOMPARE(fresh.total, 2);
    QCOMPARE(fresh.done, 2);
    QVERIFY2(store.finishSettlement(fresh, QStringLiteral("manual"), QStringLiteral("AI 报告"),
                                    QStringLiteral("DeepSeek API · demo-model"), now, &error),
             qPrintable(error));
    QCOMPARE(taskRowCount(path), 0);
    QCOMPARE(archiveRowCount(path), 2);
    QCOMPARE(archiveField(path, QStringLiteral("A"), QStringLiteral("cycle_key")), oldKey);
    QCOMPARE(archiveField(path, QStringLiteral("B"), QStringLiteral("cycle_key")), oldKey);
    QVERIFY(store.unitLog(oldKey, &error).valid());
    QVERIFY(store.currentCycleKey() != oldKey); // 同一天结束：键追加序号，不覆盖旧周期
    QVERIFY(store.currentCycleKey().endsWith(QStringLiteral("#1")));
    QCOMPARE(store.todayOrdinal(), 1);
}

// 快照后任务条数、完成数都没变，但具体哪条完成变了（A 完成→未完成、B 未完成→完成）：旧快照必须被拒绝。
// 用 overdue 原因隔离“全量任务状态比对”逻辑（manual 另有“必须全部完成”的后端校验）。
void TodayStoreTest::finishSettlementRejectsSameCountStateChange()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("pose.db"));
    TodayStore store(path);
    store.setTodayForTests(QDate(2026, 12, 17));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const qint64 a = store.addTask(QStringLiteral("A"), &error);
    const qint64 b = store.addTask(QStringLiteral("B"), &error);
    QVERIFY(a > 0 && b > 0);
    QVERIFY(store.setDone(a, true, &error));
    CycleSettlement snap;
    QVERIFY2(store.currentCycleSnapshot(&snap, &error), qPrintable(error));
    QCOMPARE(snap.total, 2);
    QCOMPARE(snap.done, 1);

    // 条数仍为 2、完成数仍为 1，但 A 变成未完成、B 变成已完成（模拟另一实例/外部写入）
    QVERIFY(store.setDone(a, false, &error));
    QVERIFY(store.setDone(b, true, &error));
    const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    error.clear();
    QVERIFY(!store.finishSettlement(snap, QStringLiteral("overdue"), QStringLiteral("AI 报告"),
                                    QStringLiteral("DeepSeek API · demo-model"), now, &error));
    QVERIFY2(error.contains(QStringLiteral("发生了变化")), qPrintable(error));
    QCOMPARE(taskRowCount(path), 2);
    QCOMPARE(archiveRowCount(path), 0);
    QVERIFY(!store.unitLog(QStringLiteral("2026-12-17"), &error).valid());
    QCOMPARE(store.unitStart(), QDate(2026, 12, 17));
    QVERIFY(store.currentCycleKey() == QStringLiteral("2026-12-17"));

    // 重新取最新快照后成功：归档反映真实状态（A done=0、B done=1），不是旧快照的 A done=1/B done=0
    CycleSettlement fresh;
    QVERIFY2(store.currentCycleSnapshot(&fresh, &error), qPrintable(error));
    QCOMPARE(fresh.done, 1);
    QVERIFY2(store.finishSettlement(fresh, QStringLiteral("overdue"), QStringLiteral("AI 报告"),
                                    QStringLiteral("DeepSeek API · demo-model"), now, &error),
             qPrintable(error));
    QCOMPARE(taskRowCount(path), 0);
    QCOMPARE(archiveRowCount(path), 2);
    QCOMPARE(archiveField(path, QStringLiteral("A"), QStringLiteral("done")), QStringLiteral("0"));
    QCOMPARE(archiveField(path, QStringLiteral("A"), QStringLiteral("tag")), QString());
    QCOMPARE(archiveField(path, QStringLiteral("B"), QStringLiteral("done")), QStringLiteral("1"));
    QCOMPARE(archiveField(path, QStringLiteral("B"), QStringLiteral("tag")), QStringLiteral("1st"));
    QVERIFY(store.unitLog(QStringLiteral("2026-12-17"), &error).valid());
}

// 日期窗口外的活跃遗留行：不归档、也不被 DELETE 全表误删（不静默丢数据；正常界面不会产生这种行）。
void TodayStoreTest::finishSettlementKeepsOutOfWindowTasks()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("pose.db"));
    TodayStore store(path);
    store.setTodayForTests(QDate(2026, 12, 17));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const qint64 a = store.addTask(QStringLiteral("A"), &error);
    QVERIFY(a > 0);
    QVERIFY(store.setDone(a, true, &error));
    const QString oldKey = store.currentCycleKey();
    QVERIFY(execRaw(path, QStringLiteral("INSERT INTO tasks(day,title,position,created_at) "
                                         "VALUES('2026-12-14','旧遗留',0,'2026-12-14T00:00:00Z')")));
    QVERIFY(execRaw(path, QStringLiteral("INSERT INTO tasks(day,title,position,created_at) "
                                         "VALUES('2026-12-21','窗口外',0,'2026-12-21T00:00:00Z')")));
    QCOMPARE(taskRowCount(path), 3);

    CycleSettlement snap;
    QVERIFY2(store.currentCycleSnapshot(&snap, &error), qPrintable(error));
    QCOMPARE(snap.total, 1); // 只看窗口内当前周期任务
    QCOMPARE(snap.tasks.at(0).title, QStringLiteral("A"));
    const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    QVERIFY2(store.finishSettlement(snap, QStringLiteral("manual"), QStringLiteral("AI 报告"),
                                    QStringLiteral("DeepSeek API · demo-model"), now, &error),
             qPrintable(error));

    // 窗口内 A：归档 + 从活跃清单删除；窗口外两行：留在 tasks 里，不归档、不丢失
    QCOMPARE(archiveRowCount(path), 1);
    QCOMPARE(archiveField(path, QStringLiteral("A"), QStringLiteral("cycle_key")), oldKey);
    QCOMPARE(taskRowCount(path), 2);
    QCOMPARE(scalarCount(path, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE title IN ('旧遗留','窗口外')")), 2);
    QCOMPARE(store.tasksForUnit(&error).size(), 0); // 新周期不显示窗口外遗留行
    QVERIFY(store.unitLog(oldKey, &error).valid());
}

// 事务最后阶段写 meta 失败：整笔回滚（日志、归档、删除任务都不生效），错误含原因；移除故障后可重试成功。
void TodayStoreTest::finishSettlementRollsBackOnMetaFailure()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("pose.db"));
    TodayStore store(path);
    store.setTodayForTests(QDate(2026, 12, 17));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const qint64 a = store.addTask(QStringLiteral("A"), &error);
    QVERIFY(a > 0);
    QVERIFY(store.setDone(a, true, &error));
    const QString oldKey = store.currentCycleKey();
    CycleSettlement snap;
    QVERIFY2(store.currentCycleSnapshot(&snap, &error), qPrintable(error));
    const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);

    QVERIFY(execRaw(path, QStringLiteral(
        "CREATE TRIGGER fail_cycle_key BEFORE INSERT ON meta "
        "WHEN NEW.key = 'cycle_key' BEGIN SELECT RAISE(ABORT, 'forced meta failure'); END")));
    error.clear();
    QVERIFY(!store.finishSettlement(snap, QStringLiteral("manual"), QStringLiteral("AI 报告"),
                                    QStringLiteral("DeepSeek API · demo-model"), now, &error));
    QVERIFY2(error.contains(QStringLiteral("写入周期状态失败")), qPrintable(error));
    QVERIFY2(error.contains(QStringLiteral("forced meta failure")), qPrintable(error)); // 详情不再为空
    QCOMPARE(taskRowCount(path), 1);
    QCOMPARE(archiveRowCount(path), 0);
    QVERIFY(!store.unitLog(oldKey, &error).valid());
    QCOMPARE(store.unitStart(), QDate(2026, 12, 17));
    QVERIFY(store.currentCycleKey() == oldKey);
    QCOMPARE(scalarCount(path, QStringLiteral("SELECT COUNT(*) FROM meta WHERE key='unit_anchor' AND value='2026-12-17'")), 1);

    // 移除故障后，同一快照重试即可成功
    QVERIFY(execRaw(path, QStringLiteral("DROP TRIGGER fail_cycle_key")));
    QVERIFY2(store.finishSettlement(snap, QStringLiteral("manual"), QStringLiteral("AI 报告"),
                                    QStringLiteral("DeepSeek API · demo-model"), now, &error),
             qPrintable(error));
    QCOMPARE(taskRowCount(path), 0);
    QCOMPARE(archiveRowCount(path), 1);
    QVERIFY(store.unitLog(oldKey, &error).valid());
    QCOMPARE(store.currentCycleKey(), QStringLiteral("2026-12-17#1"));
}

// manual = 本周期全部完成；后端也不允许把未完成的任务按“主动结束”结算掉。
void TodayStoreTest::finishSettlementRejectsManualWithUnfinishedTasks()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("pose.db"));
    TodayStore store(path);
    store.setTodayForTests(QDate(2026, 12, 17));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const qint64 a = store.addTask(QStringLiteral("A"), &error);
    const qint64 b = store.addTask(QStringLiteral("B"), &error);
    QVERIFY(a > 0 && b > 0);
    QVERIFY(store.setDone(a, true, &error)); // B 未完成
    CycleSettlement snap;
    QVERIFY2(store.currentCycleSnapshot(&snap, &error), qPrintable(error));
    QCOMPARE(snap.total, 2);
    QCOMPARE(snap.done, 1);
    const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);

    error.clear();
    QVERIFY(!store.finishSettlement(snap, QStringLiteral("manual"), QStringLiteral("AI 报告"),
                                    QStringLiteral("DeepSeek API · demo-model"), now, &error));
    QVERIFY2(error.contains(QStringLiteral("未完成")), qPrintable(error));
    QCOMPARE(taskRowCount(path), 2);
    QCOMPARE(archiveRowCount(path), 0);
    QVERIFY(!store.unitLog(QStringLiteral("2026-12-17"), &error).valid());
    QCOMPARE(store.unitStart(), QDate(2026, 12, 17));
    QVERIFY(store.currentCycleKey() == QStringLiteral("2026-12-17"));

    // 真正全部完成后，重新取快照才允许 manual 结算
    QVERIFY(store.setDone(b, true, &error));
    CycleSettlement fresh;
    QVERIFY2(store.currentCycleSnapshot(&fresh, &error), qPrintable(error));
    QCOMPARE(fresh.done, 2);
    QVERIFY2(store.finishSettlement(fresh, QStringLiteral("manual"), QStringLiteral("AI 报告"),
                                    QStringLiteral("DeepSeek API · demo-model"), now, &error),
             qPrintable(error));
    QCOMPARE(taskRowCount(path), 0);
    QCOMPARE(archiveRowCount(path), 2);
    QVERIFY(store.unitLog(QStringLiteral("2026-12-17"), &error).valid());
}

// 系统日期回退到本周期起点之前：add/setDone/remove 都必须拒绝，不能“保存成功却看不见”或写出错周期的完成日。
void TodayStoreTest::dateBeforeAnchorBlocksMutations()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("pose.db"));
    TodayStore store(path);
    store.setTodayForTests(QDate(2026, 12, 17));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const qint64 a = store.addTask(QStringLiteral("A"), &error);
    QVERIFY(a > 0);
    CycleSettlement snap;
    QVERIFY2(store.currentCycleSnapshot(&snap, &error), qPrintable(error));

    store.setTodayForTests(QDate(2026, 12, 16)); // 早于 anchor 2026-12-17
    error.clear();
    QCOMPARE(store.addTask(QStringLiteral("B"), &error), qint64(-1));
    QVERIFY2(error.contains(QStringLiteral("早于本周期起点")), qPrintable(error));
    error.clear();
    QVERIFY(!store.setDone(a, true, &error));
    QVERIFY2(error.contains(QStringLiteral("早于本周期起点")), qPrintable(error));
    error.clear();
    QVERIFY(!store.removeTask(a, &error));
    QVERIFY2(error.contains(QStringLiteral("早于本周期起点")), qPrintable(error));
    QCOMPARE(taskRowCount(path), 1);
    QCOMPARE(store.tasksForUnit(&error).size(), 1);
    QVERIFY(!store.tasksForUnit(&error).at(0).done);

    // 生成期间日期被回拨：finishSettlement 同样拒绝，任务保留、不写报告/归档、周期不动
    error.clear();
    QVERIFY(!store.finishSettlement(snap, QStringLiteral("overdue"), QStringLiteral("AI 报告"),
                                    QStringLiteral("DeepSeek API · demo-model"),
                                    QDateTime::currentDateTimeUtc().toString(Qt::ISODate), &error));
    QVERIFY2(error.contains(QStringLiteral("早于本周期起点")), qPrintable(error));
    QCOMPARE(taskRowCount(path), 1);
    QVERIFY(!store.unitLog(QStringLiteral("2026-12-17"), &error).valid());
    QCOMPARE(archiveRowCount(path), 0);
    QVERIFY(store.currentCycleKey() == QStringLiteral("2026-12-17"));

    // 日期回到周期内后，一切恢复正常
    store.setTodayForTests(QDate(2026, 12, 17));
    QVERIFY(store.setDone(a, true, &error));
    QVERIFY(store.addTask(QStringLiteral("B"), &error) > 0);
    QCOMPARE(taskRowCount(path), 2);
    QCOMPARE(store.tasksForUnit(&error).size(), 2);
    QVERIFY(store.tasksForUnit(&error).at(0).done);
}

void TodayStoreTest::persistenceAcrossReopen()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("pose.db"));
    const QDate day(2026, 12, 17);
    qint64 keepId = 0;
    {
        TodayStore store(path);
        store.setTodayForTests(day);
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        const qint64 a = store.addTask(QStringLiteral("第一件"), &error);
        keepId = store.addTask(QStringLiteral("第二件"), &error);
        QVERIFY(a > 0 && keepId > 0);
        QVERIFY(store.setDone(a, true, &error));
    }
    {
        TodayStore store(path);
        store.setTodayForTests(day);
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        QCOMPARE(store.anchorDate(), day);
        QCOMPARE(store.currentCycleKey(), QStringLiteral("2026-12-17"));
        const QVector<PoseTask> tasks = store.tasksForUnit(&error);
        QCOMPARE(tasks.size(), 2);
        QVERIFY(tasks.at(0).done);
        QCOMPARE(tasks.at(0).title, QStringLiteral("第一件"));
        QCOMPARE(tasks.at(0).tag, QStringLiteral("1st"));
        QCOMPARE(tasks.at(1).id, keepId);
        QVERIFY(!tasks.at(1).done);
        QVERIFY(store.setDone(keepId, true, &error));
        QCOMPARE(store.tasksForUnit(&error).at(1).tag, QStringLiteral("1st"));
    }
}

void TodayStoreTest::migrationFromV01()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("pose-legacy.db"));
    const QString connName = QStringLiteral("pose_legacy_test");
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connName);
        db.setDatabaseName(path);
        QVERIFY2(db.open(), qPrintable(db.lastError().text()));
        QSqlQuery q(db);
        QVERIFY2(q.exec(QStringLiteral(
                     "CREATE TABLE tasks ("
                     " id INTEGER PRIMARY KEY AUTOINCREMENT,"
                     " day TEXT NOT NULL,"
                     " title TEXT NOT NULL,"
                     " position INTEGER NOT NULL DEFAULT 0,"
                     " done_at TEXT,"
                     " created_at TEXT NOT NULL)")),
                 qPrintable(q.lastError().text()));
        QSqlQuery insert(db);
        insert.prepare(QStringLiteral(
            "INSERT INTO tasks(day,title,position,done_at,created_at) VALUES(?,?,?,?,?)"));
        const QString created = QDateTime(QDate(2026, 12, 17), QTime(1, 0)).toUTC().toString(Qt::ISODate);
        const QString done = QDateTime(QDate(2026, 12, 17), QTime(12, 0)).toUTC().toString(Qt::ISODate);
        insert.addBindValue(QStringLiteral("2026-12-17"));
        insert.addBindValue(QStringLiteral("昨天做好的"));
        insert.addBindValue(0);
        insert.addBindValue(done);
        insert.addBindValue(created);
        QVERIFY2(insert.exec(), qPrintable(insert.lastError().text()));
        insert.bindValue(0, QStringLiteral("2026-12-17"));
        insert.bindValue(1, QStringLiteral("昨天没做完"));
        insert.bindValue(2, 1);
        insert.bindValue(3, QVariant(QMetaType(QMetaType::QString)));
        insert.bindValue(4, created);
        QVERIFY2(insert.exec(), qPrintable(insert.lastError().text()));
        db.close();
    }
    QSqlDatabase::removeDatabase(connName);

    TodayStore store(path);
    store.setTodayForTests(QDate(2026, 12, 18));
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    // 老库有任务但没有锚点：用最早任务日 12/17 作为当前周期起点（1st 日）。
    QCOMPARE(store.anchorDate(), QDate(2026, 12, 17));
    QCOMPARE(store.currentCycleKey(), QStringLiteral("2026-12-17"));
    QCOMPARE(store.todayOrdinal(), 2);
    QVERIFY(!store.isOverdue());
    QVector<PoseTask> unit = store.tasksForUnit(&error);
    QCOMPARE(unit.size(), 2);
    QCOMPARE(unit.at(0).title, QStringLiteral("昨天做好的"));
    QVERIFY(unit.at(0).done);
    QCOMPARE(unit.at(0).doneDay, QStringLiteral("2026-12-17"));
    QCOMPARE(unit.at(0).tag, QStringLiteral("1st"));
    QCOMPARE(unit.at(1).title, QStringLiteral("昨天没做完"));
    QVERIFY(!unit.at(1).done);
    QVERIFY(unit.at(1).tag.isEmpty());

    // 今天把它做完 → 2nd
    QVERIFY(store.setDone(unit.at(1).id, true, &error));
    unit = store.tasksForUnit(&error);
    QCOMPARE(unit.at(1).tag, QStringLiteral("2nd"));
}

void TodayStoreTest::viewModelFlow()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    TodayViewModel vm(dbPath);
    QCOMPARE(vm.total(), 0);
    QVERIFY(vm.storageError().isEmpty());
    QVERIFY(!vm.overdue());
    QCOMPARE(vm.todayOrdinalText(), QStringLiteral("1st"));

    // 空标题：失败并给出短错误；clearError 后清掉
    QVERIFY(!vm.addTask(QStringLiteral("   ")));
    QVERIFY(!vm.error().isEmpty());
    vm.clearError();
    QVERIFY(vm.error().isEmpty());

    // 条数不限：一次加 5 条
    for (int i = 0; i < 5; ++i)
        QVERIFY(vm.addTask(QStringLiteral("任务 %1").arg(i)));
    QCOMPARE(vm.total(), 5);
    QCOMPARE(vm.done(), 0);
    QVariantList tasks = vm.tasks();
    QCOMPARE(tasks.size(), 5);
    QVERIFY(tasks.at(0).toMap().value(QStringLiteral("current")).toBool());
    QVERIFY(!tasks.at(1).toMap().value(QStringLiteral("current")).toBool());
    QVERIFY(tasks.at(0).toMap().value(QStringLiteral("tag")).toString().isEmpty());

    // 完成第一条：出现 1st 小字；当前项变成下一条。
    const int id0 = tasks.at(0).toMap().value(QStringLiteral("id")).toInt();
    const int id1 = tasks.at(1).toMap().value(QStringLiteral("id")).toInt();
    QVERIFY(vm.toggleTask(id0));
    QCOMPARE(vm.done(), 1);
    tasks = vm.tasks();
    QCOMPARE(tasks.at(0).toMap().value(QStringLiteral("tag")).toString(), QStringLiteral("1st"));
    QVERIFY(tasks.at(1).toMap().value(QStringLiteral("current")).toBool());

    // 撤销完成：标记消失
    QVERIFY(vm.toggleTask(id0));
    QCOMPARE(vm.done(), 0);
    QVERIFY(vm.tasks().at(0).toMap().value(QStringLiteral("tag")).toString().isEmpty());

    // 全部完成 5 条后仍可继续加第 6 条
    for (int i = 0; i < 5; ++i) {
        const int id = vm.tasks().at(i).toMap().value(QStringLiteral("id")).toInt();
        QVERIFY(vm.toggleTask(id));
    }
    QCOMPARE(vm.done(), 5);
    QVERIFY(vm.addTask(QStringLiteral("任务 5")));
    QCOMPARE(vm.total(), 6);
    const int id5 = vm.tasks().at(5).toMap().value(QStringLiteral("id")).toInt();
    QVERIFY(vm.toggleTask(id5));
    QCOMPARE(vm.tasks().at(5).toMap().value(QStringLiteral("tag")).toString(), QStringLiteral("1st"));

    // 已完成任务不能删（VM 拒绝）；先撤销完成再删，删后仍可继续加
    QVERIFY(!vm.removeTask(id1));
    QVERIFY(vm.error().contains(QStringLiteral("已完成")));
    vm.clearError();
    QVERIFY(vm.toggleTask(id1)); // id1 撤销完成 → done 5
    QVERIFY(vm.removeTask(id1)); // 现在未完成可删 → total 5, done 5
    QCOMPARE(vm.total(), 5);
    QVERIFY(vm.addTask(QStringLiteral("任务 6")));
    QCOMPARE(vm.total(), 6);
    const int id6 = vm.tasks().at(5).toMap().value(QStringLiteral("id")).toInt();
    QVERIFY(vm.toggleTask(id6));
    QCOMPARE(vm.done(), 6);

    // 生成期间锁住任务增删改
    vm.setSettling(true);
    QVERIFY(vm.settling());
    QVERIFY(!vm.addTask(QStringLiteral("锁住时不能加")));
    QVERIFY(vm.error().contains(QStringLiteral("正在生成 AI 日报")));
    QVERIFY(!vm.toggleTask(id0));
    QVERIFY(!vm.removeTask(id0));
    QCOMPARE(vm.total(), 6);
    vm.setSettling(false);
    QVERIFY(!vm.settling());
    vm.clearError();

    // 结算入口：全部完成时先取快照（调 AI），成功后 finishSettlement 清任务、开新周期
    const QString oldKey = vm.unitKey();
    CycleSettlement out;
    QVERIFY(vm.snapshotCurrentCycle(&out));
    QCOMPARE(out.done, 6);
    QCOMPARE(out.total, 6);
    out.closedReason = QStringLiteral("manual");
    QVERIFY(vm.finishSettlement(out, QStringLiteral("manual"), QStringLiteral("AI 生成的日报"),
                                QStringLiteral("DeepSeek API · demo-model"),
                                QDateTime::currentDateTimeUtc().toString(Qt::ISODate)));
    QVERIFY(vm.unitLog(oldKey).valid());
    QCOMPARE(vm.unitLog(oldKey).content, QStringLiteral("AI 生成的日报"));
    QCOMPARE(archiveRowCount(dbPath), 6);
    QCOMPARE(vm.total(), 0);
    QVERIFY(vm.unitKey() != oldKey);
    QCOMPARE(vm.todayOrdinalText(), QStringLiteral("1st"));
    QVERIFY(vm.addTask(QStringLiteral("新周期任务")));
    QCOMPARE(vm.total(), 1);
}

void TodayStoreTest::purposeAndRenameGuardsAndSnapshot()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QDate day1(2026, 12, 21);
    TodayViewModel vm(dbPath);
    QVERIFY(vm.setTodayForTests(day1));
    QVERIFY(vm.addTask(QStringLiteral("手抄三遍代码模板")));
    QVERIFY(vm.addTask(QStringLiteral("第二件事")));
    const int id1 = vm.tasks().at(0).toMap().value(QStringLiteral("id")).toInt();
    const int id2 = vm.tasks().at(1).toMap().value(QStringLiteral("id")).toInt();

    // 1) 正常写 purpose；超长拒绝、原 purpose 不被改坏。
    QVERIFY2(vm.setTaskPurpose(id1, QStringLiteral("记住这份代码模板")), qPrintable(vm.error()));
    QCOMPARE(vm.tasks().at(0).toMap().value(QStringLiteral("purpose")).toString(),
             QStringLiteral("记住这份代码模板"));
    QVERIFY(!vm.setTaskPurpose(id1, QString(61, QChar(0x957F))));
    QCOMPARE(vm.tasks().at(0).toMap().value(QStringLiteral("purpose")).toString(),
             QStringLiteral("记住这份代码模板"));

    // 2) renameTask 保留内部换行（只 trim 首尾），并清掉旧 purpose 防旧目的盖住新标题。
    QVERIFY(vm.setTaskPurpose(id2, QStringLiteral("旧目的")));
    QVERIFY2(vm.renameTask(id2, QStringLiteral("  第一行\n第二行  ")), qPrintable(vm.error()));
    QCOMPARE(vm.tasks().at(1).toMap().value(QStringLiteral("title")).toString(),
             QStringLiteral("第一行\n第二行"));
    QCOMPARE(vm.tasks().at(1).toMap().value(QStringLiteral("purpose")).toString(), QString());

    // 3) settling 期间 setTaskPurpose / clearTaskPurpose / renameTask 全被拦。
    vm.setSettling(true);
    QVERIFY(!vm.setTaskPurpose(id1, QStringLiteral("结算中改目的")));
    QVERIFY(!vm.clearTaskPurpose(id1));
    QVERIFY(!vm.renameTask(id2, QStringLiteral("结算中改名")));
    QVERIFY(!vm.error().isEmpty());
    vm.setSettling(false);
    QCOMPARE(vm.tasks().at(0).toMap().value(QStringLiteral("purpose")).toString(),
             QStringLiteral("记住这份代码模板"));

    // 4) 快照比对含 purpose：AI 生成期间外部改 purpose → finishSettlement 拒绝、不归档不清任务。
    QVERIFY(vm.toggleTask(id1));
    QVERIFY(vm.toggleTask(id2));
    CycleSettlement snap;
    QVERIFY(vm.snapshotCurrentCycle(&snap));
    {
        TodayStore external(dbPath);
        external.setTodayForTests(day1);
        QString error;
        QVERIFY2(external.open(&error), qPrintable(error));
        QVERIFY2(external.setPurpose(id1, QStringLiteral("外部改的目的"), &error), qPrintable(error));
        external.close();
    }
    const QString closedKey = snap.closedKey;
    QVERIFY(!vm.finishSettlement(snap, QStringLiteral("manual"), QStringLiteral("日报"),
                                 QStringLiteral("M"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)));
    QVERIFY(vm.error().contains(QStringLiteral("发生了变化")));
    QCOMPARE(vm.total(), 2);
    QCOMPARE(archiveRowCount(dbPath), 0);
    QVERIFY(!vm.unitLog(closedKey).valid());

    // 5) Store 层逾期守卫 + 窗口外 id 守卫（绕过 VM 直接调 Store 也进不来）。
    const QString storeDb = dir.filePath(QStringLiteral("store-guards.db"));
    {
        TodayStore store(storeDb);
        store.setTodayForTests(QDate(2026, 12, 21));
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        const qint64 sid = store.addTask(QStringLiteral("当前周期任务"), &error);
        QVERIFY(sid > 0);
        store.setTodayForTests(QDate(2026, 12, 24)); // 已超第 3 天（12-23）
        QVERIFY(store.isOverdue());
        QVERIFY(!store.setPurpose(sid, QStringLiteral("逾期不能改"), &error));
        QVERIFY(!store.renameTask(sid, QStringLiteral("逾期改名"), &error));
        store.setTodayForTests(QDate(2026, 12, 22)); // 回到第 2 天
        QVERIFY(!store.isOverdue());
        QVERIFY(store.setPurpose(sid, QStringLiteral("正常目的"), &error));
    }

    // 6) 窗口外遗留任务（day 不在 anchor..anchor+2）不允许 setPurpose / renameTask 改到。
    const QString winDb = dir.filePath(QStringLiteral("window-guards.db"));
    {
        TodayStore store(winDb);
        store.setTodayForTests(QDate(2026, 12, 21));
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        const qint64 sid = store.addTask(QStringLiteral("将被挪出窗口"), &error);
        QVERIFY(sid > 0);
        {
            QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                         QStringLiteral("win_guard_raw"));
            raw.setDatabaseName(winDb);
            QVERIFY(raw.open());
            QSqlQuery q(raw);
            q.prepare(QStringLiteral("UPDATE tasks SET day = '2026-12-10' WHERE id = ?"));
            q.addBindValue(sid);
            QVERIFY(q.exec());
            raw.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("win_guard_raw"));
        QVERIFY(!store.setPurpose(sid, QStringLiteral("不该写进"), &error));
        QVERIFY(!store.renameTask(sid, QStringLiteral("不该改名"), &error));
        store.close();
    }
}

void TodayStoreTest::carryOverAndLegacyReasonBackfill()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    {
        TodayViewModel vm(dbPath);
        QVERIFY(vm.setTodayForTests(QDate(2026, 12, 17)));
        QVERIFY(vm.addTask(QStringLiteral("做完的A")));
        QVERIFY(vm.addTask(QStringLiteral("手写的B")));
        QCOMPARE(vm.addAssistantTasks({QStringLiteral("助手的C")}), 1);
        int idA = 0, idC = 0;
        for (const QVariant &v : vm.tasks()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("title")).toString() == QStringLiteral("做完的A"))
                idA = m.value(QStringLiteral("id")).toInt();
            if (m.value(QStringLiteral("title")).toString() == QStringLiteral("助手的C"))
                idC = m.value(QStringLiteral("id")).toInt();
        }
        QVERIFY(vm.setTaskPurpose(idC, QStringLiteral("C的目的")));
        QVERIFY(vm.toggleTask(idA));

        // 第 4 天（12-20）逾期结算：真实覆盖末日仍记原第 3 天 12-19，不写成 12-20。
        QVERIFY(vm.setTodayForTests(QDate(2026, 12, 20)));
        QVERIFY(vm.overdue());
        CycleSettlement snap;
        QVERIFY(vm.snapshotCurrentCycle(&snap));
        QCOMPARE(snap.startDate, QStringLiteral("2026-12-17"));
        QCOMPARE(snap.endDate, QStringLiteral("2026-12-19"));
        QVERIFY(vm.finishSettlement(snap, QStringLiteral("overdue"), QStringLiteral("逾期日报"),
                                    QStringLiteral("测试模型"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)));
        const QString closedKey = vm.lastClosedKey();
        QCOMPARE(closedKey, QStringLiteral("2026-12-17"));
        QCOMPARE(vm.unitLog(closedKey).startDate, QStringLiteral("2026-12-17"));
        QCOMPARE(vm.unitLog(closedKey).endDate, QStringLiteral("2026-12-19"));
        QCOMPARE(vm.unitLog(closedKey).reason, QStringLiteral("overdue"));

        // 结算绝不自动带入未完成：新周期 active tasks 仍为 0，但承接卡可见（2 条未完成：B、C）。
        QCOMPARE(vm.total(), 0);
        QVERIFY(vm.hasCarryOver());
        QCOMPARE(vm.carryOverCount(), 2);
        QCOMPARE(vm.carryOverPreview().size(), 2);

        // 用户已在新清单写了同名 B → 承接只补 C、不重复加 B；保留 source=assistant 与 purpose。
        QVERIFY(vm.addTask(QStringLiteral("手写的B")));
        const int added = vm.adoptCarryOver();
        QCOMPARE(added, 1);
        QCOMPARE(vm.total(), 2);
        bool sawCarriedC = false;
        for (const QVariant &v : vm.tasks()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("title")).toString() == QStringLiteral("助手的C")) {
                sawCarriedC = true;
                QVERIFY(m.value(QStringLiteral("assistant")).toBool());
                QCOMPARE(m.value(QStringLiteral("purpose")).toString(), QStringLiteral("C的目的"));
            }
        }
        QVERIFY(sawCarriedC);
        QVERIFY(!vm.hasCarryOver());

        // 重开实例：已承接标记落库，卡片不再出现。
        TodayViewModel vmReopen(dbPath);
        QVERIFY(vmReopen.setTodayForTests(QDate(2026, 12, 20)));
        QVERIFY(!vmReopen.hasCarryOver());

        // 新一轮有未完成结算后：settling 中拦承接；解除后可承接。
        QVERIFY(vm.addTask(QStringLiteral("下一轮没做完")));
        QVERIFY(vm.setTodayForTests(QDate(2026, 12, 24)));
        CycleSettlement snap2;
        QVERIFY(vm.snapshotCurrentCycle(&snap2));
        QVERIFY(vm.finishSettlement(snap2, QStringLiteral("overdue"), QStringLiteral("第二轮日报"),
                                    QStringLiteral("测试模型"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)));
        QVERIFY(vm.hasCarryOver());
        vm.setSettling(true);
        QCOMPARE(vm.adoptCarryOver(), 0);
        QVERIFY(vm.hasCarryOver());
        vm.setSettling(false);
        vm.dismissCarryOver();
        QVERIFY(!vm.hasCarryOver());
        TodayViewModel vmReopen2(dbPath);
        QVERIFY(vmReopen2.setTodayForTests(QDate(2026, 12, 24)));
        QVERIFY(!vmReopen2.hasCarryOver());
    }

    // 旧库回填：把 unit_logs 新三列清成空、meta 保留 last_closed_reason → 重开 Store 自动回填。
    {
        const QString conn = QStringLiteral("carry_legacy_sql");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
            db.setDatabaseName(dbPath);
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec(QStringLiteral("UPDATE unit_logs SET start_date = '', end_date = '', reason = ''")));
            QVERIFY(q.exec(QStringLiteral(
                "UPDATE meta SET value = 'overdue' WHERE key = 'last_closed_reason'")));
            db.close();
        }
        QSqlDatabase::removeDatabase(conn);
        TodayStore store(dbPath);
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        const QString lastKey = store.lastClosedKey();
        const UnitLog lg = store.unitLog(lastKey, &error);
        QCOMPARE(lg.reason, QStringLiteral("overdue"));
        const QDate st = QDate::fromString(lg.startDate, Qt::ISODate);
        const QDate en = QDate::fromString(lg.endDate, Qt::ISODate);
        QVERIFY(st.isValid() && en.isValid());
        QVERIFY(en >= st && en <= st.addDays(2));
        store.close();
    }
}

void TodayStoreTest::doneTaskCannotBeDeletedUntilUndone()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    TodayViewModel vm(dbPath);
    QVERIFY(vm.setTodayForTests(QDate(2026, 12, 24)));
    QVERIFY(vm.addTask(QStringLiteral("完成项")));
    QVERIFY(vm.addTask(QStringLiteral("未完成项")));
    const int doneId = vm.tasks().at(0).toMap().value(QStringLiteral("id")).toInt();
    const int keepId = vm.tasks().at(1).toMap().value(QStringLiteral("id")).toInt();
    QVERIFY(vm.toggleTask(doneId));
    QCOMPARE(vm.done(), 1);

    // VM 拒绝删已完成（即使绕过按钮直接调接口也不行），任务与顺序不变。
    QVERIFY(!vm.removeTask(doneId));
    QVERIFY(vm.error().contains(QStringLiteral("已完成")));
    QCOMPARE(vm.total(), 2);
    QCOMPARE(vm.done(), 1);
    QVERIFY(vm.tasks().at(0).toMap().value(QStringLiteral("done")).toBool());
    vm.clearError();

    // 直接用 Store（绕过 VM 守卫）也拒绝。
    TodayStore rawStore(dbPath);
    rawStore.setTodayForTests(QDate(2026, 12, 24));
    QString err;
    QVERIFY2(rawStore.open(&err), qPrintable(err));
    QVERIFY(!rawStore.removeTask(doneId, &err));
    QVERIFY(err.contains(QStringLiteral("已完成")));
    rawStore.close();

    // 撤销完成后可删；其他行 position 正常压紧。
    QVERIFY(vm.toggleTask(doneId));
    QVERIFY(!vm.tasks().at(0).toMap().value(QStringLiteral("done")).toBool());
    QVERIFY(vm.removeTask(doneId));
    QCOMPARE(vm.total(), 1);
    QCOMPARE(vm.tasks().at(0).toMap().value(QStringLiteral("id")).toInt(), keepId);
    QVERIFY(vm.removeTask(keepId));

    // 周期结算归档清空不受新删除保护影响（已完成任务在结算时仍正常归档并清空活跃表）。
    QVERIFY(vm.addTask(QStringLiteral("本周期做完A")));
    QVERIFY(vm.addTask(QStringLiteral("本周期做完B")));
    for (const QVariant &v : vm.tasks())
        QVERIFY(vm.toggleTask(v.toMap().value(QStringLiteral("id")).toInt()));
    CycleSettlement snap;
    QVERIFY(vm.snapshotCurrentCycle(&snap));
    const QString closedKey = snap.closedKey;
    QVERIFY(vm.finishSettlement(snap, QStringLiteral("manual"), QStringLiteral("全部完成日报"),
                                QStringLiteral("本地测试"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)));
    QCOMPARE(vm.total(), 0);
    QCOMPARE(archiveRowCount(dbPath), 2);
    QCOMPARE(vm.archivedTasksForKey(closedKey).size(), 2);
}

// v0.30：行内改原句（保留已有目的句）与守卫；旧默认 renameTask 仍清空 purpose（旧行为锁定）。
void TodayStoreTest::renameKeepPurposeAndInlineGuards()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    TodayViewModel vm(dbPath);
    QVERIFY(vm.setTodayForTests(QDate(2026, 12, 19)));
    QVERIFY(vm.addTask(QStringLiteral("原来的原句")));
    const int id = vm.tasks().first().toMap().value(QStringLiteral("id")).toInt();
    QVERIFY(vm.setTaskPurpose(id, QStringLiteral("保留的目的句")));

    // 改多行原句：原句变、目的句保留、id/顺序不变。
    QVERIFY(vm.renameTaskKeepPurpose(id, QStringLiteral("  改后的原句\n第二行  ")));
    QCOMPARE(vm.total(), 1);
    QVariantMap m = vm.tasks().first().toMap();
    QCOMPARE(m.value(QStringLiteral("id")).toInt(), id);
    QCOMPARE(m.value(QStringLiteral("title")).toString(), QStringLiteral("改后的原句\n第二行"));
    QCOMPARE(m.value(QStringLiteral("purpose")).toString(), QStringLiteral("保留的目的句"));

    // 空 / 超长 / 已完成 / 逾期都拒绝，且不改库。
    vm.clearError();
    QVERIFY(!vm.renameTaskKeepPurpose(id, QStringLiteral("   ")));
    QVERIFY(vm.error().contains(QStringLiteral("1–120")));
    QVERIFY(!vm.renameTaskKeepPurpose(id, QString(121, QChar(0x5B57))));
    QVERIFY(!vm.error().isEmpty());
    QCOMPARE(vm.tasks().first().toMap().value(QStringLiteral("title")).toString(), QStringLiteral("改后的原句\n第二行"));
    QVERIFY(vm.toggleTask(id));
    QVERIFY(!vm.renameTaskKeepPurpose(id, QStringLiteral("已完成不能改")));
    QVERIFY(vm.error().contains(QStringLiteral("已经完成")));
    QVERIFY(vm.toggleTask(id));
    QVERIFY(vm.setTodayForTests(QDate(2026, 12, 22))); // 第 4 天：逾期
    QVERIFY(vm.overdue());
    QVERIFY(!vm.renameTaskKeepPurpose(id, QStringLiteral("逾期不能改")));
    QVERIFY(vm.error().contains(QStringLiteral("逾期")));

    // 旧默认 renameTask 仍按旧规则清空 purpose（旧流程 / 旧测试行为不变）。
    QVERIFY(vm.setTodayForTests(QDate(2026, 12, 20))); // 第 2 天：不逾期
    QVERIFY(!vm.overdue());
    QVERIFY(vm.renameTask(id, QStringLiteral("默认改名清目的")));
    m = vm.tasks().first().toMap();
    QCOMPARE(m.value(QStringLiteral("title")).toString(), QStringLiteral("默认改名清目的"));
    QCOMPARE(m.value(QStringLiteral("purpose")).toString(), QString());

    // Store 默认参数也锁旧行为：renameTask 不传 clearPurpose 时清空 purpose。
    QVERIFY(vm.setTaskPurpose(id, QStringLiteral("再设一个目的")));
    {
        TodayStore store(dbPath);
        store.setTodayForTests(QDate(2026, 12, 20));
        QString err;
        QVERIFY2(store.open(&err), qPrintable(err));
        QVERIFY2(store.renameTask(id, QStringLiteral("Store 默认改名"), &err), qPrintable(err));
        store.close();
    }
    vm.refresh();
    QCOMPARE(vm.tasks().first().toMap().value(QStringLiteral("title")).toString(), QStringLiteral("Store 默认改名"));
    QCOMPARE(vm.tasks().first().toMap().value(QStringLiteral("purpose")).toString(), QString());
}

// v0.30：跨天手动顺序（上移/下移/设为下一步）——按界面看到的平铺顺序调整，不改 day，meta 持久化。
void TodayStoreTest::manualReorderAcrossDaysAndPromoteNext()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    TodayViewModel vm(dbPath);
    QVERIFY(vm.setTodayForTests(QDate(2026, 12, 17))); // 周期第 1 天
    QVERIFY(vm.addTask(QStringLiteral("第一天A")));
    QVERIFY(vm.addTask(QStringLiteral("第一天B")));
    const int idA = vm.tasks().at(0).toMap().value(QStringLiteral("id")).toInt();
    const int idB = vm.tasks().at(1).toMap().value(QStringLiteral("id")).toInt();
    QVERIFY(vm.setTodayForTests(QDate(2026, 12, 18))); // 周期第 2 天
    QVERIFY(vm.addTask(QStringLiteral("第二天C")));
    QVERIFY(vm.addTask(QStringLiteral("第二天D")));
    const int idC = vm.tasks().at(2).toMap().value(QStringLiteral("id")).toInt();
    const int idD = vm.tasks().at(3).toMap().value(QStringLiteral("id")).toInt();

    auto titles = [&vm]() {
        QStringList out;
        for (const QVariant &v : vm.tasks())
            out << v.toMap().value(QStringLiteral("title")).toString();
        return out;
    };
    auto field = [&dbPath](const QString &sql) {
        static int counter = 0;
        const QString conn = QStringLiteral("pose_today_v030_%1").arg(++counter);
        QString value;
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
            db.setDatabaseName(dbPath);
            if (db.open()) {
                QSqlQuery q(db);
                if (q.exec(sql) && q.next())
                    value = q.value(0).toString();
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(conn);
        return value;
    };
    const QString dayA = QStringLiteral("2026-12-17");
    const QString dayB = QStringLiteral("2026-12-17");
    const QString dayC = QStringLiteral("2026-12-18");
    const QString dayD = QStringLiteral("2026-12-18");

    // 未手动排序过：默认按 day, position, id。
    QCOMPARE(titles(), (QStringList{QStringLiteral("第一天A"), QStringLiteral("第一天B"),
                                    QStringLiteral("第二天C"), QStringLiteral("第二天D")}));
    QCOMPARE(field(QStringLiteral("SELECT COUNT(*) FROM meta WHERE key = 'unit_manual_order_v030'")),
             QStringLiteral("0"));

    // 同一天内 ↑ / ↓
    QVERIFY(vm.moveTaskOrder(idA, 1));
    QCOMPARE(titles(), (QStringList{QStringLiteral("第一天B"), QStringLiteral("第一天A"),
                                    QStringLiteral("第二天C"), QStringLiteral("第二天D")}));
    QVERIFY(vm.moveTaskOrder(idA, -1));
    QCOMPARE(titles(), (QStringList{QStringLiteral("第一天A"), QStringLiteral("第一天B"),
                                    QStringLiteral("第二天C"), QStringLiteral("第二天D")}));

    // 跨天也能动（按平铺顺序），且 day 字段不被篡改。
    QVERIFY(vm.moveTaskOrder(idA, 1));
    QVERIFY(vm.moveTaskOrder(idA, 1)); // A 从第 1 天挪过 B，再和 C 交换
    QCOMPARE(titles(), (QStringList{QStringLiteral("第一天B"), QStringLiteral("第二天C"),
                                    QStringLiteral("第一天A"), QStringLiteral("第二天D")}));
    QVERIFY(vm.moveTaskOrder(idD, -1));
    QCOMPARE(titles(), (QStringList{QStringLiteral("第一天B"), QStringLiteral("第二天C"),
                                    QStringLiteral("第二天D"), QStringLiteral("第一天A")}));
    QCOMPARE(field(QStringLiteral("SELECT day FROM tasks WHERE id=%1").arg(idA)), dayA);
    QCOMPARE(field(QStringLiteral("SELECT day FROM tasks WHERE id=%1").arg(idB)), dayB);
    QCOMPARE(field(QStringLiteral("SELECT day FROM tasks WHERE id=%1").arg(idC)), dayC);
    QCOMPARE(field(QStringLiteral("SELECT day FROM tasks WHERE id=%1").arg(idD)), dayD);

    // 边界不变、非法 offset / 不存在 id 报错。
    QVERIFY(vm.moveTaskOrder(idB, -1)); // 已在首行
    QCOMPARE(titles(), (QStringList{QStringLiteral("第一天B"), QStringLiteral("第二天C"),
                                    QStringLiteral("第二天D"), QStringLiteral("第一天A")}));
    QVERIFY(vm.moveTaskOrder(idA, 1)); // 已在末行
    QCOMPARE(titles(), (QStringList{QStringLiteral("第一天B"), QStringLiteral("第二天C"),
                                    QStringLiteral("第二天D"), QStringLiteral("第一天A")}));
    QVERIFY(!vm.moveTaskOrder(idA, 2));
    QVERIFY(!vm.error().isEmpty());
    vm.clearError();
    QVERIFY(!vm.moveTaskOrder(999999, -1));
    QVERIFY(!vm.error().isEmpty());
    vm.clearError();

    // 手动顺序落 meta（当前周期 key），重开 ViewModel 仍保持。
    QVERIFY(field(QStringLiteral("SELECT value FROM meta WHERE key = 'unit_manual_order_v030'"))
                .contains(QStringLiteral("\"key\":\"2026-12-17\"")));
    {
        TodayViewModel reopened(dbPath);
        QVERIFY(reopened.setTodayForTests(QDate(2026, 12, 18)));
        QStringList reopenedTitles;
        for (const QVariant &v : reopened.tasks())
            reopenedTitles << v.toMap().value(QStringLiteral("title")).toString();
        QCOMPARE(reopenedTitles, (QStringList{QStringLiteral("第一天B"), QStringLiteral("第二天C"),
                                              QStringLiteral("第二天D"), QStringLiteral("第一天A")}));
    }

    // 设为下一步：B 先标完成（在前面不动），把 A（第 4 行）提到第一件未完成的位置（C 的位置）。
    QVERIFY(vm.toggleTask(idB));
    QVERIFY(vm.promoteTaskNext(idA));
    QCOMPARE(titles(), (QStringList{QStringLiteral("第一天B"), QStringLiteral("第一天A"),
                                    QStringLiteral("第二天C"), QStringLiteral("第二天D")}));
    QVERIFY(vm.tasks().at(0).toMap().value(QStringLiteral("done")).toBool());
    QVERIFY(!vm.tasks().at(0).toMap().value(QStringLiteral("current")).toBool());
    QVERIFY(vm.tasks().at(1).toMap().value(QStringLiteral("current")).toBool());
    QVERIFY(vm.promoteTaskNext(idA)); // 已是下一步：不变
    QCOMPARE(titles(), (QStringList{QStringLiteral("第一天B"), QStringLiteral("第一天A"),
                                    QStringLiteral("第二天C"), QStringLiteral("第二天D")}));
    QVERIFY(!vm.promoteTaskNext(idB)); // 已完成不能设为下一步
    QVERIFY(vm.error().contains(QStringLiteral("已完成")));
    QVERIFY(!vm.promoteTaskNext(999999));
    vm.clearError();
    QCOMPARE(field(QStringLiteral("SELECT day FROM tasks WHERE id=%1").arg(idA)), dayA);

    // 逾期后排序 / 设为下一步按现有守卫拒绝。
    QVERIFY(vm.setTodayForTests(QDate(2026, 12, 20))); // 第 4 天：逾期
    QVERIFY(vm.overdue());
    QVERIFY(!vm.moveTaskOrder(idA, 1));
    QVERIFY(vm.error().contains(QStringLiteral("逾期")));
    vm.clearError();
    QVERIFY(!vm.promoteTaskNext(idC));
    QVERIFY(vm.error().contains(QStringLiteral("逾期")));
    QCOMPARE(titles(), (QStringList{QStringLiteral("第一天B"), QStringLiteral("第一天A"),
                                    QStringLiteral("第二天C"), QStringLiteral("第二天D")}));
}

// v0.30：上一轮承接——单条认领划掉 / 同名跳过也划掉 / 收起持久化 / 逾期拒绝 / 换周期键不误伤新一轮。
void TodayStoreTest::carryOverClaimCollapsePersistence()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    TodayViewModel vm(dbPath);
    QVERIFY(vm.setTodayForTests(QDate(2026, 12, 17)));
    QVERIFY(vm.addTask(QStringLiteral("上轮任务甲")));
    QVERIFY(vm.addTask(QStringLiteral("上轮任务乙")));
    QVERIFY(vm.addTask(QStringLiteral("上轮任务丙")));
    QVERIFY(vm.addTask(QStringLiteral("上轮做完的")));
    int id甲 = 0;
    int id做完 = 0;
    for (const QVariant &v : vm.tasks()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("title")).toString() == QStringLiteral("上轮任务甲"))
            id甲 = m.value(QStringLiteral("id")).toInt();
        if (m.value(QStringLiteral("title")).toString() == QStringLiteral("上轮做完的"))
            id做完 = m.value(QStringLiteral("id")).toInt();
    }
    QVERIFY(vm.setTaskPurpose(id甲, QStringLiteral("甲的目的")));
    QVERIFY(vm.toggleTask(id做完));

    // 第 4 天逾期结算：上一轮未完成 3 条进入承接（已完成的不算）。
    QVERIFY(vm.setTodayForTests(QDate(2026, 12, 20)));
    QVERIFY(vm.overdue());
    CycleSettlement snap;
    QVERIFY(vm.snapshotCurrentCycle(&snap));
    QVERIFY(vm.finishSettlement(snap, QStringLiteral("overdue"), QStringLiteral("上一轮日报"),
                                QStringLiteral("测试"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)));
    QVERIFY(vm.hasCarryOver());
    QCOMPARE(vm.carryOverCount(), 3);
    QCOMPARE(vm.carryOverItems().size(), 3);
    QVERIFY(!vm.carryOverCollapsed());
    QMap<QString, QVariantMap> byTitle;
    for (const QVariant &v : vm.carryOverItems()) {
        const QVariantMap m = v.toMap();
        byTitle.insert(m.value(QStringLiteral("title")).toString(), m);
        QVERIFY(m.value(QStringLiteral("archiveId")).toLongLong() > 0);
    }
    QVERIFY(byTitle.contains(QStringLiteral("上轮任务甲")));
    QVERIFY(byTitle.contains(QStringLiteral("上轮任务乙")));
    QVERIFY(byTitle.contains(QStringLiteral("上轮任务丙")));
    QCOMPARE(byTitle.value(QStringLiteral("上轮任务甲")).value(QStringLiteral("purpose")).toString(),
             QStringLiteral("甲的目的"));
    QCOMPARE(byTitle.value(QStringLiteral("上轮任务甲")).value(QStringLiteral("displayTitle")).toString(),
             QStringLiteral("甲的目的"));
    const qint64 aid甲 = byTitle.value(QStringLiteral("上轮任务甲")).value(QStringLiteral("archiveId")).toLongLong();
    const qint64 aid乙 = byTitle.value(QStringLiteral("上轮任务乙")).value(QStringLiteral("archiveId")).toLongLong();
    const qint64 aid丙 = byTitle.value(QStringLiteral("上轮任务丙")).value(QStringLiteral("archiveId")).toLongLong();

    // 本轮先写一条同名「上轮任务乙」→ 单条认领甲成功；认领乙被同名跳过，但两条都划掉。
    QVERIFY(vm.addTask(QStringLiteral("上轮任务乙")));
    QVariantMap res = vm.claimCarryOverItems(QVariantList{QVariant(aid甲)});
    QVERIFY(res.value(QStringLiteral("ok")).toBool());
    QCOMPARE(res.value(QStringLiteral("added")).toInt(), 1);
    QCOMPARE(res.value(QStringLiteral("skipped")).toInt(), 0);
    QCOMPARE(res.value(QStringLiteral("message")).toString(), QStringLiteral("已把 1 条放进清单末尾。"));
    QCOMPARE(vm.carryOverCount(), 2);
    QCOMPARE(vm.carryOverItems().size(), 2);
    QCOMPARE(vm.total(), 2);
    {
        const QVariantMap last = vm.tasks().last().toMap();
        QCOMPARE(last.value(QStringLiteral("title")).toString(), QStringLiteral("上轮任务甲"));
        QCOMPARE(last.value(QStringLiteral("purpose")).toString(), QStringLiteral("甲的目的"));
        QCOMPARE(last.value(QStringLiteral("source")).toString(), QStringLiteral("manual"));
    }
    res = vm.claimCarryOverItems(QVariantList{QVariant(aid乙)});
    QVERIFY(res.value(QStringLiteral("ok")).toBool());
    QCOMPARE(res.value(QStringLiteral("added")).toInt(), 0);
    QCOMPARE(res.value(QStringLiteral("skipped")).toInt(), 1);
    QCOMPARE(res.value(QStringLiteral("message")).toString(), QStringLiteral("这些在清单里都已经有了，没有重复添加。"));
    QCOMPARE(vm.total(), 2); // 没有重复插入
    QCOMPARE(vm.carryOverCount(), 1);
    QCOMPARE(vm.carryOverItems().size(), 1);
    QCOMPARE(vm.carryOverItems().first().toMap().value(QStringLiteral("title")).toString(), QStringLiteral("上轮任务丙"));
    QCOMPARE(vm.tasks().at(0).toMap().value(QStringLiteral("title")).toString(), QStringLiteral("上轮任务乙")); // 原清单里的不在末尾重复

    // 全部放入：剩余丙加入末尾，承接消失，旧 handled_key 同步写上。
    res = vm.claimAllCarryOver();
    QVERIFY(res.value(QStringLiteral("ok")).toBool());
    QCOMPARE(res.value(QStringLiteral("added")).toInt(), 1);
    QCOMPARE(vm.carryOverCount(), 0);
    QVERIFY(!vm.hasCarryOver());
    QCOMPARE(vm.total(), 3);
    QCOMPARE(vm.tasks().last().toMap().value(QStringLiteral("title")).toString(), QStringLiteral("上轮任务丙"));
    {
        QString metaVal;
        const QString conn = QStringLiteral("pose_carry_meta_1");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
            db.setDatabaseName(dbPath);
            if (db.open()) {
                QSqlQuery q(db);
                if (q.exec(QStringLiteral("SELECT value FROM meta WHERE key='carry_over_handled_key'")) && q.next())
                    metaVal = q.value(0).toString();
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(conn);
        QCOMPARE(metaVal, vm.lastClosedKey());
    }
    {
        TodayViewModel reopened(dbPath);
        QVERIFY(reopened.setTodayForTests(QDate(2026, 12, 20)));
        QVERIFY(!reopened.hasCarryOver());
    }

    // 再结束一轮（换 lastClosedKey）→ 上一轮残留的认领/收起标记不影响新一轮承接。
    QVERIFY(vm.setTodayForTests(QDate(2026, 12, 21)));
    CycleSettlement snap2;
    QVERIFY(vm.snapshotCurrentCycle(&snap2));
    QVERIFY(vm.finishSettlement(snap2, QStringLiteral("manual"), QStringLiteral("第二轮日报"),
                                QStringLiteral("测试"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate),
                                true)); // 允许未完成的手动提前结束
    QVERIFY(vm.hasCarryOver());
    QCOMPARE(vm.carryOverCount(), 3);
    QCOMPARE(vm.carryOverItems().size(), 3);

    // 收起状态落库：重开仍保持收起；认领一条后重开仍记得已认领。
    vm.setCarryOverCollapsed(true);
    QVERIFY(vm.carryOverCollapsed());
    QVERIFY(vm.hasCarryOver());
    qint64 aidNext = 0;
    {
        TodayViewModel vm3(dbPath);
        QVERIFY(vm3.setTodayForTests(QDate(2026, 12, 21)));
        QVERIFY(vm3.hasCarryOver());
        QVERIFY(vm3.carryOverCollapsed());
        QCOMPARE(vm3.carryOverCount(), 3);
        QCOMPARE(vm3.carryOverItems().size(), 3);
        aidNext = vm3.carryOverItems().first().toMap().value(QStringLiteral("archiveId")).toLongLong();
        vm3.setCarryOverCollapsed(false);
        QVERIFY(!vm3.carryOverCollapsed());
        res = vm3.claimCarryOverItems(QVariantList{QVariant(aidNext)});
        QVERIFY(res.value(QStringLiteral("ok")).toBool());
        QCOMPARE(res.value(QStringLiteral("added")).toInt(), 1);
    }
    {
        TodayViewModel vm4(dbPath);
        QVERIFY(vm4.setTodayForTests(QDate(2026, 12, 21)));
        QCOMPARE(vm4.carryOverCount(), 2);
        QCOMPARE(vm4.carryOverItems().size(), 2);
        QVERIFY(!vm4.carryOverCollapsed());
        // 收起后再收起，跨重开保持。
        vm4.setCarryOverCollapsed(true);
        TodayViewModel vm5(dbPath);
        QVERIFY(vm5.setTodayForTests(QDate(2026, 12, 21)));
        QVERIFY(vm5.carryOverCollapsed());
        vm5.setCarryOverCollapsed(false);
        QVERIFY(!vm5.carryOverCollapsed());

        // 当前周期逾期：认领被拒绝且不写库（任务数/剩余条数不变）。
        vm5.setTodayForTests(QDate(2026, 12, 24)); // 周期 12/21–12/23 的第 4 天：逾期
        QVERIFY(vm5.overdue());
        const int totalBefore = vm5.total();
        const qint64 aidLeft = vm5.carryOverItems().first().toMap().value(QStringLiteral("archiveId")).toLongLong();
        res = vm5.claimCarryOverItems(QVariantList{QVariant(aidLeft)});
        QVERIFY(!res.value(QStringLiteral("ok")).toBool());
        QCOMPARE(res.value(QStringLiteral("added")).toInt(), 0);
        QVERIFY(res.value(QStringLiteral("message")).toString().contains(QStringLiteral("逾期")));
        QCOMPARE(vm5.total(), totalBefore);
        TodayViewModel vm6(dbPath);
        QVERIFY(vm6.setTodayForTests(QDate(2026, 12, 21))); // 回到不逾期
        QCOMPARE(vm6.carryOverCount(), 2); // 拒绝时没有写认领标记
    }
}

void TodayStoreTest::externalLockBusyTimeoutAndCorruptMeta()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));

    TodayStore store(dbPath);
    QString err;
    QVERIFY(store.open(&err));
    QVERIFY(store.addTask(QStringLiteral("原有任务A")) > 0);
    QVERIFY(store.addTask(QStringLiteral("原有任务B")) > 0);

    // Corrupted manual order meta -> tasks still all returned
    {
        QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("tst_corrupt_meta_conn"));
        raw.setDatabaseName(dbPath);
        QVERIFY(raw.open());
        {
            QSqlQuery q(raw);
            QVERIFY(q.exec(QStringLiteral("INSERT OR REPLACE INTO meta(key,value) VALUES('unit_manual_order_v030','{broken json')")));
        }
        raw.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("tst_corrupt_meta_conn"));
    QCOMPARE(store.tasksForUnit().size(), 2);

    // External exclusive lock -> bounded wait (<6s), Chinese friendly message, no crash, works after unlock
    {
        QSqlDatabase ldb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("tst_lock_conn"));
        ldb.setDatabaseName(dbPath);
        QVERIFY(ldb.open());
        {
            QSqlQuery q(ldb);
            QVERIFY(q.exec(QStringLiteral("PRAGMA busy_timeout=0")));
            QVERIFY(q.exec(QStringLiteral("BEGIN EXCLUSIVE")));
        }
        QElapsedTimer timer;
        timer.start();
        const qint64 newId = store.addTask(QStringLiteral("锁内写入"), &err);
        const qint64 ms = timer.elapsed();
        QVERIFY(newId < 0);
        QVERIFY2(err.contains(QStringLiteral("占用")), qPrintable(err));
        QVERIFY2(ms < 6000, qPrintable(QStringLiteral("lock wait too long: %1ms").arg(ms)));
        {
            QSqlQuery q(ldb);
            QVERIFY(q.exec(QStringLiteral("ROLLBACK")));
        }
        ldb.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("tst_lock_conn"));

    const int afterId = store.addTask(QStringLiteral("解锁后写入"), &err);
    QVERIFY2(afterId > 0, qPrintable(err));
    store.close();
}

void TodayStoreTest::carryOverInvalidIdsAndExtremeAnchorGuard()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));

    // 1) claimCarryOverItems 传空列表或全是非法 id 时绝不触发「全部认领」；claimAllCarryOver 仍正常全认领。
    {
        TodayViewModel vm(dbPath);
        QVERIFY(vm.setTodayForTests(QDate(2026, 12, 17)));
        QVERIFY(vm.addTask(QStringLiteral("上轮甲")));
        QVERIFY(vm.addTask(QStringLiteral("上轮乙")));
        QVERIFY(vm.setTodayForTests(QDate(2026, 12, 20)));
        QVERIFY(vm.overdue());
        CycleSettlement snap;
        QVERIFY(vm.snapshotCurrentCycle(&snap));
        QVERIFY(vm.finishSettlement(snap, QStringLiteral("overdue"), QStringLiteral("日报"),
                                    QStringLiteral("测试"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)));
        QVERIFY(vm.hasCarryOver());
        QCOMPARE(vm.carryOverCount(), 2);
        const int baseTotal = vm.total();

        const QVariantMap rBad = vm.claimCarryOverItems(QVariantList{QVariant(0), QVariant(-3), QVariant(QStringLiteral("abc"))});
        QVERIFY(!rBad.value(QStringLiteral("ok")).toBool());
        QCOMPARE(rBad.value(QStringLiteral("added")).toInt(), 0);
        QCOMPARE(vm.total(), baseTotal);
        QCOMPARE(vm.carryOverCount(), 2);

        const QVariantMap rEmpty = vm.claimCarryOverItems(QVariantList());
        QCOMPARE(rEmpty.value(QStringLiteral("added")).toInt(), 0);
        QCOMPARE(vm.total(), baseTotal);
        QCOMPARE(vm.carryOverCount(), 2);

        const QVariantMap rAll = vm.claimAllCarryOver();
        QVERIFY(rAll.value(QStringLiteral("ok")).toBool());
        QCOMPARE(rAll.value(QStringLiteral("added")).toInt(), 2);
        QCOMPARE(vm.total(), baseTotal + 2);
    }

    // 2) 污染的极端未来锚点 9999-12-31：addDays(2) 不溢出、unitEnd 有效、周期范围文案非空。
    {
        const QString extremeDb = dir.filePath(QStringLiteral("extreme.db"));
        {
            TodayStore seed(extremeDb);
            QString err;
            QVERIFY2(seed.open(&err), qPrintable(err));
            QVERIFY2(seed.addTask(QStringLiteral("锚点任务")) > 0, qPrintable(err));
            seed.close();
        }
        {
            QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("tst_extreme_anchor_conn"));
            raw.setDatabaseName(extremeDb);
            QVERIFY(raw.open());
            {
                QSqlQuery q(raw);
                QVERIFY(q.exec(QStringLiteral("INSERT OR REPLACE INTO meta(key,value) VALUES('unit_anchor','9999-12-31')")));
            }
            raw.close();
        }
        QSqlDatabase::removeDatabase(QStringLiteral("tst_extreme_anchor_conn"));

        TodayViewModel vm(extremeDb);
        QVERIFY(vm.unitStart().isValid());
        QVERIFY(vm.unitStart().addDays(2).isValid());
        QVERIFY(!vm.unitRangeLabel().isEmpty());
        QVERIFY2(vm.tasks().size() == 1,
                 qPrintable(QStringLiteral("start=%1 range=%2 err=%3 storeErr=%4 total=%5")
                                    .arg(vm.unitStart().toString(Qt::ISODate), vm.unitRangeLabel(), vm.error(), vm.storageError())
                                    .arg(vm.total())));
    }
}

QTEST_GUILESS_MAIN(TodayStoreTest)
#include "tst_today.moc"
