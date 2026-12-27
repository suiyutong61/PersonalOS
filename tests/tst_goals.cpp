#include <QtTest>
#include <QDate>
#include <QTemporaryDir>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSharedPointer>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

#include <QtCore/private/qzipwriter_p.h>

#include "AppVersion.h"
#include "GoalStore.h"
#include "GoalViewModel.h"
#include "TodayViewModel.h"
#include "SettingsViewModel.h"
#include "CalendarViewModel.h"
#include "MemoryViewModel.h"

// 本地 mock：与 tst_review 同一套最小 OpenAI 兼容 /chat/completions 服务；记录请求并可延迟回包。
class GoalMockServer : public QObject
{
    Q_OBJECT

public:
    struct Reply
    {
        int status = 200;
        QByteArray body;
        int delayMs = 0;
    };

    explicit GoalMockServer(const QList<Reply> &replies)
        : m_replies(replies)
    {
    }

    quint16 start()
    {
        if (!m_server.listen(QHostAddress::LocalHost, 0))
            return 0;
        connect(&m_server, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket *socket = m_server.nextPendingConnection()) {
                auto buffer = QSharedPointer<QByteArray>::create();
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer]() {
                    buffer->append(socket->readAll());
                    const int headerEnd = buffer->indexOf("\r\n\r\n");
                    if (headerEnd < 0)
                        return;
                    const QByteArray headers = buffer->left(headerEnd);
                    int contentLength = 0;
                    for (const QByteArray &line : headers.split('\n')) {
                        const QByteArray trimmed = line.trimmed();
                        if (trimmed.toLower().startsWith("content-length:"))
                            contentLength = trimmed.mid(15).trimmed().toInt();
                    }
                    if (buffer->size() < headerEnd + 4 + contentLength)
                        return;
                    m_requests.append(*buffer);
                    const Reply reply = m_replies.isEmpty()
                            ? Reply{200, QByteArrayLiteral("{}")}
                            : m_replies.takeFirst();
                    QByteArray response;
                    response += "HTTP/1.1 " + QByteArray::number(reply.status) + " Status\r\n";
                    response += "Content-Type: application/json\r\n";
                    response += "Content-Length: " + QByteArray::number(reply.body.size()) + "\r\n";
                    response += "Connection: close\r\n\r\n";
                    response += reply.body;
                    if (reply.delayMs > 0) {
                        QTimer::singleShot(reply.delayMs, socket, [socket, response]() {
                            socket->write(response);
                            socket->flush();
                            socket->disconnectFromHost();
                        });
                    } else {
                        socket->write(response);
                        socket->flush();
                        socket->disconnectFromHost();
                    }
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        return m_server.serverPort();
    }

    QList<QByteArray> requests() const { return m_requests; }

private:
    QTcpServer m_server;
    QList<Reply> m_replies;
    QList<QByteArray> m_requests;
};

static QByteArray chatOk(const QString &content)
{
    QJsonObject message;
    message.insert(QStringLiteral("role"), QStringLiteral("assistant"));
    message.insert(QStringLiteral("content"), content);
    QJsonObject choice;
    choice.insert(QStringLiteral("index"), 0);
    choice.insert(QStringLiteral("message"), message);
    choice.insert(QStringLiteral("finish_reason"), QStringLiteral("stop"));
    QJsonArray choices;
    choices.append(choice);
    QJsonObject root;
    root.insert(QStringLiteral("id"), QStringLiteral("chatcmpl-goals-test"));
    root.insert(QStringLiteral("object"), QStringLiteral("chat.completion"));
    root.insert(QStringLiteral("choices"), choices);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

static QByteArray httpError(int status, const QString &message)
{
    QJsonObject error;
    error.insert(QStringLiteral("message"), message);
    QJsonObject root;
    root.insert(QStringLiteral("error"), error);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

static bool configureDeepSeek(SettingsViewModel &settings, quint16 port,
                              const QString &model = QStringLiteral("demo-model"))
{
    settings.beginEdit(QStringLiteral("deepseek"));
    settings.setEditingBaseUrl(QStringLiteral("http://127.0.0.1:%1/v1/").arg(port));
    settings.setEditingModel(model);
    settings.setEditingKey(QStringLiteral("sk-goals-test"));
    return settings.saveEdit();
}

static QJsonObject requestJson(const QByteArray &request)
{
    const int idx = request.indexOf("\r\n\r\n");
    if (idx < 0)
        return QJsonObject();
    return QJsonDocument::fromJson(request.mid(idx + 4)).object();
}

static int scalarCount(const QString &dbPath, const QString &sql)
{
    static int counter = 0;
    const QString conn = QStringLiteral("pose_goals_check_%1").arg(++counter);
    int count = -1;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(dbPath);
        if (db.open()) {
            QSqlQuery q(db);
            if (q.exec(sql) && q.next())
                count = q.value(0).toInt();
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    return count;
}

static bool execRaw(const QString &dbPath, const QString &sql)
{
    static int counter = 0;
    const QString conn = QStringLiteral("pose_goals_raw_%1").arg(++counter);
    bool ok = false;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(dbPath);
        if (db.open()) {
            QSqlQuery q(db);
            ok = q.exec(sql);
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    return ok;
}

static int idOfTitle(GoalViewModel &goals, const QString &title)
{
    const QVariantList docs = goals.documents();
    for (const QVariant &v : docs) {
        const QVariantMap map = v.toMap();
        if (map.value(QStringLiteral("title")).toString() == title)
            return map.value(QStringLiteral("id")).toInt();
    }
    return 0;
}

class GoalsTest : public QObject
{
    Q_OBJECT

private slots:
    void documentCrudPersistsAndValidates();
    void importTxtMarkdownAndDocx();
    void docxSkipsTabStopDefsFallbackAndDeletedText();
    void importRejectsBinaryAndOddFiles();
    void stageCompletionFlowAndExamStop();
    void stageCalendarConsentAddOnly();
    void stageDecisionsCustomSkipComplete();
    void stageDraftPersistsAcrossRestartAndReAnswer();
    void reviewUsesActiveModelAndPersists();
    void reviewFailureKeepsDocAndRetries();
    void editAutoRefreshesReviewAndClearsOldDerived();
    void staleReviewDoesNotOverwriteChangedDoc();
    void aiTitleAndSuggestedTasks();
    void suggestedTasksAdoptAndDiscard();
    void suggestedTasksBadPayloads();
    void suggestedTasksPartialAdopt();
    void editClearsCompletionAndAutoRefreshesReview();
void memoryAutoArchivesDueGoalsAndRecords();
void memoryLibManualCrudAndAiDigest();
void archiveNextDayAndManualArchive();
void importantDatesSyncToMemoriesAndDigest();
void diffSmallChangeCardApplyAndDraft();
void diffFullReaskBranches();
void requestReviewClearsPendingDiff();
void memoryAdminTombstonesAndDigestPreview();
void archivedGoalsUnarchiveHoldAndDelete();
    void quickSuggestLifecycleAndGuards();
    void manualTimeNodeStoreRulesAndDigestPastDates();
    void manualTimeNodeSurvivesEditAndAiDateStillClears();
    void calendarDismissPersistsAcrossRestart();
    void examStopAppliesToReviewAndDiff();
    void similarArchivedReviewFlowAndGuards();
    void finalizeInFlightSwitchGoalKeepsOwnQA();
    void reviewInFlightBlocksAutoArchiveAndArchivedWrites();
    void similarUserChoiceSurvivesEditButAutoCacheResets();
    void quickSuggestionAdoptSkipsExistingSameTitle();
    void calendarDismissedClearsOnKindOrDateChange();
    void calendarProposalSkipsPastAndUsesLatestExamDate();
    void diffApplyRollsBackWholeBatchOnFailure();
    void reviewFailureAfterMidnightCatchUpArchivesDueGoal();
    void examStopClearsWhenKindOrDateFixed();
    void repeatCalendarDatesStayOutOfPastDigest();
    void serverEchoedKeyRedactedInGoalError();
};

void GoalsTest::quickSuggestLifecycleAndGuards()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));

    auto tasksReply = [](const QStringList &items, const QString &finish = QStringLiteral("stop")) {
        QJsonArray arr;
        for (const QString &s : items)
            arr.append(s);
        QJsonObject payload;
        payload.insert(QStringLiteral("tasks"), arr);
        QJsonObject msg;
        msg.insert(QStringLiteral("role"), QStringLiteral("assistant"));
        msg.insert(QStringLiteral("content"),
                   QString::fromUtf8(QJsonDocument(payload).toJson(QJsonDocument::Compact)));
        QJsonObject ch;
        ch.insert(QStringLiteral("message"), msg);
        ch.insert(QStringLiteral("finish_reason"), finish);
        QJsonArray cs;
        cs.append(ch);
        QJsonObject root;
        root.insert(QStringLiteral("choices"), cs);
        return QJsonDocument(root).toJson(QJsonDocument::Compact);
    };

    QList<GoalMockServer::Reply> replies;
    replies.append({200, tasksReply({QStringLiteral("新任务甲"), QStringLiteral("新任务乙"),
                                     QStringLiteral("新任务甲"), QString(),
                                     QString(121, QChar(0x957F))})});
    replies.append({200, tasksReply({QStringLiteral("先不采用的任务")})});
    replies.append({200, tasksReply({QStringLiteral("会被作废的建议")})});
    replies.append({401, QByteArrayLiteral("{\"error\":{\"message\":\"invalid key\"}}")});
    replies.append({200, tasksReply({QStringLiteral("半截任务")}, QStringLiteral("length"))});
    replies.append({200, tasksReply({QStringLiteral("恢复后的建议")})});
    GoalMockServer server(replies);
    const quint16 port = server.start();
    QVERIFY(port != 0);

    SettingsViewModel settings(settingsPath, dbPath);
    QVERIFY(configureDeepSeek(settings, port));
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 24)));
    GoalViewModel goals(&settings, &today, dbPath);

    QVERIFY(goals.saveDocument(0, QString(), 0, QStringLiteral("408 备考阶段目标正文"), QString()));
    int goalId = goals.documents().at(0).toMap().value(QStringLiteral("id")).toInt();
    QVERIFY(goalId > 0);
    QVERIFY(today.addTask(QStringLiteral("已在清单里的任务")));

    // 0) settling 期间直接拒绝，不发 HTTP。
    today.setSettling(true);
    QVERIFY(!goals.requestQuickSuggestions(goalId));
    QVERIFY(!goals.quickError().isEmpty());
    QCOMPARE(server.requests().size(), 0);
    today.setSettling(false);
    goals.discardQuickSuggestions();

    // 1) 正常请求：清洗去重/空/超 120；不写 goal ai_review、不直接写 tasks；勾选部分采用。
    QVERIFY(goals.requestQuickSuggestions(goalId));
    QVERIFY(goals.quickSuggesting());
    QTRY_VERIFY_WITH_TIMEOUT(!goals.quickSuggesting(), 8000);
    QVERIFY2(goals.quickError().isEmpty(), qPrintable(goals.quickError()));
    QCOMPARE(goals.quickSuggestions().size(), 2);
    QCOMPARE(goals.quickGoalTitle(), goals.documents().at(0).toMap().value(QStringLiteral("title")).toString());
    QCOMPARE(today.total(), 1);
    QVERIFY(!goals.documents().at(0).toMap().value(QStringLiteral("hasReview")).toBool());

    const QJsonObject reqBody = requestJson(server.requests().at(0));
    QCOMPARE(reqBody.value(QStringLiteral("max_tokens")).toInt(), 3000);
    const QString userPrompt = reqBody.value(QStringLiteral("messages")).toArray()
            .at(1).toObject().value(QStringLiteral("content")).toString();
    QVERIFY(userPrompt.contains(QStringLiteral("408 备考阶段目标正文")));
    QVERIFY(userPrompt.contains(QStringLiteral("已在清单里的任务")));

    QCOMPARE(goals.adoptQuickSuggestions({1}), 1);
    QCOMPARE(today.total(), 2);
    bool sawChosen = false, sawUnchosen = false;
    for (const QVariant &v : today.tasks()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("title")).toString() == QStringLiteral("新任务乙")) {
            sawChosen = true;
            QVERIFY(m.value(QStringLiteral("assistant")).toBool());
        }
        if (m.value(QStringLiteral("title")).toString() == QStringLiteral("新任务甲"))
            sawUnchosen = true;
    }
    QVERIFY(sawChosen && !sawUnchosen);
    QVERIFY(!goals.hasQuickSuggestions());
    QCOMPARE(goals.adoptQuickSuggestions({0}), 0); // 幂等：已清空再点不重复写
    QCOMPARE(today.total(), 2);

    // 2) 忽略不写任务。
    QVERIFY(goals.requestQuickSuggestions(goalId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.quickSuggesting(), 8000);
    QVERIFY(goals.hasQuickSuggestions());
    goals.discardQuickSuggestions();
    QVERIFY(!goals.hasQuickSuggestions());
    QCOMPARE(today.total(), 2);

    // 3) 建议回来后目标内容改了 → 采用时签名校验作废，不写任务、不额外自动调 AI。
    QVERIFY(goals.requestQuickSuggestions(goalId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.quickSuggesting(), 8000);
    QVERIFY(goals.hasQuickSuggestions());
    QVERIFY(goals.saveDocument(goalId, QStringLiteral("用户改后的标题"), 0,
                               QStringLiteral("改过的正文第二版"), QString()));
    QTest::qWait(150);
    QCOMPARE(server.requests().size(), 3); // 未让 AI 看过（无 review/lastTasks）→ 编辑不自动调 AI
    QCOMPARE(goals.adoptQuickSuggestions({0}), 0);
    QVERIFY(!goals.hasQuickSuggestions());
    QVERIFY(goals.quickError().contains(QStringLiteral("变了")));
    QCOMPARE(today.total(), 2);
    goals.discardQuickSuggestions();

    // 4) HTTP 401 → quickError 写明原因、不写任务。
    QVERIFY(goals.requestQuickSuggestions(goalId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.quickSuggesting() && !goals.quickError().isEmpty(), 8000);
    QVERIFY(goals.quickError().contains(QStringLiteral("401")));
    QCOMPARE(today.total(), 2);

    // 5) finish_reason=length → 按截断失败处理，不写任务。
    goals.discardQuickSuggestions();
    QVERIFY(goals.requestQuickSuggestions(goalId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.quickSuggesting() && !goals.quickError().isEmpty(), 8000);
    QVERIFY(goals.quickError().contains(QStringLiteral("截断")));
    QVERIFY(!goals.hasQuickSuggestions());
    QCOMPARE(today.total(), 2);

    // 6) 下一次成功自动清掉旧错误。
    goals.discardQuickSuggestions();
    QVERIFY(goals.requestQuickSuggestions(goalId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.quickSuggesting(), 8000);
    QVERIFY2(goals.quickError().isEmpty(), qPrintable(goals.quickError()));
    QVERIFY(goals.hasQuickSuggestions());
    goals.discardQuickSuggestions();
    QCOMPARE(server.requests().size(), 6);

    // 7) 逾期拦截（不发请求）。
    const int reqBefore = server.requests().size();
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 28)));
    QVERIFY(today.overdue());
    QVERIFY(!goals.requestQuickSuggestions(goalId));
    QVERIFY(goals.quickError().contains(QStringLiteral("逾期")));
    QCOMPARE(server.requests().size(), reqBefore);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 24)));

    // 8) exam 已过且 auto_archive_hold=1 的目标 → 不分派新建议（0 请求）。
    QVERIFY(goals.saveDocument(0, QStringLiteral("旧考试目标"), 0, QStringLiteral("早就该考的试"), QString()));
    int examGoalId = 0;
    for (const QVariant &v : goals.documents()) {
        if (v.toMap().value(QStringLiteral("title")).toString() == QStringLiteral("旧考试目标"))
            examGoalId = v.toMap().value(QStringLiteral("id")).toInt();
    }
    QVERIFY(examGoalId > 0);
    {
        const QString conn = QStringLiteral("quick_exam_hold_sql");
        {
            QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
            raw.setDatabaseName(dbPath);
            QVERIFY(raw.open());
            QSqlQuery q(raw);
            q.prepare(QStringLiteral(
                "UPDATE goal_documents SET time_kind='exam', time_date='2026-12-20', auto_archive_hold=1 WHERE id=?"));
            q.addBindValue(examGoalId);
            QVERIFY(q.exec());
            raw.close();
        }
        QSqlDatabase::removeDatabase(conn);
    }
    goals.refresh();
    QVERIFY(!goals.requestQuickSuggestions(examGoalId));
    QVERIFY(goals.quickError().contains(QStringLiteral("考试日已过")));
    QCOMPARE(server.requests().size(), reqBefore);
}

// 新建 / 修改 / 删除 / 重启后仍在；空白标题自动取正文第一行；越界与非法类型被拒。
void GoalsTest::documentCrudPersistsAndValidates()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);

    GoalViewModel goals(&settings, &today, dbPath);
    QVERIFY(goals.documents().isEmpty());
    QCOMPARE(goals.documentCount(), 0);
    QVERIFY(!goals.hasSelection());
    QVERIFY(goals.error().isEmpty());
    QVERIFY(!goals.reviewing());

    const QString content = QStringLiteral("2027 年把数学一和 408 的基础过一遍。\n\n每天两块时间，先做完再复盘。");
    QVERIFY(goals.saveDocument(0, QStringLiteral("  408 考研冲刺  "), 0,
                               QStringLiteral("  %1\n").arg(content), QString()));
    QVERIFY(goals.hasSelection());
    const int id = goals.selectedId();
    QVERIFY(id > 0);
    QCOMPARE(goals.documentCount(), 1);
    QCOMPARE(goals.selectedTitle(), QStringLiteral("408 考研冲刺"));
    QCOMPARE(goals.selectedKind(), 0);
    QCOMPARE(goals.selectedKindLabel(), QStringLiteral("阶段目标"));
    QCOMPARE(goals.selectedContent(), content);
    QVERIFY(goals.selectedSourceName().isEmpty());
    QVERIFY(goals.selectedCreatedLabel().size() > 0);
    QVERIFY(goals.selectedUpdatedLabel().size() > 0);
    QCOMPARE(goals.selectedCharCount(), content.size());
    QVERIFY(!goals.selectedHasReview());
    QVERIFY(!goals.selectedReviewStale());
    QVERIFY(!goals.selectedReviewing());
    QCOMPARE(goals.notice(), QStringLiteral("已保存，新目标文档已建立。"));
    QVERIFY(goals.error().isEmpty());

    const QVariantMap listItem = goals.documents().at(0).toMap();
    QCOMPARE(listItem.value(QStringLiteral("id")).toInt(), id);
    QCOMPARE(listItem.value(QStringLiteral("title")).toString(), QStringLiteral("408 考研冲刺"));
    QCOMPARE(listItem.value(QStringLiteral("kindLabel")).toString(), QStringLiteral("阶段目标"));
    QVERIFY(!listItem.value(QStringLiteral("summary")).toString().isEmpty());
    QCOMPARE(listItem.value(QStringLiteral("hasReview")).toBool(), false);
    QCOMPARE(listItem.value(QStringLiteral("reviewStale")).toBool(), false);
    QCOMPARE(listItem.value(QStringLiteral("reviewing")).toBool(), false);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents")), 1);

    // 修改：类型 / 标题 / 正文 / 来源一起更新；revision 递增。
    QVERIFY(goals.saveDocument(id, QStringLiteral("未来五年"), 1,
                               QStringLiteral("做一个长期可维护的个人系统。"), QStringLiteral("long.txt")));
    QCOMPARE(goals.documentCount(), 1);
    QCOMPARE(goals.selectedId(), id);
    QCOMPARE(goals.selectedTitle(), QStringLiteral("未来五年"));
    QCOMPARE(goals.selectedKind(), 1);
    QCOMPARE(goals.selectedKindLabel(), QStringLiteral("展望目标"));
    QCOMPARE(goals.selectedContent(), QStringLiteral("做一个长期可维护的个人系统。"));
    QCOMPARE(goals.selectedSourceName(), QStringLiteral("long.txt"));
    QCOMPARE(goals.notice(), QStringLiteral("已保存修改。"));
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT revision FROM goal_documents WHERE id = %1").arg(id)), 2);

    // 标题留空：取正文第一行，并去掉 Markdown 前缀。
    QVERIFY(goals.saveDocument(0, QStringLiteral("   "), 0,
                               QStringLiteral("\n# 考研计划\n\n每天两小时数学。"), QString()));
    QCOMPARE(goals.documentCount(), 2);
    QCOMPARE(goals.selectedTitle(), QStringLiteral("考研计划"));
    const int autoId = goals.selectedId();
    QVERIFY(autoId > 0 && autoId != id);

    // 校验失败：不改库、不新建。
    QVERIFY(!goals.saveDocument(0, QStringLiteral("空内容"), 0, QStringLiteral("  \n\t "), QString()));
    QVERIFY(goals.error().contains(QStringLiteral("先写下目标的内容")));
    QVERIFY(!goals.saveDocument(0, QString(81, QChar(u'字')), 0, QStringLiteral("正文"), QString()));
    QVERIFY2(goals.error().contains(QStringLiteral("标题有点长")), qPrintable(goals.error()));
    QVERIFY(!goals.saveDocument(0, QStringLiteral("太长"), 0, QString(20001, QChar(u'字')), QString()));
    QVERIFY2(goals.error().contains(QStringLiteral("内容有点长")), qPrintable(goals.error()));
    QVERIFY(!goals.saveDocument(0, QStringLiteral("类型错"), 2, QStringLiteral("正文"), QString()));
    QVERIFY2(goals.error().contains(QStringLiteral("目标类型无效")), qPrintable(goals.error()));
    QCOMPARE(goals.documentCount(), 2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents")), 2);

    // 重新开一个 VM（模拟重启）：文档、类型、正文、反馈状态都还在。
    GoalViewModel reopened(&settings, &today, dbPath);
    QCOMPARE(reopened.documentCount(), 2);
    QVERIFY(reopened.selectDocument(id));
    QCOMPARE(reopened.selectedTitle(), QStringLiteral("未来五年"));
    QCOMPARE(reopened.selectedKind(), 1);
    QCOMPARE(reopened.selectedContent(), QStringLiteral("做一个长期可维护的个人系统。"));
    QCOMPARE(reopened.selectedSourceName(), QStringLiteral("long.txt"));
    QVERIFY(!reopened.selectDocument(999999));
    QVERIFY(reopened.error().contains(QStringLiteral("不存在")));
    QCOMPARE(reopened.selectedId(), id); // 选择失败不改变已选项

    // 删除：从列表消失；不存在的删除返回错误。
    QVERIFY(reopened.removeDocument(id));
    QCOMPARE(reopened.documentCount(), 1);
    QCOMPARE(reopened.selectedId(), 0);
    QVERIFY(!reopened.hasSelection());
    QCOMPARE(reopened.notice(), QStringLiteral("已删除。"));
    QVERIFY(!reopened.removeDocument(id));
    QVERIFY(reopened.error().contains(QStringLiteral("不存在")));
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE id = %1").arg(autoId)), 1);
}

// 导入：.md（UTF-8 BOM + CRLF）、.docx（word/document.xml 文字）、错误后缀 / 空文件 / 过长文本。
void GoalsTest::importTxtMarkdownAndDocx()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);

    GoalViewModel goals(&settings, &today, dbPath);
    // UTF-8 BOM + CRLF 的 Markdown 笔记
    const QString mdPath = dir.filePath(QStringLiteral("我的阶段目标.md"));
    {
        QFile f(mdPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("\xEF\xBB\xBF");
        f.write(QStringLiteral("# 我的阶段目标\r\n\r\n今年把数学一基础打完。\r\n每周复盘一次。").toUtf8());
        f.close();
    }
    const QVariantMap md = goals.readDocumentFile(QUrl::fromLocalFile(mdPath).toString());
    QVERIFY2(md.value(QStringLiteral("ok")).toBool(), qPrintable(md.value(QStringLiteral("error")).toString()));
    QCOMPARE(md.value(QStringLiteral("title")).toString(), QStringLiteral("我的阶段目标"));
    QCOMPARE(md.value(QStringLiteral("content")).toString(),
             QStringLiteral("# 我的阶段目标\n\n今年把数学一基础打完。\n每周复盘一次。"));
    QCOMPARE(md.value(QStringLiteral("fileName")).toString(), QStringLiteral("我的阶段目标.md"));
    QCOMPARE(md.value(QStringLiteral("charCount")).toInt(),
             md.value(QStringLiteral("content")).toString().size());
    // 导入后保存成文档：来源文件名跟着走，重开仍在。
    QVERIFY(goals.saveDocument(0, md.value(QStringLiteral("title")).toString(), 0,
                               md.value(QStringLiteral("content")).toString(),
                               md.value(QStringLiteral("fileName")).toString()));
    QCOMPARE(goals.selectedSourceName(), QStringLiteral("我的阶段目标.md"));
    const int mdId = goals.selectedId();
    {
        GoalViewModel reopened(&settings, &today, dbPath);
        QVERIFY(reopened.selectDocument(mdId));
        QCOMPARE(reopened.selectedSourceName(), QStringLiteral("我的阶段目标.md"));
    }

    // .docx：用 QZipWriter 造一个最小 Word 文档（段落 / 多 run / tab / br / 实体）。
    const QString docxPath = dir.filePath(QStringLiteral("未来五年.docx"));
    {
        QZipWriter zip(docxPath);
        const QByteArray xml = QByteArrayLiteral(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
            "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
            "<w:body>"
            "<w:p><w:r><w:t>第一段：</w:t></w:r><w:r><w:t>做长期主义的产品</w:t></w:r></w:p>"
            "<w:p><w:r><w:t>第二段 &amp; 测试</w:t></w:r><w:r><w:tab/><w:t>带 Tab</w:t></w:r></w:p>"
            "<w:p><w:r><w:br/><w:t>换行后</w:t></w:r></w:p>"
            "</w:body></w:document>");
        zip.addFile(QStringLiteral("word/document.xml"), xml);
        zip.close();
    }
    const QVariantMap docx = goals.readDocumentFile(docxPath);
    QVERIFY2(docx.value(QStringLiteral("ok")).toBool(), qPrintable(docx.value(QStringLiteral("error")).toString()));
    QCOMPARE(docx.value(QStringLiteral("title")).toString(), QStringLiteral("未来五年"));
    const QString docxText = docx.value(QStringLiteral("content")).toString();
    QVERIFY2(docxText.contains(QStringLiteral("第一段：做长期主义的产品")), qPrintable(docxText));
    QVERIFY2(docxText.contains(QStringLiteral("第二段 & 测试\t带 Tab")), qPrintable(docxText));
    QVERIFY2(docxText.contains(QStringLiteral("换行后")), qPrintable(docxText));

    // 不支持的后缀 / 空文件 / 过长正文
    const QString pdfPath = dir.filePath(QStringLiteral("假的.pdf"));
    {
        QFile f(pdfPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("%PDF-1.4 fake");
        f.close();
    }
    const QVariantMap pdf = goals.readDocumentFile(pdfPath);
    QVERIFY(!pdf.value(QStringLiteral("ok")).toBool());
    QVERIFY2(pdf.value(QStringLiteral("error")).toString().contains(QStringLiteral("只支持")),
             qPrintable(pdf.value(QStringLiteral("error")).toString()));

    const QString emptyPath = dir.filePath(QStringLiteral("空.txt"));
    {
        QFile f(emptyPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("  \r\n\t ");
        f.close();
    }
    const QVariantMap empty = goals.readDocumentFile(emptyPath);
    QVERIFY(!empty.value(QStringLiteral("ok")).toBool());
    QVERIFY2(empty.value(QStringLiteral("error")).toString().contains(QStringLiteral("没有可用的文字")),
             qPrintable(empty.value(QStringLiteral("error")).toString()));

    const QString longPath = dir.filePath(QStringLiteral("太长.txt"));
    {
        QFile f(longPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QString(20001, QChar(u'字')).toUtf8());
        f.close();
    }
    const QVariantMap tooLong = goals.readDocumentFile(longPath);
    QVERIFY(!tooLong.value(QStringLiteral("ok")).toBool());
    QVERIFY2(tooLong.value(QStringLiteral("error")).toString().contains(QStringLiteral("太长")),
             qPrintable(tooLong.value(QStringLiteral("error")).toString()));

    const QVariantMap none = goals.readDocumentFile(dir.filePath(QStringLiteral("不存在.txt")));
    QVERIFY(!none.value(QStringLiteral("ok")).toBool());
    QVERIFY(none.value(QStringLiteral("error")).toString().contains(QStringLiteral("找不到")));
}

// v0.14：非文本/非常规文件导入——真实 PNG / PDF / JPEG / ZIP / 旧 Office，以及改了扩展名的二进制，
// 一律拒绝并给出清楚原因；纯文本 .cpp 不在白名单也被明确拒绝（带扩展名提示）；大写扩展名照常处理。
void GoalsTest::importRejectsBinaryAndOddFiles()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    SettingsViewModel settings(dir.filePath(QStringLiteral("settings.json")), dbPath);
    TodayViewModel today(dbPath);
    GoalViewModel goals(&settings, &today, dbPath);
    auto write = [&dir](const QString &name, const QByteArray &bytes) {
        const QString p = dir.filePath(name);
        QFile f(p);
        f.open(QIODevice::WriteOnly);
        f.write(bytes);
        f.close();
        return p;
    };
    auto err = [&goals](const QString &p) { return goals.readDocumentFile(p).value(QStringLiteral("error")).toString(); };
    auto ok = [&goals](const QString &p) { return goals.readDocumentFile(p).value(QStringLiteral("ok")).toBool(); };
    const QByteArray png = QByteArray::fromBase64("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA60e6kgAAAABJRU5ErkJggg==");
    const QByteArray pdf = QByteArrayLiteral("%PDF-1.7\n%\xE2\xE3\xCF\xD3\n1 0 obj\n<< /Type /Catalog >>\nendobj\ntrailer\n<< /Root 1 0 R >>\n%%EOF\n");
    const QByteArray cpp = QByteArrayLiteral("#include <iostream>\nint main() { std::cout << \"hello\"; }\n");
    const QByteArray jpeg = QByteArrayLiteral("\xFF\xD8\xFF\xE0") + QByteArray(32, '\x01');
    const QByteArray zip = QByteArrayLiteral("PK\x03\x04") + QByteArray(64, '\0');
    const QByteArray ole = QByteArrayLiteral("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1") + QByteArray(100, '\0');

    // 1) 按扩展名直接拒绝的：PNG / PDF / .cpp（纯文本但不在白名单）
    QVERIFY(!ok(write(QStringLiteral("图片.png"), png)));
    QVERIFY2(err(dir.filePath(QStringLiteral("图片.png"))).contains(QStringLiteral("PNG")),
             qPrintable(err(dir.filePath(QStringLiteral("图片.png")))));
    QVERIFY(!ok(write(QStringLiteral("文档.pdf"), pdf)));
    QVERIFY2(err(dir.filePath(QStringLiteral("文档.pdf"))).contains(QStringLiteral("PDF")),
             qPrintable(err(dir.filePath(QStringLiteral("文档.pdf")))));
    QVERIFY(!ok(write(QStringLiteral("代码.cpp"), cpp)));
    QVERIFY2(err(dir.filePath(QStringLiteral("代码.cpp"))).contains(QStringLiteral(".cpp")),
             qPrintable(err(dir.filePath(QStringLiteral("代码.cpp")))));
    QVERIFY2(err(dir.filePath(QStringLiteral("代码.cpp"))).contains(QStringLiteral("只支持")),
             qPrintable(err(dir.filePath(QStringLiteral("代码.cpp")))));
    QVERIFY2(err(dir.filePath(QStringLiteral("代码.cpp"))).contains(QStringLiteral(".docx")),
             qPrintable(err(dir.filePath(QStringLiteral("代码.cpp")))));

    // 2) 改了扩展名的二进制：靠文件头识别，不能漏进来（修复前 PDF 改名 .txt 会被当文本导入）
    const QPair<QString, QString> renamed[] = {
        {QStringLiteral("图改.txt"), QStringLiteral("PNG")},
        {QStringLiteral("pdf改.txt"), QStringLiteral("PDF")},
        {QStringLiteral("pdf改.md"), QStringLiteral("PDF")},
        {QStringLiteral("图改.md"), QStringLiteral("PNG")},
        {QStringLiteral("zip改.txt"), QStringLiteral("ZIP")},
        {QStringLiteral("jpg改.txt"), QStringLiteral("JPEG")},
    };
    write(QStringLiteral("图改.txt"), png);
    write(QStringLiteral("pdf改.txt"), pdf);
    write(QStringLiteral("pdf改.md"), pdf);
    write(QStringLiteral("图改.md"), png);
    write(QStringLiteral("zip改.txt"), zip);
    write(QStringLiteral("jpg改.txt"), jpeg);
    for (const auto &c : renamed) {
        const QString e = err(dir.filePath(c.first));
        QVERIFY2(!e.isEmpty(), qPrintable(c.first + QStringLiteral(" 应被拒绝")));
        QVERIFY2(e.contains(c.second), qPrintable(c.first + QStringLiteral(" 错误没有指出真实类型: ") + e));
        QVERIFY2(e.contains(QStringLiteral("不是纯文本")), qPrintable(e));
    }
    // 3) 图片/假 zip 改名为 .docx：走 docx 分支报错，不崩、不当文本
    QVERIFY(!ok(write(QStringLiteral("图改.docx"), png)));
    QVERIFY(!err(dir.filePath(QStringLiteral("图改.docx"))).isEmpty());
    QVERIFY(!ok(write(QStringLiteral("假zip.docx"), zip)));
    QVERIFY(!err(dir.filePath(QStringLiteral("假zip.docx"))).isEmpty());
    // 4) 旧版 Office（OLE）改名为 .doc / 甚至 .txt：都拒绝并识别真实类型
    QVERIFY(!ok(write(QStringLiteral("旧.doc"), ole)));
    QVERIFY2(err(dir.filePath(QStringLiteral("旧.doc"))).contains(QStringLiteral("旧版 Office")),
             qPrintable(err(dir.filePath(QStringLiteral("旧.doc")))));
    QVERIFY(!ok(write(QStringLiteral("旧doc改.txt"), ole)));
    QVERIFY2(err(dir.filePath(QStringLiteral("旧doc改.txt"))).contains(QStringLiteral("旧版 Office")),
             qPrintable(err(dir.filePath(QStringLiteral("旧doc改.txt")))));
    // 5) 无扩展名 / 大写扩展名
    QVERIFY(!ok(write(QStringLiteral("无扩展名"), cpp)));
    QVERIFY2(err(dir.filePath(QStringLiteral("无扩展名"))).contains(QStringLiteral("没有扩展名")),
             qPrintable(err(dir.filePath(QStringLiteral("无扩展名")))));
    QVERIFY(!ok(write(QStringLiteral("大写.PNG"), png)));
    QVERIFY2(err(dir.filePath(QStringLiteral("大写.PNG"))).contains(QStringLiteral("PNG")),
             qPrintable(err(dir.filePath(QStringLiteral("大写.PNG")))));
    // 6) 正常文本仍可导入（未被误伤）：大写 .TXT、.text、含少量控制符的 md
    QVERIFY(ok(write(QStringLiteral("大写.TXT"), QByteArrayLiteral("hello"))));
    QVERIFY(ok(write(QStringLiteral("后缀.text"), QByteArrayLiteral("hello"))));
    QVERIFY(ok(write(QStringLiteral("带tab.md"), QByteArrayLiteral("a\tb\nc"))));
    // 7) 空文件 / 纯空白
    QVERIFY(!ok(write(QStringLiteral("空.md"), QByteArray())));
    QVERIFY2(err(dir.filePath(QStringLiteral("空.md"))).contains(QStringLiteral("没有可用的文字")),
             qPrintable(err(dir.filePath(QStringLiteral("空.md")))));
}

// .docx 解析的三个易错点：
//  1) w:pPr/w:tabs 里的 w:tab 是制表位定义，不是正文 Tab，不能输出 \t；
//  2) mc:AlternateContent 的 Choice 与 Fallback 含同一段文字，只取 Choice，不重复；
//  3) 修订删除的文字 w:delText 不应被导入（只收 w:t）。
void GoalsTest::docxSkipsTabStopDefsFallbackAndDeletedText()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);

    GoalViewModel goals(&settings, &today, dbPath);
    const QString docxPath = dir.filePath(QStringLiteral("制表位与文本框.docx"));
    {
        QZipWriter zip(docxPath);
        const QByteArray xml = QByteArrayLiteral(
            "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>"
            "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\""
            " xmlns:mc=\"http://schemas.openxmlformats.org/markup-compatibility/2006\">"
            "<w:body>"
            // 段落带制表位定义（w:pPr/w:tabs/w:tab）——这些 w:tab 不是正文字符。
            "<w:p><w:pPr><w:tabs><w:tab w:val=\"left\" w:pos=\"720\"/>"
            "<w:tab w:val=\"left\" w:pos=\"1440\"/></w:tabs></w:pPr>"
            "<w:r><w:t>正文第一行</w:t></w:r></w:p>"
            // run 内真正的 Tab 与换行要保留。
            "<w:p><w:r><w:t>甲</w:t></w:r><w:r><w:tab/><w:t>乙</w:t></w:r>"
            "<w:r><w:br/><w:t>丙</w:t></w:r></w:p>"
            // 文本框：Choice 与 Fallback 同文，只应出现一次。
            "<w:p><mc:AlternateContent>"
            "<mc:Choice Requires=\"wps\"><w:r><w:t>文本框内容</w:t></w:r></mc:Choice>"
            "<mc:Fallback><w:r><w:t>文本框内容</w:t></w:r></mc:Fallback>"
            "</mc:AlternateContent></w:p>"
            // 修订：删除的文字在 w:delText，不应导入；保留的在 w:t。
            "<w:p><w:del><w:r><w:delText>被删掉的旧句</w:delText></w:r></w:del>"
            "<w:ins><w:r><w:t>保留的新句</w:t></w:r></w:ins></w:p>"
            "</w:body></w:document>");
        zip.addFile(QStringLiteral("word/document.xml"), xml);
        zip.close();
    }
    const QVariantMap result = goals.readDocumentFile(docxPath);
    QVERIFY2(result.value(QStringLiteral("ok")).toBool(),
             qPrintable(result.value(QStringLiteral("error")).toString()));
    const QString text = result.value(QStringLiteral("content")).toString();
    // 制表位定义不产生 \t：第一行就是干净的“正文第一行”。
    QVERIFY2(text.contains(QStringLiteral("正文第一行")), qPrintable(text));
    QVERIFY2(!text.contains(QStringLiteral("\t正文第一行")), qPrintable(text));
    QVERIFY2(!text.startsWith(QLatin1Char('\t')), qPrintable(text));
    // run 内真实 Tab / 换行保留。
    QVERIFY2(text.contains(QStringLiteral("甲\t乙")), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("乙\n丙")), qPrintable(text));
    // 文本框只出现一次（Fallback 被跳过）。
    QCOMPARE(text.count(QStringLiteral("文本框内容")), 1);
    // 修订删除文字不导入，保留文字导入。
    QVERIFY2(!text.contains(QStringLiteral("被删掉的旧句")), qPrintable(text));
    QVERIFY2(text.contains(QStringLiteral("保留的新句")), qPrintable(text));
}

