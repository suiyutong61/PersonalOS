// 第一阶段：首次初始化（A 段 + B 段 + 基线 + 首个小行动）
// 覆盖：目录与必答/跳过语义、退出续答、确定性基线、推测反馈、B 段续答与 v0.2、
//       先开始物化真实目标 + active MEL + 任务、幂等、老用户不强制初始化。
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QSqlError>
#include <QSqlQuery>

#include "application/usecases/onboarding/OnboardingUseCases.h"
#include "database/DatabaseManager.h"
#include "database/Migrations.h"
#include "infrastructure/persistence/UserProfileBootstrap.h"
#include "presentation/viewmodels/OnboardingViewModel.h"

using namespace PersonOS;
using namespace PersonOS::Application::Onboarding;

class TstOnboarding : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_path = QDir::temp().filePath(QStringLiteral("personos_onboarding_test.db"));
        QFile::remove(m_path);
        QFile::remove(m_path + QStringLiteral("-wal"));
        QFile::remove(m_path + QStringLiteral("-shm"));
        qputenv("PERSONOS_DB_PATH", m_path.toUtf8());
        QVERIFY2(DatabaseManager::instance().open(),
                 qPrintable(DatabaseManager::instance().lastError()));
        QVERIFY(Infrastructure::ensureStartupSeeded(DatabaseManager::instance().database()));
        QCOMPARE(Migrations::kLatestVersion, 19);
    }

    void catalog()
    {
        QCOMPARE(aQuestions().size(), 10);
        QCOMPARE(bQuestions().size(), 19);
        QCOMPARE(bQuestions().first().code, QStringLiteral("Q11"));
        QString error;
        Answer empty;
        QVERIFY(!validateAnswer(*questionByCode(QStringLiteral("Q03")), empty, &error));
        QVERIFY(validateAnswer(*questionByCode(QStringLiteral("Q01")), empty, &error));
        Answer unknown;
        unknown.unknown = true;
        QVERIFY(validateAnswer(*questionByCode(QStringLiteral("Q02")), unknown, &error));
        QVERIFY(!validateAnswer(*questionByCode(QStringLiteral("Q03")), unknown, &error));
    }

    void wizardSavesAndResumes()
    {
        OnboardingViewModel vm;
        vm.refresh();
        QCOMPARE(vm.screen(), QStringLiteral("wizard"));
        QCOMPARE(vm.questionCount(), 10);
        QVERIFY(vm.currentCanSkip());
        QVERIFY(vm.submitCurrent());            // Q01 留空 → skipped
        QCOMPARE(vm.currentCode(), QStringLiteral("Q02"));
        QVERIFY(!vm.submitCurrent());           // 必答
        vm.setCurrentAnswerText(QStringLiteral("考研 408"));
        QVERIFY(vm.submitCurrent());
        vm.setCurrentAnswerText(QStringLiteral("12 月通过四级"));
        QVERIFY(vm.submitCurrent());
        QCOMPARE(vm.currentCode(), QStringLiteral("Q04"));

        OnboardingViewModel resumed;
        resumed.refresh();
        QCOMPARE(resumed.currentCode(), QStringLiteral("Q04"));
        resumed.goBack();
        QCOMPARE(resumed.currentAnswerText(), QStringLiteral("12 月通过四级"));
        QVERIFY(resumed.submitCurrent());
        QCOMPARE(resumed.currentCode(), QStringLiteral("Q04"));
    }

    void completesABaselineAndDeepInterview()
    {
        OnboardingViewModel vm;
        vm.refresh();
        QCOMPARE(vm.currentCode(), QStringLiteral("Q04"));
        QVERIFY(vm.submitCurrent());                       // Q04 留空 skipped
        QVERIFY(vm.skipCurrent());                         // Q05
        QCOMPARE(vm.currentCode(), QStringLiteral("Q06"));
        const QStringList options = vm.currentOptions();
        QVERIFY(options.size() >= 3);
        vm.toggleOption(0);
        vm.toggleOption(2);
        vm.setCurrentAnswerText(QStringLiteral("能讲清替换策略"));
        QVERIFY(vm.submitCurrent());                       // Q06
        vm.setCurrentAnswerText(QStringLiteral("每周可用约 5 小时"));
        QVERIFY(vm.submitCurrent());                       // Q07
        vm.toggleOption(0);                                // 启动困难
        vm.toggleOption(1);                                // 难以持续（Q08 已改多选）
        QVERIFY(vm.submitCurrent());                       // Q08
        QVERIFY(vm.submitCurrent());                       // Q09 默认
        QVERIFY(vm.submitCurrent());                       // Q10 默认
        QCOMPARE(vm.screen(), QStringLiteral("baseline"));
        QVERIFY(!vm.onboardingCompleted());
        QCOMPARE(vm.actionCount(), 3);
        QVERIFY(!vm.actionTitle().isEmpty());
        QCOMPARE(vm.baselineVersionLabel(), QStringLiteral("v0.1"));
        QString facts;
        for (const auto &row : vm.baselineFacts())
            facts += row.toMap().value(QStringLiteral("value")).toString() + "|";
        QVERIFY(facts.contains(QStringLiteral("12 月通过四级")));
        QVERIFY(facts.contains(QStringLiteral("启动困难")));
        QVERIFY(facts.contains(QStringLiteral("难以持续")));
        QVERIFY(vm.baselineUnknowns().join("|").contains(QStringLiteral("已有基础（尚未填写）")));

        // B 段：续答、中途返回、完成升 v0.2。
        vm.startDeepInterview();
        QCOMPARE(vm.questionCount(), 19);
        QCOMPARE(vm.currentCode(), QStringLiteral("Q11"));
        vm.setCurrentAnswerText(QStringLiteral("王道计组"));
        QVERIFY(vm.submitCurrent());
        vm.returnToBaseline();
        QCOMPARE(vm.screen(), QStringLiteral("baseline"));
        QCOMPARE(vm.baselineDeepFacts().size(), 1);
        vm.startDeepInterview();
        QCOMPARE(vm.currentCode(), QStringLiteral("Q12"));
        for (int guard = 0; guard < 40 && vm.screen() == QStringLiteral("wizard"); ++guard) {
            if (vm.currentCode() == QStringLiteral("Q13")) {
                const int index = vm.currentOptions().indexOf(QStringLiteral("25–45 分钟"));
                QVERIFY(index >= 0);
                vm.toggleOption(index);
                QVERIFY(vm.submitCurrent());
            } else {
                QVERIFY(vm.skipCurrent());
            }
        }
        QCOMPARE(vm.screen(), QStringLiteral("baseline"));
        QCOMPARE(vm.baselineVersionLabel(), QStringLiteral("v0.2"));
        QCOMPARE(vm.actionMinutes(), 15);   // Q08=启动困难 → tiny 方案，30 的一半

        // 推测反馈落库并覆盖。
        vm.setBaselineVerdict(QStringLiteral("I01"), QStringLiteral("agree"));
        vm.setBaselineVerdict(QStringLiteral("I01"), QStringLiteral("unsure"));
        QCOMPARE(countOf(QStringLiteral(
                     "SELECT COUNT(*) FROM baseline_feedback_v13 WHERE verdict='unsure'")),
                 1);
    }

    void confirmStartMaterializesPlan()
    {
        OnboardingViewModel vm;
        vm.refresh();
        QCOMPARE(vm.screen(), QStringLiteral("baseline"));
        const QString title = vm.actionTitle();
        const int minutes = vm.actionMinutes();
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM goals_v3")), 0);
        QVERIFY(vm.confirmStart());
        QCOMPARE(vm.screen(), QStringLiteral("lightHome"));
        QVERIFY(vm.onboardingCompleted());
        QVERIFY(vm.lightHasPlan());
        QCOMPARE(vm.lightNextTitle(), title);
        QCOMPARE(vm.lightNextMinutes(), minutes);
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM goals_v3 WHERE status='active'")), 1);
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mels_v4 WHERE state='active'")), 1);
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mel_tasks_v4 WHERE required=1")), 1);
        QVERIFY(vm.confirmStart());   // 幂等
        QCOMPARE(countOf(QStringLiteral("SELECT COUNT(*) FROM mels_v4")), 1);
    }

    void completedUserLandsOnLightHome()
    {
        OnboardingViewModel vm;
        vm.refresh();
        QCOMPARE(vm.screen(), QStringLiteral("lightHome"));
        vm.editBaseline();
        QCOMPARE(vm.screen(), QStringLiteral("baseline"));
        vm.backToLightHome();
        QCOMPARE(vm.screen(), QStringLiteral("lightHome"));
    }

    void legacyUserWithDataSkipsOnboarding()
    {
        QSqlQuery cleanup(DatabaseManager::instance().database());
        QVERIFY(cleanup.exec(QStringLiteral("DELETE FROM onboarding_sessions_v13")));
        OnboardingViewModel vm;
        vm.refresh();
        QCOMPARE(vm.screen(), QStringLiteral("existing"));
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

QTEST_GUILESS_MAIN(TstOnboarding)
#include "tst_onboarding.moc"
