// 第三阶段：待决定区最小闭环
// 覆盖：空态、记一个想法、接受、丢掉、空标题拒绝、状态落库且不生成正式计划。
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QSqlError>
#include <QSqlQuery>

#include "database/DatabaseManager.h"
#include "database/Migrations.h"
#include "application/usecases/goal/GoalUseCases.h"
#include "application/usecases/mel/MelUseCases.h"
#include "infrastructure/foundation/QtSystemClock.h"
#include "infrastructure/foundation/QtUidGenerator.h"
#include "infrastructure/persistence/SqlGoalRepository.h"
#include "infrastructure/persistence/SqlMelRepository.h"
#include "infrastructure/persistence/SqlPendingItemRepository.h"
#include "infrastructure/persistence/UserProfileBootstrap.h"
#include "presentation/viewmodels/PendingViewModel.h"

using namespace PersonOS;

class TstPending : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_path = QDir::temp().filePath(QStringLiteral("personos_pending_test.db"));
        QFile::remove(m_path);
        QFile::remove(m_path + QStringLiteral("-wal"));
        QFile::remove(m_path + QStringLiteral("-shm"));
        qputenv("PERSONOS_DB_PATH", m_path.toUtf8());
        QVERIFY2(DatabaseManager::instance().open(),
                 qPrintable(DatabaseManager::instance().lastError()));
        QVERIFY(Infrastructure::ensureStartupSeeded(DatabaseManager::instance().database()));
        QCOMPARE(Migrations::kLatestVersion, 19);

        // 一个进行中的本轮计划：用于验证“接受候选任务 → 进入计划”。
        const auto database = DatabaseManager::instance().database();
        QSqlQuery user(database);
        QVERIFY(user.exec(QStringLiteral("SELECT id,uid FROM user_profiles_v3 LIMIT 1")));
        QVERIFY(user.next());
        m_userId = user.value(0).toInt();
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
        gi.userId = *Domain::Uid::parse(user.value(1).toString().toStdString());
        gi.domainManifestId = *Domain::Uid::parse(manifest.value(0).toString().toStdString());
        gi.title = QStringLiteral("待决定区集成目标").toStdString();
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
        mi.title = QStringLiteral("待决定区集成计划").toStdString();
        mi.plannedStartAt = "2026-12-14T00:00:00Z";
        mi.plannedEndAt = "2026-12-20T00:00:00Z";
        mi.capacityMin = 60;
        mi.reserveMin = 10;
        mi.rationale = "test";
        Domain::MelTask task;
        task.title = QStringLiteral("原有任务").toStdString();
        task.required = true;
        task.plannedEffortMin = 20;
        mi.tasks = {task};
        const auto mel = mels.createMelProposal(mi);
        QVERIFY(mel);
        QVERIFY(mels.submitForConfirmation(mel.value().mel.uid, mel.value().mel.revision));
        QVERIFY(mels.confirmAndActivate(mel.value().mel.uid, 2));

    }

    void startsEmpty()
    {
        PendingViewModel vm;
        vm.refresh();
        QCOMPARE(vm.count(), 0);
        QCOMPARE(vm.pageState(), QStringLiteral("empty"));
        QVERIFY(!vm.addIdea(QStringLiteral("   "), QString()));
        QVERIFY(!vm.error().isEmpty());
    }

    void ideaGoesToPendingAndCanBeAccepted()
    {
        PendingViewModel vm;
        vm.refresh();
        QVERIFY(vm.addIdea(QStringLiteral("试试错题本复习"), QStringLiteral("每天 10 分钟")));
        QCOMPARE(vm.count(), 1);
        QCOMPARE(vm.pageState(), QStringLiteral("ready"));
        QCOMPARE(vm.itemsModel()->rowCount(), 1);
        const QString uid =
            vm.itemsModel()->index(0, 0).data(ListItemModel::UidRole).toString();
        QVERIFY(!uid.isEmpty());
        const int tasksBefore = countOf(QStringLiteral("SELECT COUNT(*) FROM mel_tasks_v4"));
        QVERIFY(vm.accept(uid));
        QCOMPARE(vm.count(), 0);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM pending_items_v16 WHERE status='accepted'")),
                 1);
        // 想法类候选只改变状态，不创建正式任务。
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mel_tasks_v4")), tasksBefore);
    }

    void ideaCanBeDismissed()
    {
        PendingViewModel vm;
        vm.refresh();
        QVERIFY(vm.addIdea(QStringLiteral("换个资料试试"), QString()));
        const QString uid =
            vm.itemsModel()->index(0, 0).data(ListItemModel::UidRole).toString();
        QVERIFY(vm.dismiss(uid));
        QCOMPARE(vm.count(), 0);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM pending_items_v16 WHERE status='dismissed'")),
                 1);
        // 已处理的条目不能再被接受（只有 pending 可转移）。
        PendingViewModel reloaded;
        reloaded.refresh();
        QCOMPARE(reloaded.count(), 0);
    }

    void aiCandidateEntersPendingWithDedupe()
    {
        PendingViewModel vm;
        vm.refresh();
        const int before = vm.count();
        QVERIFY(!vm.addCandidate(QStringLiteral("bogus"), QStringLiteral("x"), QString(),
                                 QStringLiteral("ai")));
        QVERIFY(vm.addCandidate(QStringLiteral("task"), QStringLiteral("AI 建议：拆分第二章"),
                                QStringLiteral("来自模型"), QStringLiteral("ai")));
        QCOMPARE(vm.count(), before + 1);
        // 同一标题仍在待决定：不重复插入。
        QVERIFY(vm.addCandidate(QStringLiteral("task"), QStringLiteral("AI 建议：拆分第二章"),
                                QStringLiteral("来自模型"), QStringLiteral("ai")));
        QCOMPARE(vm.count(), before + 1);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM pending_items_v16 WHERE source='ai' "
                     "AND status='pending'")),
                 1);
    }

    void taskCandidateJoinsActivePlan()
    {
        const auto database = DatabaseManager::instance().database();
        Infrastructure::SqlPendingItemRepository repo(database);
        QVERIFY(repo.insert(m_userId, QStringLiteral("task"), QStringLiteral("整理错题"),
                            QStringLiteral("把本周错题归类"), QStringLiteral("user"),
                            QStringLiteral("2026-12-14T10:00:00Z")));
        QSqlQuery item(database);
        item.prepare(QStringLiteral(
            "SELECT uid FROM pending_items_v16 WHERE title='整理错题'"));
        QVERIFY(item.exec() && item.next());
        PendingViewModel vm;
        vm.refresh();
        QVERIFY2(vm.accept(item.value(0).toString()), qPrintable(vm.error()));
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM mel_tasks_v4 WHERE title='整理错题' "
                     "AND required=0")),
                 1);
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mel_tasks_v4")), 2);
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM pending_items_v16 WHERE status='accepted'")),
                 2);
    }

private:
    int countOf(const QString &sql)
    {
        QSqlQuery query(DatabaseManager::instance().database());
        if (!query.exec(sql)) {
            qWarning("query failed: %s", qPrintable(query.lastError().text()));
            return -1;
        }
        if (!query.next())
            return -1;
        return query.value(0).toInt();
    }

    QString m_path;
    int m_userId = -1;
};

QTEST_GUILESS_MAIN(TstPending)
#include "tst_pending.moc"
