#include <QtTest>
#include <QDate>
#include <QDateTime>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>

#include "AchievementViewModel.h"
#include "GoalStore.h"
#include <QVariantMap>
#include "TodayViewModel.h"

namespace {

QString insertTask(QSqlDatabase &db, const QString &day, const QString &title, int pos, bool done,
                   const QString &doneDay, const QString &source = QStringLiteral("manual"))
{
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "INSERT INTO tasks(day, title, position, done_at, done_day, source, created_at) "
        "VALUES(?, ?, ?, ?, ?, ?, ?)"));
    q.addBindValue(day);
    q.addBindValue(title);
    q.addBindValue(pos);
    q.addBindValue(done ? QDateTime(QDate::fromString(doneDay, Qt::ISODate), QTime(10, 0), Qt::UTC).toString(Qt::ISODate) : QVariant());
    q.addBindValue(done ? QVariant(doneDay) : QVariant());
    q.addBindValue(source);
    q.addBindValue(QStringLiteral("2026-12-20T00:00:00Z"));
    if (!q.exec())
        return QStringLiteral("insert task failed: ") + q.lastError().text();
    return QString();
}

QString insertArchive(QSqlDatabase &db, const QString &key, const QString &title, const QString &day,
                      int pos, bool done, const QString &tag, const QString &source = QStringLiteral("manual"))
{
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "INSERT INTO cycle_archive(cycle_key, title, day, position, done, done_day, tag, created_at, archived_at, source) "
        "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"));
    q.addBindValue(key);
    q.addBindValue(title);
    q.addBindValue(day);
    q.addBindValue(pos);
    q.addBindValue(done ? 1 : 0);
    q.addBindValue(done ? QVariant(day) : QVariant());
    q.addBindValue(tag.isNull() ? QStringLiteral("") : tag);
    q.addBindValue(QStringLiteral("2026-12-19T00:00:00Z"));
    q.addBindValue(QStringLiteral("2026-12-19T12:00:00Z"));
    q.addBindValue(source);
    if (!q.exec())
        return QStringLiteral("insert archive failed: ") + q.lastError().text();
    return QString();
}

bool upsertLog(QSqlDatabase &db, const QString &key, const QString &content)
{
    QSqlQuery q(db);
    q.prepare(QStringLiteral(
        "INSERT INTO unit_logs(unit_key, content, model_label, generated_at) VALUES(?, ?, ?, ?)"));
    q.addBindValue(key);
    q.addBindValue(content);
    q.addBindValue(QStringLiteral("mock · model"));
    q.addBindValue(QStringLiteral("2026-12-19T12:00:00Z"));
    return q.exec();
}

} // namespace

class TstAchievements : public QObject
{
    Q_OBJECT

private slots:
    void countsCyclesAndLogs();
    void completedGoalsIncludeArchivedAndOnlyStage();
    void emptyDatabaseIsZero();
    void currentCycleAndZeroDoneHidden();
    void actualRangeAndPurposeShown();
};

void TstAchievements::actualRangeAndPurposeShown()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("ach-range.db"));
    {
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 17)));
        QVERIFY(today.addTask(QStringLiteral("手抄代码模板三遍")));
        QVERIFY(today.addTask(QStringLiteral("背 20 个单词")));
        const int id1 = today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt();
        QVERIFY(today.setTaskPurpose(id1, QStringLiteral("记住代码模板")));
        for (const QVariant &v : today.tasks())
            QVERIFY(today.toggleTask(v.toMap().value(QStringLiteral("id")).toInt()));

        // 第 1 天全部完成，第 2 天（12/18）主动提前结束 → 真实区间 12/17..12/18（2 天，非名义 3 天）。
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 18)));
        CycleSettlement snap;
        QVERIFY(today.snapshotCurrentCycle(&snap));
        QVERIFY(today.finishSettlement(snap, QStringLiteral("manual"), QStringLiteral("两天完成的日报"),
                                       QStringLiteral("本地测试"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)));
    }
    {
        AchievementViewModel ach(dbPath);
        QCOMPARE(ach.cycles().size(), 1);
        const QVariantMap cyc = ach.cycles().first().toMap();
        QCOMPARE(cyc.value(QStringLiteral("rangeLabel")).toString(), QStringLiteral("12月17日-12月18日"));
        QCOMPARE(cyc.value(QStringLiteral("doneCount")).toInt(), 2);
        QCOMPARE(ach.completedTaskCount(), 2);
        bool sawPurpose = false;
        for (const QVariant &v : cyc.value(QStringLiteral("tasks")).toList()) {
            const QVariantMap t = v.toMap();
            if (t.value(QStringLiteral("purpose")).toString() == QStringLiteral("记住代码模板")) {
                sawPurpose = true;
                QCOMPARE(t.value(QStringLiteral("displayTitle")).toString(), QStringLiteral("记住代码模板"));
            }
        }
        QVERIFY(sawPurpose);
    }
}


