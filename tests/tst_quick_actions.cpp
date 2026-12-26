// 极简一键记录（2026-12-16）：做完了按预计分钟一键完成；只记 15/30 分钟一键不改进度。
#include <QtTest>

#include <QDir>
#include <QFile>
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

class TstQuickActions : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_path = QDir::temp().filePath(QStringLiteral("personos_quick_actions_test.db"));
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
        gi.userId = *Domain::Uid::parse(user.value(0).toString().toStdString());
        gi.domainManifestId = *Domain::Uid::parse(manifest.value(0).toString().toStdString());
        gi.title = QStringLiteral("一键记录测试目标").toStdString();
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
        mi.title = QStringLiteral("一键记录测试计划").toStdString();
        mi.plannedStartAt = "2026-12-16T00:00:00Z";
        mi.plannedEndAt = "2026-12-22T00:00:00Z";
        mi.capacityMin = 120;
        mi.reserveMin = 20;
        mi.rationale = "test";
        Domain::MelTask first;
        first.title = QStringLiteral("读完第一章").toStdString();
        first.plannedEffortMin = 30;
        first.required = true;
        Domain::MelTask second;
        second.title = QStringLiteral("做五道练习").toStdString();
        second.plannedEffortMin = 25;
        second.required = true;
        mi.tasks = {first, second};
        const auto mel = mels.createMelProposal(mi);
        QVERIFY(mel);
        QVERIFY(mels.submitForConfirmation(mel.value().mel.uid, mel.value().mel.revision));
        QVERIFY(mels.confirmAndActivate(mel.value().mel.uid, 2));

        QSqlQuery tasks(database);
        QVERIFY(tasks.exec(QStringLiteral("SELECT uid FROM mel_tasks_v4 ORDER BY sequence_no,id")));
        QVERIFY(tasks.next());
        m_firstTask = tasks.value(0).toString();
        QVERIFY(tasks.next());
        m_secondTask = tasks.value(0).toString();
    }

    void oneTapLogThenOneTapComplete()
    {
        NowViewModel vm;
        vm.refresh();
        QCOMPARE(vm.nextTaskTitle(), QStringLiteral("读完第一章"));

        // 一键只记 15 分钟：进度不变、分钟入账。
        QVERIFY2(vm.quickLogMinutes(15), qPrintable(vm.error()));
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM mel_tasks_v4 WHERE uid='%1' AND progress=0.0")
                             .arg(m_firstTask)),
                 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM progress_events_v4 WHERE unit='minutes' AND amount=15")),
                 1);
        QCOMPARE(vm.nextTaskTitle(), QStringLiteral("读完第一章"));
        QVERIFY(vm.notice().contains(QStringLiteral("进度保持原样")));

        // 一键「做完了」：只记完成，不把预计 30 分钟冒充成实际用时（预计 vs 实际要留给真实记录/复盘）。
        QVERIFY2(vm.quickComplete(), qPrintable(vm.error()));
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM mel_tasks_v4 WHERE uid='%1' AND state='completed'")
                             .arg(m_firstTask)),
                 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM progress_events_v4 WHERE unit='minutes' AND amount=30")),
                 0);
        QCOMPARE(vm.nextTaskTitle(), QStringLiteral("做五道练习"));
        QVERIFY(vm.notice().contains(QStringLiteral("已记下完成")));
        QVERIFY(vm.notice().contains(QStringLiteral("未记实际分钟")));

        // 第二件一键完成（同样不自动记分钟）。
        QVERIFY2(vm.quickComplete(), qPrintable(vm.error()));
        QVERIFY(vm.allRequiredDone());
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM mel_tasks_v4 WHERE uid='%1' AND state='completed'")
                             .arg(m_secondTask)),
                 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM progress_events_v4 WHERE unit='minutes' AND amount=25")),
                 0);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM progress_events_v4 WHERE unit='minutes'")),
                 1);   // 只有此前一键「只记 15 分钟」那一条，没有伪造的 30/25

        // 已无未完成必做：一键动作拒绝且不新增任何记录。
        const int eventsBefore = countOf(QStringLiteral(
            "SELECT COUNT(*) FROM progress_events_v4 WHERE unit='minutes'"));
        QVERIFY(!vm.quickComplete());
        QVERIFY(!vm.error().isEmpty());
        QVERIFY(!vm.quickLogMinutes(10));
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM progress_events_v4 WHERE unit='minutes'")),
                 eventsBefore);
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mel_tasks_v4")), 2);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM mel_tasks_v4 WHERE state='failed'")),
                 0);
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
    QString m_firstTask;
    QString m_secondTask;
};

QTEST_GUILESS_MAIN(TstQuickActions)
#include "tst_quick_actions.moc"
