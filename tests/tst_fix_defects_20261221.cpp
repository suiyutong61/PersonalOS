// 2026-12-21 缺陷清零回归：D-012 目标激活 / D-014 旧轮再结算 / D-018 标签提示 / D-019 删条目清关联。
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QSqlQuery>

#include "application/usecases/goal/GoalUseCases.h"
#include "application/usecases/knowledge/KnowledgeUseCases.h"
#include "application/usecases/mel/MelUseCases.h"
#include "database/DatabaseManager.h"
#include "database/Migrations.h"
#include "infrastructure/foundation/QtSystemClock.h"
#include "infrastructure/foundation/QtUidGenerator.h"
#include "infrastructure/knowledge/SqlKnowledgeFtsIndex.h"
#include "infrastructure/knowledge/SqlEmbeddingRepository.h"
#include "infrastructure/persistence/SqlGoalRepository.h"
#include "infrastructure/persistence/SqlKnowledgeRepository.h"
#include "infrastructure/persistence/SqlMelRepository.h"
#include "infrastructure/persistence/UserProfileBootstrap.h"
#include "presentation/viewmodels/CollectionsViewModel.h"
#include "presentation/viewmodels/SettingsViewModel.h"

using namespace PersonOS;

class TstFixDefects20261221 : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_path = QDir::temp().filePath(QStringLiteral("personos_fix_defects_20261221.db"));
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
        m_userUid = user.value(0).toString();
        QSqlQuery manifest(database);
        QVERIFY(manifest.exec(QStringLiteral(
            "SELECT uid FROM domain_manifests_v3 WHERE domain_code='learning' LIMIT 1")));
        QVERIFY(manifest.next());
        m_manifestUid = manifest.value(0).toString();
        QSqlQuery version(database);
        QVERIFY(version.exec(QStringLiteral(
            "SELECT v.uid FROM domain_manifest_versions_v3 v "
            "JOIN domain_manifests_v3 m ON m.id=v.manifest_id "
            "WHERE m.domain_code='learning' ORDER BY v.version_no DESC LIMIT 1")));
        QVERIFY(version.next());
        m_manifestVersionUid = version.value(0).toString();
    }

    // D-012：新建的 draft 目标可设为当前；同一用户其它 active 目标降为 paused。
    void d012ActivateGoalBecomesCurrent()
    {
        Infrastructure::QtSystemClock clock;
        Infrastructure::QtUidGenerator uids;
        Infrastructure::SqlGoalRepository repo(DatabaseManager::instance().database(), clock);
        Application::GoalUseCases goals(repo, uids, clock);

        const auto g1 = makeGoal(goals, QStringLiteral("目标甲"));
        const auto g2 = makeGoal(goals, QStringLiteral("目标乙"));
        QVERIFY(g1 && g2);
        QVERIFY(g1->goal.status == Domain::GoalStatus::Draft);

        const auto a1 = goals.activateGoal(g1->goal.uid, g1->goal.revision);
        QVERIFY(a1);
        QVERIFY(a1.value().status == Domain::GoalStatus::Active);
        QVERIFY(repo.findByUid(g1->goal.uid)->status == Domain::GoalStatus::Active);

        const auto a2 = goals.activateGoal(g2->goal.uid, g2->goal.revision);
        QVERIFY(a2);
        QVERIFY(repo.findByUid(g2->goal.uid)->status == Domain::GoalStatus::Active);
        // 当前目标唯一：旧的 active 降为 paused（数据/路由不动）
        QVERIFY(repo.findByUid(g1->goal.uid)->status == Domain::GoalStatus::Paused);

        // 再次激活甲：乙被降为 paused；旧 revision 冲突不生效
        const auto g1Now = repo.findByUid(g1->goal.uid);
        const auto a1Again = goals.activateGoal(g1->goal.uid, g1Now->revision);
        QVERIFY(a1Again);
        QVERIFY(repo.findByUid(g1->goal.uid)->status == Domain::GoalStatus::Active);
        QVERIFY(repo.findByUid(g2->goal.uid)->status == Domain::GoalStatus::Paused);
        QVERIFY(!goals.activateGoal(g1->goal.uid, 1));
    }

    // D-014：旧轮曾有过 settle 转移（夹具/恢复回退到 execution_complete），再点收尾必须能继续，
    // 不能被历史 settle 转移误判为"已结算"而静默返回。
    void d014SettleAgainAfterRestoredExecutionComplete()
    {
        Infrastructure::QtSystemClock clock;
        Infrastructure::QtUidGenerator uids;
        const auto database = DatabaseManager::instance().database();
        Infrastructure::SqlMelRepository melRepo(database, clock);
        Application::MelUseCases mels(melRepo, uids, clock);

        Application::MelUseCases::CreateInput mi;
        mi.userId = *Domain::Uid::parse(m_userUid.toStdString());
        mi.goalId = *Domain::Uid::parse(m_manifestUid.toStdString());   // 仅占位，下面重设
        // goalId 必须引用真实 goal；用之前激活的甲目标
        QSqlQuery goalQ(database);
        QVERIFY(goalQ.exec(QStringLiteral("SELECT uid FROM goals_v3 WHERE status='active' LIMIT 1")));
        QVERIFY(goalQ.next());
        mi.goalId = *Domain::Uid::parse(goalQ.value(0).toString().toStdString());
        mi.manifestVersionId = *Domain::Uid::parse(m_manifestVersionUid.toStdString());
        mi.title = QStringLiteral("D-014 再结算测试").toStdString();
        mi.plannedStartAt = "2026-12-21T00:00:00Z";
        mi.plannedEndAt = "2026-12-28T00:00:00Z";
        mi.capacityMin = 60;
        mi.reserveMin = 0;
        mi.rationale = "test";
        Domain::MelTask t;
        t.title = QStringLiteral("唯一任务").toStdString();
        t.plannedEffortMin = 10;
        t.required = true;
        mi.tasks = {t};
        const auto created = mels.createMelProposal(mi);
        QVERIFY(created);
        const Domain::Uid melUid = created.value().mel.uid;
        QVERIFY(mels.submitForConfirmation(melUid, created.value().mel.revision));
        const auto active = mels.confirmAndActivate(melUid, 2);
        QVERIFY(active);

        const auto task = melRepo.tasksOf(melUid).front();
        Application::MelUseCases::ProgressInput pi;
        pi.taskUid = task.uid;
        pi.progress = 1.0;
        pi.idempotencyKey = "d014-test-progress-1";
        QVERIFY(mels.recordProgress(melUid, pi));
        const auto complete = mels.completeExecution(melUid, active.value().revision);
        QVERIFY(complete);

        const auto settled = mels.settleMel(melUid, complete.value().revision);
        QVERIFY(settled);
        QVERIFY(settled.value().mel.state == Domain::MelState::AwaitingAssessment);

        // 模拟：历史已有 settle 转移，但该轮被恢复/还原回 execution_complete（D-014 现场）
        auto restored = melRepo.findByUid(melUid);
        QVERIFY(restored);
        restored->state = Domain::MelState::ExecutionComplete;
        const auto saved = melRepo.update(*restored, restored->revision);
        QVERIFY(saved.ok);
        const auto again = melRepo.findByUid(melUid);
        QVERIFY(again);
        QVERIFY(again->state == Domain::MelState::ExecutionComplete);

        const auto resettled = mels.settleMel(melUid, again->revision);
        QVERIFY(resettled);
        QVERIFY(resettled.value().mel.state == Domain::MelState::AwaitingAssessment);
        QVERIFY(melRepo.findByUid(melUid)->state == Domain::MelState::AwaitingAssessment);
    }

    // D-018/D-019：重复标签不谎报"已添加"；切换集合清旧提示；删除条目级联清集合/标签/在用关联。
    void d018d019CollectionNoticesAndOrphanCleanup()
    {
        const auto database = DatabaseManager::instance().database();
        const QString itemUid = QStringLiteral("11111111-1111-1111-1111-111111111111");
        QSqlQuery ins(database);
        QVERIFY(ins.exec(QStringLiteral(
            "INSERT INTO knowledge_items_v5(uid,library_type,title,domain_code,status,"
            "owner_scope,created_by,created_at,updated_at,revision) VALUES"
            "('%1','tip','测试贴士','learning','active','user','user','t','t',1)")
            .arg(itemUid)));

        CollectionsViewModel vm;
        vm.refresh();
        QVERIFY(vm.createCollection(QStringLiteral("回归集合")));
        QVERIFY(vm.addItemToSelected(itemUid));
        QVERIFY(vm.addTag(itemUid, QStringLiteral("重点")));
        QVERIFY(vm.notice().contains(QStringLiteral("已添加标签")));
        // 重复标签：仍然去重（返回 true），但提示必须是"已经贴过"而不是"已添加"
        QVERIFY(vm.addTag(itemUid, QStringLiteral("重点")));
        QVERIFY(vm.notice().contains(QStringLiteral("已经贴过")));
        QVERIFY(vm.removeTag(itemUid, QStringLiteral("重点")));
        QVERIFY(vm.notice().contains(QStringLiteral("已移除标签")));
        // 切集合清旧提示
        QVERIFY(vm.addTag(itemUid, QStringLiteral("另一枚")));
        QVERIFY(vm.notice().contains(QStringLiteral("已添加标签")));
        vm.selectCollection(vm.selectedUid());
        QVERIFY(vm.notice().isEmpty());

        // 重新建立关联用于验证删除级联
        QVERIFY(vm.addItemToSelected(itemUid));
        QVERIFY(vm.addTag(itemUid, QStringLiteral("待删")));
        QSqlQuery inUse(database);
        QVERIFY(inUse.exec(QStringLiteral(
            "INSERT OR REPLACE INTO in_use_items_v18(user_id,item_uid,added_at) "
            "SELECT id,'%1','t' FROM user_profiles_v3 ORDER BY id LIMIT 1").arg(itemUid)));

        Infrastructure::QtSystemClock clock;
        Infrastructure::SqlKnowledgeRepository repo(database, clock);
        const auto removed = repo.deleteItemCascade(*Domain::Uid::parse(itemUid.toStdString()));
        QVERIFY(removed.ok);
        for (const char *table : {"in_use_items_v18", "collection_items_v19", "item_tags_v19",
                                   "knowledge_items_v5"}) {
            QSqlQuery q(database);
            QVERIFY(q.exec(QStringLiteral("SELECT COUNT(*) FROM %1 WHERE %2='%3'")
                               .arg(QLatin1String(table),
                                    QLatin1String(table).contains(QStringLiteral("items_v5"))
                                        ? QStringLiteral("uid") : QStringLiteral("item_uid"),
                                    itemUid)));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), 0);
        }
    }

    // D-007：重建向量索引的反馈必须是实际写入总数（知识条目 + 43 个领域行），而不是只报知识条目数。
    void d007RebuildReportsTotalVectorCount()
    {
        SettingsViewModel vm;
        vm.refresh();
        vm.rebuildVectorIndex();
        QTRY_VERIFY_WITH_TIMEOUT(vm.notice().contains(QStringLiteral("已重建"))
                                     || !vm.lastError().isEmpty(),
                                 120000);
        QVERIFY2(vm.lastError().isEmpty(), qPrintable(vm.lastError()));
        // 修复前文案是「已重建 0 条知识向量（0 条失败）」；修复后必须带领域计数。
        QVERIFY2(vm.notice().contains(QStringLiteral("领域")), qPrintable(vm.notice()));
        QVERIFY2(!vm.notice().startsWith(QStringLiteral("已重建 0 条向量")),
                 qPrintable(vm.notice()));
    }

private:
    std::optional<Application::GoalUseCases::CreateOutput> makeGoal(
        Application::GoalUseCases &goals, const QString &title)
    {
        Application::GoalUseCases::CreateInput gi;
        gi.userId = *Domain::Uid::parse(m_userUid.toStdString());
        gi.domainManifestId = *Domain::Uid::parse(m_manifestUid.toStdString());
        gi.title = title.toStdString();
        gi.desiredLevelJson = "{}";
        gi.userDefinedLevel = false;
        const auto r = goals.createGoal(gi);
        if (!r)
            return std::nullopt;
        return r.value();
    }

    QString m_path;
    QString m_userUid;
    QString m_manifestUid;
    QString m_manifestVersionUid;
};

QTEST_GUILESS_MAIN(TstFixDefects20261221)
#include "tst_fix_defects_20261221.moc"