void TstAchievements::countsCyclesAndLogs()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("achievements.db"));

    // TodayViewModel 建立 tasks / cycle_archive / unit_logs / meta 等表并设置当前周期锚点。
    TodayViewModel today(dbPath);
    QVERIFY2(today.setTodayForTests(QDate(2026, 12, 20)), qPrintable(today.error()));

    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("ach_seed"));
    db.setDatabaseName(dbPath);
    QVERIFY2(db.open(), qPrintable(db.lastError().text()));

    // 当前周期（2026-12-20 .. 12-22）：3 条，完成 2 条（1st / 2nd）。
    QVERIFY(insertTask(db, QStringLiteral("2026-12-20"), QStringLiteral("手写 A"), 0, true, QStringLiteral("2026-12-20")).isEmpty());
    QVERIFY(insertTask(db, QStringLiteral("2026-12-20"), QStringLiteral("手写 B"), 1, false, QStringLiteral("2026-12-20")).isEmpty());
    QVERIFY(insertTask(db, QStringLiteral("2026-12-21"), QStringLiteral("AI 任务 C"), 0, true, QStringLiteral("2026-12-21"), QStringLiteral("assistant")).isEmpty());

    // 已结算周期 12-17#1：3 条，完成 2 条；有 AI 日报。
    QVERIFY(insertArchive(db, QStringLiteral("2026-12-17#1"), QStringLiteral("旧任务 1"), QStringLiteral("2026-12-17"), 0, true, QStringLiteral("1st")).isEmpty());
    QVERIFY(insertArchive(db, QStringLiteral("2026-12-17#1"), QStringLiteral("旧任务 2"), QStringLiteral("2026-12-18"), 1, true, QStringLiteral("2nd"), QStringLiteral("assistant")).isEmpty());
    QVERIFY(insertArchive(db, QStringLiteral("2026-12-17#1"), QStringLiteral("旧任务 3"), QStringLiteral("2026-12-18"), 2, false, QString()).isEmpty());
    QVERIFY(upsertLog(db, QStringLiteral("2026-12-17#1"), QStringLiteral("这是 12-17 的 AI 日报。\n第二段。")));
    // 已结算周期 12-14#1：1 条完成；无日报。
    QVERIFY(insertArchive(db, QStringLiteral("2026-12-14#1"), QStringLiteral("旧任务 0"), QStringLiteral("2026-12-14"), 0, true, QStringLiteral("1st")).isEmpty());
    // 已结算但一条都没完成的周期（对应真实库里「9 条 · 完成 0」那种）：不进成就。
    QVERIFY(insertArchive(db, QStringLiteral("2026-12-11#1"), QStringLiteral("没做 A"), QStringLiteral("2026-12-11"), 0, false, QString()).isEmpty());
    QVERIFY(insertArchive(db, QStringLiteral("2026-12-11#1"), QStringLiteral("没做 B"), QStringLiteral("2026-12-12"), 1, false, QString()).isEmpty());
    QVERIFY(upsertLog(db, QStringLiteral("2026-12-11#1"), QStringLiteral("逾期日报：都没做。")));
    db.close();
    QSqlDatabase::removeDatabase(QStringLiteral("ach_seed"));

    AchievementViewModel vm(dbPath);
    QVERIFY2(vm.error().isEmpty(), qPrintable(vm.error()));
    // 成就只统计已结算周期：3 = 归档完成 3；当前周期完成的 2 条不计入。
    QCOMPARE(vm.completedTaskCount(), 3);
    QCOMPARE(vm.longTermCount(), 0);
    const QVariantList cycles = vm.cycles();
    QCOMPARE(cycles.size(), 2);
    // 0 完成的周期 12-11#1 不出现；列出的每个周期都至少完成 1 条。
    for (const QVariant &v : cycles) {
        const QVariantMap c = v.toMap();
        QVERIFY(c.value(QStringLiteral("doneCount")).toInt() > 0);
        QVERIFY(c.value(QStringLiteral("key")).toString() != QStringLiteral("2026-12-11#1"));
    }

    // 最新在前：12-17#1 → 12-14#1；当前周期（2026-12-20..22，已完成 2 条）不统计、不出现。
    for (const QVariant &v : cycles) {
        const QVariantMap c = v.toMap();
        QVERIFY(c.value(QStringLiteral("key")).toString() != QStringLiteral("__current__"));
        QVERIFY(!c.value(QStringLiteral("isCurrent")).toBool());
    }
    const QVariantMap c17 = cycles.at(0).toMap();
    QCOMPARE(c17.value(QStringLiteral("key")).toString(), QStringLiteral("2026-12-17#1"));
    QCOMPARE(c17.value(QStringLiteral("rangeLabel")).toString(), QStringLiteral("12月17日-12月19日"));
    QCOMPARE(c17.value(QStringLiteral("isCurrent")).toBool(), false);
    QCOMPARE(c17.value(QStringLiteral("doneCount")).toInt(), 2);
    QCOMPARE(c17.value(QStringLiteral("totalCount")).toInt(), 3);
    QCOMPARE(c17.value(QStringLiteral("report")).toString(), QStringLiteral("这是 12-17 的 AI 日报。\n第二段。"));
    const QVariantList t17 = c17.value(QStringLiteral("tasks")).toList();
    QCOMPARE(t17.size(), 3);
    QCOMPARE(t17.at(1).toMap().value(QStringLiteral("assistant")).toBool(), true);
    QCOMPARE(t17.at(2).toMap().value(QStringLiteral("done")).toBool(), false);

    const QVariantMap c14 = cycles.at(1).toMap();
    QCOMPARE(c14.value(QStringLiteral("rangeLabel")).toString(), QStringLiteral("12月14日-12月16日"));
    QCOMPARE(c14.value(QStringLiteral("doneCount")).toInt(), 1);
    QCOMPARE(c14.value(QStringLiteral("report")).toString(), QString());

    // 只读：再刷新一次数字不变。
    vm.refresh();
    QCOMPARE(vm.completedTaskCount(), 3);
    QCOMPARE(vm.cycles().size(), 2);
}

