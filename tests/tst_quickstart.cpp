// “零访谈”快速开始：只答 Q03/Q07/Q10 三题即可得到基线 + 首个小行动。
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QSqlQuery>

#include "database/DatabaseManager.h"
#include "database/Migrations.h"
#include "infrastructure/persistence/UserProfileBootstrap.h"
#include "presentation/viewmodels/OnboardingViewModel.h"

using namespace PersonOS;

class TstQuickStart : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_path = QDir::temp().filePath(QStringLiteral("personos_quickstart_test.db"));
        QFile::remove(m_path);
        QFile::remove(m_path + QStringLiteral("-wal"));
        QFile::remove(m_path + QStringLiteral("-shm"));
        qputenv("PERSONOS_DB_PATH", m_path.toUtf8());
        QVERIFY2(DatabaseManager::instance().open(),
                 qPrintable(DatabaseManager::instance().lastError()));
        QVERIFY(Infrastructure::ensureStartupSeeded(DatabaseManager::instance().database()));
        QCOMPARE(Migrations::kLatestVersion, 19);
    }

    void threeQuestionsReachBaselineAndStart()
    {
        OnboardingViewModel vm;
        vm.refresh();
        QCOMPARE(vm.screen(), QStringLiteral("wizard"));
        QCOMPARE(vm.questionIndex(), 0);
        QVERIFY(!vm.quickMode());

        vm.startQuickStart();
        QVERIFY(vm.quickMode());
        QCOMPARE(vm.currentCode(), QStringLiteral("Q03"));
        vm.setCurrentAnswerText(QStringLiteral("两周看完概率论第一章"));
        QVERIFY(vm.submitCurrent());
        QCOMPARE(vm.currentCode(), QStringLiteral("Q07"));   // 跳过 Q04–Q06
        vm.setCurrentAnswerText(QStringLiteral("每周可用约 4 小时"));
        QVERIFY(vm.submitCurrent());
        QCOMPARE(vm.currentCode(), QStringLiteral("Q10"));
        QVERIFY(vm.submitCurrent());

        QCOMPARE(vm.screen(), QStringLiteral("baseline"));
        QVERIFY(!vm.quickMode());
        QString facts;
        for (const auto &row : vm.baselineFacts())
            facts += row.toMap().value(QStringLiteral("value")).toString() + "|";
        QVERIFY(facts.contains(QStringLiteral("两周看完概率论第一章")));
        QVERIFY(facts.contains(QStringLiteral("每周可用约 4 小时")));
        QVERIFY(vm.baselineUnknowns().join("|").contains(QStringLiteral("已有基础（尚未填写）")));
        QVERIFY(!vm.actionTitle().isEmpty());
        // 未答的 A 段题没有被伪造成答案。
        QSqlQuery count(DatabaseManager::instance().database());
        QVERIFY(count.exec(QStringLiteral(
            "SELECT COUNT(*) FROM onboarding_answers_v13 WHERE answer_state='answered'")));
        QVERIFY(count.next());
        QCOMPARE(count.value(0).toInt(), 3);

        QVERIFY2(vm.confirmStart(), qPrintable(vm.validationMessage()));
        QCOMPARE(vm.screen(), QStringLiteral("lightHome"));
        QSqlQuery goals(DatabaseManager::instance().database());
        QVERIFY(goals.exec(QStringLiteral("SELECT COUNT(*) FROM goals_v3 WHERE status='active'")));
        QVERIFY(goals.next());
        QCOMPARE(goals.value(0).toInt(), 1);

        // 刷新后仍回到 lightHome（不是 wizard）。
        OnboardingViewModel reloaded;
        reloaded.refresh();
        QCOMPARE(reloaded.screen(), QStringLiteral("lightHome"));
    }

private:
    QString m_path;
};

QTEST_GUILESS_MAIN(TstQuickStart)
#include "tst_quickstart.moc"