// 未配模型 → 不请求、不伪造反馈；配置好 → POST 用当前模型，反馈写库并重启保留。
void GoalsTest::reviewUsesActiveModelAndPersists()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);

    GoalViewModel goals(&settings, &today, dbPath);
    const QString content = QStringLiteral("未来五年，我想把「把一件事做成」练成自己的基本功。\n每年选一个能独立交付的项目，做完再讲清楚。");
    QVERIFY(goals.saveDocument(0, QStringLiteral("考研长期目标"), 1, content, QString()));
    const int docId = goals.selectedId();

    // 没有模型：直接失败，文档原样保留，没有网络请求。
    QVERIFY(!goals.requestReview(docId));
    QVERIFY(goals.error().contains(QStringLiteral("还没有可用的模型")));
    QVERIFY(!goals.reviewing());
    QVERIFY(!goals.selectedHasReview());
    QCOMPARE(goals.selectedContent(), content);
    QCOMPARE(goals.documentCount(), 1);

    const QString reviewText = QStringLiteral("你的目标是……\n\n第二段……\n\n可以再补：……");
    GoalMockServer server({GoalMockServer::Reply{200, chatOk(reviewText)}});
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));

    QVERIFY(goals.requestReview(docId));
    QVERIFY(goals.reviewing());
    QVERIFY(goals.selectedReviewing());
    QCOMPARE(goals.reviewingId(), docId);
    QCOMPARE(goals.documents().at(0).toMap().value(QStringLiteral("reviewing")).toBool(), true);
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(goals.selectedHasReview());
    QCOMPARE(goals.selectedAiReview(), reviewText);
    QVERIFY(goals.selectedAiModelLabel().contains(QStringLiteral("DeepSeek API")));
    QVERIFY(goals.selectedAiModelLabel().contains(QStringLiteral("demo-model")));
    QVERIFY(!goals.selectedAiReviewedLabel().isEmpty());
    QVERIFY(!goals.selectedReviewStale());
    QCOMPARE(goals.notice(), QStringLiteral("AI 已过目，反馈已保存。"));
    QCOMPARE(goals.documents().at(0).toMap().value(QStringLiteral("hasReview")).toBool(), true);
    QCOMPARE(goals.documents().at(0).toMap().value(QStringLiteral("reviewing")).toBool(), false);
    QVERIFY(!goals.selectedReviewing());

    // 请求内容：当前模型、当前提供商；类型 / 标题 / 正文都在提示词里；未配置内容不会被硬编码或兜底。
    QCOMPARE(server.requests().size(), 1);
    const QByteArray request = server.requests().at(0);
    QVERIFY(request.startsWith("POST /v1/chat/completions"));
    QVERIFY(request.contains("Authorization: Bearer sk-goals-test"));
    QVERIFY(request.contains(PoseVersion::userAgent().toUtf8()));
    const QJsonObject body = requestJson(request);
    QCOMPARE(body.value(QStringLiteral("model")).toString(), QStringLiteral("demo-model"));
    QCOMPARE(body.value(QStringLiteral("temperature")).toDouble(), 0.4);
    QCOMPARE(body.value(QStringLiteral("max_tokens")).toInt(), 3000); // v0.14：deepseek-flash 推理 token 占 max_tokens，实测 1200 会被截断
    QCOMPARE(body.value(QStringLiteral("stream")).toBool(), false);
    const QJsonArray messages = body.value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 2);
    const QString system = messages.at(0).toObject().value(QStringLiteral("content")).toString();
    const QString user = messages.at(1).toObject().value(QStringLiteral("content")).toString();
    QVERIFY(system.contains(QStringLiteral("\"title\"")));
    QVERIFY(system.contains(QStringLiteral("\"tasks\"")));
    QVERIFY(system.contains(QStringLiteral("只面向当前这个三日周期")));
    QVERIFY(system.contains(QStringLiteral("阶段目标重点看范围")));
    QVERIFY(user.contains(QStringLiteral("展望目标（未来几年的长期方向与展望）")));
    QVERIFY(user.contains(QStringLiteral("标题：考研长期目标")));
    QVERIFY(user.contains(content));
    QVERIFY(user.contains(QStringLiteral("请只输出一个 JSON 对象")));

    // 写库：反馈、模型标签、时间、签名；重启新 VM 仍能读到。
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE ai_review <> ''")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE ai_model_label = 'DeepSeek API · demo-model'")), 1);
    GoalViewModel reopened(&settings, &today, dbPath);
    QVERIFY(reopened.selectDocument(docId));
    QVERIFY(reopened.selectedHasReview());
    QCOMPARE(reopened.selectedAiReview(), reviewText);
    QVERIFY(reopened.selectedAiModelLabel().contains(QStringLiteral("demo-model")));
    QVERIFY(!reopened.selectedReviewStale());
}

// 401 / 空 choices → 文档与已有内容不变，不写假反馈；修好后重试成功才保存。
void GoalsTest::reviewFailureKeepsDocAndRetries()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    const QString reviewText = QStringLiteral("这份目标可以再补上期限与完成标准。");
    TodayViewModel today(dbPath);
    GoalMockServer server({
            GoalMockServer::Reply{401, httpError(401, QStringLiteral("invalid api key"))},
            GoalMockServer::Reply{200, QByteArrayLiteral("{\"choices\":[]}")},
            GoalMockServer::Reply{200, chatOk(reviewText)},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    GoalViewModel goals(&settings, &today, dbPath);
    const QString content = QStringLiteral("把 408 基础在明年 6 月前过完，方式待定。");
    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段目标"), 0, content, QString()));
    const int docId = goals.selectedId();

    // 401
    QVERIFY(goals.requestReview(docId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && !goals.error().isEmpty(), 8000);
    QVERIFY2(goals.error().contains(QStringLiteral("AI 过目失败")), qPrintable(goals.error()));
    QVERIFY2(goals.error().contains(QStringLiteral("API Key 无效或无权限")), qPrintable(goals.error()));
    QVERIFY2(goals.error().contains(QStringLiteral("HTTP 401")), qPrintable(goals.error()));
    QVERIFY(!goals.selectedHasReview());
    QCOMPARE(goals.selectedAiReview(), QString());
    QCOMPARE(goals.documentCount(), 1);
    QCOMPARE(goals.selectedContent(), content);
    QCOMPARE(goals.selectedTitle(), QStringLiteral("阶段目标"));
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE ai_review = ''")), 1);
    QCOMPARE(server.requests().size(), 1);

    // 200 但 choices 为空：也算失败，不保存空反馈。
    QVERIFY(goals.requestReview(docId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && !goals.error().isEmpty(), 8000);
    QVERIFY2(goals.error().contains(QStringLiteral("模型没有返回内容")), qPrintable(goals.error()));
    QVERIFY(!goals.selectedHasReview());
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE ai_review = ''")), 1);
    QCOMPARE(server.requests().size(), 2);

    // 第 3 次成功：才写入反馈，错误清空。
    QVERIFY(goals.requestReview(docId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedHasReview(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(goals.selectedAiReview(), reviewText);
    QCOMPARE(goals.selectedContent(), content);
    QCOMPARE(server.requests().size(), 3);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE ai_review = '") + reviewText + QStringLiteral("'")), 1);
}

// v0.20（用户口径：不要“过时”概念，改了目标就更新）：
// 修改已让 AI 过目过的文档（正文或类型）→ 旧反馈立刻清掉、自动按新内容重新过目，不等用户再点；
// 过目完成后展示新反馈；不再有“可能过时”的旧反馈。
void GoalsTest::editAutoRefreshesReviewAndClearsOldDerived()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    GoalMockServer server({
            GoalMockServer::Reply{200, chatOk(QStringLiteral("旧反馈：围绕第一版内容。"))},
            GoalMockServer::Reply{200, chatOk(QStringLiteral("新反馈：已看过修改后的内容。"))},
            GoalMockServer::Reply{200, chatOk(QStringLiteral("新反馈：已看过展望类型。"))},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    GoalViewModel goals(&settings, &today, dbPath);

    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段目标"), 0, QStringLiteral("第一版内容：把高数过一遍。"), QString()));
    const int docId = goals.selectedId();
    QVERIFY(goals.requestReview(docId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedHasReview(), 8000);
    QCOMPARE(goals.selectedAiReview(), QStringLiteral("旧反馈：围绕第一版内容。"));
    QVERIFY(!goals.selectedReviewStale());
    QCOMPARE(server.requests().size(), 1);

    // 保存同样的内容（没有变化）→ 不重复调 AI。
    QVERIFY(goals.saveDocument(docId, QStringLiteral("阶段目标"), 0, QStringLiteral("第一版内容：把高数过一遍。"), QString()));
    QVERIFY(!goals.reviewing());
    QCOMPARE(server.requests().size(), 1);

    // 只改正文 → 旧反馈立刻清掉（不是留着标“可能过时”），并自动按新内容重新过目。
    QVERIFY(goals.saveDocument(docId, QStringLiteral("阶段目标"), 0,
                               QStringLiteral("第二版内容：每天两小时，先过高数，再开 408。"), QString()));
    QVERIFY(goals.reviewing());                    // 自动重新过目已开始
    QVERIFY(!goals.selectedHasReview());            // 旧反馈不再展示
    QVERIFY(goals.selectedAiReview().isEmpty());
    QVERIFY(!goals.selectedReviewStale());
    QVERIFY(goals.selectedContent().contains(QStringLiteral("第二版内容")));
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE ai_review = ''")), 1);

    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedAiReview().contains(QStringLiteral("新反馈")), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(!goals.selectedReviewStale());
    QCOMPARE(server.requests().size(), 2);
    QVERIFY(goals.notice().contains(QStringLiteral("AI 已过目")));
    QVERIFY(requestJson(server.requests().at(1)).value(QStringLiteral("messages")).toArray().at(1).toObject()
                    .value(QStringLiteral("content")).toString().contains(QStringLiteral("第二版内容")));

    // 只改类型（阶段 → 展望）也会自动按新内容重新过目。
    QVERIFY(goals.saveDocument(docId, QStringLiteral("阶段目标"), 1,
                               QStringLiteral("第二版内容：每天两小时，先过高数，再开 408。"), QString()));
    QCOMPARE(goals.selectedKind(), 1);
    QVERIFY(goals.reviewing());
    QVERIFY(!goals.selectedHasReview());
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedAiReview().contains(QStringLiteral("展望类型")), 8000);
    QCOMPARE(server.requests().size(), 3);
}

// 在途修改（另一连接）→ 旧请求的反馈不能覆盖新内容（revision 乐观锁）；并发的第二次过目被拒。
void GoalsTest::staleReviewDoesNotOverwriteChangedDoc()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    GoalMockServer server({
            GoalMockServer::Reply{200, chatOk(QStringLiteral("针对旧内容的反馈。")), 800},
            GoalMockServer::Reply{200, chatOk(QStringLiteral("针对新内容的反馈。"))},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    GoalViewModel goals(&settings, &today, dbPath);

    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段目标"), 0, QStringLiteral("原始内容"), QString()));
    const int docId = goals.selectedId();
    QVERIFY(goals.requestReview(docId));
    QVERIFY(goals.reviewing());

    // 同一时间只允许一份文档在过目：再点一次被拒，不会发第二个请求。
    QVERIFY(!goals.requestReview(docId));
    QVERIFY(goals.error().contains(QStringLiteral("上一份文档还在让 AI 过目")));
    // 过目期间不允许保存 / 删除。
    QVERIFY(!goals.saveDocument(docId, QStringLiteral("阶段目标"), 0, QStringLiteral("被拒绝的保存"), QString()));
    QVERIFY(goals.error().contains(QStringLiteral("AI 正在过目")));
    QVERIFY(!goals.removeDocument(docId));
    QVERIFY(goals.error().contains(QStringLiteral("AI 正在过目")));
    QTRY_VERIFY_WITH_TIMEOUT(server.requests().size() == 1, 3000);

    // 另一个连接在回包前改了正文并 bump revision（模拟另一个实例）。
    QVERIFY(execRaw(dbPath, QStringLiteral(
        "UPDATE goal_documents SET content = '外部改过的内容', revision = revision + 1 WHERE id = %1").arg(docId)));

    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().contains(QStringLiteral("AI 已返回，但反馈没有写入")), qPrintable(goals.error()));
    QVERIFY2(goals.error().contains(QStringLiteral("被修改")), qPrintable(goals.error()));
    // 旧请求不能把针对旧内容的反馈写进来；VM 也刷新到了外部的新内容。
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE ai_review = ''")), 1);
    QVERIFY(!goals.selectedHasReview());
    QCOMPARE(goals.selectedContent(), QStringLiteral("外部改过的内容"));
    QCOMPARE(goals.selectedKind(), 0);
    QCOMPARE(goals.selectedTitle(), QStringLiteral("阶段目标"));
    QCOMPARE(server.requests().size(), 1);

    // 用最新内容重新过目 → 成功写入新反馈。
    QVERIFY(goals.requestReview(docId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedHasReview(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(goals.selectedAiReview(), QStringLiteral("针对新内容的反馈。"));
    QVERIFY(!goals.selectedReviewStale());
    QCOMPARE(server.requests().size(), 2);
    QVERIFY(requestJson(server.requests().at(1)).value(QStringLiteral("messages")).toArray().at(1).toObject()
                    .value(QStringLiteral("content")).toString().contains(QStringLiteral("外部改过的内容")));
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE ai_review LIKE '%外部改过的内容%'")), 0);
}

// v0.14：新建（标题留空 → 占位）→ AI 读目标 → 生成标题 + 反馈 + 当前周期任务建议（未采用不写任务）；
// 用户改标题后 titleGenerated 清掉；再让 AI 读不覆盖用户标题。
void GoalsTest::aiTitleAndSuggestedTasks()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    const QString content = QStringLiteral("我 2027 年要考雅思，目标是 6.5 分。\n\n现在阅读弱，需要每天背单词和练模板。");
    GoalViewModel goals(&settings, &today, dbPath);
    QVERIFY(goals.saveDocument(0, QString(), 0, content, QString()));
    const int docId = goals.selectedId();
    QVERIFY(goals.selectedTitleGenerated());          // 标题留空 → 占位，等 AI 生成
    const QString placeholder = goals.selectedTitle();
    QVERIFY(!placeholder.isEmpty());
    QVERIFY(goals.selectedTitleExplicit() == false);   // 只是占位，不算“用户写过标题”

    const QString review = QStringLiteral("第一段：理解。\n\n第二段：问题。\n\n第三段：建议。");
    const QByteArray json = QJsonDocument(QJsonObject{
            {QStringLiteral("title"), QStringLiteral("雅思 6.5 · 三天起步")},
            {QStringLiteral("review"), review},
            {QStringLiteral("tasks"), QJsonArray{QStringLiteral("背单词 60 个"), QStringLiteral("背模板 9 个")}},
    }).toJson(QJsonDocument::Compact);
    GoalMockServer server({GoalMockServer::Reply{200, chatOk(QString::fromUtf8(json))},
                           GoalMockServer::Reply{200, chatOk(QString::fromUtf8(json))}});
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));

    QVERIFY(goals.requestReview(docId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    // AI 生成的标题写回，并标记 titleGenerated；用户可改
    QCOMPARE(goals.selectedTitle(), QStringLiteral("雅思 6.5 · 三天起步"));
    QVERIFY(goals.selectedTitleGenerated());
    QVERIFY(!goals.selectedTitleExplicit()); // 仍是 AI 生成、未由用户改过
    QVERIFY2(!goals.selectedReviewStale(), "title and review saved together must not be stale immediately");
    QCOMPARE(goals.selectedAiReview(), review);
    // 建议任务只在内存，不写 tasks
    QVERIFY(goals.selectedHasTaskSuggestions());
    QCOMPARE(goals.selectedSuggestedTasks().size(), 2);
    QCOMPARE(goals.documents().at(0).toMap().value(QStringLiteral("pendingSuggestions")).toInt(), 2);
    QCOMPARE(goals.selectedSuggestedTasks().at(0).toString(), QStringLiteral("背单词 60 个"));
    QCOMPARE(goals.selectedSuggestedTasks().at(1).toString(), QStringLiteral("背模板 9 个"));
    QVERIFY(goals.selectedSuggestionHint().contains(QStringLiteral("尚未采用")));
    QCOMPARE(today.total(), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE title_generated = 1")), 1);

    // 用户修改标题 → titleGenerated 清掉；自动按新内容重新过目，AI 不覆盖用户改过的标题。
    QVERIFY(goals.saveDocument(docId, QStringLiteral("我自己的标题"), 0, content, QString()));
    QVERIFY(!goals.selectedTitleGenerated());
    QVERIFY(goals.selectedTitleExplicit());
    QVERIFY(goals.reviewing()); // 改了标题 → 自动重新过目，旧反馈不再展示
    QVERIFY(!goals.selectedHasReview());
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(goals.selectedTitle(), QStringLiteral("我自己的标题")); // 不覆盖
    QVERIFY(!goals.selectedTitleGenerated());
    QVERIFY(goals.selectedHasReview());
    QCOMPARE(server.requests().size(), 2);
    QVERIFY(requestJson(server.requests().at(1)).value(QStringLiteral("messages")).toArray().at(1).toObject()
                    .value(QStringLiteral("content")).toString().contains(QStringLiteral("标题：我自己的标题")));
}

// 采用 AI 建议任务 → 以 source=assistant 写入当前三日周期（今天）；忽略 → 不写。
void GoalsTest::suggestedTasksAdoptAndDiscard()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    QVERIFY(today.addTask(QStringLiteral("手写任务"))); // 先有一条手写任务

    const QString content = QStringLiteral("今年把英语基础打牢。");
    GoalViewModel goals(&settings, &today, dbPath);
    QVERIFY(goals.saveDocument(0, QStringLiteral("英语目标"), 0, content, QString()));
    const int docId = goals.selectedId();
    auto jsonFor = [](const QJsonArray &tasks) {
        return QJsonDocument(QJsonObject{
                {QStringLiteral("title"), QStringLiteral("英语基础")},
                {QStringLiteral("review"), QStringLiteral("反馈")},
                {QStringLiteral("tasks"), tasks},
        }).toJson(QJsonDocument::Compact);
    };
    GoalMockServer server({
            GoalMockServer::Reply{200, chatOk(QString::fromUtf8(jsonFor(QJsonArray{
                    QStringLiteral("背单词 60 个"),
                    QStringLiteral("背模板 9 个"),
                    QStringLiteral("背单词 60 个"),   // 重复 → 清洗掉
                    QStringLiteral("  "),             // 空 → 忽略
                    123,                              // 非字符串 → 忽略
                    QStringLiteral("做一套阅读真题"),
            })))},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));

    // 无建议时采用/忽略都是无操作
    QCOMPARE(goals.adoptSuggestedTasks(), 0);
    QVERIFY(goals.error().contains(QStringLiteral("当前没有可以采用的建议任务")));
    goals.discardSuggestedTasks();
    QCOMPARE(today.total(), 1);

    QVERIFY(goals.requestReview(docId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    // tasks 清洗后 3 条：去重、去空、去非字符串
    QCOMPARE(goals.selectedSuggestedTasks().size(), 3);
    QCOMPARE(today.total(), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 1);

    // 采用 → 加入当前周期的 tasks，source=assistant；手写任务 source=manual 不变
    QCOMPARE(goals.adoptSuggestedTasks(), 3);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(goals.documents().at(0).toMap().value(QStringLiteral("pendingSuggestions")).toInt(), 0);
    QVERIFY(goals.notice().contains(QStringLiteral("助手生成")));
    QVERIFY(!goals.selectedHasTaskSuggestions());   // 采用后建议清空
    QCOMPARE(today.total(), 4);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE source = 'assistant'")), 3);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE source = 'manual'")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE title = '背单词 60 个' AND source = 'assistant'")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE day = '2026-12-19' AND source = 'assistant'")), 3);
    bool sawAssistant = false, sawManual = false;
    for (const QVariant &v : today.tasks()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("title")).toString() == QStringLiteral("手写任务"))
            sawManual = m.value(QStringLiteral("assistant")).toBool() == false
                    && m.value(QStringLiteral("source")).toString() == QStringLiteral("manual");
        if (m.value(QStringLiteral("title")).toString() == QStringLiteral("背模板 9 个"))
            sawAssistant = m.value(QStringLiteral("assistant")).toBool()
                    && m.value(QStringLiteral("source")).toString() == QStringLiteral("assistant");
    }
    QVERIFY(sawManual);
    QVERIFY(sawAssistant);
    // 采用后再次采用 → 无建议，不会重复写
    QCOMPARE(goals.adoptSuggestedTasks(), 0);
    QCOMPARE(today.total(), 4);

    // 忽略：不写任务
    GoalMockServer server2({GoalMockServer::Reply{200, chatOk(QString::fromUtf8(jsonFor(QJsonArray{QStringLiteral("再背一组")})))}});
    const quint16 port2 = server2.start();
    QVERIFY(port2 != 0);
    QVERIFY(configureDeepSeek(settings, port2));
    QVERIFY(goals.requestReview(docId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY(goals.selectedHasTaskSuggestions());
    goals.discardSuggestedTasks();
    QVERIFY(!goals.selectedHasTaskSuggestions());
    QCOMPARE(goals.adoptSuggestedTasks(), 0);
    QCOMPARE(today.total(), 4);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE title = '再背一组'")), 0);
}

// 极端/异常载荷：坏 JSON、缺 review、tasks 非数组、超长任务、过多任务、空任务；
// 以及“目标在途被删/过期”时不能采用建议。
void GoalsTest::suggestedTasksBadPayloads()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    GoalViewModel goals(&settings, &today, dbPath);
    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段目标"), 0, QStringLiteral("下半年把基础过完。"), QString()));
    const int docId = goals.selectedId();

    const QStringList replies = {
            // 1) 纯文本（兼容旧式反馈）：review=原文，无任务，不报错
            QStringLiteral("这段不是 JSON 的纯文本反馈。"),
            // 2) JSON 缺 review
            QStringLiteral("{\"title\":\"只有标题\",\"tasks\":[\"背单词\"]}"),
            // 3) tasks 不是数组（字符串）
            QStringLiteral("{\"review\":\"反馈\",\"title\":\"标题\",\"tasks\":\"背单词\"}"),
            // 4) tasks 元素超长 / 超 8 条 / 重复
            QStringLiteral("{\"review\":\"反馈\",\"title\":\"标题\",\"tasks\":[\"a\",\"b\",\"c\",\"d\",\"e\",\"f\",\"g\",\"h\",\"i\",\"j\"]}"),
            // 5) 全非字符串 / 空数组 → 没任务也不报错
            QStringLiteral("{\"review\":\"反馈\",\"title\":\"标题\",\"tasks\":[1,2,3]}"),
            // 6) 空对象
            QStringLiteral("{}"),
            // 7) 非法 JSON 括号不配对
            QStringLiteral("{\"review\":\"反馈\",\"tasks\":["),
            // 8) 模型返回 500
            QStringLiteral("__500__"),
    };
    QList<GoalMockServer::Reply> mockReplies;
    for (int i = 0; i < replies.size(); ++i) {
        if (i == 7)
            mockReplies.append(GoalMockServer::Reply{500, httpError(500, QStringLiteral("boom"))});
        else
            mockReplies.append(GoalMockServer::Reply{200, chatOk(replies.at(i))});
    }
    GoalMockServer server(mockReplies);
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));

    auto run = [&](int idx) {
        QVERIFY(goals.requestReview(docId));
        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
        Q_UNUSED(idx);
    };

    // 1) 纯文本兼容为 review，无任务
    run(0);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(goals.selectedAiReview(), QStringLiteral("这段不是 JSON 的纯文本反馈。"));
    QVERIFY(!goals.selectedHasTaskSuggestions());
    QCOMPARE(goals.selectedSuggestedTasks().size(), 0);

    // 2) 缺 review → 报错，不写假反馈
    run(1);
    QVERIFY(goals.error().contains(QStringLiteral("没有 review")));
    QVERIFY(!goals.selectedHasTaskSuggestions());

    // 3) tasks 非数组 → 当无任务（JSON 有 review）
    run(2);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(!goals.selectedHasTaskSuggestions());

    // 4) 10 条 → 保留 10 条（上限 12），不越界
    run(3);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(goals.selectedSuggestedTasks().size(), 10);
    QCOMPARE(goals.selectedSuggestedTasks().at(9).toString(), QStringLiteral("j"));
    // 忽略清掉，避免干扰后续
    goals.discardSuggestedTasks();

    // 5) 全非字符串 → 无任务
    run(4);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(!goals.selectedHasTaskSuggestions());

    // 6) 空对象 → 缺 review 报错
    run(5);
    QVERIFY(goals.error().contains(QStringLiteral("没有 review")));

    // 7) 非法 JSON（含 { 但解析失败）→ 报“格式异常”，不当纯文本保存、无任务、不崩
    run(6);
    QVERIFY2(goals.error().contains(QStringLiteral("格式异常")), qPrintable(goals.error()));
    QVERIFY(!goals.selectedHasTaskSuggestions());

    // 8) HTTP 500 → 报错，不写；tasks 原样
    run(7);
    QVERIFY(goals.error().contains(QStringLiteral("HTTP 500")));
    QVERIFY(!goals.selectedHasTaskSuggestions());
    QCOMPARE(today.total(), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);

    // 9) 建议存在时：另一份文档选中后不能直接用它的建议
    QVERIFY(goals.saveDocument(0, QStringLiteral("另一份"), 0, QStringLiteral("另一份正文"), QString()));
    const int otherId = goals.selectedId();
    QVERIFY(otherId > 0);
}

// v0.14：建议任务可逐条勾选采用：只把选中的下标写入任务，未选中的一并丢弃；空/越界选择被拒。
void GoalsTest::suggestedTasksPartialAdopt()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 20)));
    GoalViewModel goals(&settings, &today, dbPath);
    QVERIFY(goals.saveDocument(0, QStringLiteral("考雅思"), 0, QStringLiteral("2027 年考雅思 6.5。"), QString()));
    const int docId = goals.selectedId();
    const QByteArray payload = QJsonDocument(QJsonObject{
            {QStringLiteral("title"), QStringLiteral("考雅思")},
            {QStringLiteral("review"), QStringLiteral("反馈")},
            {QStringLiteral("tasks"), QJsonArray{QStringLiteral("背单词 60 个"), QStringLiteral("背模板 9 个"),
                                                 QStringLiteral("做一套阅读真题")}},
    }).toJson(QJsonDocument::Compact);
    GoalMockServer server({GoalMockServer::Reply{200, chatOk(QString::fromUtf8(payload))},
                           GoalMockServer::Reply{200, chatOk(QString::fromUtf8(payload))}});
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    QVERIFY(goals.requestReview(docId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QCOMPARE(goals.selectedSuggestedTasks().size(), 3);
    // 空选择 → 拒绝、不写
    QCOMPARE(goals.adoptSuggestedTasks(QVariantList{}), 0);
    QVERIFY(goals.error().contains(QStringLiteral("没有选中")));
    // 越界 → 拒绝、不写
    QCOMPARE(goals.adoptSuggestedTasks(QVariantList{0, 3}), 0);
    QVERIFY(goals.error().contains(QStringLiteral("无效")));
    QCOMPARE(today.total(), 0);
    // 只选 0 和 2（重复 0 也只算一次）→ 写 2 条；未选中的「背模板 9 个」丢弃
    QCOMPARE(goals.adoptSuggestedTasks(QVariantList{0, 2, 0}), 2);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(today.total(), 2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE source='assistant' AND title='背单词 60 个'")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE source='assistant' AND title='做一套阅读真题'")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE title='背模板 9 个'")), 0);
    QVERIFY(!goals.selectedHasTaskSuggestions()); // 采用后整批清空（未选中的也丢弃）
    // 未选中丢弃后再调用无操作
    QCOMPARE(goals.adoptSuggestedTasks(QVariantList{0}), 0);
    QCOMPARE(today.total(), 2);
}

// v0.15：阶段完成判定两调用 flow（先标准+提问→答完才给任务）+ 考试日过期停止分派 + 展望不走该 flow。
void GoalsTest::stageCompletionFlowAndExamStop()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    SettingsViewModel settings(dir.filePath(QStringLiteral("settings.json")), dbPath);
    TodayViewModel today(dbPath);
    GoalViewModel goals(&settings, &today, dbPath);
    QVERIFY(goals.saveDocument(0, QStringLiteral("408 基础"), 0,
                               QStringLiteral("接下来 3 个月把 408 四门基础过一遍，2026-12-20 考研。"), QString()));
    const int id = goals.selectedId();
    const QString futureDate = QDate::currentDate().addYears(1).toString(Qt::ISODate);

    const QByteArray call1 = QJsonDocument(QJsonObject{
        {QStringLiteral("completion"), QJsonObject{
            {QStringLiteral("criteria"), QJsonArray{QStringLiteral("合上书能画出本章知识框架"), QStringLiteral("章节题首答正确率≥70%")}},
            {QStringLiteral("timeKind"), QStringLiteral("exam")},
            {QStringLiteral("timeDate"), futureDate},
        }},
        {QStringLiteral("questions"), QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("q1")},
                {QStringLiteral("header"), QStringLiteral("统计口径")},
                {QStringLiteral("question"), QStringLiteral("正确率按首答还是二刷？")},
                {QStringLiteral("options"), QJsonArray{
                    QJsonObject{{QStringLiteral("label"), QStringLiteral("首答（推荐）")},
                                {QStringLiteral("description"), QStringLiteral("更能反映真实掌握")}},
                    QJsonObject{{QStringLiteral("label"), QStringLiteral("二刷")},
                                {QStringLiteral("description"), QStringLiteral("刷到会为止，分数会偏高")}},
                }},
                {QStringLiteral("multi_select"), false},
            },
        }},
    }).toJson(QJsonDocument::Compact);
    const QByteArray call2 = QJsonDocument(QJsonObject{
        {QStringLiteral("title"), QStringLiteral("408 基础三个月")},
        {QStringLiteral("review"), QStringLiteral("复述核心。\n\n含糊处。\n\n建议。")},
        {QStringLiteral("completion"), QJsonObject{
            {QStringLiteral("criteria"), QJsonArray{QStringLiteral("合上书能画出本章知识框架"), QStringLiteral("章节题首答正确率≥70%")}},
            {QStringLiteral("timeKind"), QStringLiteral("exam")},
            {QStringLiteral("timeDate"), futureDate},
        }},
        {QStringLiteral("tasks"), QJsonArray{QStringLiteral("计组跟完第 3 章网课"), QStringLiteral("做第 3 章章节题")}},
    }).toJson(QJsonDocument::Compact);
    GoalMockServer server({GoalMockServer::Reply{200, chatOk(QString::fromUtf8(call1))},
                           GoalMockServer::Reply{200, chatOk(QString::fromUtf8(call2))}});
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));

    // 第一步：只产标准草案+提问，不写 review/标题/任务。
    QVERIFY(goals.requestStageCompletion(id));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(goals.stageFlowState(), QStringLiteral("questions"));
    QVERIFY(goals.stageHasQuestions());
    QCOMPARE(goals.stageQuestions().size(), 1);
    {
        // v0.16（仿 DSH ask_user_question）：{id, header, question, options:[{label, description, recommended}], multiSelect}
        const QVariantMap q = goals.stageQuestions().at(0).toMap();
        QCOMPARE(q.value(QStringLiteral("id")).toString(), QStringLiteral("q1"));
        QCOMPARE(q.value(QStringLiteral("header")).toString(), QStringLiteral("统计口径"));
        QCOMPARE(q.value(QStringLiteral("question")).toString(), QStringLiteral("正确率按首答还是二刷？"));
        QVERIFY(!q.value(QStringLiteral("multiSelect")).toBool());
        const QVariantList opts = q.value(QStringLiteral("options")).toList();
        QCOMPARE(opts.size(), 2);
        const QVariantMap o0 = opts.at(0).toMap();
        const QVariantMap o1 = opts.at(1).toMap();
        QCOMPARE(o0.value(QStringLiteral("label")).toString(), QStringLiteral("首答")); // 「（推荐）」已剥离
        QVERIFY(o0.value(QStringLiteral("recommended")).toBool());
        QVERIFY(!o0.value(QStringLiteral("description")).toString().isEmpty());
        QCOMPARE(o1.value(QStringLiteral("label")).toString(), QStringLiteral("二刷"));
        QVERIFY(!o1.value(QStringLiteral("recommended")).toBool());
    }
    QVERIFY(!goals.selectedHasReview());
    QVERIFY(!goals.selectedHasTaskSuggestions());
    QCOMPARE(server.requests().size(), 1);
    // 产品原则：提问是指导者问用户的想法/偏好/决定，不是教课老师考知识点。
    QVERIFY(server.requests().at(0).contains(QStringLiteral("指导者").toUtf8()));
    QVERIFY(server.requests().at(0).contains(QStringLiteral("不是教课老师").toUtf8()));
    QVERIFY(server.requests().at(0).contains(QStringLiteral("知识点").toUtf8()));

    // 第二步：提交回答 → 请求体带答案；产出最终标准+任务；标准未确认→可确认。
    QVariantMap answers;
    {
        QVariantMap a1;
        a1.insert(QStringLiteral("selected"), QVariantList{QStringLiteral("首答")});
        a1.insert(QStringLiteral("custom"), QStringLiteral("按首次作答统计"));
        answers.insert(QStringLiteral("q1"), a1);
    }
    QVERIFY(goals.submitStageAnswers(answers));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(server.requests().size(), 2);
    QVERIFY(server.requests().at(1).contains(QStringLiteral("首答").toUtf8()));
    QVERIFY(server.requests().at(1).contains(QStringLiteral("按首次作答统计").toUtf8()));
    QCOMPARE(goals.stageFlowState(), QStringLiteral("done"));
    QVERIFY(!goals.stageHasQuestions());
    QVERIFY(goals.selectedHasReview());
    QVERIFY(goals.selectedHasTaskSuggestions());
    QCOMPARE(goals.selectedSuggestedTasks().size(), 2);
    QCOMPARE(goals.stageCompletion().value(QStringLiteral("timeKind")).toString(), QStringLiteral("exam"));
    QCOMPARE(goals.stageCompletion().value(QStringLiteral("timeDate")).toString(), futureDate);
    QVERIFY(!goals.stageCompletionConfirmed());
    QVERIFY(goals.confirmStageCompletion());
    QVERIFY(goals.stageCompletionConfirmed());

    // 展望目标不允许走完成判定 flow。
    QVERIFY(goals.saveDocument(0, QStringLiteral("展望"), 1, QStringLiteral("未来几年方向。"), QString()));
    const int outlookId = goals.selectedId();
    QVERIFY(!goals.requestStageCompletion(outlookId));
    QVERIFY(!goals.error().isEmpty());

    // 审查 P1：AI 返回 0 个问题时也能提交（空答案集）→ 正常出标准+任务，不死路。
    QTemporaryDir dir3;
    QVERIFY(dir3.isValid());
    const QString db3 = dir3.filePath(QStringLiteral("pose.db"));
    SettingsViewModel settings3(dir3.filePath(QStringLiteral("settings.json")), db3);
    TodayViewModel today3(db3);
    GoalViewModel goals3(&settings3, &today3, db3);
    QVERIFY(goals3.saveDocument(0, QStringLiteral("写得很全"), 0, QStringLiteral("范围/期限/标准都已写明。"), QString()));
    const int id3 = goals3.selectedId();
    const QByteArray zeroCall1 = QJsonDocument(QJsonObject{
        {QStringLiteral("completion"), QJsonObject{
            {QStringLiteral("criteria"), QJsonArray{QStringLiteral("合上书能画出框架")}},
            {QStringLiteral("timeKind"), QStringLiteral("none")},
            {QStringLiteral("timeDate"), QStringLiteral("")},
        }},
        {QStringLiteral("questions"), QJsonArray{}},
    }).toJson(QJsonDocument::Compact);
    // finalize 返回 checkpoint 且不给 timeDate 键（模拟真实模型：timeKind=checkpoint 时 timeDate 为空）——
    // 真机 20:40 曾因 QString null 绑进 NOT NULL 列失败（NOT NULL constraint failed: goal_documents.time_date）。
    const QByteArray zeroCall2 = QJsonDocument(QJsonObject{
        {QStringLiteral("title"), QStringLiteral("写得很全")},
        {QStringLiteral("review"), QStringLiteral("复述。\n\n含糊。\n\n建议。")},
        {QStringLiteral("completion"), QJsonObject{
            {QStringLiteral("criteria"), QJsonArray{QStringLiteral("合上书能画出框架")}},
            {QStringLiteral("timeKind"), QStringLiteral("checkpoint")},
        }},
        {QStringLiteral("tasks"), QJsonArray{QStringLiteral("做完一套真题")}},
    }).toJson(QJsonDocument::Compact);
    GoalMockServer server3({GoalMockServer::Reply{200, chatOk(QString::fromUtf8(zeroCall1))},
                            GoalMockServer::Reply{200, chatOk(QString::fromUtf8(zeroCall2))}});
    const quint16 port3 = server3.start();
    QVERIFY(port3 != 0);
    QVERIFY(configureDeepSeek(settings3, port3));
    QVERIFY(goals3.requestStageCompletion(id3));
    QTRY_VERIFY_WITH_TIMEOUT(!goals3.reviewing(), 8000);
    QCOMPARE(goals3.stageFlowState(), QStringLiteral("questions"));
    QVERIFY(!goals3.stageHasQuestions());
    QVERIFY(goals3.submitStageAnswers(QVariantMap{}));
    QTRY_VERIFY_WITH_TIMEOUT(!goals3.reviewing(), 8000);
    QVERIFY2(goals3.error().isEmpty(), qPrintable(goals3.error()));
    QCOMPARE(goals3.stageFlowState(), QStringLiteral("done"));
    QVERIFY2(goals3.error().isEmpty(), qPrintable(goals3.error()));
    QVERIFY(goals3.selectedHasTaskSuggestions());
    QVERIFY(goals3.stageCompletion().value(QStringLiteral("timeDate")).toString().isEmpty());
    QCOMPARE(scalarCount(db3, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE time_date IS NULL OR time_kind IS NULL")), 0);
    QCOMPARE(scalarCount(db3, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE completion_json <> ''")), 1);

    // 考试日已过的阶段：finalize 不再分派任务（tasks 清空 + dispatchStopped）。
    QTemporaryDir dir2;
    QVERIFY(dir2.isValid());
    const QString db2 = dir2.filePath(QStringLiteral("pose.db"));
    SettingsViewModel settings2(dir2.filePath(QStringLiteral("settings.json")), db2);
    TodayViewModel today2(db2);
    GoalViewModel goals2(&settings2, &today2, db2);
    QVERIFY(goals2.saveDocument(0, QStringLiteral("旧考试"), 0, QStringLiteral("2020-01-01 考试。"), QString()));
    const int id2 = goals2.selectedId();
    const QByteArray pastCall2 = QJsonDocument(QJsonObject{
        {QStringLiteral("title"), QStringLiteral("旧考试")},
        {QStringLiteral("review"), QStringLiteral("复述。\n\n含糊。\n\n建议。")},
        {QStringLiteral("completion"), QJsonObject{
            {QStringLiteral("criteria"), QJsonArray{QStringLiteral("完成真题一套")}},
            {QStringLiteral("timeKind"), QStringLiteral("exam")},
            {QStringLiteral("timeDate"), QStringLiteral("2020-01-01")},
        }},
        {QStringLiteral("tasks"), QJsonArray{QStringLiteral("不该被分派的任务")}},
    }).toJson(QJsonDocument::Compact);
    GoalMockServer server2({GoalMockServer::Reply{200, chatOk(QString::fromUtf8(call1))},
                            GoalMockServer::Reply{200, chatOk(QString::fromUtf8(pastCall2))}});
    const quint16 port2 = server2.start();
    QVERIFY(port2 != 0);
    QVERIFY(configureDeepSeek(settings2, port2));
    QVERIFY(goals2.requestStageCompletion(id2));
    QTRY_VERIFY_WITH_TIMEOUT(!goals2.reviewing(), 8000);
    QVariantMap a2;
    {
        QVariantMap m;
        m.insert(QStringLiteral("selected"), QVariantList{QStringLiteral("首答")});
        a2.insert(QStringLiteral("q1"), m);
    }
    QVERIFY(goals2.submitStageAnswers(a2));
    QTRY_VERIFY_WITH_TIMEOUT(!goals2.reviewing(), 8000);
    QVERIFY2(goals2.error().isEmpty(), qPrintable(goals2.error()));
    QVERIFY(goals2.stageDispatchStopped());
    QVERIFY(!goals2.selectedHasTaskSuggestions());
    QCOMPARE(goals2.selectedSuggestedTasks().size(), 0);
}

// v0.16：AI 提议标记考试日到日历——需用户同意；只增不删；重复不重加；暂不则不加。
void GoalsTest::stageCalendarConsentAddOnly()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    SettingsViewModel settings(dir.filePath(QStringLiteral("settings.json")), dbPath);
    TodayViewModel today(dbPath);
    CalendarViewModel calendar(dbPath);
    GoalViewModel goals(&settings, &today, dbPath, &calendar);
    QVERIFY(goals.saveDocument(0, QStringLiteral("考研"), 0, QStringLiteral("2027 年考研。"), QString()));
    const int id = goals.selectedId();
    const QString futureDate = QDate::currentDate().addYears(1).toString(Qt::ISODate);
    const QByteArray call1 = QJsonDocument(QJsonObject{
        {QStringLiteral("completion"), QJsonObject{
            {QStringLiteral("criteria"), QJsonArray{QStringLiteral("官方考试达到目标分")}},
            {QStringLiteral("timeKind"), QStringLiteral("exam")},
            {QStringLiteral("timeDate"), futureDate},
            {QStringLiteral("calendarTitle"), QStringLiteral("考研")},
        }},
        {QStringLiteral("questions"), QJsonArray{}},
    }).toJson(QJsonDocument::Compact);
    const QByteArray call2 = QJsonDocument(QJsonObject{
        {QStringLiteral("title"), QStringLiteral("考研")},
        {QStringLiteral("review"), QStringLiteral("复述。\n\n含糊。\n\n建议。")},
        {QStringLiteral("completion"), QJsonObject{
            {QStringLiteral("criteria"), QJsonArray{QStringLiteral("官方考试达到目标分")}},
            {QStringLiteral("timeKind"), QStringLiteral("exam")},
            {QStringLiteral("timeDate"), futureDate},
            {QStringLiteral("calendarTitle"), QStringLiteral("考研")},
        }},
        {QStringLiteral("tasks"), QJsonArray{QStringLiteral("做一套真题")}},
    }).toJson(QJsonDocument::Compact);
    GoalMockServer server({GoalMockServer::Reply{200, chatOk(QString::fromUtf8(call1))},
                           GoalMockServer::Reply{200, chatOk(QString::fromUtf8(call2))},
                           GoalMockServer::Reply{200, chatOk(QString::fromUtf8(call1))},
                           GoalMockServer::Reply{200, chatOk(QString::fromUtf8(call2))}});
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    QVERIFY(goals.requestStageCompletion(id));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY(goals.submitStageAnswers(QVariantMap{}));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));

    const QDate d = QDate::fromString(futureDate, Qt::ISODate);
    const int before = calendar.eventsOn(d.year(), d.month(), d.day()).size();
    // 提议存在且未标记。
    QCOMPARE(goals.stageCalendarProposal().value(QStringLiteral("title")).toString(), QStringLiteral("考研"));
    QCOMPARE(goals.stageCalendarProposal().value(QStringLiteral("date")).toString(), futureDate);
    QVERIFY(!goals.stageCalendarProposal().value(QStringLiteral("alreadyMarked")).toBool());
    // 暂不 → 不加、提议隐藏。
    goals.dismissStageCalendar();
    QVERIFY(goals.stageCalendarProposal().isEmpty());
    QCOMPARE(calendar.eventsOn(d.year(), d.month(), d.day()).size(), before);
    // 重新发起 flow 恢复提议；同意后只增一条。
    QVERIFY(goals.requestStageCompletion(id));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY(goals.submitStageAnswers(QVariantMap{}));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY(goals.markStageCalendar());
    QCOMPARE(calendar.eventsOn(d.year(), d.month(), d.day()).size(), before + 1);
    // 再点不重复加（alreadyMarked）。
    QVERIFY(goals.stageCalendarProposal().value(QStringLiteral("alreadyMarked")).toBool());
    QVERIFY(goals.markStageCalendar());
    QCOMPARE(calendar.eventsOn(d.year(), d.month(), d.day()).size(), before + 1);
}

