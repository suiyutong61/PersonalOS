// 第三阶段：短复盘（三问 + 下一步选择）
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QSqlQuery>

#include "database/DatabaseManager.h"
#include "database/Migrations.h"
#include "application/usecases/goal/GoalUseCases.h"
#include "application/usecases/mel/MelUseCases.h"
#include "infrastructure/foundation/QtSystemClock.h"
#include "infrastructure/foundation/QtUidGenerator.h"
#include "infrastructure/persistence/SqlGoalRepository.h"
#include "infrastructure/persistence/SqlMelRepository.h"
#include "infrastructure/persistence/UserProfileBootstrap.h"
#include "presentation/viewmodels/ShortReviewViewModel.h"

using namespace PersonOS;

class TstShortReview : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_path = QDir::temp().filePath(QStringLiteral("personos_short_review_test.db"));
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
        gi.title = QStringLiteral("短复盘联动目标").toStdString();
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
        mi.title = QStringLiteral("短复盘联动计划").toStdString();
        mi.plannedStartAt = "2026-12-14T00:00:00Z";
        mi.plannedEndAt = "2026-12-20T00:00:00Z";
        mi.capacityMin = 60;
        mi.reserveMin = 10;
        mi.rationale = "test";
        Domain::MelTask task;
        task.title = QStringLiteral("任务").toStdString();
        task.required = true;
        task.plannedEffortMin = 20;
        mi.tasks = {task};
        const auto mel = mels.createMelProposal(mi);
        QVERIFY(mel);
        QVERIFY(mels.submitForConfirmation(mel.value().mel.uid, mel.value().mel.revision));
        QVERIFY(mels.confirmAndActivate(mel.value().mel.uid, 2));
        m_melUid = QString::fromStdString(mel.value().mel.uid.value());
    }

    void validatesThenSaves()
    {
        ShortReviewViewModel vm;
        vm.refresh();
        QCOMPARE(vm.count(), 0);
        QVERIFY(!vm.submit(QStringLiteral("做了一点"), QString(), QStringLiteral("bogus")));
        QVERIFY(!vm.error().isEmpty());

        // 极简复盘：不写字、只选下一步也能保存（2026-12-16 减负）。
        QVERIFY2(vm.submit(QString(), QString(), QStringLiteral("continue")), qPrintable(vm.error()));
        QCOMPARE(vm.count(), 1);
        QVERIFY(vm.lastSummary().contains(QStringLiteral("继续")));
        QVERIFY(vm.lastSummary().contains(QStringLiteral("没写字")));

        QVERIFY2(vm.submit(QStringLiteral("读完第一章，做了三题"),
                           QStringLiteral("估时少了，晚上走神"),
                           QStringLiteral("adjust")),
                 qPrintable(vm.error()));
        QCOMPARE(vm.count(), 2);
        QVERIFY(vm.notice().contains(QStringLiteral("调整")));
        QVERIFY(vm.lastSummary().contains(QStringLiteral("读完第一章")));

        QSqlQuery query(DatabaseManager::instance().database());
        QVERIFY(query.exec(QStringLiteral(
            "SELECT actual,deviation,next_choice FROM short_reviews_v17 ORDER BY id DESC LIMIT 1")));
        QVERIFY(query.next());
        QCOMPARE(query.value(2).toString(), QStringLiteral("adjust"));

        ShortReviewViewModel reloaded;
        reloaded.refresh();
        QCOMPARE(reloaded.count(), 2);
        QVERIFY(reloaded.lastSummary().contains(QStringLiteral("估时少了")));
        QCOMPARE(stateOf(), QStringLiteral("active"));   // adjust 不改 MEL 状态
    }

    void nextChoiceDrivesMelState()
    {
        ShortReviewViewModel vm;
        vm.refresh();
        QVERIFY2(vm.submit(QStringLiteral("先暂停一下"), QString(), QStringLiteral("pause")),
                 qPrintable(vm.error()));
        QCOMPARE(stateOf(), QStringLiteral("paused"));
        QVERIFY(vm.notice().contains(QStringLiteral("暂停")));
        QVERIFY(vm.submit(QStringLiteral("继续推进"), QString(), QStringLiteral("continue")));
        QCOMPARE(stateOf(), QStringLiteral("active"));
        QVERIFY(vm.submit(QStringLiteral("这轮到这里"), QString(), QStringLiteral("end")));
        QCOMPARE(stateOf(), QStringLiteral("cancelled"));
        // 已取消后再次选择“暂停”不会改状态，只记录复盘。
        QVERIFY(vm.submit(QStringLiteral("还是想复盘一次"), QString(), QStringLiteral("pause")));
        QCOMPARE(stateOf(), QStringLiteral("cancelled"));
    }

    QString stateOf()
    {
        QSqlQuery query(DatabaseManager::instance().database());
        query.prepare(QStringLiteral("SELECT state FROM mels_v4 WHERE uid=?"));
        query.addBindValue(m_melUid);
        return query.exec() && query.next() ? query.value(0).toString() : QString();
    }

private:
    QString m_path;
    QString m_melUid;
};

QTEST_GUILESS_MAIN(TstShortReview)
#include "tst_short_review.moc"
