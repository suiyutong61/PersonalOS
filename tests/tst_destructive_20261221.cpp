// 2026-12-21 破坏性测试：只读→可写同会话恢复（D-025）；手录知识真实删除（O9/D-019）。
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QSqlError>
#include <QSqlQuery>

#include "database/DatabaseManager.h"
#include "application/usecases/goal/GoalUseCases.h"
#include "application/usecases/mel/MelUseCases.h"
#include "infrastructure/foundation/QtSystemClock.h"
#include "infrastructure/foundation/QtUidGenerator.h"
#include "infrastructure/persistence/SqlGoalRepository.h"
#include "infrastructure/persistence/SqlMelRepository.h"
#include "infrastructure/persistence/UserProfileBootstrap.h"
#include "presentation/viewmodels/KnowledgeViewModel.h"
#include "presentation/viewmodels/NowViewModel.h"

using namespace PersonOS;

class TstDestructive20261221 : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_path = QDir::temp().filePath(QStringLiteral("personos_destructive_20261221.db"));
        QFile::remove(m_path);
        QFile::remove(m_path + QStringLiteral("-wal"));
        QFile::remove(m_path + QStringLiteral("-shm"));
        qputenv("PERSONOS_DB_PATH", m_path.toUtf8());
        QVERIFY2(DatabaseManager::instance().open(),
                 qPrintable(DatabaseManager::instance().lastError()));
        QVERIFY(Infrastructure::ensureStartupSeeded(DatabaseManager::instance().database()));
        DatabaseManager::instance().closeConnection();
    }

    // 破坏性：把数据库文件设为只读 → 打开（应能只读打开）→ 写失败 → 恢复写权限 →
    // 不重启应用，下一次取连接应自动重开并写入成功。
    void readOnlyThenWritableRecoversInSameSession()
    {
        const QFileDevice::Permissions original = QFile::permissions(m_path);
        const QFileDevice::Permissions readOnly =
            original & ~(QFileDevice::WriteOwner | QFileDevice::WriteUser
                         | QFileDevice::WriteGroup | QFileDevice::WriteOther);
        QVERIFY(QFile::setPermissions(m_path, readOnly));
        QVERIFY(!QFileInfo(m_path).isWritable());

        QVERIFY2(DatabaseManager::instance().open(),
                 qPrintable(DatabaseManager::instance().lastError()));
        {
            // SQLite 连接是只读打开：写应失败（不是静默成功）
            QSqlQuery q(DatabaseManager::instance().database());
            QVERIFY(!q.exec(QStringLiteral(
                "CREATE TABLE IF NOT EXISTS d025_probe(id INTEGER PRIMARY KEY, v TEXT)")));
        }
        // 恢复写权限（模拟用户去掉了只读属性/修好了权限）
        QVERIFY(QFile::setPermissions(m_path, original));
        QVERIFY(QFileInfo(m_path).isWritable());

        // 同会话下一次取连接自动重开
        {
            QSqlQuery q(DatabaseManager::instance().database());
            if (!q.exec(QStringLiteral(
                    "CREATE TABLE IF NOT EXISTS d025_probe(id INTEGER PRIMARY KEY, v TEXT)"))) {
                // 一个调用可能先触发重开但本次仍失败（连接刚换）；重试一次应成功
                QSqlQuery q2(DatabaseManager::instance().database());
                QVERIFY2(q2.exec(QStringLiteral(
                             "CREATE TABLE IF NOT EXISTS d025_probe(id INTEGER PRIMARY KEY, v TEXT)")),
                         qPrintable(q2.lastError().text()));
            }
            QSqlQuery ins(DatabaseManager::instance().database());
            QVERIFY2(ins.exec(QStringLiteral("INSERT INTO d025_probe(v) VALUES('ok')")),
                     qPrintable(ins.lastError().text()));
        }
        {
            QSqlQuery q(DatabaseManager::instance().database());
            QVERIFY2(q.exec(QStringLiteral("SELECT COUNT(*) FROM d025_probe WHERE v='ok'")),
                     qPrintable(q.lastError().text()));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), 1);
        }
    }

    // 破坏性：通过真实 ViewModel 手动添加一条知识 → 修改资料状态后删除 → 所有关联表清零。
    void manualKnowledgeAddThenDeleteCascades()
    {
        KnowledgeViewModel vm;
        vm.refresh();
        vm.addItem(QStringLiteral("tip"), QStringLiteral("破坏性删除测试"),
                   QStringLiteral("这是一条用于验证手动添加条目可删除的摘要。"));
        QTRY_VERIFY_WITH_TIMEOUT(vm.pageState() == QStringLiteral("ready")
                                     || vm.pageState() == QStringLiteral("empty"),
                                 30000);
        const auto database = DatabaseManager::instance().database();
        QString uid;
        {
            QSqlQuery q(database);
            QVERIFY(q.exec(QStringLiteral(
                "SELECT uid FROM knowledge_items_v5 WHERE title='破坏性删除测试'")));
            QVERIFY(q.next());
            uid = q.value(0).toString();
        }
        QVERIFY(!uid.isEmpty());
        // 加一个集合关联和标签（模拟真实使用后删除）
        QSqlQuery c(database);
        QVERIFY(c.exec(QStringLiteral(
            "INSERT INTO collections_v19(uid,user_id,name,created_at,updated_at) "
            "SELECT '44444444-4444-4444-4444-444444444444',id,'破坏性测试集合','t','t' "
            "FROM user_profiles_v3 LIMIT 1")));
        QVERIFY(c.exec(QStringLiteral(
            "INSERT INTO collection_items_v19(collection_id,item_uid,added_at) "
            "SELECT id,'%1','t' FROM collections_v19 "
            "WHERE uid='44444444-4444-4444-4444-444444444444'").arg(uid)));
        QVERIFY(c.exec(QStringLiteral(
            "INSERT INTO item_tags_v19(user_id,item_uid,tag,created_at) "
            "SELECT id,'%1','破坏性标签','t' FROM user_profiles_v3 LIMIT 1").arg(uid)));

        vm.removeGeneratedItem(uid);
        QVERIFY2(vm.lastError().isEmpty(), qPrintable(vm.lastError()));
        for (const char *table : {"knowledge_items_v5", "collection_items_v19", "item_tags_v19"}) {
            QSqlQuery q(database);
            const QString col = QString::fromLatin1(table).contains(QStringLiteral("knowledge_items"))
                                    ? QStringLiteral("uid") : QStringLiteral("item_uid");
            QVERIFY(q.exec(QStringLiteral("SELECT COUNT(*) FROM %1 WHERE %2='%3'")
                               .arg(QLatin1String(table), col, uid)));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), 0);
        }
    }

    // 破坏性：连续两次点「开始下一轮」（重复点击/脚本重放）不得出现两个 active 轮。
    void doubleStartNextRoundMustNotCreateTwoActiveRounds()
    {
        const auto database = DatabaseManager::instance().database();
        QSqlQuery user(database);
        QVERIFY(user.exec(QStringLiteral("SELECT uid FROM user_profiles_v3 LIMIT 1")));
        QVERIFY(user.next());
        const auto userUid = *Domain::Uid::parse(user.value(0).toString().toStdString());
        QSqlQuery manifest(database);
        QVERIFY(manifest.exec(QStringLiteral(
            "SELECT v.uid, m.uid FROM domain_manifest_versions_v3 v "
            "JOIN domain_manifests_v3 m ON m.id=v.manifest_id "
            "WHERE m.domain_code='learning' ORDER BY v.version_no DESC LIMIT 1")));
        QVERIFY(manifest.next());
        const auto manifestVerUid = *Domain::Uid::parse(manifest.value(0).toString().toStdString());
        const auto manifestUid = *Domain::Uid::parse(manifest.value(1).toString().toStdString());

        Infrastructure::QtSystemClock clock;
        Infrastructure::QtUidGenerator uids;
        Infrastructure::SqlGoalRepository goalRepo(database, clock);
        Infrastructure::SqlMelRepository melRepo(database, clock);
        Application::GoalUseCases goals(goalRepo, uids, clock);
        Application::MelUseCases mels(melRepo, uids, clock);
        Application::GoalUseCases::CreateInput gi;
        gi.userId = userUid;
        gi.domainManifestId = manifestUid;
        gi.title = QStringLiteral("破坏性下一轮目标").toStdString();
        gi.desiredLevelJson = "{}";
        gi.userDefinedLevel = false;
        const auto createdGoal = goals.createGoal(gi);
        QVERIFY(createdGoal);
        Domain::Goal activeGoal = createdGoal.value().goal;
        activeGoal.status = Domain::GoalStatus::Active;
        QVERIFY(goals.reviseGoal(activeGoal.uid, activeGoal, activeGoal.revision));

        Application::MelUseCases::CreateInput mi;
        mi.userId = userUid;
        mi.goalId = activeGoal.uid;
        mi.manifestVersionId = manifestVerUid;
        mi.title = QStringLiteral("上一轮").toStdString();
        mi.plannedStartAt = "2026-12-20T00:00:00Z";
        mi.plannedEndAt = "2026-12-21T00:00:00Z";
        mi.capacityMin = 10;
        mi.reserveMin = 0;
        Domain::MelTask task;
        task.title = QStringLiteral("上一轮任务").toStdString();
        task.required = true;
        task.plannedEffortMin = 10;
        mi.tasks.push_back(task);
        const auto created = mels.createMelProposal(mi);
        QVERIFY(created);
        const auto submitted =
            mels.submitForConfirmation(created.value().mel.uid, created.value().mel.revision);
        QVERIFY(submitted);
        QVERIFY(mels.confirmAndActivate(created.value().mel.uid, submitted.value().revision));
        // 模拟该轮已经结束（closed），现在可开下一轮
        {
            QSqlQuery q(database);
            q.prepare(QStringLiteral("UPDATE mels_v4 SET state='closed' WHERE uid=?"));
            q.addBindValue(QString::fromStdString(created.value().mel.uid.value()));
            QVERIFY(q.exec());
        }
        NowViewModel vm;
        vm.refresh();
        QVERIFY(vm.canStartNextRound());
        QVERIFY2(vm.startNextRound(), qPrintable(vm.error()));
        const int activeAfterFirst = countOf(QStringLiteral(
            "SELECT COUNT(*) FROM mels_v4 WHERE state='active'"));
        QCOMPARE(activeAfterFirst, 1);

        // 重复调用（模拟连点/重放）：必须拒绝，且不得再建一个 active 轮
        vm.startNextRound();
        const int activeAfterSecond = countOf(QStringLiteral(
            "SELECT COUNT(*) FROM mels_v4 WHERE state='active'"));
        const int totalMels = countOf(QStringLiteral("SELECT COUNT(*) FROM mels_v4"));
        QCOMPARE(activeAfterSecond, 1);
        QCOMPARE(totalMels, 2);
    }

    // 破坏性：把数据库路径指向一个「不是 SQLite 的垃圾文件」，open() 必须失败且给出错误，不得崩溃。
    void corruptDatabaseFileFailsCleanly()
    {
        DatabaseManager::instance().closeConnection();
        const QString badPath = QDir::temp().filePath(QStringLiteral("personos_garbage_20261221.txt"));
        {
            QFile f(badPath);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("this is not a sqlite database, just garbage bytes 0987654321\n");
        }
        qputenv("PERSONOS_DB_PATH", badPath.toUtf8());
        const bool opened = DatabaseManager::instance().open();
        QVERIFY2(!opened, "garbage file must not be accepted as a database");
        QVERIFY(!DatabaseManager::instance().lastError().trimmed().isEmpty());
        QFile::remove(badPath);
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
};

QTEST_GUILESS_MAIN(TstDestructive20261221)
#include "tst_destructive_20261221.moc"