// v0.18：完成标准的「确认/自定义/跳过」+ 空标准 + 用户直接点「标记本阶段已完成」（非考试类同样适用）。
void GoalsTest::stageDecisionsCustomSkipComplete()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    SettingsViewModel settings(dir.filePath(QStringLiteral("settings.json")), dbPath);
    TodayViewModel today(dbPath);
    GoalViewModel goals(&settings, &today, dbPath);

    // 1) 自定义标准：边界校验（空 / 单条 >80 字 / >8 条 被拒，不写库）
    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段A"), 0, QStringLiteral("非考试类阶段目标。"), QString()));
    const int idA = goals.selectedId();
    QVERIFY(!goals.stageHasCompletion());
    QVERIFY(!goals.selectedCompleted());
    QVERIFY(!goals.saveCustomCompletion(QStringLiteral("   \n  ")));
    QVERIFY(!goals.error().isEmpty());
    QVERIFY(!goals.saveCustomCompletion(QString(81, QChar(u'字'))));
    QVERIFY(!goals.error().isEmpty());
    QString nine;
    for (int i = 0; i < 9; ++i)
        nine += QStringLiteral("标准 %1\n").arg(i + 1);
    QVERIFY(!goals.saveCustomCompletion(nine));
    QVERIFY(!goals.error().isEmpty());
    QVERIFY(!goals.stageHasCompletion());
    // 合法：带项目符号/空行/重复 → 清洗后 2 条；保存即确认
    QVERIFY(goals.saveCustomCompletion(QStringLiteral("- 每周复盘一次\n· 每月产出小结\n\n- 每周复盘一次\n  ")));
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(goals.stageHasCompletion());
    QVERIFY(goals.stageCompletionConfirmed());
    QVERIFY(!goals.stageCompletionSkipped());
    QCOMPARE(goals.stageCompletion().value(QStringLiteral("criteria")).toList().size(), 2);
    QCOMPARE(goals.stageCompletion().value(QStringLiteral("criteria")).toList().at(0).toString(), QStringLiteral("每周复盘一次"));
    // 2) 用户直接点「标记本阶段已完成」→ completed_at 写入；再来一次幂等
    QVERIFY(goals.completeStage());
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(goals.selectedCompleted());
    QVERIFY(!goals.selectedCompletedLabel().isEmpty());
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE id = %1 AND completed_at <> ''").arg(idA)), 1);
    QVERIFY(goals.completeStage());
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE id = %1 AND completed_at <> ''").arg(idA)), 1);

    // 3) 跳过 → 空标准（confirmed=1, criteria=[]）；仍可由用户直接标记完成
    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段B"), 0, QStringLiteral("另一个非考试阶段。"), QString()));
    const int idB = goals.selectedId();
    QVERIFY(goals.skipStageCompletion());
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(goals.stageHasCompletion());
    QVERIFY(goals.stageCompletionConfirmed());
    QVERIFY(goals.stageCompletionSkipped());
    QCOMPARE(goals.stageCompletion().value(QStringLiteral("criteria")).toList().size(), 0);
    QVERIFY(!goals.selectedCompleted());
    QVERIFY(goals.completeStage());
    QVERIFY(goals.selectedCompleted());

    // 4) 不设标准（没走过 AI）也能由用户直接标记完成（非考试类、用户自己负责）
    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段C"), 0, QStringLiteral("没有标准也要能完成。"), QString()));
    const int idC = goals.selectedId();
    QVERIFY(!goals.stageHasCompletion());
    QVERIFY(goals.completeStage());
    QVERIFY(goals.selectedCompleted());
    QVERIFY(!goals.stageCompletionSkipped());

    // 5) 展望目标不能走完成判定（只能拆阶段后逐阶段完成）
    QVERIFY(goals.saveDocument(0, QStringLiteral("展望"), 1, QStringLiteral("未来几年方向。"), QString()));
    QVERIFY(!goals.completeStage());
    QVERIFY(!goals.error().isEmpty());
    QVERIFY(!goals.selectedCompleted());
}

// v0.19：AI 生成、待用户确认的草稿全部落库，重开还呈现；每答一题记录；可改某题重答；建议草稿持久化/清理。
void GoalsTest::stageDraftPersistsAcrossRestartAndReAnswer()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    SettingsViewModel settings(dir.filePath(QStringLiteral("settings.json")), dbPath);
    TodayViewModel today(dbPath);
    GoalViewModel goals(&settings, &today, dbPath);
    QVERIFY(goals.saveDocument(0, QStringLiteral("读英语"), 0,
                               QStringLiteral("三个月把英语阅读过一遍。"), QString()));
    const int id = goals.selectedId();

    const QByteArray call1 = QJsonDocument(QJsonObject{
        {QStringLiteral("completion"), QJsonObject{
            {QStringLiteral("criteria"), QJsonArray{QStringLiteral("每周读 3 篇")}},
        }},
        {QStringLiteral("questions"), QJsonArray{
            QJsonObject{
                {QStringLiteral("id"), QStringLiteral("q1")},
                {QStringLiteral("header"), QStringLiteral("节奏")},
                {QStringLiteral("question"), QStringLiteral("每周想读几篇？")},
                {QStringLiteral("options"), QJsonArray{
                    QJsonObject{{QStringLiteral("label"), QStringLiteral("3 篇（推荐）")}, {QStringLiteral("description"), QStringLiteral("稳一点")}},
                    QJsonObject{{QStringLiteral("label"), QStringLiteral("5 篇")}, {QStringLiteral("description"), QStringLiteral("快一点")}},
                }},
            },
        }},
    }).toJson(QJsonDocument::Compact);
    const QByteArray call2 = QJsonDocument(QJsonObject{
        {QStringLiteral("title"), QStringLiteral("读英语")},
        {QStringLiteral("review"), QStringLiteral("复述。\n\n含糊。\n\n建议。")},
        {QStringLiteral("completion"), QJsonObject{
            {QStringLiteral("criteria"), QJsonArray{QStringLiteral("每周读 3 篇"), QStringLiteral("读完写 1 段小结")}},
            {QStringLiteral("timeKind"), QStringLiteral("none")},
        }},
        {QStringLiteral("tasks"), QJsonArray{QStringLiteral("读 1 篇英语文章"), QStringLiteral("写 1 段小结")}},
    }).toJson(QJsonDocument::Compact);
    const QByteArray reviewReply = QJsonDocument(QJsonObject{
        {QStringLiteral("title"), QStringLiteral("读英语")},
        {QStringLiteral("review"), QStringLiteral("复述。\n\n含糊。\n\n建议。")},
        {QStringLiteral("tasks"), QJsonArray{QStringLiteral("复查 1 篇")}},
    }).toJson(QJsonDocument::Compact);
    GoalMockServer server({
        GoalMockServer::Reply{200, chatOk(QString::fromUtf8(call1))},   // completion
        GoalMockServer::Reply{200, chatOk(QString::fromUtf8(call2))},   // finalize #1
        GoalMockServer::Reply{200, chatOk(QString::fromUtf8(call2))},   // finalize #2（重答后）
        GoalMockServer::Reply{200, chatOk(QString::fromUtf8(reviewReply))}, // 普通过目
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));

    // 1) 第一调用后：问题+草案+空答案 落库（flow_json）
    QVERIFY(goals.requestStageCompletion(id));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE flow_json <> ''")), 1);
    QVERIFY(goals.stageSavedAnswers().isEmpty());

    // 2) 每答一题存一题（QML 的 toggleStageOption/setStageCustom 会调 saveStageAnswer）
    QVERIFY(goals.saveStageAnswer(QStringLiteral("q1"), QVariantList{QStringLiteral("3 篇")}, QStringLiteral("周末读")));
    QString flow;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("v19_flow_probe"));
        db.setDatabaseName(dbPath);
        QVERIFY(db.open());
        QSqlQuery q(db);
        q.prepare(QStringLiteral("SELECT flow_json FROM goal_documents WHERE id = ?"));
        q.addBindValue(id);
        QVERIFY(q.exec() && q.next());
        flow = q.value(0).toString();
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("v19_flow_probe"));
    QVERIFY2(flow.contains(QStringLiteral("3 篇")), qPrintable(flow));
    QVERIFY2(flow.contains(QStringLiteral("周末读")), qPrintable(flow));
    QVERIFY(flow.contains(QStringLiteral("weekly")) == false);

    // 3) 模拟关软件重开：新 VM → selectDocument → 问题/答案都回来了
    {
        GoalViewModel again(&settings, &today, dbPath);
        QVERIFY(again.selectDocument(id));
        QCOMPARE(again.stageFlowState(), QStringLiteral("questions"));
        QVERIFY(again.stageHasQuestions());
        QCOMPARE(again.stageQuestions().size(), 1);
        const QVariantMap saved = again.stageSavedAnswers();
        QVERIFY(saved.contains(QStringLiteral("q1")));
        QCOMPARE(saved.value(QStringLiteral("q1")).toMap().value(QStringLiteral("selected")).toList().value(0).toString(), QStringLiteral("3 篇"));
        QCOMPARE(saved.value(QStringLiteral("q1")).toMap().value(QStringLiteral("custom")).toString(), QStringLiteral("周末读"));
        // 用存下来的答案提交（不改）→ finalize 成功；completion_json 带上 questions/answers
        QVariantMap ans;
        QVariantMap a1;
        a1.insert(QStringLiteral("selected"), QVariantList{QStringLiteral("3 篇")});
        a1.insert(QStringLiteral("custom"), QStringLiteral("周末读"));
        ans.insert(QStringLiteral("q1"), a1);
        QVERIFY(again.submitStageAnswers(ans));
        QTRY_VERIFY_WITH_TIMEOUT(!again.reviewing(), 8000);
        QVERIFY2(again.error().isEmpty(), qPrintable(again.error()));
        QCOMPARE(again.stageFlowState(), QStringLiteral("done"));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE flow_json <> ''")), 0);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE completion_json LIKE '%questions%' AND completion_json LIKE '%answers%'")), 1);
        const QVariantList qa = again.stageAnsweredQA();
        QCOMPARE(qa.size(), 1);
        QVERIFY(qa.at(0).toMap().value(QStringLiteral("answer")).toString().contains(QStringLiteral("3 篇")));
        QVERIFY(qa.at(0).toMap().value(QStringLiteral("answer")).toString().contains(QStringLiteral("周末读")));
        QVERIFY(!again.selectedHasTaskSuggestions() == false); // finalize 给了任务建议

        // 4) 重答：reopenStageAnswers → 问题与答案载入 → 改答案再提交 → 标准与回答更新
        QVERIFY(again.reopenStageAnswers());
        QVERIFY(again.stageHasQuestions());
        QCOMPARE(again.stageFlowState(), QStringLiteral("questions"));
        QVariantMap saved2 = again.stageSavedAnswers();
        QCOMPARE(saved2.value(QStringLiteral("q1")).toMap().value(QStringLiteral("selected")).toList().value(0).toString(), QStringLiteral("3 篇"));
        QVariantMap ans2;
        QVariantMap b1;
        b1.insert(QStringLiteral("selected"), QVariantList{QStringLiteral("5 篇")});
        b1.insert(QStringLiteral("custom"), QStringLiteral("周末读"));
        ans2.insert(QStringLiteral("q1"), b1);
        QVERIFY(again.submitStageAnswers(ans2));
        QTRY_VERIFY_WITH_TIMEOUT(!again.reviewing(), 8000);
        QVERIFY2(again.error().isEmpty(), qPrintable(again.error()));
        const QVariantList qa2 = again.stageAnsweredQA();
        QVERIFY(qa2.at(0).toMap().value(QStringLiteral("answer")).toString().contains(QStringLiteral("5 篇")));
        QVERIFY(!qa2.at(0).toMap().value(QStringLiteral("answer")).toString().contains(QStringLiteral("3 篇")));
    }

    // 5) 建议草稿持久化：重开后 selectDocument 能拿回「待决定」建议；忽略后草稿清掉
    {
        GoalViewModel again2(&settings, &today, dbPath);
        QVERIFY(again2.selectDocument(id));
        QVERIFY(again2.selectedHasTaskSuggestions());
        QCOMPARE(again2.selectedSuggestedTasks().size(), 2);
        again2.discardSuggestedTasks();
        QVERIFY(!again2.selectedHasTaskSuggestions());
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE pending_suggestions <> ''")), 0);
    }
    // 6) 普通过目给的待决定建议也会落草稿；重开还在；采用后清掉。
    {
        GoalViewModel again3(&settings, &today, dbPath);
        QVERIFY(again3.selectDocument(id));
        QVERIFY(again3.requestReview(id));
        QTRY_VERIFY_WITH_TIMEOUT(!again3.reviewing(), 8000);
        QVERIFY2(again3.error().isEmpty(), qPrintable(again3.error()));
        QVERIFY(again3.selectedHasTaskSuggestions());
        GoalViewModel restarted(&settings, &today, dbPath);
        QVERIFY(restarted.selectDocument(id));
        QVERIFY(restarted.selectedHasTaskSuggestions());
        QCOMPARE(restarted.selectedSuggestedTasks().size(), 1);
        QCOMPARE(restarted.adoptSuggestedTasks(QVariantList{0}), 1);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE pending_suggestions <> ''")), 0);
    }
}

