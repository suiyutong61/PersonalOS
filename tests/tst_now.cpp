// 第二阶段：“现在”页数据源与低成本记录
// 覆盖：下一步选择、完成写进度+分钟、只记分钟不改进度、三类事实只追加、
//       确认执行完成进入待结算、高级模式持久化、无活跃计划空态。
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QSettings>
#include <QSqlError>
#include <QSqlQuery>

#include "application/usecases/goal/GoalUseCases.h"
#include "application/usecases/mel/MelUseCases.h"
#include "database/DatabaseManager.h"
#include "database/Migrations.h"
#include "infrastructure/foundation/QtSystemClock.h"
#include "infrastructure/foundation/QtUidGenerator.h"
#include "infrastructure/persistence/SqlGoalRepository.h"
#include "infrastructure/persistence/SqlMelRepository.h"
#include "infrastructure/persistence/UserProfileBootstrap.h"
#include "presentation/viewmodels/NowViewModel.h"

using namespace PersonOS;

class TstNow : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // 隔离“今天只做一件事”的 QSettings，避免测试写进真实用户设置。
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                           QDir::temp().filePath(QStringLiteral("personos_now_settings")));
        QSettings settings(QStringLiteral("PersonalOS"), QStringLiteral("PersonalOS"));
        settings.clear();
        settings.sync();

        m_path = QDir::temp().filePath(QStringLiteral("personos_now_test.db"));
        QFile::remove(m_path);
        QFile::remove(m_path + QStringLiteral("-wal"));
        QFile::remove(m_path + QStringLiteral("-shm"));
        qputenv("PERSONOS_DB_PATH", m_path.toUtf8());
        QVERIFY2(DatabaseManager::instance().open(),
                 qPrintable(DatabaseManager::instance().lastError()));
        QVERIFY(Infrastructure::ensureStartupSeeded(DatabaseManager::instance().database()));
        QCOMPARE(Migrations::kLatestVersion, 19);

        const auto database = DatabaseManager::instance().database();
        QSqlQuery user(database);
        QVERIFY(user.exec(QStringLiteral("SELECT uid FROM user_profiles_v3 LIMIT 1")));
        QVERIFY(user.next());
        const QString userUid = user.value(0).toString();
        QSqlQuery manifest(database);
        QVERIFY(manifest.exec(QStringLiteral(
            "SELECT uid FROM domain_manifests_v3 WHERE domain_code='learning' LIMIT 1")));
        QVERIFY(manifest.next());
        QSqlQuery version(database);
        QVERIFY(version.exec(QStringLiteral(
            "SELECT v.uid FROM domain_manifest_versions_v3 v "
            "JOIN domain_manifests_v3 m ON m.id=v.manifest_id "
            "WHERE m.domain_code='learning' ORDER BY v.version_no DESC LIMIT 1")));
        QVERIFY(version.next());

        Infrastructure::QtSystemClock clock;
        Infrastructure::QtUidGenerator uids;
        Infrastructure::SqlGoalRepository goalsRepo(database, clock);
        Application::GoalUseCases goals(goalsRepo, uids, clock);
        Application::GoalUseCases::CreateInput gi;
        gi.userId = *Domain::Uid::parse(userUid.toStdString());
        gi.domainManifestId = *Domain::Uid::parse(manifest.value(0).toString().toStdString());
        gi.title = QStringLiteral("现在页集成目标").toStdString();
        gi.desiredLevelJson = "{}";
        gi.userDefinedLevel = true;
        const auto goal = goals.createGoal(gi);
        QVERIFY(goal);

        Infrastructure::SqlMelRepository melRepo(database, clock);
        Application::MelUseCases mels(melRepo, uids, clock);
        Application::MelUseCases::CreateInput mi;
        mi.userId = gi.userId;
        mi.goalId = goal.value().goal.uid;
        mi.manifestVersionId = *Domain::Uid::parse(version.value(0).toString().toStdString());
        mi.title = QStringLiteral("现在页集成计划").toStdString();
        mi.plannedStartAt = "2026-12-14T00:00:00Z";
        mi.plannedEndAt = "2026-12-20T00:00:00Z";
        mi.capacityMin = 120;
        mi.reserveMin = 20;
        mi.rationale = "test";
        Domain::MelTask first;
        first.title = QStringLiteral("读完第一章").toStdString();
        first.description = QStringLiteral("读完并记三点").toStdString();
        first.plannedEffortMin = 30;
        first.required = true;
        Domain::MelTask second;
        second.title = QStringLiteral("做五道练习").toStdString();
        second.description = QStringLiteral("做完并订正").toStdString();
        second.plannedEffortMin = 25;
        second.required = true;
        mi.tasks = {first, second};
        const auto mel = mels.createMelProposal(mi);
        QVERIFY(mel);
        QVERIFY(mels.submitForConfirmation(mel.value().mel.uid, mel.value().mel.revision));
        QVERIFY(mels.confirmAndActivate(mel.value().mel.uid, 2));
        m_melUid = QString::fromStdString(mel.value().mel.uid.value());

        QSqlQuery tasks(database);
        QVERIFY(tasks.exec(QStringLiteral(
            "SELECT uid FROM mel_tasks_v4 ORDER BY sequence_no,id")));
        QVERIFY(tasks.next());
        m_firstTask = tasks.value(0).toString();
        QVERIFY(tasks.next());
        m_secondTask = tasks.value(0).toString();
    }

    void showsNextTask()
    {
        NowViewModel vm;
        vm.refresh();
        QCOMPARE(vm.pageState(), QStringLiteral("ready"));
        QVERIFY(vm.hasActiveMel());
        QCOMPARE(vm.nextTaskTitle(), QStringLiteral("读完第一章"));
        QVERIFY(vm.nextTaskCriteria().contains(QStringLiteral("读完并记三点")));
        QCOMPARE(vm.tasksModel()->rowCount(), 2);
        QVERIFY(!vm.allRequiredDone());
    }

    void completesTaskWithMinutes()
    {
        NowViewModel vm;
        vm.refresh();
        QVERIFY2(vm.recordTask(m_firstTask, true, 25, QStringLiteral("记了三句话")),
                 qPrintable(vm.error()));
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM mel_tasks_v4 WHERE uid='%1' AND state='completed'")
                             .arg(m_firstTask)),
                 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM progress_events_v4 WHERE unit='minutes' AND amount=25")),
                 1);
        QCOMPARE(vm.nextTaskTitle(), QStringLiteral("做五道练习"));
    }

    void minutesOnlyKeepsProgress()
    {
        NowViewModel vm;
        vm.refresh();
        QVERIFY2(vm.recordTask(m_secondTask, false, 15, QStringLiteral("只做了三道")),
                 qPrintable(vm.error()));
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM mel_tasks_v4 WHERE uid='%1' AND progress=0.0")
                             .arg(m_secondTask)),
                 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM progress_events_v4 WHERE unit='minutes' AND amount=15")),
                 1);
    }

    void factsAreAppendOnly()
    {
        NowViewModel vm;
        vm.refresh();
        QVERIFY(vm.recordNoProgress(QStringLiteral("临时有课")));
        QVERIFY(vm.recordRest(40, QStringLiteral("补觉")));
        QVERIFY(vm.recordObstacle(QStringLiteral("时间不足"), QStringLiteral("开会")));
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM daily_facts_v15")), 3);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM daily_facts_v15 WHERE fact_type='rest' AND minutes=40")),
                 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM mel_tasks_v4 WHERE uid='%1' AND progress=0.0")
                             .arg(m_secondTask)),
                 1);
    }

    void oneThingFocusIsLowEnergyAndNonDestructive()
    {
        NowViewModel vm;
        vm.refresh();
        QVERIFY(!vm.oneThingActive());
        QVERIFY2(vm.startOneThing(), qPrintable(vm.error()));
        QVERIFY(vm.oneThingActive());
        QCOMPARE(vm.oneThingTaskUid(), m_secondTask);
        QCOMPARE(vm.oneThingTaskTitle(), QStringLiteral("做五道练习"));
        QCOMPARE(vm.oneThingOptionsModel()->rowCount(), 0);

        // 持久化：新实例仍处于聚焦模式。
        NowViewModel reloaded;
        reloaded.refresh();
        QVERIFY(reloaded.oneThingActive());
        QCOMPARE(reloaded.oneThingTaskUid(), m_secondTask);

        // 只能选未完成的必做任务：已完成的第一件/不存在的都拒绝。
        QVERIFY(!vm.selectOneThingTask(m_firstTask));
        QVERIFY(!vm.error().isEmpty());
        QVERIFY(!vm.selectOneThingTask(QStringLiteral("bogus")));
        QVERIFY(vm.selectOneThingTask(m_secondTask));

        // 只记分钟：进度与其它任务不变、仍处于聚焦模式。
        QVERIFY2(vm.logOneThingMinutes(10, QStringLiteral("只写了一点点")),
                 qPrintable(vm.error()));
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM mel_tasks_v4 WHERE uid='%1' AND progress=0.0")
                             .arg(m_secondTask)),
                 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM progress_events_v4 WHERE unit='minutes' AND amount=10")),
                 1);
        QVERIFY(vm.oneThingActive());
        QCOMPARE(vm.tasksModel()->rowCount(), 2);

        // 与「休息/无进展/阻碍」并存：记录事实不退出聚焦，也不改进度。
        QVERIFY(vm.recordRest(5, QStringLiteral("低能量日的小休")));
        QVERIFY(vm.recordNoProgress(QStringLiteral("今天只做了这一件")));
        QVERIFY(vm.recordObstacle(QStringLiteral("精力低"), QString()));
        QVERIFY(vm.oneThingActive());
        QCOMPARE(vm.oneThingTaskUid(), m_secondTask);

        // 按本地日期自动失效（不改其他数据）。
        {
            QSettings settings(QStringLiteral("PersonalOS"), QStringLiteral("PersonalOS"));
            settings.setValue(QStringLiteral("now/oneThingDate"), QStringLiteral("2000-01-01"));
        }
        NowViewModel expired;
        expired.refresh();
        QVERIFY(!expired.oneThingActive());
        QVERIFY2(vm.startOneThing(), qPrintable(vm.error()));

        // 完成这一件 → 自动退出聚焦；其它任务未被判失败；计划仍 2 个任务。
        QVERIFY2(vm.finishOneThing(15, QStringLiteral("做了两道")), qPrintable(vm.error()));
        QVERIFY(!vm.oneThingActive());
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM mel_tasks_v4 WHERE uid='%1' AND state='completed'")
                             .arg(m_secondTask)),
                 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM mel_tasks_v4 WHERE state='failed'")),
                 0);
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mel_tasks_v4")), 2);
        // 全部必做完成后不能再开启专注模式。
        QVERIFY(!vm.startOneThing());
        QVERIFY(!vm.error().isEmpty());
        QSettings after(QStringLiteral("PersonalOS"), QStringLiteral("PersonalOS"));
        QVERIFY(!after.value(QStringLiteral("now/oneThingEnabled"), true).toBool());
    }

    void completeExecutionMovesToSettle()
    {
        NowViewModel vm;
        vm.refresh();
        QVERIFY2(vm.recordTask(m_firstTask, true, 25, QString()), qPrintable(vm.error()));
        QVERIFY2(vm.recordTask(m_secondTask, true, 20, QString()), qPrintable(vm.error()));
        QVERIFY(vm.allRequiredDone());
        QVERIFY2(vm.completeExecution(), qPrintable(vm.error()));
        QCOMPARE(vm.melState(), QStringLiteral("execution_complete"));
        QVERIFY(!vm.hasActiveMel());
        QVERIFY(vm.planOpen());
        QVERIFY(vm.canSettle());
        QVERIFY(!vm.completeExecution());
    }

    void advancedModePersists()
    {
        QSettings settings(QStringLiteral("PersonalOS"), QStringLiteral("PersonalOS"));
        settings.remove(QStringLiteral("shell/advanced_mode"));
        NowViewModel vm;
        QVERIFY(!vm.advancedMode());
        vm.setAdvancedMode(true);
        NowViewModel reloaded;
        QVERIFY(reloaded.advancedMode());
        reloaded.setAdvancedMode(false);
        settings.remove(QStringLiteral("shell/advanced_mode"));
    }

    void inactivePlanShowsEmpty()
    {
        QSqlQuery revision(DatabaseManager::instance().database());
        revision.prepare(QStringLiteral("SELECT revision FROM mels_v4 WHERE uid=?"));
        revision.addBindValue(m_melUid);
        QVERIFY(revision.exec() && revision.next());
        Infrastructure::QtSystemClock clock;
        Infrastructure::QtUidGenerator uids;
        Infrastructure::SqlMelRepository melRepo(DatabaseManager::instance().database(), clock);
        Application::MelUseCases mels(melRepo, uids, clock);
        QVERIFY(mels.cancelMel(*Domain::Uid::parse(m_melUid.toStdString()),
                               revision.value(0).toInt(), "test"));
        NowViewModel vm;
        vm.refresh();
        QVERIFY(!vm.hasActiveMel());
        QCOMPARE(vm.pageState(), QStringLiteral("empty"));
        QCOMPARE(vm.tasksModel()->rowCount(), 0);
    }

private:
    int countOf(const QString &sql)
    {
        QSqlQuery query(DatabaseManager::instance().database());
        if (!query.exec(sql))
            return -1;
        return query.next() ? query.value(0).toInt() : -1;
    }

    QString m_path;
    QString m_melUid;
    QString m_firstTask;
    QString m_secondTask;
};

QTEST_GUILESS_MAIN(TstNow)
#include "tst_now.moc"
