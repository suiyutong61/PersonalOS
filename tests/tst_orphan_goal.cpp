// 2026-12-16：修“两个同名目标”——上次失败留下孤儿初始化草稿（会话 goal_uid 没写成），
// 再次点「先开始」时先认领复用这个草稿，而不是再新建一个目标。
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QSqlQuery>
#include <QUuid>

#include "application/usecases/goal/GoalUseCases.h"
#include "database/DatabaseManager.h"
#include "database/Migrations.h"
#include "infrastructure/foundation/QtSystemClock.h"
#include "infrastructure/foundation/QtUidGenerator.h"
#include "infrastructure/persistence/SqlGoalRepository.h"
#include "infrastructure/persistence/UserProfileBootstrap.h"
#include "presentation/viewmodels/OnboardingViewModel.h"

using namespace PersonOS;

class TstOrphanGoal : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_path = QDir::temp().filePath(QStringLiteral("personos_orphan_goal_test.db"));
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
            "SELECT uid FROM domain_manifests_v3 WHERE domain_code='learning' LIMIT 1")));
        QVERIFY(manifest.next());

        Infrastructure::QtSystemClock clock;
        Infrastructure::QtUidGenerator uids;
        Infrastructure::SqlGoalRepository goalsRepo(database, clock);
        Application::GoalUseCases goals(goalsRepo, uids, clock);
        Application::GoalUseCases::CreateInput gi;
        gi.userId = userUid;
        gi.domainManifestId = *Domain::Uid::parse(manifest.value(0).toString().toStdString());
        gi.title = QStringLiteral("顺利通过期末考试").toStdString();
        gi.description = QStringLiteral("来自首次初始化访谈的回答。\n方向：测试").toStdString();
        gi.goalType = "learning";
        gi.desiredLevelJson = "{}";
        gi.userDefinedLevel = true;
        const auto goal = goals.createGoal(gi);
        QVERIFY(goal);
        m_orphanUid = QString::fromStdString(goal.value().goal.uid.value());

        // 失败现场：会话 a_done，但 goal_uid 为空（old 代码当时 saveFirstPlan 没写成）。
        QSqlQuery session(database);
        session.prepare(QStringLiteral(
            "INSERT INTO onboarding_sessions_v13(uid,user_id,stage,current_question,"
            "first_action_variant,started_at,a_completed_at,updated_at,revision,phase,b_step) "
            "VALUES(?,?, 'a_done','Q10',0,?,?,?,1,'a',0)"));
        session.addBindValue(QUuid::createUuid().toString(QUuid::WithoutBraces));
        session.addBindValue(m_userId);
        const QString now = QStringLiteral("2026-12-16T11:08:00Z");
        session.addBindValue(now);
        session.addBindValue(now);
        session.addBindValue(now);
        QVERIFY(session.exec());
    }

    void confirmStartAdoptsOrphanGoalInsteadOfCreatingDuplicate()
    {
        OnboardingViewModel vm;
        vm.refresh();
        QCOMPARE(vm.screen(), QStringLiteral("baseline"));
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM goals_v3")), 1);

        QVERIFY2(vm.confirmStart(), qPrintable(vm.validationMessage()));
        QCOMPARE(vm.screen(), QStringLiteral("lightHome"));
        // 仍然只有 1 个目标（认领旧草稿），且被激活、挂上唯一的 MEL。
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM goals_v3")), 1);
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM goals_v3 WHERE uid='%1' AND status='active'")
                             .arg(m_orphanUid)),
                 1);
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mels_v4 WHERE state='active'")), 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM mels_v4 m JOIN goals_v3 g ON g.id=m.goal_id WHERE g.uid='%1'")
                             .arg(m_orphanUid)),
                 1);
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mel_tasks_v4")), 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM onboarding_sessions_v13 WHERE stage='complete' AND goal_uid='%1'")
                             .arg(m_orphanUid)),
                 1);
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
    QString m_orphanUid;
};

QTEST_GUILESS_MAIN(TstOrphanGoal)
#include "tst_orphan_goal.moc"