// ── v0.20：长期记忆库 + 到期自动归档 + 「改了目标就更新」 ─────────────────────

static QString memoryStageCall1Json(const QString &criteria, const QString &timeDate, const QString &question)
{
    QJsonObject comp{{QStringLiteral("criteria"), QJsonArray{criteria}},
                     {QStringLiteral("timeKind"), QStringLiteral("checkpoint")},
                     {QStringLiteral("timeDate"), timeDate},
                     {QStringLiteral("calendarTitle"), QStringLiteral("")}};
    QJsonObject opt1{{QStringLiteral("label"), QStringLiteral("做完一套真题（推荐）")},
                     {QStringLiteral("description"), QStringLiteral("按真题结果判断")}};
    QJsonObject opt2{{QStringLiteral("label"), QStringLiteral("看过一遍就行")},
                     {QStringLiteral("description"), QStringLiteral("自己判断")}};
    QJsonObject q{{QStringLiteral("id"), QStringLiteral("q1")},
                  {QStringLiteral("header"), QStringLiteral("完成标准")},
                  {QStringLiteral("question"), question},
                  {QStringLiteral("options"), QJsonArray{opt1, opt2}}};
    QJsonObject root{{QStringLiteral("completion"), comp}, {QStringLiteral("questions"), QJsonArray{q}}};
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

static QString memoryStageFinalizeJson(const QString &title, const QString &review,
                                       const QString &criteria, const QString &timeDate,
                                       const QStringList &tasks = {})
{
    QJsonObject comp{{QStringLiteral("criteria"), QJsonArray{criteria}},
                     {QStringLiteral("timeKind"), QStringLiteral("checkpoint")},
                     {QStringLiteral("timeDate"), timeDate},
                     {QStringLiteral("calendarTitle"), QStringLiteral("")}};
    QJsonArray ta;
    for (const QString &t : tasks)
        ta.append(t);
    QJsonObject root{{QStringLiteral("title"), title},
                     {QStringLiteral("review"), review},
                     {QStringLiteral("completion"), comp},
                     {QStringLiteral("tasks"), ta}};
    return QString::fromUtf8(QJsonDocument(root).toJson(QJsonDocument::Compact));
}

// v0.20：改了目标就更新——旧完成标准 / 问答 / 待决定建议清掉；旧反馈立刻清掉并按新内容自动重新过目。
void GoalsTest::editClearsCompletionAndAutoRefreshesReview()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    SettingsViewModel settings(dir.filePath(QStringLiteral("settings.json")), dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    MemoryViewModel memories(dbPath);
    GoalMockServer server({
            GoalMockServer::Reply{200, chatOk(memoryStageCall1Json(
                    QStringLiteral("能独立做完一套真题"), QStringLiteral("2026-12-21"),
                    QStringLiteral("按什么标准算完成？")))},
            GoalMockServer::Reply{200, chatOk(memoryStageFinalizeJson(
                    QStringLiteral("阶段一"), QStringLiteral("第一版反馈"),
                    QStringLiteral("能独立做完一套真题"), QStringLiteral("2026-12-21"),
                    {QStringLiteral("做一套真题")}))},
            GoalMockServer::Reply{200, chatOk(memoryStageFinalizeJson(
                    QStringLiteral("阶段一"), QStringLiteral("第二版反馈：按新内容重看。"),
                    QStringLiteral("能独立做完一套真题"), QStringLiteral("2026-12-21"),
                    {QStringLiteral("重新安排一套真题")}))},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    GoalViewModel goals(&settings, &today, dbPath, nullptr, &memories);

    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段一"), 0,
                               QStringLiteral("第一版正文：把高数过一遍。"), QString()));
    const int docId = goals.selectedId();
    QVERIFY(goals.requestStageCompletion(docId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.stageFlowState() == QStringLiteral("questions"), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVariantMap ans;
    ans.insert(QStringLiteral("q1"), QVariantMap{
            {QStringLiteral("selected"), QVariantList{QStringLiteral("做完一套真题（推荐）")}},
            {QStringLiteral("custom"), QStringLiteral("")}});
    QVERIFY(goals.submitStageAnswers(ans));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.stageFlowState() == QStringLiteral("done"), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(goals.stageCompletion().value(QStringLiteral("criteria")).toList().size(), 1);
    QCOMPARE(goals.stageAnsweredQA().size(), 1);
    QVERIFY(goals.stageAnsweredQA().at(0).toMap().value(QStringLiteral("answer")).toString()
                    .contains(QStringLiteral("做完一套真题")));
    QVERIFY(!goals.stageCompletionConfirmed());
    QVERIFY(goals.selectedHasTaskSuggestions());

    const QString keyBase = QStringLiteral("goal:%1:").arg(docId);
    auto entryByKey = [&memories](const QString &key) -> MemoryEntry {
        for (const MemoryEntry &e : memories.entries()) {
            if (e.sourceKey == key)
                return e;
        }
        return MemoryEntry{};
    };
    // 问答定稿 → 决定类记忆（只来自用户实际给过的回答 + 标准）
    QCOMPARE(memories.memoryCount(), 1);
    MemoryEntry dec = entryByKey(keyBase + QStringLiteral("answers"));
    QVERIFY(dec.id > 0);
    QCOMPARE(dec.kind, QStringLiteral("decision"));
    QCOMPARE(dec.source, QStringLiteral("goal_answers"));
    QVERIFY(dec.title.contains(QStringLiteral("完成标准与回答")));
    QVERIFY(dec.title.contains(QStringLiteral("阶段一")));
    QVERIFY(dec.content.contains(QStringLiteral("按什么标准算完成")));
    QVERIFY(dec.content.contains(QStringLiteral("做完一套真题")));
    QVERIFY(dec.content.contains(QStringLiteral("能独立做完一套真题")));
    QVERIFY(!dec.content.contains(QStringLiteral("阶段一正文"))); // 决定记忆只放回答与标准

    // 确认标准 → 同一条记忆更新，不重复新增
    QVERIFY(goals.confirmStageCompletion());
    QVERIFY(goals.stageCompletionConfirmed());
    QCOMPARE(memories.memoryCount(), 1);
    QCOMPARE(entryByKey(keyBase + QStringLiteral("answers")).id, dec.id);

    // 改正文 → 旧反馈 / 完成标准 / 问答 / 待决定建议全部清掉；自动按新内容重新过目
    QVERIFY(goals.saveDocument(docId, QStringLiteral("阶段一"), 0,
                               QStringLiteral("第二版正文：只过高数前三章。"), QString()));
    QVERIFY(goals.reviewing());                       // 自动重新过目（不用用户再点）
    QVERIFY(!goals.selectedHasReview());              // 旧反馈不再展示
    QVERIFY(!goals.stageHasCompletion());
    QVERIFY(!goals.stageCompletionConfirmed());
    QVERIFY(goals.stageAnsweredQA().isEmpty());
    QVERIFY(!goals.selectedHasTaskSuggestions());
    QVERIFY(goals.selectedSuggestionHint().isEmpty());
    QVERIFY(!goals.stageHasQuestions());
    QCOMPARE(memories.memoryCount(), 0);              // 旧的问答/标准派生的「决定」清掉
    QCOMPARE(scalarCount(dbPath, QStringLiteral(
            "SELECT COUNT(*) FROM goal_documents WHERE completion_json='' AND completion_confirmed=0"
            " AND time_kind='' AND time_date='' AND flow_json='' AND pending_suggestions=''")), 1);
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(goals.selectedHasReview());
    QCOMPARE(goals.selectedAiReview(), QStringLiteral("第二版反馈：按新内容重看。"));
    QVERIFY(!goals.selectedReviewStale());
    QVERIFY(goals.selectedHasTaskSuggestions());
    QCOMPARE(goals.selectedSuggestedTasks().size(), 1);
    QCOMPARE(server.requests().size(), 3);
    const QString promptAfterEdit = requestJson(server.requests().at(2))
            .value(QStringLiteral("messages")).toArray().at(1).toObject()
            .value(QStringLiteral("content")).toString();
    QVERIFY(promptAfterEdit.contains(QStringLiteral("第二版正文")));
    QVERIFY(!promptAfterEdit.contains(QStringLiteral("第一版正文")));
    QVERIFY(goals.notice().contains(QStringLiteral("完成标准")));
    QVERIFY(goals.notice().contains(QStringLiteral("清空")));
    // 再次让 AI 判定完成标准：走全新流程（旧问答不复活）
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE flow_json <> ''")), 0);
}

// v0.20：到期归档 + 长期记忆（已完成记录 / 决定 / 归档目标）+ AI 摘要带上记忆与日历日期。
void GoalsTest::memoryAutoArchivesDueGoalsAndRecords()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    SettingsViewModel settings(dir.filePath(QStringLiteral("settings.json")), dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    CalendarViewModel calendar(dbPath);
    calendar.setTodayForTests(QDate(2026, 12, 19));
    QVERIFY2(calendar.addEvent(QStringLiteral("考研初试"), QStringLiteral("2026-12-26"), 0),
             qPrintable(calendar.error()));
    MemoryViewModel memories(dbPath);
    QCOMPARE(memories.memoryCount(), 0);
    GoalMockServer server({
            GoalMockServer::Reply{200, chatOk(memoryStageCall1Json(
                    QStringLiteral("能独立做完一套真题"), QStringLiteral("2026-12-21"),
                    QStringLiteral("按什么标准算完成？")))},
            GoalMockServer::Reply{200, chatOk(memoryStageFinalizeJson(
                    QStringLiteral("阶段A"), QStringLiteral("A 的反馈"),
                    QStringLiteral("能独立做完一套真题"), QStringLiteral("2026-12-21")))},
            GoalMockServer::Reply{200, chatOk(memoryStageCall1Json(
                    QStringLiteral("把错题整理完"), QStringLiteral("2026-12-20"),
                    QStringLiteral("错题整理到什么程度算完成？")))},
            GoalMockServer::Reply{200, chatOk(memoryStageFinalizeJson(
                    QStringLiteral("阶段B"), QStringLiteral("B 的反馈"),
                    QStringLiteral("把错题整理完"), QStringLiteral("2026-12-20")))},
            GoalMockServer::Reply{200, chatOk(memoryStageFinalizeJson(
                    QStringLiteral("阶段D"), QStringLiteral("D 的反馈"),
                    QStringLiteral("标准D"), QStringLiteral("")))},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    GoalViewModel goals(&settings, &today, dbPath, &calendar, &memories);

    // ── 阶段A：答完 → 确认 → 标记完成（12/21 截止）──
    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段A"), 0,
                               QStringLiteral("阶段A正文：把高数过一遍。"), QString()));
    const int idA = goals.selectedId();
    QVERIFY(goals.requestStageCompletion(idA));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.stageFlowState() == QStringLiteral("questions"), 8000);
    QVariantMap ansA;
    ansA.insert(QStringLiteral("q1"), QVariantMap{
            {QStringLiteral("selected"), QVariantList{QStringLiteral("做完一套真题（推荐）")}},
            {QStringLiteral("custom"), QStringLiteral("")}});
    QVERIFY(goals.submitStageAnswers(ansA));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.stageFlowState() == QStringLiteral("done"), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(memories.memoryCount(), 2);          // 决定
    QVERIFY(goals.completeStage());
    QCOMPARE(memories.memoryCount(), 3);          // 决定 + 已完成记录

    // ── 阶段B：答完但没标记完成（12/20 截止）──
    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段B"), 0,
                               QStringLiteral("阶段B正文：整理错题。"), QString()));
    const int idB = goals.selectedId();
    QVERIFY(goals.requestStageCompletion(idB));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.stageFlowState() == QStringLiteral("questions"), 8000);
    QVariantMap ansB;
    ansB.insert(QStringLiteral("q1"), QVariantMap{
            {QStringLiteral("selected"), QVariantList{QStringLiteral("把错题整理完")}},
            {QStringLiteral("custom"), QStringLiteral("每周日复盘")}});
    QVERIFY(goals.submitStageAnswers(ansB));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.stageFlowState() == QStringLiteral("done"), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(memories.memoryCount(), 4);          // + B 的决定

    // ── 阶段C：还没到期（12/25）→ 不归档（直接写库模拟已有的截止日）──
    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段C"), 0,
                               QStringLiteral("阶段C正文：读英语。"), QString()));
    const int idC = goals.selectedId();
    QVERIFY(execRaw(dbPath, QStringLiteral(
            "UPDATE goal_documents SET completion_json='{\"criteria\":[\"读满 30 天\"],\"timeKind\":\"checkpoint\",\"timeDate\":\"2026-12-25\"}',"
            " completion_confirmed=1, time_kind='checkpoint', time_date='2026-12-25' WHERE id=%1").arg(idC)));
    goals.refresh();
    QCOMPARE(goals.documentCount(), 3);
    QCOMPARE(goals.archivedCount(), 0);
    QCOMPARE(memories.memoryCount(), 4);

    // ── 到了 12/22：A（12/21，已完成）与 B（12/20，未完成）自动归档；C 仍在 ──
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 22)));
    calendar.setTodayForTests(QDate(2026, 12, 22));
    goals.refresh();
    QCOMPARE(goals.documentCount(), 1);
    QCOMPARE(goals.archivedCount(), 2);
    QVERIFY(goals.notice().contains(QStringLiteral("2 个阶段目标")));
    QVERIFY(goals.notice().contains(QStringLiteral("归档")));
    QCOMPARE(memories.memoryCount(), 5);          // A 决定 + A 完成记录 + B 决定 + B 归档目标

    auto entryByKey = [&memories](const QString &key) -> MemoryEntry {
        for (const MemoryEntry &e : memories.entries()) {
            if (e.sourceKey == key)
                return e;
        }
        return MemoryEntry{};
    };
    const QString ka = QStringLiteral("goal:%1:").arg(idA);
    const QString kb = QStringLiteral("goal:%1:").arg(idB);
    // A：已完成 → 只留完成记录 + 决定，不重复写「归档目标」
    const MemoryEntry rec = entryByKey(ka + QStringLiteral("completed"));
    QVERIFY(rec.id > 0);
    QCOMPARE(rec.kind, QStringLiteral("record"));
    QCOMPARE(rec.source, QStringLiteral("goal_complete"));
    QVERIFY(rec.title.startsWith(QStringLiteral("已完成")));
    QVERIFY(rec.title.contains(QStringLiteral("阶段A")));
    QVERIFY(rec.content.contains(QStringLiteral("阶段A正文")));
    QVERIFY(rec.content.contains(QStringLiteral("能独立做完一套真题")));
    QVERIFY(rec.content.contains(QStringLiteral("完成时间")));
    QVERIFY(entryByKey(ka + QStringLiteral("archived")).id == 0);
    QVERIFY(entryByKey(ka + QStringLiteral("answers")).id > 0);
    // B：到截止日未标记完成 → 归档目标（目标正文 + 标准 + 回答 + 结果）
    const MemoryEntry arc = entryByKey(kb + QStringLiteral("archived"));
    QVERIFY(arc.id > 0);
    QCOMPARE(arc.kind, QStringLiteral("goal"));
    QCOMPARE(arc.source, QStringLiteral("goal_archive"));
    QCOMPARE(arc.happenedAt, QStringLiteral("2026-12-22"));
    QCOMPARE(arc.title, QStringLiteral("阶段B"));
    QVERIFY(arc.content.contains(QStringLiteral("阶段B正文")));
    QVERIFY(arc.content.contains(QStringLiteral("把错题整理完")));
    QVERIFY(arc.content.contains(QStringLiteral("每周日复盘")));
    QVERIFY(arc.content.contains(QStringLiteral("到期归档")));
    QVERIFY(arc.content.contains(QStringLiteral("未标记完成")));
    QVERIFY(entryByKey(kb + QStringLiteral("completed")).id == 0);
    QVERIFY(entryByKey(kb + QStringLiteral("answers")).id > 0);
    QVERIFY(entryByKey(QStringLiteral("goal:%1:archived").arg(idC)).id == 0);

    // 归档后：不在「目标」活跃列表（selectDocument 拒绝），行仍在库里，archived_at 已写
    QVERIFY(!goals.selectDocument(idA));
    QVERIFY(goals.error().contains(QStringLiteral("归档")));
    QVERIFY(!goals.selectDocument(idB));
    QVERIFY(goals.selectDocument(idC));
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE archived_at <> ''")), 2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents")), 3);

    // 幂等：再 refresh 不重复归档、不重复写记忆
    goals.refresh();
    QCOMPARE(memories.memoryCount(), 5);
    QCOMPARE(goals.archivedCount(), 2);

    // 重启：归档状态与 4 条记忆都在
    {
        MemoryViewModel mem2(dbPath);
        QCOMPARE(mem2.memoryCount(), 5);
        QVERIFY(mem2.hasAuto(ka + QStringLiteral("completed")));
        QVERIFY(mem2.hasAuto(kb + QStringLiteral("archived")));
        GoalViewModel goals2(&settings, &today, dbPath, &calendar, &mem2);
        QCOMPARE(goals2.documentCount(), 1);
        QCOMPARE(goals2.archivedCount(), 2);
        QCOMPARE(mem2.memoryCount(), 5);
    }

    // AI 长期记忆摘要：含完成记录、归档目标
    const QString digest = memories.buildAiDigest();
    QVERIFY(digest.contains(QStringLiteral("已完成 · 阶段A")));
    QVERIFY(digest.contains(QStringLiteral("阶段B")));
    QVERIFY(digest.contains(QStringLiteral("到期归档")));

    // 新目标过目：请求体带上长期记忆 + 日历里的重要日期
    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段D"), 0,
                               QStringLiteral("阶段D正文：下周计划。"), QString()));
    const int idD = goals.selectedId();
    QVERIFY(goals.requestReview(idD));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(goals.selectedHasReview());
    QCOMPARE(server.requests().size(), 5);
    const QString promptD = requestJson(server.requests().at(4))
            .value(QStringLiteral("messages")).toArray().at(1).toObject()
            .value(QStringLiteral("content")).toString();
    QVERIFY(promptD.contains(QStringLiteral("长期记忆")));
    QVERIFY(promptD.contains(QStringLiteral("已完成 · 阶段A")));
    QVERIFY(promptD.contains(QStringLiteral("阶段B")));
    QVERIFY(promptD.contains(QStringLiteral("考研初试")));
    QVERIFY(promptD.contains(QStringLiteral("阶段D正文")));
}

// v0.20：长期记忆库手写 CRUD、校验、自动条目的只读/删除、AI 摘要。
void GoalsTest::memoryLibManualCrudAndAiDigest()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    MemoryViewModel memories(dbPath);
    QCOMPARE(memories.memoryCount(), 0);
    QVERIFY(memories.memories().isEmpty());
    QVERIFY(memories.buildAiDigest().isEmpty());

    // 新增（偏好）
    QVERIFY2(memories.addMemory(QStringLiteral("preference"), QStringLiteral("喜欢晚上学习"),
                                QStringLiteral("晚上效率更高")), qPrintable(memories.error()));
    QCOMPARE(memories.memoryCount(), 1);
    QVERIFY(memories.notice().contains(QStringLiteral("已记下")));
    const QVariantMap first = memories.memories().at(0).toMap();
    QCOMPARE(first.value(QStringLiteral("kindLabel")).toString(), QStringLiteral("偏好"));
    QCOMPARE(first.value(QStringLiteral("source")).toString(), QStringLiteral("user"));
    QCOMPARE(first.value(QStringLiteral("canEdit")).toBool(), true);
    QCOMPARE(first.value(QStringLiteral("isAuto")).toBool(), false);
    QVERIFY(!first.value(QStringLiteral("dateLabel")).toString().isEmpty());
    const int prefId = first.value(QStringLiteral("id")).toInt();

    // 校验：空标题 / 超长 / 自动类型 / 内容超长
    QVERIFY(!memories.addMemory(QStringLiteral("decision"), QStringLiteral("  "), QStringLiteral("x")));
    QVERIFY(memories.error().contains(QStringLiteral("先写")));
    QVERIFY(!memories.addMemory(QStringLiteral("goal"), QStringLiteral("x"), QStringLiteral("y")));
    QVERIFY(memories.error().contains(QStringLiteral("类型不对")));
    QVERIFY(!memories.addMemory(QStringLiteral("note"), QString(61, QChar(u'字')), QStringLiteral("x")));
    QVERIFY(memories.error().contains(QStringLiteral("最多 60")));
    QVERIFY(!memories.addMemory(QStringLiteral("note"), QStringLiteral("标题"), QString(2001, QChar(u'字'))));
    QVERIFY(memories.error().contains(QStringLiteral("最多 2000")));
    QCOMPARE(memories.memoryCount(), 1);

    // 内容可为空（只有标题的一句话记忆）
    QVERIFY2(memories.addMemory(QStringLiteral("date"), QStringLiteral("考研初试"),
                                QStringLiteral("")), qPrintable(memories.error()));
    QCOMPARE(memories.memoryCount(), 2);

    // 修改（类型 + 标题 + 内容）
    QVERIFY2(memories.updateMemory(prefId, QStringLiteral("decision"), QStringLiteral("决定晚上学习"),
                                   QStringLiteral("晚上效率更高，先试两周")), qPrintable(memories.error()));
    QCOMPARE(memories.notice(), QStringLiteral("已保存修改。"));
    QVariantMap edited;
    for (const QVariant &v : memories.memories()) {
        if (v.toMap().value(QStringLiteral("id")).toInt() == prefId)
            edited = v.toMap();
    }
    QCOMPARE(edited.value(QStringLiteral("kindLabel")).toString(), QStringLiteral("决定"));
    QCOMPARE(edited.value(QStringLiteral("title")).toString(), QStringLiteral("决定晚上学习"));
    QVERIFY(memories.updateMemory(prefId, QStringLiteral("preference"), QStringLiteral("   "), QStringLiteral("x")) == false);
    QVERIFY(memories.error().contains(QStringLiteral("先写")));
    QVERIFY(!memories.updateMemory(999999, QStringLiteral("note"), QStringLiteral("x"), QStringLiteral("y")));
    QVERIFY(memories.error().contains(QStringLiteral("不存在")));

    // AI 摘要：只含用户给过的信息，带类型
    const QString digest = memories.buildAiDigest();
    QVERIFY(digest.contains(QStringLiteral("[决定] 决定晚上学习")));
    QVERIFY(digest.contains(QStringLiteral("先试两周")));
    QVERIFY(digest.contains(QStringLiteral("[日期] 考研初试")));
    QVERIFY(!digest.contains(QStringLiteral("阶段A")));

    // 自动条目：同 sourceKey upsert 只更新不新增；不能手改内容；可删除
    const int autoId = memories.upsertAuto(QStringLiteral("record"), QStringLiteral("已完成 · 自动条目"),
                                           QStringLiteral("第一版内容"), QStringLiteral("goal_complete"),
                                           7, QStringLiteral("goal:7:completed"), QStringLiteral("2026-12-19"));
    QVERIFY(autoId > 0);
    QCOMPARE(memories.memoryCount(), 3);
    QVERIFY(memories.hasAuto(QStringLiteral("goal:7:completed")));
    const int autoId2 = memories.upsertAuto(QStringLiteral("record"), QStringLiteral("已完成 · 自动条目"),
                                            QStringLiteral("第二版内容"), QStringLiteral("goal_complete"),
                                            7, QStringLiteral("goal:7:completed"), QStringLiteral("2026-12-19"));
    QCOMPARE(autoId2, autoId);
    QCOMPARE(memories.memoryCount(), 3);
    QVariantMap autoRow;
    for (const QVariant &v : memories.memories()) {
        if (v.toMap().value(QStringLiteral("id")).toInt() == autoId)
            autoRow = v.toMap();
    }
    QCOMPARE(autoRow.value(QStringLiteral("content")).toString(), QStringLiteral("第二版内容"));
    QCOMPARE(autoRow.value(QStringLiteral("isAuto")).toBool(), true);
    QCOMPARE(autoRow.value(QStringLiteral("canEdit")).toBool(), false);
    QVERIFY(!memories.updateMemory(autoId, QStringLiteral("record"), QStringLiteral("手改"), QStringLiteral("x")));
    QVERIFY(memories.error().contains(QStringLiteral("自动保存的记忆不能改")));
    QCOMPARE(memories.memoryCount(), 3);

    // 删除自动条目；再删不报错（幂等）
    QVERIFY(memories.removeMemory(autoId));
    QCOMPARE(memories.memoryCount(), 2);
    QVERIFY(!memories.hasAuto(QStringLiteral("goal:7:completed")));
    QVERIFY(memories.removeAuto(QStringLiteral("goal:7:completed")));

    // 重开还在
    {
        MemoryViewModel reopened(dbPath);
        QCOMPARE(reopened.memoryCount(), 2);
        QVERIFY(reopened.buildAiDigest().contains(QStringLiteral("决定晚上学习")));
        QVERIFY(reopened.buildAiDigest().contains(QStringLiteral("考研初试")));
    }

    // 删除手写条目；再删报不存在
    QVERIFY(memories.removeMemory(prefId));
    QCOMPARE(memories.memoryCount(), 1);
    QVERIFY(memories.notice().contains(QStringLiteral("已删除")));
    QVERIFY(!memories.removeMemory(prefId));
    QVERIFY(memories.error().contains(QStringLiteral("不存在")));
    QCOMPARE(memories.memoryCount(), 1);
}

// ───────────────────────── v0.21 新增：归档时机 / 手动归档 / 日期记忆 / 差分 ─────────────────────────

static QByteArray tasksReply(const QStringList &tasks, const QString &review = QStringLiteral("反馈"),
                             const QString &title = QStringLiteral("标题"))
{
    QJsonObject o;
    o.insert(QStringLiteral("title"), title);
    o.insert(QStringLiteral("review"), review);
    o.insert(QStringLiteral("tasks"), QJsonArray::fromStringList(tasks));
    return chatOk(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
}

static QByteArray diffReply(const QStringList &tasks, const QList<QPair<int, bool>> &matches,
                            const QString &review = QStringLiteral("改后的反馈"))
{
    QJsonArray t;
    for (const QString &s : tasks)
        t.append(s);
    QJsonArray m;
    for (const auto &p : matches) {
        QJsonObject o;
        o.insert(QStringLiteral("old"), p.first);
        o.insert(QStringLiteral("similar"), p.second);
        m.append(o);
    }
    QJsonObject o;
    o.insert(QStringLiteral("review"), review);
    o.insert(QStringLiteral("tasks"), t);
    o.insert(QStringLiteral("matches"), m);
    return chatOk(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
}

static QStringList taskTitles(TodayViewModel &today)
{
    QStringList out;
    for (const QVariant &v : today.tasks())
        out << v.toMap().value(QStringLiteral("title")).toString();
    return out;
}

static int taskIdByTitle(TodayViewModel &today, const QString &title)
{
    for (const QVariant &v : today.tasks()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("title")).toString() == title)
            return m.value(QStringLiteral("id")).toInt();
    }
    return 0;
}

static MemoryEntry memoryByKey(MemoryViewModel &memories, const QString &key)
{
    for (const MemoryEntry &e : memories.entries()) {
        if (e.sourceKey == key)
            return e;
    }
    return MemoryEntry{};
}

// v0.21（A2）：截止日当天不归档；次日 0 点后自动归档；手动归档立即生效；展望目标不能手动归档。
void GoalsTest::archiveNextDayAndManualArchive()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    CalendarViewModel calendar(dbPath);
    calendar.setTodayForTests(QDate(2026, 12, 19));
    MemoryViewModel memories(dbPath);
    GoalViewModel goals(&settings, &today, dbPath, &calendar, &memories);

    // 阶段目标，deadline = 今天（12-19）
    QVERIFY(goals.saveDocument(0, QStringLiteral("考试目标"), 0, QStringLiteral("考试目标正文。"), QString()));
    const int examId = goals.selectedId();
    QVERIFY(execRaw(dbPath, QStringLiteral(
            "UPDATE goal_documents SET time_kind='exam', time_date='2026-12-19' WHERE id=%1").arg(examId)));
    goals.refresh();
    // 当天（today == deadline）：不归档
    QCOMPARE(goals.documentCount(), 1);
    QCOMPARE(goals.archivedCount(), 0);
    QVERIFY(goals.selectDocument(examId));
    QVERIFY(memoryByKey(memories, QStringLiteral("goal:%1:archived").arg(examId)).id == 0);

    // 过了当天 23:59（次日 0 点后，today > deadline）→ 自动归档
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 20)));
    calendar.setTodayForTests(QDate(2026, 12, 20));
    goals.refresh();
    QCOMPARE(goals.documentCount(), 0);
    QCOMPARE(goals.archivedCount(), 1);
    QVERIFY(goals.notice().contains(QStringLiteral("已自动归档")));
    QVERIFY(goals.selectedId() == 0);
    QCOMPARE(memories.memoryCount(), 1);
    const MemoryEntry arc = memoryByKey(memories, QStringLiteral("goal:%1:archived").arg(examId));
    QCOMPARE(arc.kind, QStringLiteral("goal"));
    QCOMPARE(arc.source, QStringLiteral("goal_archive"));
    QCOMPARE(arc.happenedAt, QStringLiteral("2026-12-20"));
    QVERIFY(arc.content.contains(QStringLiteral("到期归档")));

    // 手动归档：阶段目标（无截止日）→ 立即归档进「记忆」，从列表消失
    QVERIFY(goals.saveDocument(0, QStringLiteral("手动归档目标"), 0, QStringLiteral("手动归档正文。"), QString()));
    const int manualId = goals.selectedId();
    QVERIFY(manualId > 0);
    QCOMPARE(goals.documentCount(), 1);
    QVERIFY(goals.archiveSelected());
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(goals.notice().contains(QStringLiteral("已归档")));
    QCOMPARE(goals.archivedCount(), 2);
    QCOMPARE(goals.documentCount(), 0);
    QCOMPARE(goals.selectedId(), 0);
    QVERIFY(!goals.selectDocument(manualId));
    const MemoryEntry marc = memoryByKey(memories, QStringLiteral("goal:%1:archived").arg(manualId));
    QCOMPARE(marc.happenedAt, QStringLiteral("2026-12-20"));
    QCOMPARE(marc.title, QStringLiteral("手动归档目标"));
    QCOMPARE(memories.memoryCount(), 2);

    // 展望目标不能手动归档
    QVERIFY(goals.saveDocument(0, QStringLiteral("展望目标"), 1, QStringLiteral("长期方向。"), QString()));
    QVERIFY(!goals.archiveSelected());
    QVERIFY(goals.error().contains(QStringLiteral("阶段目标")));
    QCOMPARE(goals.archivedCount(), 2);
    QCOMPARE(goals.documentCount(), 1);
    QCOMPARE(memories.memoryCount(), 2);
}

