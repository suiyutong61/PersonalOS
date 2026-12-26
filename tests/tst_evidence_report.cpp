// 学习证据周报：只读聚合最近 7 天的投入/事实/短复盘。
#include <QtTest>

#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QSqlQuery>
#include <QStandardPaths>

#include "database/DatabaseManager.h"
#include "database/Migrations.h"
#include "infrastructure/persistence/UserProfileBootstrap.h"
#include "presentation/viewmodels/EvidenceReportViewModel.h"

using namespace PersonOS;

class TstEvidenceReport : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // 导出到默认位置时使用 Qt 测试目录，避免写入真实“文档”目录。
        QStandardPaths::setTestModeEnabled(true);
        m_path = QDir::temp().filePath(QStringLiteral("personos_report_test.db"));
        QFile::remove(m_path);
        QFile::remove(m_path + QStringLiteral("-wal"));
        QFile::remove(m_path + QStringLiteral("-shm"));
        qputenv("PERSONOS_DB_PATH", m_path.toUtf8());
        QVERIFY2(DatabaseManager::instance().open(),
                 qPrintable(DatabaseManager::instance().lastError()));
        QVERIFY(Infrastructure::ensureStartupSeeded(DatabaseManager::instance().database()));
        QCOMPARE(Migrations::kLatestVersion, 19);
    }

    void emptyWeekIsHonestAndExports()
    {
        EvidenceReportViewModel vm;
        vm.refresh();
        QVERIFY(vm.reportText().contains(QStringLiteral("PersonOS 学习证据周报")));
        QVERIFY(vm.reportText().contains(QStringLiteral("未记录不等于没有发生")));
        QVERIFY(vm.reportText().contains(QStringLiteral("这周还没有短复盘")));
        QVERIFY(!vm.reportText().contains(QStringLiteral("综合得分")));
        const QString out = QDir::temp().filePath(QStringLiteral("personos_report_export.md"));
        QFile::remove(out);
        QCOMPARE(vm.exportToFile(out), out);
        QVERIFY(QFile::exists(out));
        QFile f(out);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(QString::fromUtf8(f.readAll()).contains(QStringLiteral("学习证据周报")));
        QVERIFY(vm.exportToFile(QString()).isEmpty());
    }

    void aggregatesFactsAndReviews()
    {
        QSqlQuery user(DatabaseManager::instance().database());
        QVERIFY(user.exec(QStringLiteral("SELECT id FROM user_profiles_v3 LIMIT 1")));
        QVERIFY(user.next());
        const int userId = user.value(0).toInt();
        user.finish();
        const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
        QSqlQuery q(DatabaseManager::instance().database());
        q.prepare(QStringLiteral(
            "INSERT INTO daily_facts_v15(uid,user_id,fact_type,reason,note,minutes,occurred_at,"
            "recorded_at,actor_type,idempotency_key) VALUES('f1',?,'rest','','补觉',30,?,?,'user','k1')"));
        q.addBindValue(userId); q.addBindValue(now); q.addBindValue(now);
        QVERIFY(q.exec());
        q.finish();
        QSqlQuery r(DatabaseManager::instance().database());
        r.prepare(QStringLiteral(
            "INSERT INTO short_reviews_v17(uid,user_id,actual,deviation,next_choice,created_at) "
            "VALUES('r1',?,?,?,'adjust',?)"));
        r.addBindValue(userId); r.addBindValue(QStringLiteral("读完第一章"));
        r.addBindValue(QStringLiteral("估时少了")); r.addBindValue(now);
        QVERIFY(r.exec());
        r.finish();

        EvidenceReportViewModel vm;
        vm.refresh();
        const QString text = vm.reportText();
        QVERIFY(text.contains(QStringLiteral("主动休息：1 次，共 30 分钟")));
        QVERIFY(text.contains(QStringLiteral("调整 1")));
        QVERIFY(text.contains(QStringLiteral("读完第一章")));
        QVERIFY(text.contains(QStringLiteral("估时少了")));
    }

    void exportsToDefaultDocumentsFolder()
    {
        EvidenceReportViewModel vm;
        vm.refresh();
        const QString path = vm.exportToDefault();
        QVERIFY2(!path.isEmpty(), qPrintable(vm.error()));
        QVERIFY(path.contains(QStringLiteral("PersonOS")));
        QVERIFY(path.endsWith(QStringLiteral(".md")));
        QVERIFY(QFile::exists(path));
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QVERIFY(QString::fromUtf8(f.readAll()).contains(QStringLiteral("学习证据周报")));
        QVERIFY(vm.notice().contains(QStringLiteral("已导出周报到")));
        f.close();
        QVERIFY(QFile::remove(path));
    }

private:
    QString m_path;
};

QTEST_GUILESS_MAIN(TstEvidenceReport)
#include "tst_evidence_report.moc"
