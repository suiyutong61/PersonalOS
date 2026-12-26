// IMP-008：QML 冒烟测试（requirements 10.8 UI 验收的一部分）
// 离屏加载九页 + 导航壳，验证类型注册、组件与页面无 QML 错误；
// 页面级 ViewModel 的加载行为通过临时数据库验证（空数据 → empty 状态不崩溃）。
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QSettings>
#include <QSignalSpy>
#include <QSqlQuery>

#include "application/usecases/goal/GoalUseCases.h"
#include "application/usecases/mel/MelUseCases.h"
#include "application/usecases/review/ReviewUseCases.h"
#include "database/DatabaseManager.h"
#include "infrastructure/knowledge/LearningManifestSeed.h"
#include "infrastructure/knowledge/ReviewQuestionnaireSeed.h"
#include "infrastructure/knowledge/StateDefinitionsSeed.h"
#include "infrastructure/foundation/QtSystemClock.h"
#include "infrastructure/foundation/QtUidGenerator.h"
#include "infrastructure/persistence/SqlGoalRepository.h"
#include "infrastructure/persistence/SqlMelRepository.h"
#include "infrastructure/persistence/SqlReviewRepository.h"
#include "presentation/viewmodels/AdvisorViewModel.h"
#include "presentation/viewmodels/AppNotifier.h"
#include "presentation/viewmodels/ListItemModel.h"
#include "presentation/viewmodels/ReviewViewModel.h"

namespace {
QStringList g_qmlDiagnostics;

void collectQmlDiagnostic(QtMsgType type, const QMessageLogContext &, const QString &message)
{
    if (type == QtWarningMsg || type == QtCriticalMsg)
        g_qmlDiagnostics.append(message);
}
} // namespace