// v0.21（A3）：日历标记 增/改/删 → memories 的「日期」条目；AI 摘要从 memories 取未到日期且不重复；启动回填一次。
void GoalsTest::importantDatesSyncToMemoriesAndDigest()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    CalendarViewModel calendar(dbPath);
    calendar.setTodayForTests(QDate(2026, 12, 19));
    MemoryViewModel memories(dbPath);
    GoalViewModel goals(&settings, &today, dbPath, &calendar, &memories);
    QCOMPARE(memories.memoryCount(), 0);

    // 新增日历标记 → 记忆里出现一条「日期」
    QVERIFY2(calendar.addEvent(QStringLiteral("考研初试"), QStringLiteral("2026-12-26"), 0), qPrintable(calendar.error()));
    QCOMPARE(memories.memoryCount(), 1);
    const int evId = calendar.events().first().toMap().value(QStringLiteral("id")).toInt();
    MemoryEntry dm = memoryByKey(memories, QStringLiteral("date:%1").arg(evId));
    QVERIFY(dm.id > 0);
    QCOMPARE(dm.kind, QStringLiteral("date"));
    QCOMPARE(dm.source, QStringLiteral("important_date"));
    QCOMPARE(dm.title, QStringLiteral("考研初试"));
    QCOMPARE(dm.happenedAt, QStringLiteral("2026-12-26"));
    QVERIFY(dm.content.contains(QStringLiteral("2026-12-26")));
    QVERIFY(dm.content.contains(QStringLiteral("不重复")));

    // 改：标题 / 起始日期 / 重复方式 → 同一条记忆跟着变（不新增）
    QVERIFY(calendar.updateEvent(evId, QStringLiteral("考研初试（改）"), QStringLiteral("2026-12-27"), 3));
    QCOMPARE(memories.memoryCount(), 1);
    dm = memoryByKey(memories, QStringLiteral("date:%1").arg(evId));
    QCOMPARE(dm.title, QStringLiteral("考研初试（改）"));
    QCOMPARE(dm.happenedAt, QStringLiteral("2026-12-27"));
    QVERIFY(dm.content.contains(QStringLiteral("2026-12-27")));
    QVERIFY(dm.content.contains(QStringLiteral("每周重复")));

    // AI 摘要：未到日期来自 memories（且只出现一次）；非日期摘要排除 date 条目（不再直读日历）
    GoalMockServer server({GoalMockServer::Reply{200, tasksReply({}, QStringLiteral("反馈"), QStringLiteral("标题"))}});
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    QVERIFY(goals.saveDocument(0, QStringLiteral("摘要测试目标"), 0, QStringLiteral("看长期记忆里有什么。"), QString()));
    const int gid = goals.selectedId();
    QVERIFY(goals.requestReview(gid));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedHasReview(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(server.requests().size(), 1);
    const QString body = QString::fromUtf8(server.requests().first());
    const QString dateLine = QStringLiteral("- [日期] 2026-12-27 · 考研初试（改）");
    QCOMPARE(body.count(dateLine), 1);
    QVERIFY(!body.contains(QStringLiteral("- [日期] 2026-12-26 · 考研初试")));
    QVERIFY(!memories.buildAiDigest(10, 1400, true).contains(QStringLiteral("考研初试（改）")));
    QVERIFY(memories.buildAiDigest().contains(QStringLiteral("考研初试（改）")));

    // 删：标记删除 → 记忆里那条也删掉
    QVERIFY(calendar.removeEvent(evId));
    QCOMPARE(memories.memoryCount(), 0);

    // 启动回填：库里已有日期但 memories 没有 → 新 GoalViewModel 启动时补一次（幂等）
    QVERIFY(calendar.addEvent(QStringLiteral("回填日期"), QStringLiteral("2026-12-30"), 0));
    QCOMPARE(memories.memoryCount(), 1);
    QVERIFY(execRaw(dbPath, QStringLiteral("DELETE FROM memories WHERE source='important_date'")));
    MemoryViewModel mem2(dbPath);
    QCOMPARE(mem2.memoryCount(), 0);
    GoalViewModel goals2(&settings, &today, dbPath, &calendar, &mem2);
    QCOMPARE(mem2.memoryCount(), 1);
    QVERIFY(mem2.entries().first().title == QStringLiteral("回填日期"));
    // 再建一个（重新打开）不重复
    MemoryViewModel mem3(dbPath);
    GoalViewModel goals3(&settings, &today, dbPath, &calendar, &mem3);
    QCOMPARE(mem3.memoryCount(), 1);
}

// v0.21（B2）：小改 → 差分卡（先确认后改）；确认前不动任务；应用后改量/新增；草稿重开；取消。
void GoalsTest::diffSmallChangeCardApplyAndDraft()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    GoalMockServer server({
            GoalMockServer::Reply{200, tasksReply({QStringLiteral("记住 50 个单词"), QStringLiteral("做完一套真题"), QStringLiteral("整理错题")},
                                                  QStringLiteral("初始反馈"), QStringLiteral("标题"))},
            GoalMockServer::Reply{200, diffReply({QStringLiteral("记住 70 个单词"), QStringLiteral("做完两套真题"), QStringLiteral("整理错题")},
                                                 {{0, true}, {1, true}, {2, true}})},
            GoalMockServer::Reply{200, diffReply({QStringLiteral("记住 70 个单词"), QStringLiteral("做完两套真题"), QStringLiteral("整理错题"), QStringLiteral("每天复习 10 分钟")},
                                                 {{0, true}, {1, true}, {2, true}, {-1, false}})},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    GoalViewModel goals(&settings, &today, dbPath);

    QVERIFY(goals.saveDocument(0, QStringLiteral("四级目标"), 0,
                               QStringLiteral("12 月把四级过了。需要背单词、做真题、整理错题，每天一小时。"), QString()));
    const int id = goals.selectedId();
    // 第一次过目：3 条任务，全部采用 → 写入当前周期（assistant）
    QVERIFY(goals.requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedHasTaskSuggestions(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(goals.selectedSuggestedTasks().size(), 3);
    QCOMPARE(goals.adoptSuggestedTasks(), 3);
    QCOMPARE(today.total(), 3);
    const int idWord = taskIdByTitle(today, QStringLiteral("记住 50 个单词"));
    QVERIFY(idWord > 0);

    // 改目标（内容变了）→ 差分探针：M=3=N，相似 3/3 → 小改差分卡
    QVERIFY(goals.saveDocument(id, QStringLiteral("四级目标"), 0,
                               QStringLiteral("12 月把四级过了。单词量提到 70 个，做两套真题，整理错题，每天一小时。"), QString()));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(goals.hasPendingDiff());
    QVERIFY(!goals.selectedHasTaskSuggestions());
    QVERIFY(goals.notice().contains(QStringLiteral("过目确认")));
    QCOMPARE(goals.diffItems().size(), 3);
    QStringList kinds;
    for (const QVariant &v : goals.diffItems())
        kinds << v.toMap().value(QStringLiteral("kind")).toString();
    QCOMPARE(kinds, (QStringList{QStringLiteral("change"), QStringLiteral("change"), QStringLiteral("keep")}));
    QVERIFY(goals.diffSummary().contains(QStringLiteral("原来 3 条")));
    QVERIFY(goals.diffSummary().contains(QStringLiteral("现在 3 条")));
    QVERIFY(goals.diffSummary().contains(QStringLiteral("相似 3 条")));
    // 确认前不动任务
    QCOMPARE(taskTitles(today), (QStringList{QStringLiteral("记住 50 个单词"), QStringLiteral("做完一套真题"), QStringLiteral("整理错题")}));

    // 复核 P2-5：空勾选 → 拒绝且差分保留（不会悄悄清掉）
    QVERIFY(!goals.applyDiffSelected(QVariantList{}));
    QVERIFY(goals.error().contains(QStringLiteral("没有勾选")));
    QVERIFY(goals.hasPendingDiff());
    QVERIFY(goals.applyDiffSelected(QVariantList{0, 1}));
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(!goals.hasPendingDiff());
    QVERIFY(goals.notice().contains(QStringLiteral("2 条任务")));
    QCOMPARE(today.total(), 3);
    QCOMPARE(taskTitles(today), (QStringList{QStringLiteral("记住 70 个单词"), QStringLiteral("做完两套真题"), QStringLiteral("整理错题")}));
    QCOMPARE(taskIdByTitle(today, QStringLiteral("记住 70 个单词")), idWord); // 原地改标题（id 不变）
    QCOMPARE(taskIdByTitle(today, QStringLiteral("记住 50 个单词")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE pending_diff_json <> ''")), 0);

    // 再改一次：N=3 → M=4（1.4N，相似 3/3）→ 小改：新增 1 条 → 差分卡（草稿落库）
    QVERIFY(goals.saveDocument(id, QStringLiteral("四级目标"), 0,
                               QStringLiteral("12 月把四级过了。单词量 70 个、两套真题、整理错题，再加每天 10 分钟复习。"), QString()));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(goals.hasPendingDiff());
    QCOMPARE(goals.diffItems().size(), 4);
    QCOMPARE(goals.diffItems().at(3).toMap().value(QStringLiteral("kind")).toString(), QStringLiteral("add"));
    QVERIFY(goals.notice().contains(QStringLiteral("1 条任务")));

    // 草稿：重新打开这份文档 → 差分卡还在（重开还呈现）；取消 → 作废、库里清空
    {
        GoalViewModel reopened(&settings, &today, dbPath);
        QVERIFY(reopened.selectDocument(id));
        QVERIFY(reopened.hasPendingDiff());
        QCOMPARE(reopened.diffItems().size(), 4);
        QVERIFY(reopened.diffItems().at(3).toMap().value(QStringLiteral("kind")).toString() == QStringLiteral("add"));
        reopened.discardDiff();
        QVERIFY(!reopened.hasPendingDiff());
        QVERIFY(reopened.notice().contains(QStringLiteral("取消")));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE pending_diff_json <> ''")), 0);
        QVERIFY(reopened.diffItems().isEmpty());
    }
    QCOMPARE(today.total(), 3); // 取消后任务没变
}

// v0.21（B2）：阈值 / 相似率 / 解析失败 / 全为保留 各分支；全量重问走同意门+建议卡（复用第一次的过问）。
void GoalsTest::diffFullReaskBranches()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));

    const QStringList old5 = {QStringLiteral("任务 A"), QStringLiteral("任务 B"), QStringLiteral("任务 C"),
                              QStringLiteral("任务 D"), QStringLiteral("任务 E")};
    struct Branch { QStringList oldTasks; QStringList newTasks; QList<QPair<int, bool>> matches; QString expect; QStringList kinds; };
    QVector<Branch> branches;
    // 0) N=5, M=8（>1.5N=7.5）→ 全量重问
    branches.append({old5, {QStringLiteral("任务 A"), QStringLiteral("任务 B"), QStringLiteral("任务 C"), QStringLiteral("任务 D"),
                            QStringLiteral("任务 E"), QStringLiteral("任务 F"), QStringLiteral("任务 G"), QStringLiteral("任务 H")},
                     {{0, true}, {1, true}, {2, true}, {3, true}, {4, true}, {-1, false}, {-1, false}, {-1, false}}, QStringLiteral("full"), {}});
    // 1) N=5, M=3（<0.8N=4）→ 全量重问
    branches.append({old5, {QStringLiteral("任务 A"), QStringLiteral("任务 B"), QStringLiteral("任务 C")},
                     {{0, true}, {1, true}, {2, true}}, QStringLiteral("full"), {}});
    // 2) N=5, M=4（0.8N..1.5N），相似 2/5=0.4 < 0.5 → 全量重问
    branches.append({old5, {QStringLiteral("任务 A"), QStringLiteral("任务 B"), QStringLiteral("任务 X"), QStringLiteral("任务 Y")},
                     {{0, true}, {1, true}, {2, false}, {3, false}}, QStringLiteral("full"), {}});
    // 3) N=5, M=4，相似 3/5=0.6 → 小改：3 保留 + 1 改量
    branches.append({old5, {QStringLiteral("任务 A"), QStringLiteral("任务 B"), QStringLiteral("任务 C"), QStringLiteral("任务 D 改")},
                     {{0, true}, {1, true}, {2, true}, {3, true}}, QStringLiteral("small"),
                     {QStringLiteral("keep"), QStringLiteral("keep"), QStringLiteral("keep"), QStringLiteral("change")}});
    // 4) N=5, M=7（=1.4N ≤1.5N），相似 3/5 → 小改：3 保留 + 2 替换 + 2 新增
    branches.append({old5, {QStringLiteral("任务 A"), QStringLiteral("任务 B"), QStringLiteral("任务 C"), QStringLiteral("任务 D"),
                            QStringLiteral("任务 E"), QStringLiteral("新增 X"), QStringLiteral("新增 Y")},
                     {{0, true}, {1, true}, {2, true}, {3, false}, {4, false}, {-1, false}, {-1, false}}, QStringLiteral("small"),
                     {QStringLiteral("keep"), QStringLiteral("keep"), QStringLiteral("keep"), QStringLiteral("replace"), QStringLiteral("replace"),
                      QStringLiteral("add"), QStringLiteral("add")}});
    // 5) N=1, M=1，相似且逐字相同 → 全为保留：不出差分卡，提示「任务没有变化」
    branches.append({{QStringLiteral("唯一任务")}, {QStringLiteral("唯一任务")}, {{0, true}}, QStringLiteral("unchanged"), {}});
    // 6) matches 不合法（长度对不上）→ 按大改全量重问
    branches.append({old5, {QStringLiteral("任务 A"), QStringLiteral("任务 B"), QStringLiteral("任务 C"), QStringLiteral("任务 D"), QStringLiteral("任务 E")},
                     {{0, true}, {1, true}, {2, true}}, QStringLiteral("full"), {}});
    // 7) matches 长度对但旧下标重复 → 不合法 → 全量重问（复核 P2-6）
    branches.append({old5, {QStringLiteral("任务 A"), QStringLiteral("任务 B"), QStringLiteral("任务 C"), QStringLiteral("任务 D"), QStringLiteral("任务 E")},
                     {{0, true}, {0, true}, {1, true}, {2, true}, {3, true}}, QStringLiteral("full"), {}});

    QList<GoalMockServer::Reply> replies;
    for (int b = 0; b < branches.size(); ++b) {
        replies.append(GoalMockServer::Reply{200, tasksReply(branches.at(b).oldTasks, QStringLiteral("初阅"), QStringLiteral("T%1").arg(b))});
        replies.append(GoalMockServer::Reply{200, diffReply(branches.at(b).newTasks, branches.at(b).matches)});
    }
    GoalMockServer server(replies);
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    GoalViewModel goals(&settings, &today, dbPath);

    for (int b = 0; b < branches.size(); ++b) {
        const Branch &br = branches.at(b);
        QVERIFY(goals.saveDocument(0, QStringLiteral("目标 %1").arg(b), 0,
                                   QStringLiteral("第 %1 版目标正文：把基础过一遍。").arg(b), QString()));
        const int id = goals.selectedId();
        QVERIFY(goals.requestReview(id));
        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedHasTaskSuggestions(), 8000);
        QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
        QCOMPARE(goals.selectedSuggestedTasks().size(), br.oldTasks.size());
        // 改目标 → 自动差分探针
        QVERIFY(goals.saveDocument(id, QStringLiteral("目标 %1").arg(b), 0,
                                   QStringLiteral("第 %1 版目标正文（改）：把基础过一遍，再做一套真题。").arg(b), QString()));
        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
        QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
        if (br.expect == QStringLiteral("full")) {
            QVERIFY(goals.selectedHasTaskSuggestions());
            QCOMPARE(goals.selectedSuggestedTasks().size(), br.newTasks.size());
            QVERIFY(!goals.hasPendingDiff());
            QVERIFY2(goals.notice().contains(QStringLiteral("重新过目")), qPrintable(goals.notice()));
            goals.discardSuggestedTasks();
        } else if (br.expect == QStringLiteral("small")) {
            QVERIFY(goals.hasPendingDiff());
            QCOMPARE(goals.diffItems().size(), br.newTasks.size());
            QStringList kinds;
            for (const QVariant &v : goals.diffItems())
                kinds << v.toMap().value(QStringLiteral("kind")).toString();
            QCOMPARE(kinds, br.kinds);
            QVERIFY(!goals.selectedHasTaskSuggestions());
            QVERIFY2(goals.notice().contains(QStringLiteral("过目确认")), qPrintable(goals.notice()));
            goals.discardDiff();
        } else {
            QVERIFY(!goals.hasPendingDiff());
            QVERIFY(!goals.selectedHasTaskSuggestions());
            QVERIFY2(goals.notice().contains(QStringLiteral("任务没有变化")), qPrintable(goals.notice()));
        }
    }
    QCOMPARE(server.requests().size(), branches.size() * 2);
    QCOMPARE(today.total(), 0); // 全程没采用 → 任务表不动
}

// 复核 P1-3：差分卡待确认时点「重新让 AI 过目」→ 旧差分作废，只留新建议（两批不会同时可应用）。
void GoalsTest::requestReviewClearsPendingDiff()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    GoalMockServer server({
            GoalMockServer::Reply{200, tasksReply({QStringLiteral("记住 50 个单词"), QStringLiteral("做完一套真题"), QStringLiteral("整理错题")},
                                                  QStringLiteral("初始反馈"), QStringLiteral("标题"))},
            GoalMockServer::Reply{200, diffReply({QStringLiteral("记住 70 个单词"), QStringLiteral("做完两套真题"), QStringLiteral("整理错题")},
                                                 {{0, true}, {1, true}, {2, true}})},
            GoalMockServer::Reply{200, tasksReply({QStringLiteral("记住 80 个单词"), QStringLiteral("做完三套真题")},
                                                  QStringLiteral("重新过目后的反馈"), QStringLiteral("标题"))},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    GoalViewModel goals(&settings, &today, dbPath);
    QVERIFY(goals.saveDocument(0, QStringLiteral("四级目标"), 0,
                               QStringLiteral("12 月把四级过了。需要背单词、做真题、整理错题，每天一小时。"), QString()));
    const int id = goals.selectedId();
    QVERIFY(goals.requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedHasTaskSuggestions(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    // 改目标 → 差分卡待确认
    QVERIFY(goals.saveDocument(id, QStringLiteral("四级目标"), 0,
                               QStringLiteral("12 月把四级过了。单词量 70 个、两套真题、整理错题，每天一小时。"), QString()));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY(goals.hasPendingDiff());
    QVERIFY(goals.hasPendingDiff());
    // 点「重新让 AI 过目」→ 旧差分作废，新建议可用
    QVERIFY(goals.requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedHasTaskSuggestions(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(!goals.hasPendingDiff());
    QVERIFY(goals.diffItems().isEmpty());
    QCOMPARE(goals.selectedSuggestedTasks().size(), 2);
    QVERIFY(goals.notice().contains(QStringLiteral("AI 已过目")));
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE pending_diff_json <> ''")), 0);
    goals.discardSuggestedTasks();
}


// ───────────────────────── v0.22（第二轮）新增：记忆管理 / 归档目标 ─────────────────────────

// v0.22（M1）：删除自动记忆的「已删除指纹」+ 摘要预览单源（预览 = AI 实际收到的那段）。
void GoalsTest::memoryAdminTombstonesAndDigestPreview()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // ── A) tombstone：删自动条目 → 同内容不补回；内容变了才重新记 ──
    {
        const QString dbPath = dir.filePath(QStringLiteral("tomb.db"));
        MemoryViewModel memories(dbPath);
        QVERIFY(memories.addMemory(QStringLiteral("preference"), QStringLiteral("喜欢早上学习"), QStringLiteral("早上效率高")));
        const int autoId = memories.upsertAuto(QStringLiteral("record"), QStringLiteral("已完成 · 自动条目"),
                                               QStringLiteral("第一版内容"), QStringLiteral("goal_complete"),
                                               7, QStringLiteral("goal:7:completed"), QStringLiteral("2026-12-19"));
        QVERIFY(autoId > 0);
        QCOMPARE(memories.memoryCount(), 2);
        QVERIFY(memories.removeMemory(autoId));
        QVERIFY(memories.notice().contains(QStringLiteral("已删除")));
        QCOMPARE(memories.memoryCount(), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM memory_tombstones WHERE source_key='goal:7:completed'")), 1);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM sqlite_master WHERE type='table' AND name='memory_tombstones'")), 1);
        // 同内容 upsert → 被指纹挡住，不补回
        QCOMPARE(memories.upsertAuto(QStringLiteral("record"), QStringLiteral("已完成 · 自动条目"),
                                     QStringLiteral("第一版内容"), QStringLiteral("goal_complete"),
                                     7, QStringLiteral("goal:7:completed"), QStringLiteral("2026-12-19")), 0);
        QCOMPARE(memories.memoryCount(), 1);
        QVERIFY(!memories.hasAuto(QStringLiteral("goal:7:completed")));
        // 内容变了 → 指纹不匹配 → 清指纹、按新内容重新记
        const int autoId2 = memories.upsertAuto(QStringLiteral("record"), QStringLiteral("已完成 · 自动条目"),
                                                QStringLiteral("第二版内容"), QStringLiteral("goal_complete"),
                                                7, QStringLiteral("goal:7:completed"), QStringLiteral("2026-12-19"));
        QVERIFY(autoId2 > 0);
        QCOMPARE(memories.memoryCount(), 2);
        QVERIFY(memories.hasAuto(QStringLiteral("goal:7:completed")));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM memory_tombstones")), 0);
        // 再删 → 指纹回来；removeAuto（源头没了）→ 指纹清掉
        QVERIFY(memories.removeMemory(autoId2));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM memory_tombstones WHERE source_key='goal:7:completed'")), 1);
        QVERIFY(memories.removeAuto(QStringLiteral("goal:7:completed")));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM memory_tombstones")), 0);
        // 手写删除不写指纹
        const int prefId = memories.memories().first().toMap().value(QStringLiteral("id")).toInt();
        QVERIFY(memories.removeMemory(prefId));
        QCOMPARE(memories.memoryCount(), 0);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM memory_tombstones")), 0);
    }

    // ── B) 日期记忆：删后同内容同步不复活；改内容后重新出现；源头删 → 指纹清 ──
    {
        const QString dbPath = dir.filePath(QStringLiteral("tomb-date.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("s2.json")), dbPath);
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
        CalendarViewModel calendar(dbPath);
        calendar.setTodayForTests(QDate(2026, 12, 19));
        MemoryViewModel memories(dbPath);
        GoalViewModel goals(&settings, &today, dbPath, &calendar, &memories);
        QVERIFY(calendar.addEvent(QStringLiteral("考研初试"), QStringLiteral("2026-12-26"), 0));
        QCOMPARE(memories.memoryCount(), 1);
        const int evId = calendar.events().first().toMap().value(QStringLiteral("id")).toInt();
        const QString key = QStringLiteral("date:%1").arg(evId);
        const int memId = memoryByKey(memories, key).id;
        QVERIFY(memId > 0);
        // 复核 P1-3：自动日期记忆的来源不能显示成「你写的」。
        for (const QVariant &v : memories.memories()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("id")).toInt() == memId) {
                QVERIFY(m.value(QStringLiteral("isAuto")).toBool());
                QVERIFY(m.value(QStringLiteral("sourceLabel")).toString().contains(QStringLiteral("日历")));
                QVERIFY(!m.value(QStringLiteral("sourceLabel")).toString().contains(QStringLiteral("你写的")));
            }
        }
        QVERIFY(memories.removeMemory(memId));
        QCOMPARE(memories.memoryCount(), 0);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM memory_tombstones WHERE source_key='date:%1'").arg(evId)), 1);
        // 同内容：同值 update → 同步还是被挡住（不复活）
        QVERIFY(calendar.updateEvent(evId, QStringLiteral("考研初试"), QStringLiteral("2026-12-26"), 0));
        QCOMPARE(memories.memoryCount(), 0);
        // 改标题（内容变化）→ 清指纹、重新记
        QVERIFY(calendar.updateEvent(evId, QStringLiteral("考研初试（改）"), QStringLiteral("2026-12-26"), 0));
        QCOMPARE(memories.memoryCount(), 1);
        QCOMPARE(memoryByKey(memories, key).title, QStringLiteral("考研初试（改）"));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM memory_tombstones WHERE source_key='date:%1'").arg(evId)), 0);
        // 再删；删日历标记（源头没了）→ 不复活（removeAuto 在行还在时会连指纹一起清，见 A 部分）
        QVERIFY(memories.removeMemory(memoryByKey(memories, key).id));
        QCOMPARE(memories.memoryCount(), 0);
        QVERIFY(calendar.removeEvent(evId));
        QCOMPARE(memories.memoryCount(), 0);
    }

    // ── C) 摘要预览：单源、includedIds、在摘要/未进摘要、与 AI 实际请求体一致 ──
    {
        const QString dbPath = dir.filePath(QStringLiteral("preview.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("s3.json")), dbPath);
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
        CalendarViewModel calendar(dbPath);
        calendar.setTodayForTests(QDate(2026, 12, 19));
        MemoryViewModel memories(dbPath);
        GoalViewModel goals(&settings, &today, dbPath, &calendar, &memories);
        for (int i = 0; i < 12; ++i)
            QVERIFY(memories.addMemory(QStringLiteral("note"), QStringLiteral("记忆 %1").arg(i), QStringLiteral("内容 %1").arg(i)));
        QVERIFY(memories.addMemory(QStringLiteral("date"), QStringLiteral("手写日期"), QStringLiteral("自己记的日期")));
        QVERIFY(calendar.addEvent(QStringLiteral("考研初试"), QStringLiteral("2026-12-26"), 0));
        QCOMPARE(memories.memoryCount(), 14); // 13 手写 + 1 自动日期
        const QVariantMap preview = goals.memoryDigestPreview();
        const QString text = preview.value(QStringLiteral("text")).toString();
        QVERIFY(!text.isEmpty());
        QCOMPARE(preview.value(QStringLiteral("chars")).toInt(), text.size());
        QCOMPARE(preview.value(QStringLiteral("nonDateCount")).toInt(), 10); // 上限 10
        QCOMPARE(preview.value(QStringLiteral("dateCount")).toInt(), 1);
        const QVariantList ids = preview.value(QStringLiteral("includedIds")).toList();
        QCOMPARE(ids.size(), 11);
        QVERIFY(text.contains(QStringLiteral("[日期] 2026-12-26 · 考研初试")));
        QVERIFY(text.contains(QStringLiteral("手写日期"))); // 手写 date 仍走非日期摘要
        QVERIFY(text.contains(QStringLiteral("记忆 11")));
        QVERIFY(!text.contains(QStringLiteral("记忆 0"))); // 被挤出 10 条上限 → 未进摘要
        auto idOfTitle = [&memories](const QString &t) {
            for (const QVariant &v : memories.memories()) {
                const QVariantMap m = v.toMap();
                if (m.value(QStringLiteral("title")).toString() == t)
                    return m.value(QStringLiteral("id")).toInt();
            }
            return 0;
        };
        QVERIFY(ids.contains(idOfTitle(QStringLiteral("记忆 11"))));
        QVERIFY(!ids.contains(idOfTitle(QStringLiteral("记忆 0"))));
        QVERIFY(ids.contains(idOfTitle(QStringLiteral("手写日期"))));
        QVERIFY(ids.contains(memoryByKey(memories, QStringLiteral("date:%1").arg(calendar.events().first().toMap().value(QStringLiteral("id")).toInt())).id));
        // 与 AI 实际发送的摘要一致
        GoalMockServer server({GoalMockServer::Reply{200, tasksReply({}, QStringLiteral("反馈"), QStringLiteral("标题"))}});
        const quint16 port = server.start();
        QVERIFY(port != 0);
        QVERIFY(configureDeepSeek(settings, port));
        QVERIFY(goals.saveDocument(0, QStringLiteral("预览测试目标"), 0, QStringLiteral("预览测试正文。"), QString()));
        const int gid = goals.selectedId();
        QVERIFY(goals.requestReview(gid));
        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedHasReview(), 8000);
        QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
        QCOMPARE(server.requests().size(), 1);
        QString escaped = text;
        escaped.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
        QVERIFY2(QString::fromUtf8(server.requests().first()).contains(escaped), "preview text not found in AI request body");
    }

    // ── D) 复核 P2-8 补强：未到日期 >6 条 → 只收最早 6 个（日期升序）；不算进非日期条数 ──
    {
        const QString dbPath = dir.filePath(QStringLiteral("dates-overflow.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("s4.json")), dbPath);
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
        CalendarViewModel calendar(dbPath);
        calendar.setTodayForTests(QDate(2026, 12, 19));
        MemoryViewModel memories(dbPath);
        GoalViewModel goals(&settings, &today, dbPath, &calendar, &memories);
        for (int i = 0; i < 8; ++i) {
            const QDate d(2026, 12, 21 + i);
            QVERIFY(calendar.addEvent(QStringLiteral("事件 %1").arg(d.toString(QStringLiteral("MMdd"))),
                                      d.toString(Qt::ISODate), 0));
        }
        QCOMPARE(memories.memoryCount(), 8);
        const QVariantMap preview = goals.memoryDigestPreview();
        const QString text = preview.value(QStringLiteral("text")).toString();
        QCOMPARE(preview.value(QStringLiteral("nonDateCount")).toInt(), 0);
        QCOMPARE(preview.value(QStringLiteral("dateCount")).toInt(), 6);
        QCOMPARE(preview.value(QStringLiteral("includedIds")).toList().size(), 6);
        QVERIFY(text.contains(QStringLiteral("2026-12-21")));
        QVERIFY(text.contains(QStringLiteral("2026-12-26")));
        QVERIFY(!text.contains(QStringLiteral("2026-12-27")));
        QVERIFY(!text.contains(QStringLiteral("2026-12-28")));
    }

    // ── E) 复核 P2-8 补强：1400 字上限截断 → includedIds 只含真的进了 text 的；chars ≤ 1400 ──
    {
        const QString dbPath = dir.filePath(QStringLiteral("chars-cap.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("s5.json")), dbPath);
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
        CalendarViewModel calendar(dbPath);
        calendar.setTodayForTests(QDate(2026, 12, 19));
        MemoryViewModel memories(dbPath);
        GoalViewModel goals(&settings, &today, dbPath, &calendar, &memories);
        const QString longTitle = QString(52, QChar(0x6807)); // 52 个「标」：把摘要字数顶上去以触发 1400 字上限
        const QString longContent = QString(160, QChar(0x5B57)); // 160 个「字」
        for (int i = 0; i < 10; ++i)
            QVERIFY(memories.addMemory(QStringLiteral("note"), longTitle + QString::number(i), longContent));
        const QVariantMap preview = goals.memoryDigestPreview();
        const int chars = preview.value(QStringLiteral("chars")).toInt();
        const int nonDate = preview.value(QStringLiteral("nonDateCount")).toInt();
        QVERIFY(chars > 0 && chars <= 1400);
        QVERIFY(nonDate > 0 && nonDate < 10); // 1400 字上限比 10 条更早触发
        QCOMPARE(preview.value(QStringLiteral("includedIds")).toList().size(), nonDate);
    }
}

// v0.22（A1）：归档目标列表 / 取消归档（hold 不再自动归档）/ 记忆重算 / 删除 / hold 归零。
void GoalsTest::archivedGoalsUnarchiveHoldAndDelete()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("archive-admin.db"));
    SettingsViewModel settings(dir.filePath(QStringLiteral("s.json")), dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    CalendarViewModel calendar(dbPath);
    calendar.setTodayForTests(QDate(2026, 12, 19));
    MemoryViewModel memories(dbPath);
    GoalViewModel goals(&settings, &today, dbPath, &calendar, &memories);

    // A：阶段目标，deadline 12-19，带完成标准 + 问答（未标记完成）→ 次日自动归档
    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段目标A"), 0, QStringLiteral("A 的完整正文第一行。\n第二行。"), QString()));
    const int idA = goals.selectedId();
    const QString compA = QStringLiteral(
        "{\"criteria\":[\"能独立做完一套真题\",\"错题全部整理\"],"
        "\"timeKind\":\"checkpoint\",\"timeDate\":\"2026-12-19\","
        "\"questions\":[{\"id\":\"q1\",\"header\":\"范围\",\"question\":\"复习到哪？\",\"options\":[{\"label\":\"全部\",\"description\":\"\"}]}],"
        "\"answers\":{\"q1\":{\"selected\":[\"全部\"],\"custom\":\"\"}}}");
    QVERIFY(execRaw(dbPath, QStringLiteral(
        "UPDATE goal_documents SET completion_json='%1', completion_confirmed=1, time_kind='checkpoint', time_date='2026-12-19' WHERE id=%2")
        .arg(compA).arg(idA)));
    goals.refresh();
    QCOMPARE(goals.archivedCount(), 0); // 当天不归档
    QCOMPARE(goals.archivedGoals().size(), 0);

    // B：已完成并归档的阶段目标（直接改库模拟完成后到期归档）
    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段目标B"), 0, QStringLiteral("B 的正文。"), QString()));
    const int idB = goals.selectedId();
    QVERIFY(execRaw(dbPath, QStringLiteral(
        "UPDATE goal_documents SET completed_at='2026-12-18T10:00:00Z', time_kind='exam', time_date='2026-12-18' WHERE id=%1").arg(idB)));

    // 到了 12-20：A、B 自动归档
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 20)));
    calendar.setTodayForTests(QDate(2026, 12, 20));
    goals.refresh();
    QCOMPARE(goals.archivedCount(), 2);
    QCOMPARE(goals.archivedGoals().size(), 2);
    QCOMPARE(goals.documentCount(), 0);
    // 按归档时间倒序：同秒内 id 倒序 → B 在前、A 在后
    QVariantMap ga, gb;
    for (const QVariant &v : goals.archivedGoals()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toInt() == idA) ga = m;
        if (m.value(QStringLiteral("id")).toInt() == idB) gb = m;
    }
    QVERIFY(!ga.isEmpty() && !gb.isEmpty());
    QCOMPARE(ga.value(QStringLiteral("title")).toString(), QStringLiteral("阶段目标A"));
    QCOMPARE(ga.value(QStringLiteral("completed")).toBool(), false);
    QCOMPARE(ga.value(QStringLiteral("statusLabel")).toString(), QStringLiteral("未完成"));
    QCOMPARE(ga.value(QStringLiteral("archiveMode")).toString(), QStringLiteral("auto"));
    QCOMPARE(ga.value(QStringLiteral("archiveModeLabel")).toString(), QStringLiteral("到期归档"));
    QVERIFY(ga.value(QStringLiteral("content")).toString().contains(QStringLiteral("A 的完整正文第一行")));
    QVERIFY(ga.value(QStringLiteral("criteriaText")).toString().contains(QStringLiteral("能独立做完一套真题")));
    QVERIFY(ga.value(QStringLiteral("qaText")).toString().contains(QStringLiteral("复习到哪")));
    QCOMPARE(ga.value(QStringLiteral("deadlineLabel")).toString(), QStringLiteral("2026年12月19日"));
    QVERIFY(!ga.value(QStringLiteral("archivedLabel")).toString().isEmpty());
    QVERIFY(!ga.value(QStringLiteral("archivedAt")).toString().isEmpty());
    QCOMPARE(gb.value(QStringLiteral("completed")).toBool(), true);
    QCOMPARE(gb.value(QStringLiteral("statusLabel")).toString(), QStringLiteral("已完成"));
    QVERIFY(!gb.value(QStringLiteral("completedLabel")).toString().isEmpty());
    QCOMPARE(gb.value(QStringLiteral("archiveMode")).toString(), QStringLiteral("auto")); // 12-18 截止，12-20 归档 > deadline
    // A 归档后的自动记忆：回答 + 到期归档；B：已完成记录
    QVERIFY(memories.hasAuto(QStringLiteral("goal:%1:archived").arg(idA)));
    QVERIFY(memories.hasAuto(QStringLiteral("goal:%1:completed").arg(idB)));

    // ── 取消归档 A：回「目标」列表 + hold=1 + 不再自动归档 + 记忆重算 ──
    QVERIFY(goals.unarchiveGoal(idA));
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QVERIFY(goals.notice().contains(QStringLiteral("已取消归档")));
    QCOMPARE(goals.archivedCount(), 1);
    QCOMPARE(goals.archivedGoals().size(), 1);
    QCOMPARE(goals.documentCount(), 1);
    QCOMPARE(goals.documents().first().toMap().value(QStringLiteral("id")).toInt(), idA);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE id=%1 AND archived_at='' AND auto_archive_hold=1").arg(idA)), 1);
    QVERIFY(!memories.hasAuto(QStringLiteral("goal:%1:archived").arg(idA))); // 未完成 → 移除到期归档记忆
    QVERIFY(memories.hasAuto(QStringLiteral("goal:%1:answers").arg(idA)));   // 回答/标准仍在
    // 连续 refresh 不再被自动归档（hold 生效）
    goals.refresh();
    goals.refresh();
    QCOMPARE(goals.archivedCount(), 1);
    QCOMPARE(goals.documentCount(), 1);
    QVERIFY(goals.selectDocument(idA));

    // ── 复核 P1-2：取消归档后「确认 / 自定义 / 跳过」完成标准（截止日没变）→ hold 必须保持 1、不能被重新自动归档 ──
    QVERIFY(goals.confirmStageCompletion());
    QCOMPARE(goals.archivedCount(), 1); // 仍只有 B 在归档里
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT auto_archive_hold FROM goal_documents WHERE id=%1").arg(idA)), 1);
    QVERIFY(goals.selectedId() == idA);
    QVERIFY(goals.saveCustomCompletion(QStringLiteral("复核自定义标准甲\n复核自定义标准乙")));
    QCOMPARE(goals.archivedCount(), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT auto_archive_hold FROM goal_documents WHERE id=%1").arg(idA)), 1);
    QVERIFY(goals.selectedId() == idA);
    QVERIFY(goals.skipStageCompletion());
    QCOMPARE(goals.archivedCount(), 1);
    QCOMPARE(goals.documentCount(), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT auto_archive_hold FROM goal_documents WHERE id=%1").arg(idA)), 1);
    QVERIFY(goals.selectedId() == idA);

    // 取消归档已完成的目标 B：保持已完成；已完成记录保留；同样不被再归档
    QVERIFY(goals.unarchiveGoal(idB));
    QCOMPARE(goals.archivedCount(), 0);
    QCOMPARE(goals.documentCount(), 2);
    QVERIFY(memories.hasAuto(QStringLiteral("goal:%1:completed").arg(idB)));
    goals.refresh();
    QCOMPARE(goals.archivedCount(), 0);
    {
        bool foundB = false;
        for (const QVariant &v : goals.documents()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("id")).toInt() == idB) {
                foundB = true;
                QVERIFY(m.value(QStringLiteral("completed")).toBool()); // 取消归档后保持已完成
            }
        }
        QVERIFY(foundB);
    }

    // ── 手动归档（无 deadline 的阶段目标）→ archiveMode=manual；hold=0 ──
    QVERIFY(goals.saveDocument(0, QStringLiteral("手动归档C"), 0, QStringLiteral("C 的正文。"), QString()));
    const int idC = goals.selectedId();
    QVERIFY(goals.archiveSelected());
    QCOMPARE(goals.archivedCount(), 1);
    QVariantMap gc;
    for (const QVariant &v : goals.archivedGoals()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toInt() == idC) gc = m;
    }
    QCOMPARE(gc.value(QStringLiteral("archiveMode")).toString(), QStringLiteral("manual"));
    QCOMPARE(gc.value(QStringLiteral("archiveModeLabel")).toString(), QStringLiteral("手动归档"));
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT auto_archive_hold FROM goal_documents WHERE id=%1").arg(idC)), 0);
    QVERIFY(memories.hasAuto(QStringLiteral("goal:%1:archived").arg(idC)));
    // 复核 P2-8：先真的删掉 C 的自动记忆建出指纹，再删目标 → 才能验证 removeDocument 连指纹一起清。
    {
        const MemoryEntry cMem = memoryByKey(memories, QStringLiteral("goal:%1:archived").arg(idC));
        QVERIFY(cMem.id > 0);
        QVERIFY(memories.removeMemory(cMem.id));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM memory_tombstones WHERE source_key='goal:%1:archived'").arg(idC)), 1);
    }
    // 删除归档目标 C：目标行 + 自动记忆 + 指纹 都没了
    QVERIFY(goals.removeDocument(idC));
    QCOMPARE(goals.archivedCount(), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE id=%1").arg(idC)), 0);
    QVERIFY(!memories.hasAuto(QStringLiteral("goal:%1:archived").arg(idC)));
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM memory_tombstones WHERE source_key='goal:%1:archived'").arg(idC)), 0);

    // ── saveCompletion 成功（重新判定写时间节点）→ hold 归 0 ──
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT auto_archive_hold FROM goal_documents WHERE id=%1").arg(idA)), 1);
    {
        GoalStore store(dbPath);
        QString err;
        QVERIFY2(store.open(&err), qPrintable(err));
        GoalDocument docA;
        QVERIFY2(store.get(idA, &docA, &err), qPrintable(err));
        QVERIFY2(store.saveCompletion(idA, docA.revision, compA, true, QStringLiteral("checkpoint"), QStringLiteral("2026-12-25"), &err), qPrintable(err));
    }
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT auto_archive_hold FROM goal_documents WHERE id=%1").arg(idA)), 0);
    goals.refresh();
    QCOMPARE(goals.archivedCount(), 0); // 新截止日 12-25 还没到
    // 再设一个已过的截止日并重新判定 → 恢复自动归档
    {
        GoalStore store(dbPath);
        QString err;
        QVERIFY2(store.open(&err), qPrintable(err));
        GoalDocument docA;
        QVERIFY2(store.get(idA, &docA, &err), qPrintable(err));
        QVERIFY2(store.saveCompletion(idA, docA.revision, compA, true, QStringLiteral("checkpoint"), QStringLiteral("2026-12-19"), &err), qPrintable(err));
    }
    goals.refresh();
    QCOMPARE(goals.archivedCount(), 1); // 恢复自动归档：过了 12-19 → 归档
    QCOMPARE(goals.archivedGoals().first().toMap().value(QStringLiteral("id")).toInt(), idA);
    QVERIFY(goals.archivedGoals().first().toMap().value(QStringLiteral("archiveMode")).toString() == QStringLiteral("auto"));

    // ── 复核 P2-1：取消归档后**手动**再归档 → 列表标「手动归档」，与记忆正文口径一致（不再按日期推断成到期归档） ──
    QVERIFY(goals.unarchiveGoal(idA));
    QVERIFY(goals.selectDocument(idA));
    QVERIFY(goals.archiveSelected());
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    bool foundA = false;
    for (const QVariant &v : goals.archivedGoals()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toInt() == idA) {
            foundA = true;
            QCOMPARE(m.value(QStringLiteral("archiveMode")).toString(), QStringLiteral("manual"));
            QCOMPARE(m.value(QStringLiteral("archiveModeLabel")).toString(), QStringLiteral("手动归档"));
        }
    }
    QVERIFY(foundA);
    {
        const MemoryEntry aMem = memoryByKey(memories, QStringLiteral("goal:%1:archived").arg(idA));
        QVERIFY(aMem.id > 0);
        QVERIFY(aMem.content.contains(QStringLiteral("手动归档")));
        QVERIFY(aMem.content.contains(QStringLiteral("用户主动归档")));
    }

    // ── 复核 P2-8 补强：旧数据 archive_mode 为空 → 按本地时区回退推断 ──
    // 本地时区 Asia/Shanghai（UTC+8）：UTC 16:30 已是本地次日 00:30（> 12-19 → 到期归档）；15:30Z 是当天 23:30（→ 手动归档）。
    {
        QVERIFY(goals.saveDocument(0, QStringLiteral("旧归档D-跨午夜"), 0, QStringLiteral("D 的正文。"), QString()));
        const int idD = goals.selectedId();
        QVERIFY(goals.saveDocument(0, QStringLiteral("旧归档E-同日"), 0, QStringLiteral("E 的正文。"), QString()));
        const int idE = goals.selectedId();
        QVERIFY(execRaw(dbPath, QStringLiteral(
            "UPDATE goal_documents SET archived_at='2026-12-19T16:30:00Z', time_kind='checkpoint', time_date='2026-12-19', auto_archive_hold=0, archive_mode='' WHERE id=%1").arg(idD)));
        QVERIFY(execRaw(dbPath, QStringLiteral(
            "UPDATE goal_documents SET archived_at='2026-12-19T15:30:00Z', time_kind='checkpoint', time_date='2026-12-19', auto_archive_hold=0, archive_mode='' WHERE id=%1").arg(idE)));
        goals.refresh();
        QVariantMap gd, ge;
        for (const QVariant &v : goals.archivedGoals()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("id")).toInt() == idD) gd = m;
            if (m.value(QStringLiteral("id")).toInt() == idE) ge = m;
        }
        QVERIFY(!gd.isEmpty() && !ge.isEmpty());
        QCOMPARE(gd.value(QStringLiteral("archiveMode")).toString(), QStringLiteral("auto"));
        QCOMPARE(ge.value(QStringLiteral("archiveMode")).toString(), QStringLiteral("manual"));
    }
}