void TstAchievements::completedGoalsIncludeArchivedAndOnlyStage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("achievements-goals.db"));

    // GoalStore 建 goal_documents 表。
    GoalStore store(dbPath);
    QString err;
    QVERIFY2(store.open(&err), qPrintable(err));

    GoalDocument a;
    a.title = QStringLiteral("阶段目标 A（已归档）");
    a.kind = 0;
    a.sourceName = QStringLiteral("手写");
    a.content = QStringLiteral("阶段目标 A 的完整正文第一行\n第二行。");
    const qint64 idA = store.create(a, &err);
    QVERIFY2(idA > 0, qPrintable(err));
    GoalDocument b;
    b.title = QStringLiteral("阶段目标 B（在列表里）");
    b.kind = 0;
    b.sourceName = QStringLiteral("手写");
    b.content = QStringLiteral("阶段目标 B 的正文。");
    const qint64 idB = store.create(b, &err);
    QVERIFY2(idB > 0, qPrintable(err));
    GoalDocument c;
    c.title = QStringLiteral("阶段目标 C（未完成）");
    c.kind = 0;
    c.sourceName = QStringLiteral("手写");
    c.content = QStringLiteral("还没做完。");
    const qint64 idC = store.create(c, &err);
    QVERIFY2(idC > 0, qPrintable(err));
    GoalDocument d;
    d.title = QStringLiteral("展望目标 D（完成也不算）");
    d.kind = 1;
    d.sourceName = QStringLiteral("手写");
    d.content = QStringLiteral("长远方向。");
    const qint64 idD = store.create(d, &err);
    QVERIFY2(idD > 0, qPrintable(err));

    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("ach_goals_seed"));
    db.setDatabaseName(dbPath);
    QVERIFY2(db.open(), qPrintable(db.lastError().text()));
    {
        QSqlQuery q(db);
        q.prepare(QStringLiteral("UPDATE goal_documents SET completed_at = ?, archived_at = ? WHERE id = ?"));
        q.addBindValue(QStringLiteral("2026-12-18T02:00:00Z"));
        q.addBindValue(QStringLiteral("2026-12-19T01:00:00Z"));
        q.addBindValue(idA);
        QVERIFY(q.exec());
        q.prepare(QStringLiteral("UPDATE goal_documents SET completed_at = ? WHERE id = ?"));
        q.addBindValue(QStringLiteral("2026-12-20T02:30:00Z"));
        q.addBindValue(idB);
        QVERIFY(q.exec());
        q.prepare(QStringLiteral("UPDATE goal_documents SET completed_at = ? WHERE id = ?"));
        q.addBindValue(QStringLiteral("2026-12-20T03:00:00Z"));
        q.addBindValue(idD);
        QVERIFY(q.exec());
    }
    db.close();
    QSqlDatabase::removeDatabase(QStringLiteral("ach_goals_seed"));

    AchievementViewModel vm(dbPath);
    QCOMPARE(vm.achievedGoalCount(), 2); // 含已归档的 A + B；未完成 C、展望 D 不算
    const QVariantList goals = vm.completedGoals();
    QCOMPARE(goals.size(), 2);
    // 按完成时间倒序：B（12-20）在前，A（12-18）在后
    QCOMPARE(goals.at(0).toMap().value(QStringLiteral("title")).toString(), QStringLiteral("阶段目标 B（在列表里）"));
    QCOMPARE(goals.at(1).toMap().value(QStringLiteral("title")).toString(), QStringLiteral("阶段目标 A（已归档）"));
    QCOMPARE(goals.at(1).toMap().value(QStringLiteral("content")).toString(),
             QStringLiteral("阶段目标 A 的完整正文第一行\n第二行。"));
    QVERIFY(!goals.at(0).toMap().value(QStringLiteral("completedLabel")).toString().isEmpty());
    QVERIFY(!goals.at(1).toMap().value(QStringLiteral("completedLabel")).toString().isEmpty());
}

