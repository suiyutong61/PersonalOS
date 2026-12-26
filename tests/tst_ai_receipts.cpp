// AI 使用收据：只读 ai_calls_v6/ai_jobs_v6 的元数据与用量，不泄露提示词/凭据。
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QSqlQuery>

#include "database/DatabaseManager.h"
#include "database/Migrations.h"
#include "infrastructure/persistence/UserProfileBootstrap.h"
#include "presentation/viewmodels/AiReceiptsViewModel.h"

using namespace PersonOS;

class TstAiReceipts : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_path = QDir::temp().filePath(QStringLiteral("personos_ai_receipts_test.db"));
        QFile::remove(m_path);
        QFile::remove(m_path + QStringLiteral("-wal"));
        QFile::remove(m_path + QStringLiteral("-shm"));
        qputenv("PERSONOS_DB_PATH", m_path.toUtf8());
        QVERIFY2(DatabaseManager::instance().open(),
                 qPrintable(DatabaseManager::instance().lastError()));
        QVERIFY(Infrastructure::ensureStartupSeeded(DatabaseManager::instance().database()));
        QCOMPARE(Migrations::kLatestVersion, 19);
    }

    void emptyThenAggregatesWithoutLeakingSecrets()
    {
        AiReceiptsViewModel vm;
        vm.refresh();
        QCOMPARE(vm.callCount(), 0);
        QVERIFY(vm.summaryText().contains(QStringLiteral("还没有")));

        QSqlQuery q(DatabaseManager::instance().database());
        QVERIFY(q.exec(QStringLiteral(
            "INSERT INTO ai_provider_configs_v6(uid,provider_code,display_name,endpoint,model,"
            "credential_ref,capabilities_json,enabled,created_at,updated_at,revision) VALUES"
            "('p1','deepseek','DeepSeek 主连接','https://example.invalid','deepseek-chat',"
            "'secret-ref-123','{}',1,'2026-12-15T00:00:00Z','2026-12-15T00:00:00Z',1)")));
        QVERIFY(q.exec(QStringLiteral(
            "INSERT INTO ai_jobs_v6(uid,job_type,status,request_json,schema_version,"
            "idempotency_key,max_attempts,created_at,updated_at) VALUES"
            "('j1','advisor_answer','completed','{\"prompt\":\"私有提示词\"}','v1','k1',3,"
            "'2026-12-15T00:00:00Z','2026-12-15T00:00:00Z'),"
            "('j2','mel_proposal','failed_terminal','{\"prompt\":\"私有提示词\"}','v1','k2',3,"
            "'2026-12-15T01:00:00Z','2026-12-15T01:00:00Z')")));
        QVERIFY(q.exec(QStringLiteral(
            "INSERT INTO ai_calls_v6(uid,job_id,provider_config_id,request_hash,context_hash,"
            "usage_json,latency_ms,status,created_at) VALUES"
            "('c1',(SELECT id FROM ai_jobs_v6 WHERE uid='j1'),(SELECT id FROM ai_provider_configs_v6 WHERE uid='p1'),"
            "'reqhash','ctxhash','{\"total_tokens\":120}',800,'completed','2026-12-15T00:00:10Z'),"
            "('c2',(SELECT id FROM ai_jobs_v6 WHERE uid='j2'),(SELECT id FROM ai_provider_configs_v6 WHERE uid='p1'),"
            "'reqhash2','ctxhash2','{\"prompt_tokens\":30,\"completion_tokens\":20}',300,'failed','2026-12-15T01:00:10Z')")));
        q.finish();

        vm.refresh();
        QCOMPARE(vm.callCount(), 2);
        QCOMPARE(vm.totalTokens(), 170);
        QCOMPARE(vm.failedCount(), 1);
        QVERIFY(vm.summaryText().contains(QStringLiteral("170 tokens")));
        QVERIFY(vm.summaryText().contains(QStringLiteral("550 ms")));
        QCOMPARE(vm.callsModel()->rowCount(), 2);
        for (int i = 0; i < vm.callsModel()->rowCount(); ++i) {
            const QString title = vm.callsModel()->index(i, 0)
                                      .data(ListItemModel::TitleRole).toString();
            const QString subtitle = vm.callsModel()->index(i, 0)
                                         .data(ListItemModel::SubtitleRole).toString();
            QVERIFY(title.contains(QStringLiteral("DeepSeek 主连接")));
            QVERIFY(!title.contains(QStringLiteral("secret-ref-123")));
            QVERIFY(!title.contains(QStringLiteral("私有提示词")));
            QVERIFY(!subtitle.contains(QStringLiteral("私有提示词")));
        }
        const QString top = vm.callsModel()->index(0, 0)
                                .data(ListItemModel::TitleRole).toString();
        QVERIFY(top.startsWith(QStringLiteral("mel_proposal")));   // 最新在前
    }

private:
    QString m_path;
};

QTEST_GUILESS_MAIN(TstAiReceipts)
#include "tst_ai_receipts.moc"