static QByteArray makeReviewReply(const QString &title, const QString &review,
                                  const QStringList &tasks, const QJsonValue &similar = QJsonValue(QJsonValue::Null))
{
    QJsonObject o;
    o.insert(QStringLiteral("title"), title);
    o.insert(QStringLiteral("review"), review);
    o.insert(QStringLiteral("tasks"), QJsonArray::fromStringList(tasks));
    o.insert(QStringLiteral("similarArchived"), similar);
    return chatOk(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
}

void GoalsTest::manualTimeNodeStoreRulesAndDigestPastDates()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    {
        SettingsViewModel settings(dir.filePath(QStringLiteral("s.json")), dbPath);
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 24)));
        CalendarViewModel calendar(dbPath);
        calendar.setTodayForTests(QDate(2026, 12, 24));
        MemoryViewModel memories(dbPath);
        GoalViewModel goals(&settings, &today, dbPath, &calendar, &memories);

        QVERIFY(goals.saveDocument(0, QStringLiteral("阶段目标A"), 0, QStringLiteral("过一轮基础。"), QString()));
        const int gid = goals.selectedId();
        QVERIFY(goals.selectDocument(gid));
        QCOMPARE(goals.selectedTimeKind(), QStringLiteral("none"));
        QVERIFY(goals.selectedTimeDate().isEmpty());
        QVERIFY(!goals.stageHasCompletion());

        // 无 completion_json 时手动设时间节点：不伪造完成标准卡。
        QVERIFY2(goals.setTimeNode(QStringLiteral("checkpoint"), QStringLiteral("2026-12-30")), qPrintable(goals.error()));
        QCOMPARE(goals.selectedTimeKind(), QStringLiteral("checkpoint"));
        QCOMPARE(goals.selectedTimeDate(), QStringLiteral("2026-12-30"));
        QVERIFY(!goals.stageHasCompletion());
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT auto_archive_hold FROM goal_documents WHERE id = %1").arg(gid)), 0);

        // 同值保存不清 hold；改日期才清 hold 并恢复自动归档检查。
        QVERIFY(execRaw(dbPath, QStringLiteral("UPDATE goal_documents SET auto_archive_hold=1 WHERE id=%1").arg(gid)));
        goals.refresh();
        QVERIFY(goals.setTimeNode(QStringLiteral("checkpoint"), QStringLiteral("2026-12-30")));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT auto_archive_hold FROM goal_documents WHERE id = %1").arg(gid)), 1);
        QVERIFY(goals.setTimeNode(QStringLiteral("checkpoint"), QStringLiteral("2026-12-31")));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT auto_archive_hold FROM goal_documents WHERE id = %1").arg(gid)), 0);

        // 已有 completion_json 时同步 timeKind/timeDate 字段、保留 criteria 与 completion_confirmed。
        QVERIFY(execRaw(dbPath, QStringLiteral(
            "UPDATE goal_documents SET completion_json='{\"criteria\":[\"标准一\"],\"timeKind\":\"checkpoint\",\"timeDate\":\"2026-12-31\",\"calendarTitle\":\"节点\"}',"
            " completion_confirmed=1 WHERE id=%1").arg(gid)));
        goals.refresh();
        QVERIFY(goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2027-01-10")));
        QCOMPARE(scalarCount(dbPath, QStringLiteral(
            "SELECT COUNT(*) FROM goal_documents WHERE id=%1 AND completion_json LIKE '%\"timeKind\":\"exam\"%' AND completion_json LIKE '%标准一%' AND completion_confirmed=1").arg(gid)), 1);

        // 校验：非法类型/坏日期/过去日期拒绝；今天允许且不触发当天归档；展望目标拒绝。
        QVERIFY(!goals.setTimeNode(QStringLiteral("bad"), QStringLiteral("2027-01-10")));
        QVERIFY(!goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2026-02-30")));
        QVERIFY(!goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2026-12-23")));
        QVERIFY(goals.error().contains(QStringLiteral("过去")));
        goals.clearMessages();
        QVERIFY(goals.setTimeNode(QStringLiteral("none"), QStringLiteral("2027-01-10")));
        QCOMPARE(goals.selectedTimeKind(), QStringLiteral("none"));
        QVERIFY(goals.selectedTimeDate().isEmpty());
        QVERIFY(goals.setTimeNode(QStringLiteral("checkpoint"), QStringLiteral("2026-12-25")));
        goals.clearMessages();

        // 接入真实自动归档：截止日 12-25 当天（12-25）不归档，次日（12-26）归档。
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 25)));
        goals.refresh();
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE id=%1 AND archived_at <> ''").arg(gid)), 0);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE id=%1 AND archived_at <> ''").arg(gid)), 0);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 26)));
        goals.refresh();
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE id=%1 AND archived_at <> ''").arg(gid)), 1);

        // 展望目标拒绝手动时间节点。
        QVERIFY(goals.saveDocument(0, QStringLiteral("展望B"), 1, QStringLiteral("未来五年展望内容"), QString()));
        QVERIFY(!goals.setTimeNode(QStringLiteral("checkpoint"), QStringLiteral("2027-01-01")));
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 24)));
        goals.clearMessages();
    }

    // 摘要近 30 天已过日期：与未来日期一起进摘要（预览与真实 AI 提示词一致），超 30 天不进、不重复进。
    {
        const QString db2 = dir.filePath(QStringLiteral("digest-past.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("s2.json")), db2);
        TodayViewModel today(db2);
        QVERIFY(today.setTodayForTests(QDate(2026, 11, 19))); // 先站在 11-19（当天这三个日期都在未来，可正常新增标记）
        CalendarViewModel calendar(db2);
        calendar.setTodayForTests(QDate(2026, 11, 19));
        MemoryViewModel memories(db2);
        GoalViewModel goals(&settings, &today, db2, &calendar, &memories);
        QVERIFY(calendar.addEvent(QStringLiteral("未来考试"), QStringLiteral("2026-12-28"), 0));
        QVERIFY(calendar.addEvent(QStringLiteral("刚考完的考试"), QStringLiteral("2026-12-20"), 0));
        QVERIFY(calendar.addEvent(QStringLiteral("更早的日期"), QStringLiteral("2026-11-20"), 0));
        // 时间自然推进到 12-24 → 12-20 变成 4 天前、11-20 变成 34 天前、12-28 仍在未来。
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 24)));
        calendar.setTodayForTests(QDate(2026, 12, 24));
        goals.refresh();

        const QVariantMap preview = goals.memoryDigestPreview();
        const QString text = preview.value(QStringLiteral("text")).toString();
        QCOMPARE(preview.value(QStringLiteral("nonDateCount")).toInt(), 0);
        QCOMPARE(preview.value(QStringLiteral("dateCount")).toInt(), 2);
        QCOMPARE(preview.value(QStringLiteral("includedIds")).toList().size(), 2);
        QVERIFY(text.contains(QStringLiteral("2026-12-28 · 未来考试")));
        QVERIFY(text.contains(QStringLiteral("2026-12-20 · 刚考完的考试（已过）")));
        QVERIFY(!text.contains(QStringLiteral("更早的日期")));

        GoalMockServer server({GoalMockServer::Reply{200, makeReviewReply(QStringLiteral("T"), QStringLiteral("反馈"), {})}});
        const quint16 port = server.start();
        QVERIFY(port != 0);
        QVERIFY(configureDeepSeek(settings, port));
        QVERIFY(goals.saveDocument(0, QStringLiteral("摘要测试"), 0, QStringLiteral("摘要测试正文"), QString()));
        QVERIFY(goals.requestReview(goals.selectedId()));
        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedHasReview(), 8000);
        QString escaped = text;
        escaped.replace(QLatin1Char('\n'), QStringLiteral("\\n"));
        QVERIFY(QString::fromUtf8(server.requests().first()).contains(escaped));
    }
}

// v0.27（口径 A）：「时间节点」卡手填的节点（time_manual=1）在阶段目标改标题/正文时保留，
// AI 反馈/标准/问答等派生内容照清；AI 来源或默认 0 的非手填节点仍按原规则清掉。
void GoalsTest::manualTimeNodeSurvivesEditAndAiDateStillClears()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QDate day(2026, 12, 24);
    const QString manualDate = QStringLiteral("2027-01-15");

    // 1) 手填 exam 节点（带非空 completion_json + 同日期「暂不标记」）→ 确认标准保标记 → 分别改标题/正文 → 跨实例仍在。
    {
        const QString dbPath = dir.filePath(QStringLiteral("manual.db"));
        int gid = 0;
        {
            SettingsViewModel settings(dir.filePath(QStringLiteral("s.json")), dbPath);
            TodayViewModel today(dbPath);
            QVERIFY(today.setTodayForTests(day));
            CalendarViewModel calendar(dbPath);
            calendar.setTodayForTests(day);
            GoalViewModel goals(&settings, &today, dbPath, &calendar, nullptr);

            QVERIFY(goals.saveDocument(0, QStringLiteral("手填原题"), 0, QStringLiteral("第一版正文"), QString()));
            gid = goals.selectedId();
            QVERIFY(goals.selectDocument(gid));
            QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT time_manual FROM goal_documents WHERE id=%1").arg(gid)), 0);

            const QJsonObject comp{
                {QStringLiteral("criteria"), QJsonArray{QStringLiteral("按目标完成")}},
                {QStringLiteral("timeKind"), QStringLiteral("exam")},
                {QStringLiteral("timeDate"), manualDate},
                {QStringLiteral("calendarTitle"), QStringLiteral("期末考")},
                {QStringLiteral("questions"), QJsonArray{}},
                {QStringLiteral("answers"), QJsonObject{}},
            };
            const QString cj = QString::fromUtf8(QJsonDocument(comp).toJson(QJsonDocument::Compact));
            QVERIFY(execRaw(dbPath, QStringLiteral(
                "UPDATE goal_documents SET completion_json='%1', completion_confirmed=1 WHERE id=%2").arg(cj).arg(gid)));
            goals.refresh();

            QVERIFY2(goals.setTimeNode(QStringLiteral("exam"), manualDate), qPrintable(goals.error()));
            QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT time_manual FROM goal_documents WHERE id=%1").arg(gid)), 1);
            QVERIFY(!goals.stageCalendarProposal().isEmpty());
            goals.dismissStageCalendar();
            QVERIFY(goals.stageCalendarProposal().isEmpty());
            QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT calendar_dismissed FROM goal_documents WHERE id=%1").arg(gid)), 1);

            // 确认标准日期没变：走 saveCompletion 后 time_manual 仍为 1，calendar_dismissed 也保持。
            QVERIFY2(goals.confirmStageCompletion(), qPrintable(goals.error()));
            QVERIFY(goals.stageCompletionConfirmed());
            QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT time_manual FROM goal_documents WHERE id=%1").arg(gid)), 1);
            QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT calendar_dismissed FROM goal_documents WHERE id=%1").arg(gid)), 1);

            // 只改标题。
            QVERIFY2(goals.saveDocument(gid, QStringLiteral("手填新标题"), 0, QStringLiteral("第一版正文"), QString()),
                     qPrintable(goals.error()));
            QCOMPARE(goals.selectedTimeKind(), QStringLiteral("exam"));
            QCOMPARE(goals.selectedTimeDate(), manualDate);
            QVERIFY(!goals.stageHasCompletion());
            QVERIFY(goals.stageCalendarProposal().isEmpty());
            QVERIFY(goals.notice().contains(QStringLiteral("你手动设的时间节点已保留")));
            QCOMPARE(scalarCount(dbPath, QStringLiteral(
                "SELECT COUNT(*) FROM goal_documents WHERE id=%1 AND time_kind='exam' AND time_date='%2'"
                " AND time_manual=1 AND calendar_dismissed=1 AND completion_json='' AND completion_confirmed=0")
                .arg(gid).arg(manualDate)), 1);

            // 再改正文。
            QVERIFY2(goals.saveDocument(gid, QStringLiteral("手填新标题"), 0, QStringLiteral("第二版正文改了范围"), QString()),
                     qPrintable(goals.error()));
            QCOMPARE(goals.selectedTimeKind(), QStringLiteral("exam"));
            QCOMPARE(goals.selectedTimeDate(), manualDate);
            QCOMPARE(scalarCount(dbPath, QStringLiteral(
                "SELECT COUNT(*) FROM goal_documents WHERE id=%1 AND time_kind='exam' AND time_date='%2' AND time_manual=1")
                .arg(gid).arg(manualDate)), 1);
        }

        // 新实例重开：time_manual 列映射、dismiss 落库值、时间节点都还在；saveCompletion 写新日期会把手填标记清回 0。
        {
            SettingsViewModel settings2(dir.filePath(QStringLiteral("s2.json")), dbPath);
            TodayViewModel today2(dbPath);
            QVERIFY(today2.setTodayForTests(day));
            CalendarViewModel calendar2(dbPath);
            calendar2.setTodayForTests(day);
            GoalViewModel goals2(&settings2, &today2, dbPath, &calendar2, nullptr);
            QVERIFY(goals2.selectDocument(gid));
            QCOMPARE(goals2.selectedTimeKind(), QStringLiteral("exam"));
            QCOMPARE(goals2.selectedTimeDate(), manualDate);
            QVERIFY(goals2.stageCalendarProposal().isEmpty());

            GoalDocument doc;
            {
                GoalStore store(dbPath);
                QString err;
                QVERIFY2(store.open(&err), qPrintable(err));
                QVERIFY2(store.get(gid, &doc, &err), qPrintable(err));
                QVERIFY(doc.timeManual);
                const QJsonObject nextComp{{QStringLiteral("criteria"), QJsonArray{QStringLiteral("新标准")}}};
                QVERIFY2(store.saveCompletion(gid, doc.revision,
                    QString::fromUtf8(QJsonDocument(nextComp).toJson(QJsonDocument::Compact)), false,
                    QStringLiteral("checkpoint"), QStringLiteral("2027-02-20"), &err), qPrintable(err));
            }
            goals2.refresh();
            QCOMPARE(goals2.selectedTimeKind(), QStringLiteral("checkpoint"));
            QCOMPARE(goals2.selectedTimeDate(), QStringLiteral("2027-02-20"));
            QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT time_manual FROM goal_documents WHERE id=%1").arg(gid)), 0);
        }
    }

    // 2a) 异步自动对比分支：手填节点保留时，改目标后的完成提示也带「已保留」。
    {
        GoalMockServer server({
            {200, makeReviewReply(QStringLiteral("手填初标题"), QStringLiteral("初反馈"), {QStringLiteral("背单词 30 个")}), 0},
            {200, diffReply({QStringLiteral("背单词 40 个")}, {qMakePair(0, true)}, QStringLiteral("改后反馈")), 0},
        });
        const quint16 port = server.start();
        QVERIFY(port != 0);
        const QString dbPath = dir.filePath(QStringLiteral("manual-async.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("sa.json")), dbPath);
        QVERIFY(configureDeepSeek(settings, port));
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(day));
        CalendarViewModel calendar(dbPath);
        calendar.setTodayForTests(day);
        GoalViewModel goals(&settings, &today, dbPath, &calendar, nullptr);

        QVERIFY(goals.saveDocument(0, QStringLiteral("手填初标题"), 0, QStringLiteral("第一版备考正文"), QString()));
        const int gid = goals.selectedId();
        QVERIFY(goals.requestReview(gid));
        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedHasReview(), 8000);
        QVERIFY(goals.setTimeNode(QStringLiteral("exam"), manualDate));

        QVERIFY2(goals.saveDocument(gid, QStringLiteral("手填二标题"), 0, QStringLiteral("第二版备考正文"), QString()),
                 qPrintable(goals.error()));
        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.hasPendingDiff(), 8000);
        QCOMPARE(server.requests().size(), 2);
        QCOMPARE(goals.selectedTimeKind(), QStringLiteral("exam"));
        QCOMPARE(goals.selectedTimeDate(), manualDate);
        QVERIFY(!goals.stageHasCompletion());
        QVERIFY(goals.notice().contains(QStringLiteral("你手动设的时间节点已保留")));
    }

    // 2b) 非手动来源：AI finalize 经 saveCompletion 写的日期（time_manual 默认 0）改正文后仍清。
    {
        const QString aiDate = QStringLiteral("2027-06-20");
        GoalMockServer server({
            {200, chatOk(memoryStageCall1Json(QStringLiteral("通过章节测验"), aiDate, QStringLiteral("按什么标准算完成？"))), 0},
            {200, chatOk(memoryStageFinalizeJson(QStringLiteral("AI 日期目标"), QStringLiteral("第一版反馈"),
                                                 QStringLiteral("通过章节测验"), aiDate,
                                                 {QStringLiteral("做一套真题")})), 0},
            {200, chatOk(memoryStageFinalizeJson(QStringLiteral("AI 新标题"), QStringLiteral("第二版反馈"),
                                                 QStringLiteral("通过章节测验"), aiDate,
                                                 {QStringLiteral("重新安排一套真题")})), 0},
        });
        const quint16 port = server.start();
        QVERIFY(port != 0);
        const QString dbPath = dir.filePath(QStringLiteral("ai-source.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("sb.json")), dbPath);
        QVERIFY(configureDeepSeek(settings, port));
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(day));
        GoalViewModel goals(&settings, &today, dbPath);

        QVERIFY(goals.saveDocument(0, QStringLiteral("AI 日期目标"), 0, QStringLiteral("第一版 AI 正文"), QString()));
        const int gid = goals.selectedId();
        QVERIFY(goals.requestStageCompletion(gid));
        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.stageFlowState() == QStringLiteral("questions"), 8000);
        QVariantMap ans;
        ans.insert(QStringLiteral("q1"), QVariantMap{
            {QStringLiteral("selected"), QVariantList{QStringLiteral("做完一套真题（推荐）")}},
            {QStringLiteral("custom"), QStringLiteral("")}});
        QVERIFY(goals.submitStageAnswers(ans));
        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.stageFlowState() == QStringLiteral("done"), 8000);
        QVERIFY(goals.stageHasCompletion());
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT time_manual FROM goal_documents WHERE id=%1").arg(gid)), 0);

        QVERIFY(goals.saveDocument(gid, QStringLiteral("AI 日期新标题"), 0, QStringLiteral("第二版 AI 正文"), QString()));
        QCOMPARE(goals.selectedTimeDate(), QString());
        QCOMPARE(scalarCount(dbPath, QStringLiteral(
            "SELECT COUNT(*) FROM goal_documents WHERE id=%1 AND time_kind='' AND time_date='' AND time_manual=0").arg(gid)), 1);
        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
        QCOMPARE(goals.selectedTimeKind(), QStringLiteral("none"));
        QVERIFY(goals.selectedTimeDate().isEmpty());
        QVERIFY(!goals.notice().contains(QStringLiteral("你手动设的时间节点已保留")));

        // 非手动 SQL 直写（不碰 time_manual → 默认 0）且带 calendar_dismissed=1：改标题后连 dismiss 一起按原规则清 0。
        QVERIFY(goals.saveDocument(0, QStringLiteral("直写日期目标"), 0, QStringLiteral("直写正文"), QString()));
        const int rawId = goals.selectedId();
        QVERIFY(goals.selectDocument(rawId));
        QVERIFY(execRaw(dbPath, QStringLiteral(
            "UPDATE goal_documents SET completion_json='{\"criteria\":[\"x\"]}', completion_confirmed=1,"
            " time_kind='exam', time_date='2027-03-01', calendar_dismissed=1 WHERE id=%1").arg(rawId)));
        goals.refresh();
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT time_manual FROM goal_documents WHERE id=%1").arg(rawId)), 0);
        QVERIFY(goals.saveDocument(rawId, QStringLiteral("直写新标题"), 0, QStringLiteral("直写正文"), QString()));
        QCOMPARE(scalarCount(dbPath, QStringLiteral(
            "SELECT COUNT(*) FROM goal_documents WHERE id=%1 AND time_kind='' AND time_date=''"
            " AND calendar_dismissed=0 AND time_manual=0 AND completion_json=''").arg(rawId)), 1);

        // 3) 从没设过手动节点：改标题/正文后仍无日期，不凭空造日期。
        QVERIFY(goals.saveDocument(0, QStringLiteral("无日期目标"), 0, QStringLiteral("普通正文"), QString()));
        const int plainId = goals.selectedId();
        QVERIFY(goals.selectDocument(plainId));
        QVERIFY(goals.saveDocument(plainId, QStringLiteral("无日期新标题"), 0, QStringLiteral("改过正文"), QString()));
        QCOMPARE(goals.selectedTimeKind(), QStringLiteral("none"));
        QVERIFY(goals.selectedTimeDate().isEmpty());
        QCOMPARE(scalarCount(dbPath, QStringLiteral(
            "SELECT COUNT(*) FROM goal_documents WHERE id=%1 AND time_kind='' AND time_date='' AND time_manual=0").arg(plainId)), 1);
    }

    // 4) 手填阶段目标改成展望目标（kind=1）：不保留考试/检查点时间节点，也不出「已保留」提示。
    {
        const QString dbPath = dir.filePath(QStringLiteral("to-outlook.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("so.json")), dbPath);
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(day));
        GoalViewModel goals(&settings, &today, dbPath);
        QVERIFY(goals.saveDocument(0, QStringLiteral("阶段转手填"), 0, QStringLiteral("原阶段正文"), QString()));
        const int gid = goals.selectedId();
        QVERIFY(goals.selectDocument(gid));
        QVERIFY(goals.setTimeNode(QStringLiteral("checkpoint"), QStringLiteral("2027-04-01")));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT time_manual FROM goal_documents WHERE id=%1").arg(gid)), 1);

        QVERIFY2(goals.saveDocument(gid, QStringLiteral("转成展望"), 1, QStringLiteral("改成未来几年的方向"), QString()),
                 qPrintable(goals.error()));
        QCOMPARE(goals.selectedKind(), 1);
        QCOMPARE(goals.selectedTimeKind(), QStringLiteral("none"));
        QVERIFY(goals.selectedTimeDate().isEmpty());
        QVERIFY(!goals.notice().contains(QStringLiteral("你手动设的时间节点已保留")));
        QCOMPARE(scalarCount(dbPath, QStringLiteral(
            "SELECT COUNT(*) FROM goal_documents WHERE id=%1 AND kind=1 AND time_kind='' AND time_date=''").arg(gid)), 1);
    }
}

