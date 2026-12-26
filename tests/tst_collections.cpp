// 第四阶段：集合与标签（迁移 v19）
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QSqlQuery>

#include "database/DatabaseManager.h"
#include "database/Migrations.h"
#include "infrastructure/persistence/UserProfileBootstrap.h"
#include "presentation/viewmodels/CollectionsViewModel.h"

using namespace PersonOS;

class TstCollections : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_path = QDir::temp().filePath(QStringLiteral("personos_collections_test.db"));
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
            "('i1','method','方法一','learning','active','user','ai','t','t',1),"
            "('i2','tip','贴士二','learning','candidate','user','ai','t','t',1)")));
    }

    void collectionsAndTagsFlow()
    {
        CollectionsViewModel vm;
        vm.refresh();
        QCOMPARE(vm.count(), 0);
        QVERIFY(!vm.createCollection(QStringLiteral("  ")));
        QVERIFY(vm.createCollection(QStringLiteral("本月重点")));
        QCOMPARE(vm.count(), 1);
        QVERIFY(!vm.createCollection(QStringLiteral("本月重点")));   // 同名拒绝
        QVERIFY(!vm.selectedUid().isEmpty());
        QCOMPARE(vm.selectedName(), QStringLiteral("本月重点"));

        QVERIFY(!vm.addItemToSelected(QStringLiteral("missing")));
        QVERIFY(vm.addItemToSelected(QStringLiteral("i1")));
        QVERIFY(vm.addItemToSelected(QStringLiteral("i1")));      // 幂等
        QCOMPARE(vm.itemsModel()->rowCount(), 1);

        // 第二个集合：同一资料可属于多个集合而不复制。
        QVERIFY(vm.createCollection(QStringLiteral("待复习")));
        QCOMPARE(vm.count(), 2);
        QVERIFY(vm.addItemToSelected(QStringLiteral("i1")));
        QCOMPARE(vm.itemsModel()->rowCount(), 1);
        QCOMPARE(vm.allItemsModel()->rowCount(), 2);
        // 知识条目本身未被修改。
        QSqlQuery check(DatabaseManager::instance().database());
        QVERIFY(check.exec(QStringLiteral(
            "SELECT COUNT(*) FROM knowledge_items_v5 WHERE uid='i1' AND status='active'")));
        QVERIFY(check.next());
        QCOMPARE(check.value(0).toInt(), 1);

        QVERIFY(vm.addTag(QStringLiteral("i1"), QStringLiteral("重点")));
        QVERIFY(vm.addTag(QStringLiteral("i1"), QStringLiteral("重点")));   // 去重
        QVERIFY(vm.addTag(QStringLiteral("i1"), QStringLiteral("待复习")));
        QCOMPARE(vm.tagsOf(QStringLiteral("i1")).size(), 2);
        QVERIFY(!vm.addTag(QStringLiteral("i1"), QStringLiteral(" ")));
        QVERIFY(!vm.addTag(QStringLiteral("missing"), QStringLiteral("x")));
        QVERIFY(vm.removeTag(QStringLiteral("i1"), QStringLiteral("重点")));
        QCOMPARE(vm.tagsOf(QStringLiteral("i1")).size(), 1);

        QVERIFY(vm.removeItemFromSelected(QStringLiteral("i1")));
        QCOMPARE(vm.itemsModel()->rowCount(), 0);

        const QString secondUid = vm.selectedUid();
        QVERIFY(vm.deleteCollection(secondUid));
        QCOMPARE(vm.count(), 1);
        // 删除集合后资料仍在知识库。
        QVERIFY(check.exec(QStringLiteral(
            "SELECT COUNT(*) FROM knowledge_items_v5 WHERE uid='i1'")));
        QVERIFY(check.next());
        QCOMPARE(check.value(0).toInt(), 1);
    }

private:
    QString m_path;
};

QTEST_GUILESS_MAIN(TstCollections)
#include "tst_collections.moc"
