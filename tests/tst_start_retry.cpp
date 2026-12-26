// 2026-12-16：修复「先开始」遇到数据库忙/上次中途失败后的重试。
// 场景：第一次尝试已建好目标（draft），但 MEL 没建成；再次点「先开始」应：
// 复用该目标并激活、建且只建 1 个 MEL、不重复建目标；错误提示必须是中文。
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
#include "presentation/viewmodels/VmSupport.h"

using namespace PersonOS;

class TstStartRetry : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_path = QDir::temp().filePath(QStringLiteral("personos_start_retry_test.db"));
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
        gi.title = QStringLiteral("顺序通过期末考核").toStdString();
        gi.desiredLevelJson = "{}";
        gi.userDefinedLevel = true;
        const auto goal = goals.createGoal(gi);
        QVERIFY(goal);
        m_goalUid = QString::fromStdString(goal.value().goal.uid.value());
        QCOMPARE(QString::fromStdString(Domain::toString(goal.value().goal.status)),
                 QStringLiteral("draft"));

        // 模拟“上次先开始失败后的状态”：目标已存在(draft)，会话 a_done 且记下 goal_uid，但没有 MEL。
        QSqlQuery session(database);
        session.prepare(QStringLiteral(
            "INSERT INTO onboarding_sessions_v13(uid,user_id,stage,current_question,"
            "first_action_variant,goal_uid,started_at,a_completed_at,updated_at,revision,phase,b_step) "
            "VALUES(?,?, 'a_done','Q10',0,?,?,?,?,1,'a',0)"));
        session.addBindValue(QUuid::createUuid().toString(QUuid::WithoutBraces));
        session.addBindValue(m_userId);
        session.addBindValue(m_goalUid);
        const QString now = QStringLiteral("2026-12-16T10:20:00Z");
        session.addBindValue(now);
        session.addBindValue(now);
        session.addBindValue(now);
        QVERIFY(session.exec());
    }

    void retryAfterPartialFailureReusesGoalAndCreatesOneMel()
    {
        OnboardingViewModel vm;
        vm.refresh();
        QCOMPARE(vm.screen(), QStringLiteral("baseline"));
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mels_v4")), 0);

        QVERIFY2(vm.confirmStart(), qPrintable(vm.validationMessage()));
        QCOMPARE(vm.screen(), QStringLiteral("lightHome"));
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM goals_v3")), 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM goals_v3 WHERE status='active'")),
                 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM mels_v4 WHERE state='active'")),
                 1);
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mel_tasks_v4")), 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM onboarding_sessions_v13 WHERE stage='complete'")),
                 1);

        // 再点一次：幂等，不重复建目标/计划。
        QVERIFY(vm.confirmStart());
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM goals_v3")), 1);
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mels_v4")), 1);
    }

    void storageErrorsAreFriendlyChinese()
    {
        const QString busy = Presentation::friendlyError(
            "mel insert failed", "database is locked Unable to fetch row");
        QVERIFY(busy.contains(QStringLiteral("数据库正忙")));
        QVERIFY(!busy.contains(QStringLiteral("insert failed")));
        QVERIFY(!busy.contains(QStringLiteral("locked")));
        QVERIFY(!busy.contains(QStringLiteral("Unable")));

        const QString generic = Presentation::friendlyError(
            "goal insert failed", "NOT NULL constraint failed: goals_v3.title");
        QVERIFY(generic.contains(QStringLiteral("保存时遇到问题")));
        QVERIFY(!generic.contains(QStringLiteral("insert failed")));
        QVERIFY(!generic.contains(QStringLiteral("constraint")));

        // 已有映射不受影响。
        QCOMPARE(Presentation::friendlyError("goal belongs to another user", ""),
                 QStringLiteral("该目标不属于当前用户，已拒绝操作"));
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
    QString m_goalUid;
};

QTEST_GUILESS_MAIN(TstStartRetry)
#include "tst_start_retry.moc"