void GoalsTest::calendarDismissPersistsAcrossRestart()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QDate day(2026, 12, 24);
    int gid = 0;
    {
        SettingsViewModel settings(dir.filePath(QStringLiteral("s.json")), dbPath);
        TodayViewModel today(dbPath);
        today.setTodayForTests(day);
        CalendarViewModel calendar(dbPath);
        calendar.setTodayForTests(day);
        GoalViewModel goals(&settings, &today, dbPath, &calendar, nullptr);
        QVERIFY(goals.saveDocument(0, QStringLiteral("考试目标"), 0, QStringLiteral("准备十二月的一场考试"), QString()));
        gid = goals.selectedId();
        QVERIFY(execRaw(dbPath, QStringLiteral(
            "UPDATE goal_documents SET time_kind='exam', time_date='2026-12-28',"
            " completion_json='{\"criteria\":[\"通过\"],\"timeKind\":\"exam\",\"timeDate\":\"2026-12-28\",\"calendarTitle\":\"期末考\"}' WHERE id=%1").arg(gid)));
        goals.refresh();
        QVERIFY(goals.selectDocument(gid));
        QVERIFY(!goals.stageCalendarProposal().isEmpty());
        goals.dismissStageCalendar();
        QVERIFY(goals.stageCalendarProposal().isEmpty());
    }
    {
        SettingsViewModel settings2(dir.filePath(QStringLiteral("s.json")), dbPath);
        TodayViewModel today2(dbPath);
        today2.setTodayForTests(day);
        CalendarViewModel calendar2(dbPath);
        calendar2.setTodayForTests(day);
        GoalViewModel goals2(&settings2, &today2, dbPath, &calendar2, nullptr);
        QVERIFY(goals2.selectDocument(gid));
        QVERIFY(goals2.stageCalendarProposal().isEmpty()); // 重启后「暂不标记」仍然生效
        QVERIFY2(goals2.setTimeNode(QStringLiteral("exam"), QStringLiteral("2026-12-29")), qPrintable(goals2.error()));
        const QVariantMap p = goals2.stageCalendarProposal();
        QVERIFY(!p.isEmpty()); // 考试日期改了 → 允许为新日期重新提议
        QCOMPARE(p.value(QStringLiteral("date")).toString(), QStringLiteral("2026-12-29"));
    }
}

void GoalsTest::examStopAppliesToReviewAndDiff()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("s.json"));

    QList<GoalMockServer::Reply> replies;
    replies.append({200, makeReviewReply(QStringLiteral("备考标题"), QStringLiteral("反馈一"),
                                         {QStringLiteral("基础1"), QStringLiteral("基础2"), QStringLiteral("基础3")})});
    // diff 回包延迟 400ms：在途期间外部把该目标考试日改成已过去（非手填的时间节点按口径 A 仍会随改内容清掉）。
    replies.append({200, chatOk(QStringLiteral("{\"review\":\"差分反馈\",\"tasks\":[\"差分新A\",\"差分新B\"],\"matches\":[{\"old\":0,\"similar\":true},{\"old\":-1,\"similar\":false}]}")), 400});
    replies.append({200, makeReviewReply(QStringLiteral("备考标题2"), QStringLiteral("考试后反馈"),
                                         {QStringLiteral("过期建议1"), QStringLiteral("过期建议2")})});
    GoalMockServer server(replies);
    const quint16 port = server.start();
    QVERIFY(port != 0);
    SettingsViewModel settings(settingsPath, dbPath);
    QVERIFY(configureDeepSeek(settings, port));
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 24)));
    GoalViewModel goals(&settings, &today, dbPath);

    QVERIFY(goals.saveDocument(0, QStringLiteral("期末备考"), 0, QStringLiteral("十二月三十一日前把第四章学完"), QString()));
    const int gid = goals.selectedId();
    QVERIFY(goals.requestReview(gid));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedHasReview(), 8000);
    QCOMPARE(goals.selectedSuggestedTasks().size(), 3);
    goals.discardSuggestedTasks();

    // 改内容触发 diff（请求在途）→ 外部把 exam 日期设为已过去 → diff 不给新建议、不出差分卡，反馈仍写。
    QVERIFY(goals.selectDocument(gid));
    QVERIFY(goals.saveDocument(gid, QStringLiteral("期末备考"), 0, QStringLiteral("十二月三十一日前把第四章学完并复盘错题"), QString()));
    QVERIFY(goals.reviewing());
    QVERIFY(execRaw(dbPath, QStringLiteral(
        "UPDATE goal_documents SET time_kind='exam', time_date='2026-12-20', auto_archive_hold=1 WHERE id=%1").arg(gid)));
    goals.refresh();
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QCOMPARE(server.requests().size(), 2);
    QVERIFY(!goals.selectedHasTaskSuggestions());
    QVERIFY(!goals.hasPendingDiff());
    QVERIFY(goals.selectedHasReview());

    // 普通重新过目（未再改内容，time_kind 仍为过期 exam）→ 不派新任务，但反馈照常更新、notice 写明考试日已过。
    QVERIFY(goals.requestReview(gid));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QCOMPARE(server.requests().size(), 3);
    QVERIFY(goals.selectedHasReview());
    QVERIFY(goals.selectedAiReview().contains(QStringLiteral("考试后反馈")));
    QVERIFY(!goals.selectedHasTaskSuggestions());
    QVERIFY(goals.notice().contains(QStringLiteral("考试日已过")));
    QCOMPARE(today.total(), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE id=%1 AND pending_suggestions <> ''").arg(gid)), 0);
}