void TstAchievements::emptyDatabaseIsZero()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("achievements-empty.db"));
    TodayViewModel today(dbPath); // 只建表
    QVERIFY2(today.setTodayForTests(QDate(2026, 12, 20)), qPrintable(today.error()));
    AchievementViewModel vm(dbPath);
    QCOMPARE(vm.completedTaskCount(), 0);
    QCOMPARE(vm.achievedGoalCount(), 0);
    QCOMPARE(vm.longTermCount(), 0);
    QCOMPARE(vm.cycles().size(), 0);
    QCOMPARE(vm.completedGoals().size(), 0);
}

// v0.22 修复（用户口径）：成就只统计已结算周期；当前周期不统计；已结算但 0 完成的周期也不进成就。
void TstAchievements::currentCycleAndZeroDoneHidden()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("achievements-zero.db"));
    TodayViewModel today(dbPath);
    QVERIFY2(today.setTodayForTests(QDate(2026, 12, 20)), qPrintable(today.error()));

    QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("ach_zero_seed"));
    db.setDatabaseName(dbPath);
    QVERIFY2(db.open(), qPrintable(db.lastError().text()));
    // 当前周期：2 条任务，一条都没完成 → 当前周期不进成就。
    QVERIFY(insertTask(db, QStringLiteral("2026-12-20"), QStringLiteral("当前手写 1"), 0, false, QString()).isEmpty());
    QVERIFY(insertTask(db, QStringLiteral("2026-12-21"), QStringLiteral("当前手写 2"), 1, false, QString()).isEmpty());
    // 已结算周期 12-11#1：3 条全没完成 + 有日报 → 不进成就。
    QVERIFY(insertArchive(db, QStringLiteral("2026-12-11#1"), QStringLiteral("没做 1"), QStringLiteral("2026-12-11"), 0, false, QString()).isEmpty());
    QVERIFY(insertArchive(db, QStringLiteral("2026-12-11#1"), QStringLiteral("没做 2"), QStringLiteral("2026-12-12"), 1, false, QString()).isEmpty());
    QVERIFY(insertArchive(db, QStringLiteral("2026-12-11#1"), QStringLiteral("没做 3"), QStringLiteral("2026-12-12"), 2, false, QString()).isEmpty());
    QVERIFY(upsertLog(db, QStringLiteral("2026-12-11#1"), QStringLiteral("12/11 至 12/13 逾期结算：3 条都没完成。")));
    // 只有日报、没有归档任务的空周期 12-09#1：同样不算成就。
    QVERIFY(upsertLog(db, QStringLiteral("2026-12-09#1"), QStringLiteral("空周期日报。")));
    db.close();
    QSqlDatabase::removeDatabase(QStringLiteral("ach_zero_seed"));

    AchievementViewModel vm(dbPath);
    QVERIFY2(vm.error().isEmpty(), qPrintable(vm.error()));
    QCOMPARE(vm.completedTaskCount(), 0); // 没有完成任何任务
    QCOMPARE(vm.cycles().size(), 0);      // 也就不该有任何周期出现在「完成的任务」里

    // 当前周期完成 1 条 → 成就仍不统计当前周期；要等这一轮结算后才可能进成就。
    {
        QSqlDatabase w = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("ach_zero_write"));
        w.setDatabaseName(dbPath);
        QVERIFY(w.open());
        QSqlQuery q(w);
        QVERIFY(q.exec(QStringLiteral("UPDATE tasks SET done_at='2026-12-21T10:00:00Z', done_day='2026-12-21' WHERE title='当前手写 1'")));
        w.close();
        QSqlDatabase::removeDatabase(QStringLiteral("ach_zero_write"));
    }
    vm.refresh();
    QCOMPARE(vm.completedTaskCount(), 0);
    QCOMPARE(vm.cycles().size(), 0);
}

QTEST_MAIN(TstAchievements)
#include "tst_achievements.moc"
