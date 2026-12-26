// 第四阶段起步：资料收件箱（候选知识条目）+ 当前在用集合
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QSqlQuery>

#include "database/DatabaseManager.h"
#include "database/Migrations.h"
#include "infrastructure/persistence/UserProfileBootstrap.h"
#include "presentation/viewmodels/ShelfViewModel.h"

using namespace PersonOS;

class TstShelf : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_path = QDir::temp().filePath(QStringLiteral("personos_shelf_test.db"));
        QFile::remove(m_path);
        QFile::remove(m_path + QStringLiteral("-wal"));
        QFile::remove(m_path + QStringLiteral("-shm"));
        qputenv("PERSONOS_DB_PATH", m_path.toUtf8());
        QVERIFY2(DatabaseManager::instance().open(),
                 qPrintable(DatabaseManager::instance().lastError()));
        QVERIFY(Infrastructure::ensureStartupSeeded(DatabaseManager::instance().database()));
        QCOMPARE(Migrations::kLatestVersion, 19);
        QSqlQuery insert(DatabaseManager::instance().database());
        QVERIFY(insert.exec(QStringLiteral(
            "INSERT INTO knowledge_items_v5(uid,library_type,title,domain_code,status,"
            "owner_scope,created_by,created_at,updated_at,revision) VALUES"
            "('00000000-0000-0000-0000-0000000000a1','method','候选方法 A','learning',"
            "'candidate','user','ai','2026-12-14T00:00:00Z','2026-12-14T00:00:00Z',1),"
            "('00000000-0000-0000-0000-0000000000a2','method','正式方法 B','learning',"
            "'active','user','ai','2026-12-14T00:00:00Z','2026-12-14T00:00:00Z',1)")));
    }

    void inboxAndInUseFlow()
    {
        ShelfViewModel vm;
        vm.refresh();
        QCOMPARE(vm.inboxCount(), 1);
        QCOMPARE(vm.inUseCount(), 0);
        const QString candidateUid =
            vm.inboxModel()->index(0, 0).data(ListItemModel::UidRole).toString();
        QCOMPARE(candidateUid, QStringLiteral("00000000-0000-0000-0000-0000000000a1"));
        QVERIFY(!vm.addToInUse(QStringLiteral("no-such-item")));
        QVERIFY(vm.addToInUse(QStringLiteral("00000000-0000-0000-0000-0000000000a2")));
        QCOMPARE(vm.inUseCount(), 1);
        // 幂等：重复加入不增加。
        QVERIFY(vm.addToInUse(QStringLiteral("00000000-0000-0000-0000-0000000000a2")));
        QCOMPARE(vm.inUseCount(), 1);
        QVERIFY(vm.removeFromInUse(QStringLiteral("00000000-0000-0000-0000-0000000000a2")));
        QCOMPARE(vm.inUseCount(), 0);
        // 不改变条目本身状态。
        QSqlQuery check(DatabaseManager::instance().database());
        QVERIFY(check.exec(QStringLiteral(
            "SELECT status FROM knowledge_items_v5 WHERE uid="
            "'00000000-0000-0000-0000-0000000000a1'")));
        QVERIFY(check.next());
        QCOMPARE(check.value(0).toString(), QStringLiteral("candidate"));
        // 给候选挂一个当前版本：接受时应同步版本状态 draft → active。
        QSqlQuery versionSeed(DatabaseManager::instance().database());
        QVERIFY(versionSeed.exec(QStringLiteral(
            "INSERT INTO knowledge_versions_v5(uid,knowledge_item_id,version_no,status,summary,"
            "content_hash,language,valid_from,created_at,created_by) "
            "SELECT '00000000-0000-0000-0000-0000000000b1',id,1,'draft','摘要','h1','zh',"
            "'2026-12-14T00:00:00Z','2026-12-14T00:00:00Z','ai' FROM knowledge_items_v5 "
            "WHERE uid='00000000-0000-0000-0000-0000000000a1'")));
        QVERIFY(versionSeed.exec(QStringLiteral(
            "UPDATE knowledge_items_v5 SET current_version_uid="
            "'00000000-0000-0000-0000-0000000000b1' WHERE uid="
            "'00000000-0000-0000-0000-0000000000a1'")));
        // 候选接受：只有 candidate 能转 active。
        QVERIFY(vm.acceptCandidate(candidateUid));
        QSqlQuery versionCheck(DatabaseManager::instance().database());
        QVERIFY(versionCheck.exec(QStringLiteral(
            "SELECT status FROM knowledge_versions_v5 WHERE uid="
            "'00000000-0000-0000-0000-0000000000b1'")));
        QVERIFY(versionCheck.next());
        QCOMPARE(versionCheck.value(0).toString(), QStringLiteral("active"));
        QCOMPARE(vm.inboxCount(), 0);
        QVERIFY(!vm.acceptCandidate(candidateUid));
        QSqlQuery status(DatabaseManager::instance().database());
        QVERIFY(status.exec(QStringLiteral(
            "SELECT status FROM knowledge_items_v5 WHERE uid="
            "'00000000-0000-0000-0000-0000000000a1'")));
        QVERIFY(status.next());
        QCOMPARE(status.value(0).toString(), QStringLiteral("active"));
        // 新候选拒绝 → archived，不再出现在收件箱。
        QSqlQuery add(DatabaseManager::instance().database());
        QVERIFY(add.exec(QStringLiteral(
            "INSERT INTO knowledge_items_v5(uid,library_type,title,domain_code,status,"
            "owner_scope,created_by,created_at,updated_at,revision) VALUES"
            "('00000000-0000-0000-0000-0000000000a3','method','候选方法 C','learning',"
            "'candidate','user','ai','2026-12-14T00:00:00Z','2026-12-14T00:00:00Z',1)")));
        vm.refresh();
        QCOMPARE(vm.inboxCount(), 1);
        QVERIFY(vm.dismissCandidate(QStringLiteral("00000000-0000-0000-0000-0000000000a3")));
        QCOMPARE(vm.inboxCount(), 0);
    }

private:
    QString m_path;
};

QTEST_GUILESS_MAIN(TstShelf)
#include "tst_shelf.moc"