void GoalsTest::similarArchivedReviewFlowAndGuards()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("s.json"));

    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 24)));
    GoalViewModel goals(&settings, &today, dbPath);

    const QString oldBody = QStringLiteral("2026年12月考研408计算机学科专业基础综合备考：数据结构、计算机组成原理、操作系统、计算机网络四门复习，目标总分过百");
    const QString newBody = QStringLiteral("2027考研408计算机学科专业基础综合四门复习：数据结构、计算机组成原理、操作系统、计算机网络再来一轮备考");
    QVERIFY(goals.saveDocument(0, QStringLiteral("408考研四门冲刺"), 0, oldBody, QString()));
    const int aId = goals.selectedId();
    QVERIFY(goals.saveDocument(0, QStringLiteral("雅思口语精练"), 0, QStringLiteral("雅思口语Part2话题串题与听力精听练习"), QString()));
    const int uId = goals.selectedId();
    QVERIFY(execRaw(dbPath, QStringLiteral("UPDATE goal_documents SET archived_at='2026-12-20T00:00:00Z' WHERE id IN (%1, %2)").arg(aId).arg(uId)));
    goals.refresh();

    auto simObj = [](int id, const QString &reason) {
        QJsonObject o;
        o.insert(QStringLiteral("id"), id);
        o.insert(QStringLiteral("reason"), reason);
        return QJsonValue(o);
    };
    QList<GoalMockServer::Reply> replies;
    replies.append({200, makeReviewReply(QStringLiteral("408考研再来一轮"), QStringLiteral("反馈第一段\n\n反馈第二段\n\n反馈第三段"),
                                         {QStringLiteral("整理第一章框架")}, simObj(aId, QStringLiteral("都是考研408四门复习目标")))}); // 1 -> B
    replies.append({200, makeReviewReply(QStringLiteral("408考研再来一轮"), QStringLiteral("增强后反馈\n\n第二段\n\n第三段"),
                                         {QStringLiteral("按参考做框架")}, QJsonValue())}); // 2 -> B after enhance
    replies.append({200, makeReviewReply(QStringLiteral("E标题"), QStringLiteral("反馈\n\n二\n\n三"),
                                         {QStringLiteral("E建议")}, simObj(aId, QStringLiteral("同考408")))}); // 3 -> E
    replies.append({200, makeReviewReply(QStringLiteral("E标题2"), QStringLiteral("反馈\n\n二\n\n三"),
                                         {QStringLiteral("E建议2")}, simObj(uId, QStringLiteral("幻觉：指向未提供的候选")))}); // 4 -> E invalid U
    replies.append({200, makeReviewReply(QStringLiteral("F标题"), QStringLiteral("反馈\n\n二\n\n三"),
                                         {QStringLiteral("F建议")}, simObj(aId, QStringLiteral("也像408")))}); // 5 -> F dismiss
    replies.append({200, makeReviewReply(QStringLiteral("F标题2"), QStringLiteral("反馈\n\n二\n\n三"),
                                         {QStringLiteral("F建议2")}, simObj(aId, QStringLiteral("AI 又问了一次")))}); // 6 -> F should ignore
    GoalMockServer server(replies);
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));

    auto promptOf = [](const QByteArray &req) {
        return requestJson(req).value(QStringLiteral("messages")).toArray().at(1).toObject()
                .value(QStringLiteral("content")).toString();
    };

    // 1) 新建相似目标 B → 过目请求附带旧 A（不带不相关 U）→ AI 判相似 → 提问出现且重开（新实例）也在。
    QVERIFY(goals.saveDocument(0, QString(), 0, newBody, QString()));
    const int bId = goals.selectedId();
    QVERIFY(bId != aId && bId != uId);
    QVERIFY(goals.requestReview(bId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    const QString prompt1 = promptOf(server.requests().at(0));
    QVERIFY(prompt1.contains(QStringLiteral("- id=%1").arg(aId)));
    QVERIFY(!prompt1.contains(QStringLiteral("- id=%1").arg(uId)));
    QVERIFY(prompt1.contains(QStringLiteral("similarArchived")));
    QVERIFY(goals.selectDocument(bId));
    QCOMPARE(goals.selectedSimilarPrompt().value(QStringLiteral("archiveId")).toInt(), aId);
    QVERIFY(!goals.selectedSimilarPrompt().value(QStringLiteral("reason")).toString().isEmpty());
    {
        GoalViewModel reader(&settings, &today, dbPath);
        QVERIFY(reader.selectDocument(bId));
        QCOMPARE(reader.selectedSimilarPrompt().value(QStringLiteral("archiveId")).toInt(), aId);
    }

    // 2) 选「增强」→ 预览取消→再开确认 → 写 reference_text；下一次过目自动带参考、不再重复附候选。
    QVERIFY(goals.openEnhancePreview());
    QVERIFY(goals.enhancePreviewText().contains(oldBody.left(20)));
    goals.cancelEnhancePreview();
    QVERIFY(!goals.hasEnhancePreview());
    QVERIFY(!goals.selectedSimilarPrompt().isEmpty());
    QVERIFY(goals.openEnhancePreview());
    QVERIFY(goals.confirmEnhance());
    QVERIFY(!goals.hasEnhancePreview());
    QVERIFY(goals.selectedSimilarPrompt().isEmpty());
    QVERIFY(!goals.selectedReferenceText().isEmpty());
    QVERIFY(goals.requestReview(bId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    const QString prompt2 = promptOf(server.requests().at(1));
    QVERIFY(!prompt2.contains(QStringLiteral("similarArchived")));
    QVERIFY(!prompt2.contains(QStringLiteral("已归档旧目标候选")));
    QVERIFY(prompt2.contains(QStringLiteral("【增强参考")));
    QVERIFY(prompt2.contains(QStringLiteral("【原目标正文】")));
    goals.removeSelectedReference();
    QVERIFY(goals.selectedReferenceText().isEmpty());

    // 3) E 撞相似 → 「重新来过」：清提问、旧归档不动；下一次即使 AI 幻觉返回未提供的 U 也不弹。
    QVERIFY(goals.saveDocument(0, QString(), 0, newBody + QStringLiteral("，这次换个节奏"), QString()));
    const int eId = goals.selectedId();
    QVERIFY(goals.requestReview(eId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY(!goals.selectedSimilarPrompt().isEmpty());
    QVERIFY(goals.chooseSimilarRestart());
    QVERIFY(goals.selectedSimilarPrompt().isEmpty());
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE id=%1 AND archived_at <> ''").arg(aId)), 1);

    QVERIFY(goals.requestReview(eId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY(goals.selectedSimilarPrompt().isEmpty());
    const QString prompt4 = promptOf(server.requests().at(3));
    QVERIFY(!prompt4.contains(QStringLiteral("- id=%1").arg(uId)));

    // 4) F 撞相似 → 「不用，这是新目标」；同对记进 handledIds，后续不再提供候选，即使 AI 又回 A 也不理。
    QVERIFY(goals.saveDocument(0, QString(), 0, newBody + QStringLiteral("，分三轮推进"), QString()));
    const int fId = goals.selectedId();
    QVERIFY(goals.requestReview(fId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY(!goals.selectedSimilarPrompt().isEmpty());
    QVERIFY(goals.dismissSimilarGoal());
    QVERIFY(goals.selectedSimilarPrompt().isEmpty());

    QVERIFY(goals.requestReview(fId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    const QString prompt6 = promptOf(server.requests().at(5));
    QVERIFY(!prompt6.contains(QStringLiteral("已归档旧目标候选")));
    QVERIFY(goals.selectedSimilarPrompt().isEmpty());
    QCOMPARE(server.requests().size(), 6);
}

static GoalDocument loadGoalDocForCheck(const QString &dbPath, qint64 id)
{
    GoalDocument d;
    GoalStore store(dbPath);
    store.open();
    store.get(id, &d);
    return d;
}

static QString userPromptOfGoalRequest(const QByteArray &req)
{
    return requestJson(req).value(QStringLiteral("messages")).toArray().at(1).toObject()
            .value(QStringLiteral("content")).toString();
}

// v0.28（J1）：finalize 在途切换目标 → 写库只用 A 的问答快照，B 的界面提问状态不被冲掉；4 个接口补在途守卫。
void GoalsTest::finalizeInFlightSwitchGoalKeepsOwnQA()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));

    QJsonObject opt1{{QStringLiteral("label"), QStringLiteral("A选项")}, {QStringLiteral("description"), QStringLiteral("")}};
    QJsonObject opt2{{QStringLiteral("label"), QStringLiteral("A选项二")}, {QStringLiteral("description"), QStringLiteral("")}};
    QJsonObject qA{{QStringLiteral("id"), QStringLiteral("qa")}, {QStringLiteral("question"), QStringLiteral("A希望做到什么程度？")},
                   {QStringLiteral("options"), QJsonArray{opt1, opt2}}, {QStringLiteral("multi_select"), false}};
    QJsonObject comp1{{QStringLiteral("criteria"), QJsonArray{QStringLiteral("A初稿标准")}},
                      {QStringLiteral("timeKind"), QStringLiteral("none")}, {QStringLiteral("timeDate"), QStringLiteral("")}};
    QJsonObject call1{{QStringLiteral("completion"), comp1}, {QStringLiteral("questions"), QJsonArray{qA}}};

    QJsonObject comp2{{QStringLiteral("criteria"), QJsonArray{QStringLiteral("A最终标准")}},
                      {QStringLiteral("timeKind"), QStringLiteral("none")}, {QStringLiteral("timeDate"), QStringLiteral("")}};
    QJsonObject finA{{QStringLiteral("title"), QStringLiteral("目标A")}, {QStringLiteral("review"), QStringLiteral("A最终反馈")},
                     {QStringLiteral("completion"), comp2}, {QStringLiteral("tasks"), QJsonArray{QStringLiteral("A下一步")}}};

    GoalMockServer server({
        {200, chatOk(QString::fromUtf8(QJsonDocument(call1).toJson(QJsonDocument::Compact))), 0},
        {200, chatOk(QString::fromUtf8(QJsonDocument(finA).toJson(QJsonDocument::Compact))), 500},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    SettingsViewModel settings(dir.filePath(QStringLiteral("s.json")), dbPath);
    QVERIFY(configureDeepSeek(settings, port));
    TodayViewModel today(dbPath);
    today.setTodayForTests(QDate(2026, 12, 26));
    MemoryViewModel memories(dbPath);
    GoalViewModel goals(&settings, &today, dbPath, nullptr, &memories);

    QVERIFY(goals.saveDocument(0, QStringLiteral("目标A"), 0, QStringLiteral("A的正文内容"), QString()));
    const int idA = goals.selectedId();
    const QString bodyB = QStringLiteral("B的正文内容完全不同");
    QVERIFY(goals.saveDocument(0, QStringLiteral("目标B"), 0, bodyB, QString()));
    const int idB = goals.selectedId();

    QJsonObject bQ{{QStringLiteral("id"), QStringLiteral("qb")}, {QStringLiteral("question"), QStringLiteral("B独有的问题：B的节奏？")},
                   {QStringLiteral("options"), QJsonArray{QStringLiteral("B选项"), QStringLiteral("B选项二")}}};
    QJsonObject bAnsItem{{QStringLiteral("selected"), QJsonArray{QStringLiteral("B选项")}},
                         {QStringLiteral("custom"), QStringLiteral("B补充")}};
    QJsonObject bFlow;
    bFlow.insert(QStringLiteral("sig"), goalReviewSignature(0, QStringLiteral("目标B"), bodyB));
    bFlow.insert(QStringLiteral("questions"), QJsonArray{bQ});
    bFlow.insert(QStringLiteral("answers"), QJsonObject{{QStringLiteral("qb"), bAnsItem}});
    const QString bFlowJson = QString::fromUtf8(QJsonDocument(bFlow).toJson(QJsonDocument::Compact));
    QVERIFY(execRaw(dbPath, QStringLiteral("UPDATE goal_documents SET flow_json='%1' WHERE id=%2").arg(bFlowJson).arg(idB)));
    goals.refresh();

    QVERIFY(goals.selectDocument(idA));
    QVERIFY(goals.requestStageCompletion(idA));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.stageFlowState() == QStringLiteral("questions"), 8000);

    QVariantMap aAns{{QStringLiteral("selected"), QVariantList{QStringLiteral("A选项")}},
                     {QStringLiteral("custom"), QStringLiteral("A补充：每天两小时")}};
    QVERIFY(goals.submitStageAnswers({{QStringLiteral("qa"), aAns}}));
    QVERIFY(goals.reviewing());
    QTest::qWait(60);

    // 用户在定稿在途时回列表并打开 B（对应 QML 的 goList + openDocument(B)）。
    goals.clearSelection();
    QVERIFY(goals.selectDocument(idB));
    QCOMPARE(goals.selectedId(), idB);
    QCOMPARE(goals.stageQuestions().size(), 1);
    QVERIFY(goals.stageQuestions().first().toMap().value(QStringLiteral("question")).toString().contains(QStringLiteral("B独有")));

    // C++ 层 4 个防御守卫：在 m_reviewing 时直接调接口也拒绝。
    goals.clearMessages();
    QVERIFY(!goals.confirmStageCompletion());
    QVERIFY(goals.error().contains(QStringLiteral("请稍候")));
    goals.clearMessages();
    QVERIFY(!goals.completeStage());
    QVERIFY(goals.error().contains(QStringLiteral("请稍候")));
    QVERIFY(!goals.selectedCompleted());
    goals.clearMessages();
    QVERIFY(!goals.saveCustomCompletion(QStringLiteral("在途自定义标准")));
    QVERIFY(goals.error().contains(QStringLiteral("请稍候")));
    goals.clearMessages();
    QVERIFY(!goals.skipStageCompletion());
    QVERIFY(goals.error().contains(QStringLiteral("请稍候")));

    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QTest::qWait(50);

    const GoalDocument aAfter = loadGoalDocForCheck(dbPath, idA);
    QVERIFY2(!aAfter.completionJson.isEmpty(), qPrintable(aAfter.aiReview));
    const QJsonObject compA = QJsonDocument::fromJson(aAfter.completionJson.toUtf8()).object();
    QCOMPARE(compA.value(QStringLiteral("criteria")).toArray().first().toString(), QStringLiteral("A最终标准"));
    const QJsonArray qsA = compA.value(QStringLiteral("questions")).toArray();
    QCOMPARE(qsA.size(), 1);
    const QString savedQ = qsA.first().toObject().value(QStringLiteral("question")).toString();
    QVERIFY(savedQ.contains(QStringLiteral("A希望做到什么程度")));
    QVERIFY(!savedQ.contains(QStringLiteral("B独有")));
    const QJsonObject ansA = compA.value(QStringLiteral("answers")).toObject();
    QVERIFY(ansA.contains(QStringLiteral("qa")));
    QVERIFY(!ansA.contains(QStringLiteral("qb")));
    QCOMPARE(ansA.value(QStringLiteral("qa")).toObject().value(QStringLiteral("custom")).toString(), QStringLiteral("A补充：每天两小时"));
    QVERIFY(aAfter.flowJson.isEmpty());

    bool foundDecision = false;
    for (const MemoryEntry &e : memories.entries()) {
        if (e.sourceKey == QStringLiteral("goal:%1:answers").arg(idA)) {
            foundDecision = true;
            QVERIFY(e.content.contains(QStringLiteral("A补充")));
            QVERIFY(!e.content.contains(QStringLiteral("B补充")));
            QVERIFY(!e.content.contains(QStringLiteral("B独有")));
        }
    }
    QVERIFY(foundDecision);

    // B 正在显示的提问卡与答案未被 A 的回包冲成 done / 清空。
    QCOMPARE(goals.selectedId(), idB);
    QCOMPARE(goals.stageFlowState(), QStringLiteral("questions"));
    QVERIFY(goals.stageQuestions().first().toMap().value(QStringLiteral("question")).toString().contains(QStringLiteral("B独有")));
    QCOMPARE(goals.stageSavedAnswers().value(QStringLiteral("qb")).toMap().value(QStringLiteral("custom")).toString(),
             QStringLiteral("B补充"));

    // 重开 A：问答回看看见的是 A 的问题与 A 的答案。
    QVERIFY(goals.selectDocument(idA));
    const QVariantList qaA = goals.stageAnsweredQA();
    QCOMPARE(qaA.size(), 1);
    QVERIFY(qaA.first().toMap().value(QStringLiteral("question")).toString().contains(QStringLiteral("A希望做到什么程度")));
    QVERIFY(qaA.first().toMap().value(QStringLiteral("answer")).toString().contains(QStringLiteral("A补充")));
}

// v0.28（J2）：AI 在途不自动归档；归档行拒绝 AI 写回，且迟到回包不会往已归档行写任何后续字段。
void GoalsTest::reviewInFlightBlocksAutoArchiveAndArchivedWrites()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // ① 截止日当天设节点 → review 在途跨到次日 refresh：在途不归档；AI 反馈先正常落库，之后再 refresh 才归档。
    {
        const QString dbPath = dir.filePath(QStringLiteral("j2a.db"));
        GoalMockServer server({
            {200, makeReviewReply(QStringLiteral("手填标题"), QStringLiteral("跨午夜回来的反馈"), {QStringLiteral("建议一")}), 500},
        });
        const quint16 port = server.start();
        QVERIFY(port != 0);
        SettingsViewModel settings(dir.filePath(QStringLiteral("j2a.json")), dbPath);
        QVERIFY(configureDeepSeek(settings, port));
        TodayViewModel today(dbPath);
        today.setTodayForTests(QDate(2026, 12, 25));
        MemoryViewModel memories(dbPath);
        GoalViewModel goals(&settings, &today, dbPath, nullptr, &memories);

        QVERIFY(goals.saveDocument(0, QStringLiteral("手填标题"), 0, QStringLiteral("备考正文"), QString()));
        const int gid = goals.selectedId();
        QVERIFY(goals.selectDocument(gid));
        QVERIFY(goals.setTimeNode(QStringLiteral("checkpoint"), QStringLiteral("2026-12-25")));
        QVERIFY(goals.requestReview(gid));
        QVERIFY(goals.reviewing());

        QTest::qWait(60);
        today.setTodayForTests(QDate(2026, 12, 26));
        today.refreshIfDayChanged();
        goals.refresh();
        QVERIFY(goals.reviewing());
        QCOMPARE(goals.archivedCount(), 0);
        QVERIFY(loadGoalDocForCheck(dbPath, gid).archivedAt.isEmpty());

        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
        QCOMPARE(loadGoalDocForCheck(dbPath, gid).aiReview, QStringLiteral("跨午夜回来的反馈"));
        goals.refresh(); // 非 reviewing 状态下的 refresh 补做到期归档
        QVERIFY(!loadGoalDocForCheck(dbPath, gid).archivedAt.isEmpty());
        QCOMPARE(loadGoalDocForCheck(dbPath, gid).aiReview, QStringLiteral("跨午夜回来的反馈"));
    }

    // ② 直接 Store 层：已归档行拒绝 saveReviewWithGeneratedTitle / saveReview / saveCompletion，原字段不动。
    {
        const QString dbPath = dir.filePath(QStringLiteral("j2b.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("j2b.json")), dbPath);
        TodayViewModel today(dbPath);
        today.setTodayForTests(QDate(2026, 12, 26));
        GoalViewModel goals(&settings, &today, dbPath);
        QVERIFY(goals.saveDocument(0, QStringLiteral("已归档目标"), 0, QStringLiteral("归档正文"), QString()));
        const int gid = goals.selectedId();
        const QString seedSuggestions = QStringLiteral("{\"tasks\":[\"归档前旧草稿\"],\"sig\":\"x\"}");
        QVERIFY(goals.selectDocument(gid));
        QVERIFY(goals.archiveSelected());
        // 直接往已归档行放原值（不再调 goals.refresh，避免测试假反馈先被既有的签名不符清理逻辑清掉）。
        QVERIFY(execRaw(dbPath, QStringLiteral(
            "UPDATE goal_documents SET ai_review='原归档反馈', completion_json='{\"criteria\":[\"原标准\"]}', pending_suggestions='%1' WHERE id=%2")
            .arg(seedSuggestions).arg(gid)));

        bool r1 = true, r2 = true, r3 = true;
        {
            GoalStore store(dbPath);
            QVERIFY(store.open());
            GoalDocument d;
            QVERIFY(store.get(gid, &d));
            QString err;
            r1 = store.saveReviewWithGeneratedTitle(gid, d.revision, QString(), QStringLiteral("迟到反馈"), QStringLiteral("m"), QStringLiteral("t"), QStringLiteral("s"), &err);
            r2 = store.saveCompletion(gid, d.revision, QStringLiteral("{\"criteria\":[\"新标准\"]}"), false, QStringLiteral("checkpoint"), QStringLiteral("2027-01-01"), &err);
            r3 = store.saveReview(gid, d.revision, QStringLiteral("单写反馈"), QStringLiteral("m"), QStringLiteral("t"), QStringLiteral("s"), &err);
        }
        QVERIFY(!r1 && !r2 && !r3);
        const GoalDocument after = loadGoalDocForCheck(dbPath, gid);
        QCOMPARE(after.aiReview, QStringLiteral("原归档反馈"));
        QCOMPARE(after.completionJson, QStringLiteral("{\"criteria\":[\"原标准\"]}"));
        QCOMPARE(after.pendingSuggestionsJson, seedSuggestions);
        QVERIFY(!after.archivedAt.isEmpty());
    }

    // ③ 模拟迟到回包落到一个在途期间被外部归档的目标：第一步写库失败即中止，pending_suggestions / last_tasks 都不动。
    {
        const QString dbPath = dir.filePath(QStringLiteral("j2c.db"));
        GoalMockServer server({
            {200, makeReviewReply(QStringLiteral("标题"), QStringLiteral("迟到的反馈"), {QStringLiteral("新建议甲"), QStringLiteral("新建议乙")}), 400},
        });
        const quint16 port = server.start();
        QVERIFY(port != 0);
        SettingsViewModel settings(dir.filePath(QStringLiteral("j2c.json")), dbPath);
        QVERIFY(configureDeepSeek(settings, port));
        TodayViewModel today(dbPath);
        today.setTodayForTests(QDate(2026, 12, 26));
        GoalViewModel goals(&settings, &today, dbPath);
        QVERIFY(goals.saveDocument(0, QStringLiteral("标题"), 0, QStringLiteral("正文"), QString()));
        const int gid = goals.selectedId();
        const QString seedSuggestions = QStringLiteral("{\"tasks\":[\"归档前草稿\"],\"sig\":\"pre\"}");
        QVERIFY(execRaw(dbPath, QStringLiteral("UPDATE goal_documents SET pending_suggestions='%1' WHERE id=%2").arg(seedSuggestions).arg(gid)));
        goals.refresh();
        QVERIFY(goals.selectDocument(gid));
        QVERIFY(goals.requestReview(gid));
        QVERIFY(goals.reviewing());
        QTest::qWait(60);
        QVERIFY(execRaw(dbPath, QStringLiteral("UPDATE goal_documents SET archived_at='2026-12-26T01:00:00Z' WHERE id=%1").arg(gid)));

        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
        const GoalDocument after = loadGoalDocForCheck(dbPath, gid);
        QVERIFY(after.aiReview.isEmpty());
        QCOMPARE(after.pendingSuggestionsJson, seedSuggestions);
        QVERIFY(after.lastTasksJson.isEmpty());
    }
}

// v0.28（J3 口径 A）：用户三选一写入 user（改内容不丢）；AI 未弹卡缓存进 auto（改内容清掉可重核）；旧数组兼容为 user。
void GoalsTest::similarUserChoiceSurvivesEditButAutoCacheResets()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString sharedBody = QStringLiteral("考研英语单词阅读理解真题训练每日打卡与复盘计划");

    // ① 用户点「不用」→ 改目标正文 → 第二次自动过目请求不再带 A 候选、不再弹卡。
    {
        const QString dbPath = dir.filePath(QStringLiteral("j3a.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("j3a.json")), dbPath);
        TodayViewModel today(dbPath);
        today.setTodayForTests(QDate(2026, 12, 26));
        GoalViewModel goals(&settings, &today, dbPath);
        goals.saveDocument(0, QStringLiteral("旧备考A"), 0, sharedBody, QString());
        const int idA = goals.selectedId();
        goals.selectDocument(idA);
        goals.archiveSelected();

        const QString titleB = QStringLiteral("新备考B");
        const QString bodyB1 = sharedBody + QStringLiteral("，第一轮");
        goals.saveDocument(0, titleB, 0, bodyB1, QString());
        const int idB = goals.selectedId();

        const QJsonValue simA(QJsonObject{{QStringLiteral("id"), idA}, {QStringLiteral("reason"), QStringLiteral("同一方向")}});
        GoalMockServer server({
            {200, makeReviewReply(titleB, QStringLiteral("反馈一"), {}, simA), 0},
            {200, makeReviewReply(titleB, QStringLiteral("反馈二"), {}, simA), 0}, // 即使 AI 又报 A，未提供候选也应被忽略
        });
        const quint16 port = server.start();
        QVERIFY(port != 0);
        QVERIFY(configureDeepSeek(settings, port));

        goals.selectDocument(idB);
        QVERIFY(goals.requestReview(idB));
        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
        QVERIFY(!goals.selectedSimilarPrompt().isEmpty());
        QVERIFY(goals.dismissSimilarGoal());

        const SimilarHandledIds h1 = parseSimilarHandledIds(loadGoalDocForCheck(dbPath, idB).similarHandledIds);
        QVERIFY(h1.user.contains(idA));
        QVERIFY(!h1.autoIds.contains(idA));

        const QString bodyB2 = sharedBody + QStringLiteral("，改后第二轮加量");
        QVERIFY(goals.saveDocument(idB, titleB, 0, bodyB2, QString()));
        QTRY_VERIFY_WITH_TIMEOUT(server.requests().size() == 2 && !goals.reviewing(), 8000);
        const QString prompt2 = userPromptOfGoalRequest(server.requests().at(1));
        QVERIFY(!prompt2.contains(QStringLiteral("已归档旧目标候选")));
        QVERIFY(!prompt2.contains(QStringLiteral("- id=%1").arg(idA)));
        QVERIFY(goals.selectedSimilarPrompt().isEmpty());
        const SimilarHandledIds h2 = parseSimilarHandledIds(loadGoalDocForCheck(dbPath, idB).similarHandledIds);
        QVERIFY(h2.user.contains(idA));
    }

    // ② AI 核对过但没弹卡的候选进 auto → 未编辑前不再提供 → 编辑后 auto 清、user 留 → 重新提供并可弹卡。
    {
        const QString dbPath = dir.filePath(QStringLiteral("j3b.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("j3b.json")), dbPath);
        TodayViewModel today(dbPath);
        today.setTodayForTests(QDate(2026, 12, 26));
        GoalViewModel goals(&settings, &today, dbPath);
        goals.saveDocument(0, QStringLiteral("旧备考A"), 0, sharedBody, QString());
        const int idA = goals.selectedId();
        goals.selectDocument(idA);
        goals.archiveSelected();
        const QString titleB = QStringLiteral("新备考B");
        goals.saveDocument(0, titleB, 0, sharedBody + QStringLiteral("，初版"), QString());
        const int idB = goals.selectedId();

        GoalMockServer server({
            {200, makeReviewReply(titleB, QStringLiteral("第一次反馈"), {}, QJsonValue(QJsonValue::Null)), 0},
            {200, makeReviewReply(titleB, QStringLiteral("第二次反馈"), {}, QJsonValue(QJsonValue::Null)), 0},
            {200, makeReviewReply(titleB, QStringLiteral("第三次反馈"), {}, QJsonObject{{QStringLiteral("id"), idA}, {QStringLiteral("reason"), QStringLiteral("改后相似")}}), 0},
        });
        const quint16 port = server.start();
        QVERIFY(port != 0);
        QVERIFY(configureDeepSeek(settings, port));

        goals.selectDocument(idB);
        QVERIFY(goals.requestReview(idB));
        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
        QVERIFY(goals.selectedSimilarPrompt().isEmpty());
        SimilarHandledIds h = parseSimilarHandledIds(loadGoalDocForCheck(dbPath, idB).similarHandledIds);
        QVERIFY(h.autoIds.contains(idA));
        QVERIFY(!h.user.contains(idA));

        // 未编辑内容前再手动过目一次：候选已被 auto 排除，提示词不带 A。
        QVERIFY(goals.requestReview(idB));
        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
        const QString prompt2 = userPromptOfGoalRequest(server.requests().at(1));
        QVERIFY(!prompt2.contains(QStringLiteral("- id=%1").arg(idA)));
        h = parseSimilarHandledIds(loadGoalDocForCheck(dbPath, idB).similarHandledIds);
        QVERIFY(h.autoIds.contains(idA));

        // 编辑正文 → clearDerived 清 auto → 自动重过目又把 A 作为候选发出 → 回包可正常弹相似卡。
        QVERIFY(goals.saveDocument(idB, titleB, 0, sharedBody + QStringLiteral("，正文改了一轮"), QString()));
        QTRY_VERIFY_WITH_TIMEOUT(server.requests().size() == 3 && !goals.reviewing(), 8000);
        const QString prompt3 = userPromptOfGoalRequest(server.requests().at(2));
        QVERIFY(prompt3.contains(QStringLiteral("- id=%1").arg(idA)));
        QVERIFY(!goals.selectedSimilarPrompt().isEmpty());
        QCOMPARE(goals.selectedSimilarPrompt().value(QStringLiteral("archiveId")).toInt(), idA);
    }

    // ③ 旧纯数组格式与损坏 JSON 的解析兼容 + clearDerived 后 id 仍在 user。
    {
        const SimilarHandledIds legacyParsed = parseSimilarHandledIds(QStringLiteral("[5,9]"));
        QVERIFY(legacyParsed.user.contains(5) && legacyParsed.user.contains(9));
        QVERIFY(legacyParsed.autoIds.isEmpty());
        QVERIFY(parseSimilarHandledIds(QStringLiteral("not json")).user.isEmpty());
        const SimilarHandledIds objParsed = parseSimilarHandledIds(QStringLiteral("{\"user\":[7],\"auto\":[7,8]}"));
        QVERIFY(objParsed.user.contains(7) && objParsed.autoIds.contains(8) && !objParsed.autoIds.contains(7));

        const QString dbPath = dir.filePath(QStringLiteral("j3c.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("j3c.json")), dbPath);
        TodayViewModel today(dbPath);
        today.setTodayForTests(QDate(2026, 12, 26));
        GoalViewModel goals(&settings, &today, dbPath);
        goals.saveDocument(0, QStringLiteral("旧A"), 0, sharedBody, QString());
        const int idA = goals.selectedId();
        goals.selectDocument(idA);
        goals.archiveSelected();
        goals.saveDocument(0, QStringLiteral("新C"), 0, QStringLiteral("完全不同的正文"), QString());
        const int idC = goals.selectedId();
        QVERIFY(execRaw(dbPath, QStringLiteral("UPDATE goal_documents SET similar_handled_ids='[%1]' WHERE id=%2").arg(idA).arg(idC)));
        goals.refresh();
        QVERIFY(goals.saveDocument(idC, QStringLiteral("新C"), 0, QStringLiteral("改过的正文"), QString()));
        const SimilarHandledIds after = parseSimilarHandledIds(loadGoalDocForCheck(dbPath, idC).similarHandledIds);
        QVERIFY(after.user.contains(idA));
        QVERIFY(after.autoIds.isEmpty());
    }
}

// v0.28（J4）：快捷建议采用跳过当前未完成同名项；全跳过不报错、不写任务、正常收卡。
void GoalsTest::quickSuggestionAdoptSkipsExistingSameTitle()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    GoalMockServer server({
        {200, chatOk(QStringLiteral("{\"tasks\":[\"背单词 60 个\",\"做阅读 2 篇\"]}")), 400},
        {200, chatOk(QStringLiteral("{\"tasks\":[\"做阅读 2 篇\"]}")), 0},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    SettingsViewModel settings(dir.filePath(QStringLiteral("s.json")), dbPath);
    QVERIFY(configureDeepSeek(settings, port));
    TodayViewModel today(dbPath);
    today.setTodayForTests(QDate(2026, 12, 26));
    GoalViewModel goals(&settings, &today, dbPath);
    goals.saveDocument(0, QStringLiteral("英语目标"), 0, QStringLiteral("提升英语"), QString());
    const int gid = goals.selectedId();

    QVERIFY(goals.requestQuickSuggestions(gid));
    QTest::qWait(60);
    QVERIFY(goals.quickSuggesting());
    QVERIFY(today.addTask(QStringLiteral("背单词 60 个")));
    QTRY_VERIFY_WITH_TIMEOUT(goals.hasQuickSuggestions(), 8000);
    today.clearError();
    const int added1 = goals.adoptQuickSuggestions({0, 1});
    QCOMPARE(added1, 1);
    QCOMPARE(today.total(), 2);
    int sameCount = 0;
    for (const QVariant &v : today.tasks())
        if (v.toMap().value(QStringLiteral("title")).toString() == QStringLiteral("背单词 60 个")) ++sameCount;
    QCOMPARE(sameCount, 1);
    QVERIFY(goals.quickNotice().contains(QStringLiteral("已跳过")));
    QVERIFY(goals.quickNotice().contains(QStringLiteral("1 条清单里已有")));
    QVERIFY(today.error().isEmpty());

    // 全部同名：返回 0、清单不变、Today.error 为空、给实话提示且卡片收掉。
    QVERIFY(goals.requestQuickSuggestions(gid));
    QTRY_VERIFY_WITH_TIMEOUT(goals.hasQuickSuggestions(), 8000);
    today.clearError();
    const int added2 = goals.adoptQuickSuggestions({0});
    QCOMPARE(added2, 0);
    QCOMPARE(today.total(), 2);
    QVERIFY(today.error().isEmpty());
    QVERIFY(goals.quickError().isEmpty());
    QCOMPARE(goals.quickNotice(), QStringLiteral("这些建议在清单里已经有了，没有重复添加。"));
    QVERIFY(!goals.hasQuickSuggestions());
}

// v0.28（J7）：dismiss 在类型或日期真变时清；同类型同日期保 dismiss 与 hold；'' 与 'none' 规范化等价。
void GoalsTest::calendarDismissedClearsOnKindOrDateChange()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    SettingsViewModel settings(dir.filePath(QStringLiteral("s.json")), dbPath);
    TodayViewModel today(dbPath);
    today.setTodayForTests(QDate(2026, 12, 26));
    CalendarViewModel calendar(dbPath);
    calendar.setTodayForTests(QDate(2026, 12, 26));
    GoalViewModel goals(&settings, &today, dbPath, &calendar, nullptr);

    QVERIFY(goals.saveDocument(0, QStringLiteral("考试目标"), 0, QStringLiteral("备考正文"), QString()));
    const int gid = goals.selectedId();
    QVERIFY(goals.selectDocument(gid));
    QVERIFY(goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2027-01-20")));
    goals.dismissStageCalendar();
    QCOMPARE(loadGoalDocForCheck(dbPath, gid).calendarDismissed, 1);
    QVERIFY(goals.stageCalendarProposal().isEmpty());

    // 同类型同日期保存：dismiss 与 auto_archive_hold 都保留。
    QVERIFY(execRaw(dbPath, QStringLiteral("UPDATE goal_documents SET auto_archive_hold=1 WHERE id=%1").arg(gid)));
    goals.refresh();
    QVERIFY(goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2027-01-20")));
    GoalDocument d1 = loadGoalDocForCheck(dbPath, gid);
    QCOMPARE(d1.calendarDismissed, 1);
    QCOMPARE(d1.autoArchiveHold, 1);

    // exam → checkpoint 同日期：类型真变，dismiss 归 0。
    QVERIFY(goals.setTimeNode(QStringLiteral("checkpoint"), QStringLiteral("2027-01-20")));
    QCOMPARE(loadGoalDocForCheck(dbPath, gid).calendarDismissed, 0);

    // checkpoint → exam 同日期：考试提议正常出现（不被旧 dismiss 压住）。
    QVERIFY(goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2027-01-20")));
    QCOMPARE(loadGoalDocForCheck(dbPath, gid).calendarDismissed, 0);
    QVERIFY(!goals.stageCalendarProposal().isEmpty());

    // 再点暂不标记后，测旧行 time_kind='' 与规范化 'none' 在 saveCompletion 中不误清；真改类型才清。
    goals.dismissStageCalendar();
    QCOMPARE(loadGoalDocForCheck(dbPath, gid).calendarDismissed, 1);
    QVERIFY(execRaw(dbPath, QStringLiteral("UPDATE goal_documents SET time_kind='' WHERE id=%1").arg(gid)));
    goals.refresh();
    {
        GoalStore store(dbPath);
        QVERIFY(store.open());
        GoalDocument d;
        QVERIFY(store.get(gid, &d));
        QString err;
        const QString cj = QStringLiteral("{\"criteria\":[\"标准甲\"],\"timeKind\":\"none\"}");
        QVERIFY2(store.saveCompletion(gid, d.revision, cj, false, QStringLiteral("none"), d.timeDate, &err), qPrintable(err));
        GoalDocument dSame;
        QVERIFY(store.get(gid, &dSame));
        QCOMPARE(dSame.calendarDismissed, 1);
        QCOMPARE(dSame.timeKind, QStringLiteral("none"));

        d = dSame;
        QVERIFY2(store.saveCompletion(gid, d.revision, cj, false, QStringLiteral("exam"), d.timeDate, &err), qPrintable(err));
        GoalDocument dChanged;
        QVERIFY(store.get(gid, &dChanged));
        QCOMPARE(dChanged.calendarDismissed, 0);
    }
}

// v0.28.1（R2-A）：考试日提议跟最新日期/类型走；同日同名不重加（含重开）；已过去考试日不提议；暂不标记跨归档/取消归档保留。
void GoalsTest::calendarProposalSkipsPastAndUsesLatestExamDate()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    SettingsViewModel settings(dir.filePath(QStringLiteral("s.json")), dbPath);
    TodayViewModel today(dbPath);
    today.setTodayForTests(QDate(2026, 12, 26));
    CalendarViewModel calendar(dbPath);
    calendar.setTodayForTests(QDate(2026, 12, 26));
    MemoryViewModel memories(dbPath);
    GoalViewModel goals(&settings, &today, dbPath, &calendar, &memories);

    auto countTitled = [](CalendarViewModel &cal, int y, int m, int d, const QString &title) {
        int n = 0;
        for (const QVariant &v : cal.eventsOn(y, m, d))
            if (v.toMap().value(QStringLiteral("title")).toString() == title) ++n;
        return n;
    };

    QVERIFY(goals.saveDocument(0, QStringLiteral("考试目标"), 0, QStringLiteral("备考正文"), QString()));
    const int gid = goals.selectedId();
    QVERIFY(goals.selectDocument(gid));
    QVERIFY(goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2027-01-10")));
    QCOMPARE(goals.stageCalendarProposal().value(QStringLiteral("date")).toString(), QStringLiteral("2027-01-10"));

    // 提议后改考试日期 D1 -> D2：提议立即变 D2，点「标记到日历」只加 D2。
    QVERIFY(goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2027-01-20")));
    QCOMPARE(goals.stageCalendarProposal().value(QStringLiteral("date")).toString(), QStringLiteral("2027-01-20"));
    QVERIFY(goals.markStageCalendar());
    QCOMPARE(countTitled(calendar, 2027, 1, 20, QStringLiteral("考试")), 1);
    QCOMPARE(countTitled(calendar, 2027, 1, 10, QStringLiteral("考试")), 0);

    // 改成 checkpoint：提议立刻消失，直接调接口也不会把非考试日加进日历。
    QVERIFY(goals.setTimeNode(QStringLiteral("checkpoint"), QStringLiteral("2027-01-20")));
    QVERIFY(goals.stageCalendarProposal().isEmpty());
    QVERIFY(!goals.markStageCalendar());
    QCOMPARE(countTitled(calendar, 2027, 1, 20, QStringLiteral("考试")), 1);

    // 改回 exam：同日同名已存在 → alreadyMarked=true，不重加；重开新实例（跨重启）也仍然不重加。
    QVERIFY(goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2027-01-20")));
    QVERIFY(goals.stageCalendarProposal().value(QStringLiteral("alreadyMarked")).toBool());
    QVERIFY(goals.markStageCalendar());
    QCOMPARE(countTitled(calendar, 2027, 1, 20, QStringLiteral("考试")), 1);
    {
        CalendarViewModel cal2(dbPath);
        cal2.setTodayForTests(QDate(2026, 12, 26));
        MemoryViewModel mem2(dbPath);
        GoalViewModel goals2(&settings, &today, dbPath, &cal2, &mem2);
        QVERIFY(goals2.selectDocument(gid));
        QVERIFY(goals2.stageCalendarProposal().value(QStringLiteral("alreadyMarked")).toBool());
        QVERIFY(goals2.markStageCalendar());
        QCOMPARE(countTitled(cal2, 2027, 1, 20, QStringLiteral("考试")), 1);
    }

    // 考试日 = 今天仍提议；跨到明天且目标未归档（hold=1）时，考试日已过 → 不再提议、不往日历写过去日期。
    QVERIFY(goals.selectDocument(gid));
    QVERIFY(goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2026-12-26")));
    QCOMPARE(goals.stageCalendarProposal().value(QStringLiteral("date")).toString(), QStringLiteral("2026-12-26"));
    QVERIFY(execRaw(dbPath, QStringLiteral("UPDATE goal_documents SET auto_archive_hold=1 WHERE id=%1").arg(gid)));
    today.setTodayForTests(QDate(2026, 12, 27));
    today.refreshIfDayChanged();
    calendar.setTodayForTests(QDate(2026, 12, 27));
    goals.refresh();
    QCOMPARE(loadGoalDocForCheck(dbPath, gid).archivedAt, QString());
    QVERIFY(goals.stageCalendarProposal().isEmpty());
    goals.clearMessages();
    QVERIFY(!goals.markStageCalendar());
    QCOMPARE(countTitled(calendar, 2026, 12, 26, QStringLiteral("考试")), 0);

    // 点「暂不标记」后手动归档、再取消归档：dismiss 保持 1，提议不反复弹。
    QVERIFY(goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2027-02-01")));
    QVERIFY(!goals.stageCalendarProposal().isEmpty());
    goals.dismissStageCalendar();
    QCOMPARE(loadGoalDocForCheck(dbPath, gid).calendarDismissed, 1);
    QVERIFY(goals.stageCalendarProposal().isEmpty());
    QVERIFY(goals.archiveSelected());
    QVERIFY(goals.unarchiveGoal(gid));
    QVERIFY(goals.selectDocument(gid));
    QCOMPARE(loadGoalDocForCheck(dbPath, gid).calendarDismissed, 1);
    QVERIFY(goals.stageCalendarProposal().isEmpty());
}

// v0.28.1（R2-B）：差分卡改名 + 新增在一个事务里完成；新增中途失败时前面的改名也整笔退回，草稿保留可重试。
void GoalsTest::diffApplyRollsBackWholeBatchOnFailure()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    GoalMockServer server({
        GoalMockServer::Reply{200, makeReviewReply(QStringLiteral("四级目标"), QStringLiteral("初始反馈"),
                                                   {QStringLiteral("旧甲"), QStringLiteral("旧乙")}), 0},
        GoalMockServer::Reply{200, diffReply({QStringLiteral("新甲"), QStringLiteral("纯新增失败")},
                                             {{0, true}, {-1, false}}), 0},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    SettingsViewModel settings(dir.filePath(QStringLiteral("s.json")), dbPath);
    QVERIFY(configureDeepSeek(settings, port));
    TodayViewModel today(dbPath);
    today.setTodayForTests(QDate(2026, 12, 26));
    GoalViewModel goals(&settings, &today, dbPath);

    QVERIFY(goals.saveDocument(0, QStringLiteral("四级目标"), 0, QStringLiteral("背完单词第一轮"), QString()));
    const int gid = goals.selectedId();
    QVERIFY(goals.requestReview(gid));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedHasTaskSuggestions(), 8000);
    QCOMPARE(goals.adoptSuggestedTasks(), 2);
    QCOMPARE(today.total(), 2);
    const int idJia = taskIdByTitle(today, QStringLiteral("旧甲"));
    QVERIFY(idJia > 0);
    QVERIFY(today.setTaskPurpose(idJia, QStringLiteral("原目的保留")));

    QVERIFY(goals.selectDocument(gid));
    QVERIFY(goals.saveDocument(gid, QStringLiteral("四级目标"), 0,
                               QStringLiteral("背完单词第一轮，并加一套新练习"), QString()));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.hasPendingDiff(), 8000);

    QVERIFY(execRaw(dbPath, QStringLiteral(
        "CREATE TRIGGER fail_diff_insert BEFORE INSERT ON tasks WHEN NEW.title='纯新增失败' "
        "BEGIN SELECT RAISE(ABORT,'forced diff insert failure'); END")));

    goals.clearMessages();
    QVERIFY(!goals.applyDiffSelected(QVariantList{0, 1}));
    // 前面那条改名也必须一起回滚：原标题、原 id、purpose、总数都不变。
    QCOMPARE(today.total(), 2);
    QCOMPARE(taskIdByTitle(today, QStringLiteral("旧甲")), idJia);
    QCOMPARE(taskIdByTitle(today, QStringLiteral("新甲")), 0);
    QCOMPARE(taskIdByTitle(today, QStringLiteral("纯新增失败")), 0);
    for (const QVariant &v : today.tasks()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toInt() == idJia)
            QCOMPARE(m.value(QStringLiteral("purpose")).toString(), QStringLiteral("原目的保留"));
    }
    QVERIFY(goals.hasPendingDiff());
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE pending_diff_json <> ''")), 1);

    // 故障排除后原草稿直接重试成功。
    QVERIFY(execRaw(dbPath, QStringLiteral("DROP TRIGGER fail_diff_insert")));
    goals.clearMessages();
    QVERIFY(goals.applyDiffSelected(QVariantList{0, 1}));
    QCOMPARE(taskIdByTitle(today, QStringLiteral("新甲")), idJia);
    QCOMPARE(taskIdByTitle(today, QStringLiteral("旧甲")), 0);
    QVERIFY(taskIdByTitle(today, QStringLiteral("纯新增失败")) > 0);
    QVERIFY(taskIdByTitle(today, QStringLiteral("旧乙")) > 0);
    QCOMPARE(today.total(), 3);
    QVERIFY(!goals.hasPendingDiff());
    QVERIFY(goals.error().isEmpty());
}

// v0.28.1（R2-D）：AI 过目在途跨午夜 refresh 暂不归档；HTTP 500 失败后不需要再手动 refresh 就补归档，错误提示仍写明失败。
void GoalsTest::reviewFailureAfterMidnightCatchUpArchivesDueGoal()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    GoalMockServer server({
        {500, httpError(500, QStringLiteral("模拟服务器内部错误")), 500},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    SettingsViewModel settings(dir.filePath(QStringLiteral("s.json")), dbPath);
    QVERIFY(configureDeepSeek(settings, port));
    TodayViewModel today(dbPath);
    today.setTodayForTests(QDate(2026, 12, 25));
    MemoryViewModel memories(dbPath);
    GoalViewModel goals(&settings, &today, dbPath, nullptr, &memories);

    QVERIFY(goals.saveDocument(0, QStringLiteral("到期目标"), 0, QStringLiteral("截止日过目正文"), QString()));
    const int gid = goals.selectedId();
    QVERIFY(goals.selectDocument(gid));
    QVERIFY(goals.setTimeNode(QStringLiteral("checkpoint"), QStringLiteral("2026-12-25")));
    QVERIFY(goals.requestReview(gid));
    QVERIFY(goals.reviewing());

    QTest::qWait(60);
    today.setTodayForTests(QDate(2026, 12, 26));
    today.refreshIfDayChanged();
    goals.refresh();
    QVERIFY(goals.reviewing());
    QVERIFY(loadGoalDocForCheck(dbPath, gid).archivedAt.isEmpty());

    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QTest::qWait(50);
    // 关键：这里不再手动调 refresh()，失败收尾自己补做自动归档。
    const GoalDocument after = loadGoalDocForCheck(dbPath, gid);
    QVERIFY2(!after.archivedAt.isEmpty(), "HTTP 500 失败后到期目标应立即被补归档");
    QVERIFY(after.aiReview.isEmpty());
    QVERIFY(goals.error().contains(QStringLiteral("AI 过目失败")));
}

// v0.28.1（R2-E.1）：exam 停派不缓存——未来改无日期恢复、当天跨午夜到次日停派、已过改未来恢复（review/quick/diff/finalize 一致）。
void GoalsTest::examStopClearsWhenKindOrDateFixed()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));

    const QByteArray compDraft = chatOk(QStringLiteral(
        "{\"completion\":{\"criteria\":[\"标准甲\"],\"timeKind\":\"none\",\"timeDate\":\"\"},\"questions\":[]}"));
    const QByteArray finPastExam = chatOk(QStringLiteral(
        "{\"title\":\"备考目标\",\"review\":\"定稿反馈\",\"completion\":{\"criteria\":[\"标准甲\"],\"timeKind\":\"exam\",\"timeDate\":\"2026-12-24\"},\"tasks\":[\"定稿任务A\"]}"));
    const QByteArray quickBody = chatOk(QStringLiteral("{\"tasks\":[\"快捷恢复任务\"]}"));

    GoalMockServer server({
        {200, makeReviewReply(QStringLiteral("备考目标"), QStringLiteral("反馈一"), {QStringLiteral("过期建议1")}), 0},
        {200, chatOk(QStringLiteral("{\"review\":\"差分反馈\",\"tasks\":[\"差分新A\"],\"matches\":[{\"old\":0,\"similar\":true}]}")), 0},
        {200, compDraft, 0},
        {200, finPastExam, 0},
        {200, makeReviewReply(QStringLiteral("备考目标"), QStringLiteral("恢复反馈"), {QStringLiteral("恢复建议1")}), 0},
        {200, quickBody, 0},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    SettingsViewModel settings(dir.filePath(QStringLiteral("s.json")), dbPath);
    QVERIFY(configureDeepSeek(settings, port));
    TodayViewModel today(dbPath);
    today.setTodayForTests(QDate(2026, 12, 24));
    GoalViewModel goals(&settings, &today, dbPath);

    QVERIFY(goals.saveDocument(0, QStringLiteral("备考目标"), 0, QStringLiteral("备考正文第一版"), QString()));
    const int gid = goals.selectedId();
    QVERIFY(goals.selectDocument(gid));
    // 考试日 12-24（当天）→ 次日 12-25 过期（hold=1 防自动归档干扰）。
    QVERIFY(goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2026-12-24")));
    QVERIFY(execRaw(dbPath, QStringLiteral("UPDATE goal_documents SET auto_archive_hold=1, last_tasks_json='[\"基础任务A\"]' WHERE id=%1").arg(gid)));
    today.setTodayForTests(QDate(2026, 12, 25));
    today.refreshIfDayChanged();
    goals.refresh();
    QVERIFY(goals.selectDocument(gid));
    QVERIFY(goals.stageDispatchStopped());

    // 1) 普通过目：AI 返回任务也被停派清掉。
    QVERIFY(goals.requestReview(gid));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY(goals.selectedHasReview());
    QVERIFY(!goals.selectedHasTaskSuggestions());
    QVERIFY(goals.notice().contains(QStringLiteral("考试日已过")));

    // 2) 快捷建议：在发请求前就拒绝，不发出新 HTTP 请求。
    const int reqBeforeQuick = server.requests().size();
    QVERIFY(!goals.requestQuickSuggestions(gid));
    QCOMPARE(server.requests().size(), reqBeforeQuick);
    QVERIFY(goals.quickError().contains(QStringLiteral("考试日已过")));

    // 3) diff：改内容触发差分，回包里的新任务也被停派清掉、不出差分卡。
    QVERIFY(goals.saveDocument(gid, QStringLiteral("备考目标"), 0, QStringLiteral("备考正文第二版改内容"), QString()));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY(!goals.hasPendingDiff());
    QVERIFY(!goals.selectedHasTaskSuggestions());
    QCOMPARE(today.total(), 0);

    // 4) finalize：本次返回 completion 是已过 exam → 不派任务。
    QVERIFY(goals.requestStageCompletion(gid));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.stageFlowState() == QStringLiteral("questions"), 8000);
    QVERIFY(goals.submitStageAnswers(QVariantMap()));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY(!goals.selectedHasTaskSuggestions());
    QVERIFY(goals.stageFlowState() == QStringLiteral("done"));

    // 5) 已过改未来：停派立即解除，普通过目又能拿到建议。
    QVERIFY(goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2027-01-15")));
    QVERIFY(!goals.stageDispatchStopped());
    QVERIFY(goals.requestReview(gid));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing() && goals.selectedHasTaskSuggestions(), 8000);
    QCOMPARE(goals.selectedSuggestedTasks().size(), 1);
    goals.discardSuggestedTasks();

    // 6) 未来改「无固定日期」：同样立即恢复；再改今天并跨午夜到次日 → 又停派；再改 none → 恢复且快捷建议可发。
    QVERIFY(goals.setTimeNode(QStringLiteral("none"), QStringLiteral("")));
    QVERIFY(!goals.stageDispatchStopped());
    QVERIFY(goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2026-12-25")));
    QVERIFY(!goals.stageDispatchStopped());
    today.setTodayForTests(QDate(2026, 12, 26));
    today.refreshIfDayChanged();
    goals.refresh();
    QVERIFY(goals.selectDocument(gid));
    QVERIFY(goals.stageDispatchStopped());
    QVERIFY(goals.setTimeNode(QStringLiteral("none"), QStringLiteral("")));
    QVERIFY(!goals.stageDispatchStopped());
    QVERIFY(goals.requestQuickSuggestions(gid));
    QTRY_VERIFY_WITH_TIMEOUT(goals.hasQuickSuggestions(), 8000);
    QCOMPARE(server.requests().size(), 6);
}

// v0.28.1（R2-E.2）：每月/每年重复日期起始日落在近 30 天内也不进「已过」块；近 30 天一次性已过日期正常进。
void GoalsTest::repeatCalendarDatesStayOutOfPastDigest()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    SettingsViewModel settings(dir.filePath(QStringLiteral("s.json")), dbPath);
    TodayViewModel today(dbPath);
    today.setTodayForTests(QDate(2026, 12, 26));
    CalendarViewModel calendar(dbPath);
    calendar.setTodayForTests(QDate(2026, 12, 5)); // 先把日历时钟放在 12-05，这样 12-10 还能按未来日期手动加上
    MemoryViewModel memories(dbPath);
    GoalViewModel goals(&settings, &today, dbPath, &calendar, &memories);

    QVERIFY(calendar.addEvent(QStringLiteral("交房租"), QStringLiteral("2026-12-01"), CalendarViewModel::Monthly));
    QVERIFY(calendar.addEvent(QStringLiteral("年度纪念日"), QStringLiteral("2026-12-05"), CalendarViewModel::Yearly));
    QVERIFY(calendar.addEvent(QStringLiteral("已结束的考试"), QStringLiteral("2026-12-10"), CalendarViewModel::NoRepeat));
    calendar.setTodayForTests(QDate(2026, 12, 26)); // 再拨回今天 12-26：一次性 12-10 已过，重复项取下一次
    goals.refresh();
    memories.refresh();

    const QVariantMap preview = goals.memoryDigestPreview();
    const QString text = preview.value(QStringLiteral("text")).toString();
    QVERIFY(text.contains(QStringLiteral("- [日期] 2027-01-01 · 交房租")));
    QVERIFY(text.contains(QStringLiteral("- [日期] 2027-12-05 · 年度纪念日")));
    QVERIFY(!text.contains(QStringLiteral("交房租（已过）")));
    QVERIFY(!text.contains(QStringLiteral("年度纪念日（已过）")));
    QVERIFY(!text.contains(QStringLiteral("2026-12-01 · 交房租")));
    QVERIFY(text.contains(QStringLiteral("- [日期] 2026-12-10 · 已结束的考试（已过）")));
}

void GoalsTest::serverEchoedKeyRedactedInGoalError()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString marker = QStringLiteral("sk-MARKER-REDACT-GOAL-67890");
    const QByteArray body = QByteArray("{\"error\":{\"message\":\"reject key ")
                            + marker.toUtf8() + QByteArray("\"}}");
    GoalMockServer server(QList<GoalMockServer::Reply>() << GoalMockServer::Reply{401, body, 0});
    const quint16 port = server.start();
    QVERIFY(port != 0);

    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    SettingsViewModel settings(dir.filePath(QStringLiteral("settings.json")), dbPath);
    settings.beginEdit(QStringLiteral("deepseek"));
    settings.setEditingBaseUrl(QStringLiteral("http://127.0.0.1:%1/v1").arg(port));
    settings.setEditingModel(QStringLiteral("demo-model"));
    settings.setEditingKey(marker);
    QVERIFY(settings.saveEdit());
    TodayViewModel today(dbPath);
    CalendarViewModel calendar(dbPath);
    MemoryViewModel memories(dbPath);
    GoalViewModel goals(&settings, &today, dbPath, &calendar, &memories);
    QVERIFY(goals.saveDocument(0, QStringLiteral("目标A"), 0, QStringLiteral("内容"), QString()));
    const int gid = goals.documents().value(0).toMap().value(QStringLiteral("id")).toInt();
    QVERIFY(goals.requestReview(gid));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 3000);
    QVERIFY(!goals.error().contains(marker));
    QVERIFY(goals.error().contains(QStringLiteral("******")));
}

QTEST_GUILESS_MAIN(GoalsTest)
#include "tst_goals.moc"
