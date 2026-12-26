// 2026-12-16 自验收发现：一轮关闭后「现在」页没有下一轮入口（目标 active、无进行中计划）。
// 修：NowViewModel.canStartNextRound + startNextRound()（沿用上一轮任务与时长，新建并激活下一轮）。
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QSqlQuery>
#include <QUuid>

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

class TstNextRound : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_path = QDir::temp().filePath(QStringLiteral("personos_next_round_test.db"));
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
        QVERIFY(user.exec(QStringLiteral("SELECT id,uid FROM user_profiles_v3 LIMIT 1")));
        QVERIFY(user.next());
        m_userId = user.value(0).toInt();
        const auto userUid = *Domain::Uid::parse(user.value(1).toString().toStdString());
        QSqlQuery manifest(database);
        QVERIFY(manifest.exec(QStringLiteral(
            "SELECT v.uid FROM domain_manifest_versions_v3 v JOIN domain_manifests_v3 m ON m.id=v.manifest_id "
            "WHERE m.domain_code='learning' ORDER BY v.version_no DESC LIMIT 1")));
        QVERIFY(manifest.next());
        const auto manifestVerUid =
            *Domain::Uid::parse(manifest.value(0).toString().toStdString());
        QSqlQuery manifestRow(database);
        QVERIFY(manifestRow.exec(QStringLiteral(
            "SELECT uid FROM domain_manifests_v3 WHERE domain_code='learning' LIMIT 1")));
        QVERIFY(manifestRow.next());
        const auto manifestUid =
            *Domain::Uid::parse(manifestRow.value(0).toString().toStdString());

        Infrastructure::QtSystemClock clock;
        Infrastructure::QtUidGenerator uids;
        Infrastructure::SqlGoalRepository goalRepo(database, clock);
        Infrastructure::SqlMelRepository melRepo(database, clock);
        Application::GoalUseCases goals(goalRepo, uids, clock);
        Application::MelUseCases mels(melRepo, uids, clock);
        Application::GoalUseCases::CreateInput gi;
        gi.userId = userUid;
        gi.domainManifestId = manifestUid;
        gi.title = QStringLiteral("顺利通过期末考试").toStdString();
        gi.desiredLevelJson = "{}";
        gi.userDefinedLevel = true;
        const auto createdGoal = goals.createGoal(gi);
        QVERIFY(createdGoal);
        Domain::Goal activeGoal = createdGoal.value().goal;
        activeGoal.status = Domain::GoalStatus::Active;
        QVERIFY(goals.reviseGoal(activeGoal.uid, activeGoal, activeGoal.revision));

        Application::MelUseCases::CreateInput mi;
        mi.userId = userUid;
        mi.goalId = activeGoal.uid;
        mi.manifestVersionId = manifestVerUid;
        mi.title = "第一个小行动";
        mi.plannedStartAt = "2026-12-16T10:00:00Z";
        mi.plannedEndAt = "2026-12-17T10:00:00Z";
        mi.timezoneId = "Asia/Shanghai";
        mi.settlementMode = "deadline";
        mi.capacityMin = 10;
        mi.reserveMin = 0;
        Domain::MelTask task;
        task.title = "只花 10 分钟：写下今天能做的最小一步";
        task.sequenceNo = 1;
        task.required = true;
        task.plannedEffortMin = 10;
        mi.tasks.push_back(task);
        const auto createdMel = mels.createMelProposal(mi);
        QVERIFY(createdMel);
        const auto submittedMel =
            mels.submitForConfirmation(createdMel.value().mel.uid, createdMel.value().mel.revision);
        QVERIFY(submittedMel);
        QVERIFY(mels.confirmAndActivate(createdMel.value().mel.uid, submittedMel.value().revision));
    }

    void startNextRoundClonesPreviousTask()
    {
        // 模拟上一轮已关闭：现在没有进行中的计划，但目标 active、曾有一轮。
        QSqlQuery close(DatabaseManager::instance().database());
        QVERIFY(close.exec(QStringLiteral("UPDATE mels_v4 SET state='closed'")));
        // 上一轮复盘写下的「下一动作」→ 应成为下一轮任务的默认标题（可改）。
        QSqlQuery review(DatabaseManager::instance().database());
        QVERIFY(review.exec(QStringLiteral(
            "INSERT INTO reviews_v4(uid,mel_id,status,started_at,completed_at,summary,next_action,"
            "created_at,updated_at,revision) VALUES('r-next',1,'closed','2026-12-16T11:30:00Z',"
            "'2026-12-16T11:31:00Z','本轮完成','整理计组第 3 章 5 道错题并写错因',"
            "'2026-12-16T11:30:00Z','2026-12-16T11:31:00Z',1)")));

        NowViewModel vm;
        vm.refresh();
        QCOMPARE(vm.pageState(), QStringLiteral("empty"));
        QVERIFY(vm.canStartNextRound());
        QCOMPARE(vm.nextRoundTitle(), QStringLiteral("整理计组第 3 章 5 道错题并写错因"));
        QCOMPARE(vm.nextRoundMinutes(), 10);
        vm.setNextRoundMinutes(15);

        QVERIFY2(vm.startNextRound(), qPrintable(vm.error()));
        QVERIFY(vm.hasActiveMel());
        QCOMPARE(vm.pageState(), QStringLiteral("ready"));
        QVERIFY(!vm.canStartNextRound());
        QCOMPARE(vm.melTitle().contains(QStringLiteral("第 2 轮")), true);
        QCOMPARE(vm.nextTaskTitle(), QStringLiteral("整理计组第 3 章 5 道错题并写错因"));
        QCOMPARE(vm.nextTaskMinutes(), 15);
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mels_v4")), 2);
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mels_v4 WHERE state='active'")), 1);
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mels_v4 WHERE title LIKE '%第 2 轮%'")),
                 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM mel_tasks_v4 WHERE mel_id=2 "
                     "AND title='整理计组第 3 章 5 道错题并写错因' AND planned_effort_min=15")),
                 1);
    }

    // 2026-12-16：引导卡不再每次打开自动弹出；只有点底部「怎么用」才显示，点「知道了」收起；
    // 重新打开（新实例）保持收起。
    void guideOnlyShownWhenAsked()
    {
        NowViewModel vm;
        vm.refresh();
        QVERIFY(vm.hasActiveMel());
        QVERIFY(!vm.showGuide());
        vm.reopenGuide();
        QVERIFY(vm.showGuide());
        vm.dismissGuide();
        QVERIFY(!vm.showGuide());
        vm.reopenGuide();
        QVERIFY(vm.showGuide());
        NowViewModel reopened;
        reopened.refresh();
        QVERIFY(!reopened.showGuide());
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
    int m_userId = -1;
};

QTEST_GUILESS_MAIN(TstNextRound)
#include "tst_next_round.moc"