class TstQmlSmoke : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // 离屏渲染：验证 QML 加载，不弹出窗口
        qputenv("QT_QPA_PLATFORM", "offscreen");
        m_path = QDir::temp().filePath(QStringLiteral("personos_qml_smoke.db"));
        QFile::remove(m_path);
        QFile::remove(m_path + QStringLiteral("-wal"));
        QFile::remove(m_path + QStringLiteral("-shm"));
        qputenv("PERSONOS_DB_PATH", m_path.toUtf8());
        QVERIFY2(DatabaseManager::instance().open(),
                 qPrintable(DatabaseManager::instance().lastError()));
        PersonOS::Infrastructure::QtSystemClock clock;
        QVERIFY(PersonOS::Infrastructure::LearningManifestSeed(
                    DatabaseManager::instance().database(), clock)
                    .ensureSeeded());
        QVERIFY(PersonOS::Infrastructure::StateDefinitionsSeed(
                    DatabaseManager::instance().database(), clock)
                    .ensureSeeded());
        QVERIFY(PersonOS::Infrastructure::ReviewQuestionnaireSeed(
                    DatabaseManager::instance().database(), clock)
                    .ensureSeeded());

        // 让九页加载时进入“有数据”分支，特别是 ReviewPage 的问卷 delegate。
        QSqlQuery user(DatabaseManager::instance().database());
        QVERIFY(user.exec(QStringLiteral(
            "INSERT INTO user_profiles_v3(uid,timezone_id,locale,onboarding_status,"
            "profile_json,created_at,updated_at) VALUES("
            "'00000000-0000-0000-0000-0000000000aa','Asia/Shanghai','zh-CN',"
            "'complete','{}','2026-11-01T00:00:00Z','2026-11-01T00:00:00Z')")));
        QSqlQuery manifest(DatabaseManager::instance().database());
        QVERIFY(manifest.exec(QStringLiteral(
            "SELECT uid FROM domain_manifests_v3 WHERE domain_code='learning'")));
        QVERIFY(manifest.next());
        QSqlQuery version(DatabaseManager::instance().database());
        QVERIFY(version.exec(QStringLiteral(
            "SELECT uid FROM domain_manifest_versions_v3 WHERE version_no=1")));
        QVERIFY(version.next());

        PersonOS::Infrastructure::QtUidGenerator uids;
        PersonOS::Infrastructure::SqlGoalRepository goalsRepo(
            DatabaseManager::instance().database(), clock);
        PersonOS::Application::GoalUseCases goals(goalsRepo, uids, clock);
        PersonOS::Application::GoalUseCases::CreateInput goalInput;
        goalInput.userId = *PersonOS::Domain::Uid::parse(
            "00000000-0000-0000-0000-0000000000aa");
        goalInput.domainManifestId = *PersonOS::Domain::Uid::parse(
            manifest.value(0).toString().toStdString());
        goalInput.title = "QML Review 集成目标";
        goalInput.desiredLevelJson = "{}";
        goalInput.userDefinedLevel = true;
        const auto goal = goals.createGoal(goalInput);
        QVERIFY(goal);

        PersonOS::Infrastructure::SqlMelRepository melRepo(
            DatabaseManager::instance().database(), clock);
        PersonOS::Application::MelUseCases mels(melRepo, uids, clock);
        PersonOS::Application::MelUseCases::CreateInput melInput;
        melInput.userId = goalInput.userId;
        melInput.goalId = goal.value().goal.uid;
        melInput.manifestVersionId = *PersonOS::Domain::Uid::parse(
            version.value(0).toString().toStdString());
        melInput.title = "QML Review 集成 MEL";
        melInput.plannedStartAt = "2026-11-01T00:00:00Z";
        melInput.plannedEndAt = "2026-11-04T00:00:00Z";
        melInput.capacityMin = 120;
        melInput.reserveMin = 20;
        melInput.rationale = "QML smoke";
        PersonOS::Domain::MelTask task;
        task.title = "复习问卷与验收";
        task.plannedEffortMin = 60;
        task.required = true;
        melInput.tasks = {task};
        const auto mel = mels.createMelProposal(melInput);
        QVERIFY(mel);
        QVERIFY(mels.submitForConfirmation(mel.value().mel.uid, 1));
        QVERIFY(mels.confirmAndActivate(mel.value().mel.uid, 2));
        PersonOS::Infrastructure::SqlReviewRepository reviewsRepo(
            DatabaseManager::instance().database(), clock);
        PersonOS::Application::ReviewUseCases reviews(reviewsRepo, uids, clock);
        QVERIFY(reviews.openReview(mel.value().mel.uid));
    }

    void mainWindowLoads()
    {
        g_qmlDiagnostics.clear();
        qInstallMessageHandler(collectQmlDiagnostic);
        QQmlApplicationEngine engine;
        // 与 main.cpp 同款装配：应用内提醒横幅单例（Toast 依赖）；
        // 独立 URI PersonOS.App，避免与 QML 模块 URI 冲突
        qmlRegisterSingletonInstance("PersonOS.App", 1, 0, "AppNotifier",
                                     &PersonOS::Presentation::AppNotifier::instance());
        QSignalSpy failed(&engine, &QQmlApplicationEngine::objectCreationFailed);
        engine.loadFromModule("PersonOS", "Main");
        QTRY_COMPARE_WITH_TIMEOUT(engine.rootObjects().size(), 1, 5000);
        QCOMPARE(failed.count(), 0);
        QVERIFY(!engine.rootObjects().isEmpty());
        const QObject *window = engine.rootObjects().first();
        QVERIFY2(window, "Main window must be created");
        QTest::qWait(300);
        QStringList failures;
        for (const auto &message : g_qmlDiagnostics) {
            if (message.contains(QStringLiteral("TypeError"))
                || message.contains(QStringLiteral("ReferenceError"))
                || message.contains(QStringLiteral("Unable to assign"))
                || message.contains(QStringLiteral("is not defined"))
                || message.contains(QStringLiteral("Binding loop"))
                || message.contains(QStringLiteral("Maximum call stack")))
                failures.append(message);
        }
        qInstallMessageHandler(nullptr);
        QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QStringLiteral("\n"))));
    }

    void reviewViewModelCommands()
    {
        PersonOS::ReviewViewModel vm;
        vm.refresh();
        QCOMPARE(vm.pageState(), QStringLiteral("ready"));
        QVERIFY(!vm.reviewUid().isEmpty());
        const QString melUid = vm.pendingMelUid();
        QVERIFY(!melUid.isEmpty());
        QCOMPARE(vm.assessmentsModel()->rowCount(), 0);

        QVERIFY(QMetaObject::invokeMethod(&vm, "createLocalAssessment"));
        QVERIFY(!vm.assessmentUid().isEmpty());
        const int count = vm.assessmentsModel()->rowCount();
        QCOMPARE(count, 1);
        QVERIFY(QMetaObject::invokeMethod(&vm, "createLocalAssessment"));
        QCOMPARE(vm.assessmentsModel()->rowCount(), count);   // 不造第二份
        QCOMPARE(vm.pageState(), QStringLiteral("invalid"));

        // 完整作答→逐题三档→确认（此时 MEL 仍 active，确认不应推进状态机）。
        vm.refresh();
        QSqlQuery itemQuery(DatabaseManager::instance().database());
        itemQuery.prepare(QStringLiteral(
            "SELECT i.uid FROM assessment_items_v4 i WHERE i.assessment_id="
            "(SELECT id FROM assessments_v4 WHERE uid=?) ORDER BY i.sequence_no"));
        itemQuery.addBindValue(vm.assessmentUid());
        QVERIFY(itemQuery.exec());
        QVariantMap answers;
        QStringList assessmentItems;
        while (itemQuery.next()) {
            const QString itemUid = itemQuery.value(0).toString();
            assessmentItems.append(itemUid);
            answers.insert(itemUid, QStringLiteral("独立回答 %1").arg(assessmentItems.size()));
        }
        QVERIFY(!assessmentItems.isEmpty());
        QVERIFY(QMetaObject::invokeMethod(&vm, "submitAssessmentAnswers",
                                          Q_ARG(QVariantMap, answers)));
        QVERIFY(vm.assessmentSubmitted());
        for (const auto &itemUid : assessmentItems)
            QVERIFY(QMetaObject::invokeMethod(&vm, "setAssessmentMastery",
                                              Q_ARG(QString, itemUid),
                                              Q_ARG(QString, QStringLiteral("fluent"))));
        QVERIFY(QMetaObject::invokeMethod(&vm, "scoreAssessment"));
        QVERIFY(vm.assessmentScored());
        QVERIFY(QMetaObject::invokeMethod(&vm, "confirmAssessment"));
        QVERIFY(vm.assessmentConfirmed());
        QSqlQuery confirmedResults(DatabaseManager::instance().database());
        confirmedResults.prepare(QStringLiteral(
            "SELECT COUNT(*) FROM assessment_results_v4 r WHERE r.attempt_id="
            "(SELECT id FROM assessment_attempts_v4 WHERE assessment_id="
            "(SELECT id FROM assessments_v4 WHERE uid=?)) AND r.confirmed_by_user=1"));
        confirmedResults.addBindValue(vm.assessmentUid());
        QVERIFY(confirmedResults.exec() && confirmedResults.next());
        QCOMPARE(confirmedResults.value(0).toInt(), assessmentItems.size());

        QSqlQuery melUpdate(DatabaseManager::instance().database());
        melUpdate.prepare(QStringLiteral(
            "UPDATE mels_v4 SET state='awaiting_assessment', revision=revision+1 "
            "WHERE uid=?"));
        melUpdate.addBindValue(melUid);
        QVERIFY(melUpdate.exec() && melUpdate.numRowsAffected() == 1);
        vm.refresh();
        QVERIFY(vm.melAwaitingAssessment());
        // 待验收阶段不得提前关闭复盘（门禁在命令入口即拒绝）。
        QVERIFY(QMetaObject::invokeMethod(&vm, "closeReview"));
        QCOMPARE(vm.pageState(), QStringLiteral("invalid"));
        QVERIFY(QMetaObject::invokeMethod(&vm, "skipAssessment"));
        QSqlQuery state(DatabaseManager::instance().database());
        state.prepare(QStringLiteral(
            "SELECT m.state FROM mels_v4 m WHERE m.uid=?"));
        state.addBindValue(melUid);
        QVERIFY(state.exec() && state.next());
        QCOMPARE(state.value(0).toString(), QStringLiteral("reviewing"));

        // collecting 复盘不能提前关闭；必须先提交内容。
        const QString reviewUid = vm.reviewUid();
        QVERIFY(QMetaObject::invokeMethod(&vm, "closeReview"));
        QCOMPARE(vm.pageState(), QStringLiteral("error"));
        QSqlQuery reviewStatus(DatabaseManager::instance().database());
        reviewStatus.prepare(QStringLiteral("SELECT status FROM reviews_v4 WHERE uid=?"));
        reviewStatus.addBindValue(reviewUid);
        QVERIFY(reviewStatus.exec() && reviewStatus.next());
        QCOMPARE(reviewStatus.value(0).toString(), QStringLiteral("collecting"));

        // 模拟历史半成功：复盘被单独关闭但 MEL 仍 reviewing，页面可显式重开。
        QSqlQuery halfClose(DatabaseManager::instance().database());
        halfClose.prepare(QStringLiteral(
            "UPDATE reviews_v4 SET status='closed' WHERE uid=?"));
        halfClose.addBindValue(reviewUid);
        QVERIFY(halfClose.exec());
        vm.refresh();
        QCOMPARE(vm.reviewState(), QStringLiteral("closed"));
        QVERIFY(QMetaObject::invokeMethod(&vm, "reopenReview"));
        QCOMPARE(vm.reviewState(), QStringLiteral("collecting"));

        // 2026-12-17（v1.8.7 方案 D）：状态问卷分步视图（4 步 × 4 项 + 汇总）。
        // 只改呈现/步骤；答案仍写同一张 questionnaire_responses_v4 的三区块格式。
        {
            QCOMPARE(vm.questionnaireTotal(), 16);
            QCOMPARE(vm.questionnairePageCount(), 4);
            QVERIFY(!vm.questionnaireOpen());
            QCOMPARE(vm.questionnaireStep(), 0);
            QCOMPARE(vm.questionnaireAnsweredCount(), 0);
            QVERIFY(QMetaObject::invokeMethod(&vm, "openQuestionnaire"));
            QVERIFY(vm.questionnaireOpen());
            QCOMPARE(vm.questionnairePageModel()->rowCount(), 4);
            QCOMPARE(vm.questionnairePageModel()
                         ->data(vm.questionnairePageModel()->index(0, 0), PersonOS::ListItemModel::UidRole)
                         .toString(),
                     vm.questionnaireModel()
                         ->data(vm.questionnaireModel()->index(0, 0), PersonOS::ListItemModel::UidRole)
                         .toString());
            // 全空提交：拦下；仍留在问卷视图并给出人话
            QVERIFY(QMetaObject::invokeMethod(&vm, "submitQuestionnaire"));
            QCOMPARE(vm.pageState(), QStringLiteral("invalid"));
            QVERIFY(vm.lastError().contains(QStringLiteral("至少")));
            QVERIFY(vm.questionnaireOpen());
            // 重新打开：清错、回第 1 步
            QVERIFY(QMetaObject::invokeMethod(&vm, "openQuestionnaire"));
            QCOMPARE(vm.pageState(), QStringLiteral("ready"));
            const QString code0 = vm.questionnairePageModel()
                                      ->data(vm.questionnairePageModel()->index(0, 0), PersonOS::ListItemModel::UidRole)
                                      .toString();
            const QString code4 = vm.questionnaireModel()
                                      ->data(vm.questionnaireModel()->index(4, 0), PersonOS::ListItemModel::UidRole)
                                      .toString();
            vm.setQuestionnaireChoice(code0, QStringLiteral("answer"), 4);
            QCOMPARE(vm.questionnaireAnsweredCount(), 1);
            QCOMPARE(vm.questionnairePageModel()
                         ->data(vm.questionnairePageModel()->index(0, 0), PersonOS::ListItemModel::KindRole)
                         .toString(),
                     QStringLiteral("answer"));
            QCOMPARE(vm.questionnairePageModel()
                         ->data(vm.questionnairePageModel()->index(0, 0), PersonOS::ListItemModel::ValueRole)
                         .toInt(),
                     4);
            // 下一步 → 第 2 页是第 5–8 项
            QVERIFY(QMetaObject::invokeMethod(&vm, "questionnaireNext"));
            QCOMPARE(vm.questionnaireStep(), 1);
            QCOMPARE(vm.questionnairePageModel()->rowCount(), 4);
            QCOMPARE(vm.questionnairePageModel()
                         ->data(vm.questionnairePageModel()->index(0, 0), PersonOS::ListItemModel::UidRole)
                         .toString(),
                     code4);
            vm.setQuestionnaireChoice(code4, QStringLiteral("no_change"), 0);
            QCOMPARE(vm.questionnaireAnsweredCount(), 2);
            // 翻到第 4 页再进汇总（16 项全量）
            QVERIFY(QMetaObject::invokeMethod(&vm, "questionnaireNext"));
            QVERIFY(QMetaObject::invokeMethod(&vm, "questionnaireNext"));
            QCOMPARE(vm.questionnaireStep(), 3);
            QVERIFY(QMetaObject::invokeMethod(&vm, "questionnaireNext"));
            QCOMPARE(vm.questionnaireStep(), 4);
            QCOMPARE(vm.questionnairePageModel()->rowCount(), 16);
            QVERIFY(QMetaObject::invokeMethod(&vm, "questionnaireNext"));   // 越界保护
            QCOMPARE(vm.questionnaireStep(), 4);
            // 汇总里「改」回第 1 步，答案仍在；第 1 步再「上一步」不越界
            QVERIFY(QMetaObject::invokeMethod(&vm, "questionnaireGoToPage", Q_ARG(int, 0)));
            QCOMPARE(vm.questionnaireStep(), 0);
            QCOMPARE(vm.questionnairePageModel()
                         ->data(vm.questionnairePageModel()->index(0, 0), PersonOS::ListItemModel::ValueRole)
                         .toInt(),
                     4);
            QVERIFY(QMetaObject::invokeMethod(&vm, "questionnairePrevious"));
            QCOMPARE(vm.questionnaireStep(), 0);
            // 改分：answer 4 → 越界 9 被收紧到 5
            vm.setQuestionnaireChoice(code0, QStringLiteral("answer"), 9);
            QCOMPARE(vm.questionnairePageModel()
                         ->data(vm.questionnairePageModel()->index(0, 0), PersonOS::ListItemModel::ValueRole)
                         .toInt(),
                     5);
            // 返回复盘（不提交）：关闭问卷、答案仍在
            QVERIFY(QMetaObject::invokeMethod(&vm, "closeQuestionnaire"));
            QVERIFY(!vm.questionnaireOpen());
            QCOMPARE(vm.questionnaireAnsweredCount(), 2);
            QVERIFY(QMetaObject::invokeMethod(&vm, "openQuestionnaire"));
            QCOMPARE(vm.questionnaireStep(), 0);
            QCOMPARE(vm.questionnaireAnsweredCount(), 2);
            // 提交：至少一项即可；已保存提示 + DB 仍为 answers/no_change/skipped 三区块
            QVERIFY(QMetaObject::invokeMethod(&vm, "submitQuestionnaire"));
            QVERIFY(!vm.questionnaireOpen());
            QVERIFY(vm.questionnaireNotice().contains(QStringLiteral("已保存")));
            QCOMPARE(vm.questionnaireAnsweredCount(), 2);
            QSqlQuery qresp(DatabaseManager::instance().database());
            qresp.prepare(QStringLiteral(
                "SELECT responses_json FROM questionnaire_responses_v4 "
                "WHERE review_id=(SELECT id FROM reviews_v4 WHERE uid=?)"));
            qresp.addBindValue(vm.reviewUid());
            QVERIFY(qresp.exec() && qresp.next());
            const QJsonObject qroot =
                QJsonDocument::fromJson(qresp.value(0).toString().toUtf8()).object();
            QCOMPARE(qroot.value(QStringLiteral("answers")).toObject().value(code0).toInt(), 5);
            QCOMPARE(qroot.value(QStringLiteral("no_change")).toArray().size(), 1);
            QVERIFY(qroot.value(QStringLiteral("no_change")).toArray().contains(code4));
        }

        // 2026-12-16 修复：两栏全空的复盘不允许“提交成功/已确认”，至少写一项。
        QVERIFY(QMetaObject::invokeMethod(&vm, "submitReview"));
        QCOMPARE(vm.pageState(), QStringLiteral("invalid"));
        reviewStatus.prepare(QStringLiteral("SELECT status FROM reviews_v4 WHERE uid=?"));
        reviewStatus.addBindValue(reviewUid);
        QVERIFY(reviewStatus.exec() && reviewStatus.next());
        QCOMPARE(reviewStatus.value(0).toString(), QStringLiteral("collecting"));
        vm.setReviewSummary(QStringLiteral("本轮完成，按计划做了 10 分钟小行动。"));
        vm.setReviewNextActions(QStringLiteral("开始下一轮：继续做 10 分钟小行动"));
        QVERIFY(QMetaObject::invokeMethod(&vm, "submitReview"));
        QVERIFY(QMetaObject::invokeMethod(&vm, "closeReview"));
        reviewStatus.prepare(QStringLiteral("SELECT status FROM reviews_v4 WHERE uid=?"));
        reviewStatus.addBindValue(reviewUid);
        QVERIFY(reviewStatus.exec() && reviewStatus.next());
        QCOMPARE(reviewStatus.value(0).toString(), QStringLiteral("closed"));
        state.prepare(QStringLiteral("SELECT state FROM mels_v4 WHERE uid=?"));
        state.addBindValue(melUid);
        QVERIFY(state.exec() && state.next());
        QCOMPARE(state.value(0).toString(), QStringLiteral("closed"));
    }

    void advisorHistoryIsScopedToActiveUser()
    {
        auto database = DatabaseManager::instance().database();
        QSqlQuery cleanup(database);
        QVERIFY(cleanup.exec(QStringLiteral(
            "DELETE FROM decision_records_v6 WHERE decision_type='advisor_answer'")));
        QVERIFY(cleanup.exec(QStringLiteral(
            "DELETE FROM ai_jobs_v6 WHERE uid='00000000-0000-0000-0000-0000000000c3'")));
        QVERIFY(cleanup.exec(QStringLiteral(
            "INSERT OR IGNORE INTO user_profiles_v3(uid,timezone_id,locale,onboarding_status,"
            "profile_json,created_at,updated_at) VALUES("
            "'00000000-0000-0000-0000-0000000000bb','Asia/Shanghai','zh-CN','complete',"
            "'{}','2026-11-01T00:00:00Z','2026-11-01T00:00:00Z')")));

        const auto insertDecision = [&](const QString &uid, const QString &owner,
                                        const QString &question, const QString &answer) {
            QSqlQuery query(database);
            query.prepare(QStringLiteral(
                "INSERT INTO decision_records_v6(uid,decision_type,aggregate_type,"
                "aggregate_uid,input_snapshot_json,candidate_json,rationale,source_mode,"
                "warning_json,user_status,created_at) VALUES(?,?,?,?,?,?,?,?,?,?,?)"));
            query.addBindValue(uid);
            query.addBindValue(QStringLiteral("advisor_answer"));
            query.addBindValue(QStringLiteral("advisor"));
            query.addBindValue(uid);
            query.addBindValue(QStringLiteral("{\"question\":\"%1\",\"user_id\":\"%2\"}")
                                   .arg(question, owner));
            query.addBindValue(QStringLiteral("{\"user_text\":\"%1\",\"source_mode\":\"ungrounded\"}")
                                   .arg(answer));
            query.addBindValue(QStringLiteral("test"));
            query.addBindValue(QStringLiteral("ungrounded"));
            query.addBindValue(QStringLiteral("{}"));
            query.addBindValue(QStringLiteral("not_required"));
            query.addBindValue(QStringLiteral("2026-11-23T00:00:00Z"));
            QVERIFY(query.exec());
        };
        insertDecision(QStringLiteral("00000000-0000-0000-0000-0000000000c1"),
                       QStringLiteral("00000000-0000-0000-0000-0000000000aa"),
                       QStringLiteral("当前用户问题"), QStringLiteral("当前用户回答"));
        insertDecision(QStringLiteral("00000000-0000-0000-0000-0000000000c2"),
                       QStringLiteral("00000000-0000-0000-0000-0000000000bb"),
                       QStringLiteral("其他用户问题"), QStringLiteral("其他用户回答"));

        // 进程中断留下的 queued advisor job：刷新时必须取消并保留原问题重试。
        QSqlQuery stale(database);
        stale.prepare(QStringLiteral(
            "INSERT INTO ai_jobs_v6(uid,job_type,status,priority,request_json,schema_version,"
            "idempotency_key,attempt_count,max_attempts,created_at,updated_at,revision) "
            "VALUES(?,?,?,?,?,?,?,?,?,?,?,1)"));
        stale.addBindValue(QStringLiteral("00000000-0000-0000-0000-0000000000c3"));
        stale.addBindValue(QStringLiteral("advisor_answer"));
        stale.addBindValue(QStringLiteral("queued"));
        stale.addBindValue(50);
        stale.addBindValue(QStringLiteral(
            "{\"payload\":{\"user_id\":\"00000000-0000-0000-0000-0000000000aa\","
            "\"question\":\"上次中断的问题\"}}"));
        stale.addBindValue(QStringLiteral("1"));
        stale.addBindValue(QStringLiteral("smoke:stale-advisor-job"));
        stale.addBindValue(0);
        stale.addBindValue(3);
        stale.addBindValue(QStringLiteral("2026-11-23T00:00:00Z"));
        stale.addBindValue(QStringLiteral("2026-11-23T00:00:00Z"));
        QVERIFY(stale.exec());

        PersonOS::AdvisorViewModel vm;
        vm.refresh();
        QCOMPARE(vm.historyModel()->rowCount(), 1);
        const QModelIndex index = vm.historyModel()->index(0, 0);
        QCOMPARE(vm.historyModel()->data(index, PersonOS::ListItemModel::SubtitleRole).toString(),
                 QStringLiteral("当前用户问题"));
        const auto roles = vm.historyModel()->roleNames().values();
        QVERIFY(roles.contains("createdAt"));
        QVERIFY(roles.contains("sources"));
        QVERIFY(!vm.historyModel()
                     ->data(index, PersonOS::ListItemModel::CreatedAtRole)
                     .toString()
                     .isEmpty());
        QCOMPARE(vm.pageState(), QStringLiteral("error"));
        QCOMPARE(vm.lastFailedQuestion(), QStringLiteral("上次中断的问题"));
        QSqlQuery staleCheck(database);
        QVERIFY(staleCheck.exec(QStringLiteral(
            "SELECT status FROM ai_jobs_v6 WHERE uid="
            "'00000000-0000-0000-0000-0000000000c3'")));
        QVERIFY(staleCheck.next());
        QCOMPARE(staleCheck.value(0).toString(), QStringLiteral("cancelled"));

        vm.startNewTopic();
        QVERIFY(vm.contextNote().contains(QStringLiteral("新话题")));
        QSettings settings;
        settings.remove(QStringLiteral("advisor/contextSince/"
                                       "00000000-0000-0000-0000-0000000000aa"));

        QVERIFY(cleanup.exec(QStringLiteral(
            "DELETE FROM decision_records_v6 WHERE uid IN("
            "'00000000-0000-0000-0000-0000000000c1',"
            "'00000000-0000-0000-0000-0000000000c2')")));
        QVERIFY(cleanup.exec(QStringLiteral(
            "DELETE FROM ai_jobs_v6 WHERE uid='00000000-0000-0000-0000-0000000000c3'")));
        QVERIFY(cleanup.exec(QStringLiteral(
            "DELETE FROM user_profiles_v3 WHERE uid='00000000-0000-0000-0000-0000000000bb'")));
    }

    void appNotifierSingletonDelivers()
    {
        auto &notifier = PersonOS::Presentation::AppNotifier::instance();
        const int before = notifier.sequence();
        // 通知端口语义：deliver 即显示应用内横幅（v1 唯一通道）
        QVERIFY(notifier.deliver("Personal OS 提醒", "「测试 MEL」已到 Deadline"));
        QCOMPARE(notifier.sequence(), before + 1);
        QVERIFY(notifier.text().contains(QStringLiteral("Personal OS 提醒")));
        QVERIFY(notifier.text().contains(QStringLiteral("已到 Deadline")));
        notifier.dismiss();
        QVERIFY(notifier.text().isEmpty());
    }

private:
    QString m_path;
};

QTEST_MAIN(TstQmlSmoke)
#include "tst_qml_smoke.moc"
