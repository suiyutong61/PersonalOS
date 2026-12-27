#include <QtTest>
#include <QTemporaryDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QSharedPointer>
#include <QTimer>

#include "AppVersion.h"
#include "ReviewViewModel.h"
#include "SettingsViewModel.h"
#include "TodayViewModel.h"

// 本地 mock：模拟 OpenAI 兼容的 POST /chat/completions；按队列返回响应，并记录每个请求。
class MockChatServer : public QObject
{
    Q_OBJECT

public:
    struct Reply
    {
        int status = 200;
        QByteArray body;
        int delayMs = 0; // >0 时延迟回包，便于在途时模拟另一个写者
    };

    explicit MockChatServer(const QList<Reply> &replies)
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
    root.insert(QStringLiteral("id"), QStringLiteral("chatcmpl-test"));
    root.insert(QStringLiteral("object"), QStringLiteral("chat.completion"));
    root.insert(QStringLiteral("choices"), choices);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

static QByteArray chatWithFinish(const QString &content, const QString &finishReason)
{
    QJsonObject message;
    message.insert(QStringLiteral("role"), QStringLiteral("assistant"));
    message.insert(QStringLiteral("content"), content);
    QJsonObject choice;
    choice.insert(QStringLiteral("index"), 0);
    choice.insert(QStringLiteral("message"), message);
    choice.insert(QStringLiteral("finish_reason"), finishReason);
    QJsonArray choices;
    choices.append(choice);
    QJsonObject root;
    root.insert(QStringLiteral("choices"), choices);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

static QJsonObject requestJsonObject(const QByteArray &request)
{
    const int idx = request.indexOf("\r\n\r\n");
    if (idx < 0)
        return QJsonObject();
    return QJsonDocument::fromJson(request.mid(idx + 4)).object();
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
    settings.setEditingKey(QStringLiteral("sk-review-test"));
    return settings.saveEdit();
}

static int scalarCount(const QString &dbPath, const QString &sql)
{
    static int counter = 0;
    const QString conn = QStringLiteral("pose_review_check_%1").arg(++counter);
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
    const QString conn = QStringLiteral("pose_review_raw_%1").arg(++counter);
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

class ReviewTest : public QObject
{
    Q_OBJECT

private slots:
    void manualEndGeneratesAiLogAndClearsTasks();
    void overdueForcesAiLogAndClearsTasks();
    void overdueWithoutModelUsesLocalReportAndArchives();
    void settingsRefreshDoesNotAutoRetryOverdue();
    void allDoneButNotEndedIsForcedAtOverdue();
    void manualEndRequiresAllDone();
    void manualEndWithoutModelUsesLocalReportAndArchives();
    void manualAiFailureKeepsTasksAndAllowsRetry();
    void staleSnapshotRejectionRefreshesStateAndBlocksManualRetry();
    void overdueEmptyCycleRollsWithoutAi();
    void historyListsClosedCyclesAndArchivedTasks();
    void historySearchStatsAndSource();
    void aiTruncatedReportNeverSettles();
    void purposeFlowsIntoPromptLocalReportAndArchive();
    void actualRangeSearchAndReasonLabels();
    void manualFallbackAfterAiFailure();
    void reviewCrossMidnightRefusesStaleRangeAndCanRetry();
    void manualEarlyEndArchivesAndTruthfulReport();
    void configuredOverdueNoAutoAiAndCardChoices();
    void earlyEndRetryAndConfirmGuards();
    void serverEchoedKeyRedactedInReviewError();
};

// 手动结束 + AI 成功：报告存 unit_logs；本周期全部任务（含已完成）从 tasks 清空并归档到 cycle_archive；
// 新周期从当天起算（1st）；重新打开应用仍能看到同一份 AI 报告。
void ReviewTest::manualEndGeneratesAiLogAndClearsTasks()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));

    const QString aiReport = QStringLiteral("这三天把 A、B、C 三件事都做完了：第一天先做了 A，"
                                            "第二天又完成了 B 和 C。\n\n没有剩下的任务，本周期完整收尾。");
    MockChatServer server({MockChatServer::Reply{200, chatOk(aiReport)}});
    const quint16 port = server.start();
    QVERIFY(port != 0);

    SettingsViewModel settings(settingsPath, dbPath);
    QVERIFY(configureDeepSeek(settings, port));

    const QDate day1 = QDate::currentDate();
    const QDate day2 = day1.addDays(1);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(day1));
    QCOMPARE(today.todayOrdinalText(), QStringLiteral("1st"));
    QVERIFY(today.addTask(QStringLiteral("A")));
    QVERIFY(today.addTask(QStringLiteral("B")));
    QVERIFY(today.addTask(QStringLiteral("C")));
    // 任务写下来就落库（后台持久化），不是只存在界面内存里。
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 3);
    QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));

    QVERIFY(today.setTodayForTests(day2));
    QVERIFY(today.toggleTask(today.tasks().at(1).toMap().value(QStringLiteral("id")).toInt()));
    QVERIFY(today.toggleTask(today.tasks().at(2).toMap().value(QStringLiteral("id")).toInt()));
    QCOMPARE(today.done(), 3);
    QCOMPARE(today.total(), 3);
    const QString oldKey = today.unitKey();
    const QString oldRange = today.unitRangeLabel();
    const QString actualManualRange = QStringLiteral("%1/%2 – %3/%4")
            .arg(day1.month()).arg(day1.day()).arg(day2.month()).arg(day2.day());
    QCOMPARE(oldKey, day1.toString(Qt::ISODate));

    ReviewViewModel review(&today, &settings);
    QVERIFY(review.aiConfigured());
    QVERIFY(review.hasTasks());
    QVERIFY(review.allDone());
    QVERIFY(!review.overdue());
    QVERIFY(!review.hasClosed());
    QVERIFY(!review.hasLog());
    QVERIFY(!review.canRetry());
    QVERIFY(review.error().isEmpty());

    review.endCycle();
    QVERIFY(review.generating());
    QVERIFY(today.settling());
    QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && !review.generating(), 8000);
    QVERIFY(!today.settling());
    QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
    QVERIFY(review.hasClosed());
    QVERIFY(!review.canRetry());
    QCOMPARE(review.logText(), aiReport);
    QVERIFY(review.logModelLabel().contains(QStringLiteral("DeepSeek API")));
    QVERIFY(review.logModelLabel().contains(QStringLiteral("demo-model")));
    QVERIFY(!review.logGeneratedLabel().isEmpty());
    QCOMPARE(review.closedReason(), QStringLiteral("manual"));
    QCOMPARE(review.closedRangeLabel(), actualManualRange);

    // 新周期已经开启：今天 = 新周期 1st 日；盘点清零
    QVERIFY(today.unitKey() != oldKey);
    QCOMPARE(today.todayOrdinalText(), QStringLiteral("1st"));
    QCOMPARE(today.total(), 0);
    QCOMPARE(today.done(), 0);
    QVERIFY(!review.hasTasks());
    QVERIFY(!review.allDone());
    QCOMPARE(review.currentOrdinalText(), QStringLiteral("1st"));
    QCOMPARE(today.unitStart(), day2);
    QVERIFY(!today.overdue());

    // 请求内容校验
    QCOMPARE(server.requests().size(), 1);
    const QByteArray req = server.requests().at(0);
    QVERIFY(req.startsWith("POST /v1/chat/completions"));
    QVERIFY(req.contains("Authorization: Bearer sk-review-test"));
    QVERIFY(req.contains("\"model\":\"demo-model\""));
    QVERIFY(req.contains("\"stream\":false"));
    QVERIFY(req.contains("A（完成于 1st）"));
    QVERIFY(req.contains("B（完成于 2nd）"));
    QVERIFY(req.contains("C（完成于 2nd）"));
    QVERIFY(req.contains("已完成 3 条，未完成 0 条"));
    QVERIFY(req.contains("本周期任务已全部完成，用户主动结束本周期"));
    QVERIFY(req.contains("没有未完成的任务"));
    QCOMPARE(req.count("sk-review-test"), 1); // Key 只在 Authorization 头出现一次

    // 数据库：报告 1 份（键 = 旧周期键）；任务清空、归档 3 条（同一张 cycle_archive，按 cycle_key 区分）、没有本地汇总
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 3);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key = '")
                                   + oldKey + QStringLiteral("'")),
             3);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key = '")
                                   + oldKey + QStringLiteral("' AND done = 1 AND tag = '1st'")),
             1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key = '")
                                   + oldKey + QStringLiteral("' AND done = 1 AND tag = '2nd'")),
             2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral(
                                   "SELECT COUNT(*) FROM unit_logs WHERE unit_key = '")
                                   + oldKey + QStringLiteral("'")),
             1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral(
                                   "SELECT COUNT(*) FROM unit_logs WHERE unit_key = '")
                                   + oldKey
                                   + QStringLiteral("' AND model_label = 'DeepSeek API · demo-model'")),
             1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs WHERE content LIKE '%本地汇总%'")), 0);

    // 重新打开应用（新 VM 实例）：最近结束周期的 AI 日报仍在；新周期从 day2 起算
    SettingsViewModel settings2(settingsPath, dbPath);
    TodayViewModel today2(dbPath);
    QVERIFY(today2.setTodayForTests(day2));
    ReviewViewModel review2(&today2, &settings2);
    QVERIFY(review2.hasClosed());
    QVERIFY(review2.hasLog());
    QCOMPARE(review2.logText(), aiReport);
    QCOMPARE(review2.closedReason(), QStringLiteral("manual"));
    QCOMPARE(review2.closedRangeLabel(), actualManualRange);
    QCOMPARE(review2.currentOrdinalText(), QStringLiteral("1st"));
    QCOMPARE(today2.total(), 0);
}

// 逾期 + AI 成功：提示词必须写清做了/没做；结算后活跃任务清空（未完成项不带到新周期）、全部归档；
// 只留下 AI 日报。
void ReviewTest::overdueForcesAiLogAndClearsTasks()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));

    const QString overdueReport = QStringLiteral("这三天只完成了 A；B 和 C 没有做完。\n\n"
                                                 "本周期是逾期结算，未完成的是 B 和 C。");
    MockChatServer server({MockChatServer::Reply{200, chatOk(overdueReport)}});
    const quint16 port = server.start();
    QVERIFY(port != 0);

    SettingsViewModel settings(settingsPath, dbPath);
    QVERIFY(configureDeepSeek(settings, port));

    const QDate day1 = QDate::currentDate();
    const QDate day4 = day1.addDays(3); // 第 4 天：逾期
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(day1));
    QVERIFY(today.addTask(QStringLiteral("A")));
    QVERIFY(today.addTask(QStringLiteral("B")));
    QVERIFY(today.addTask(QStringLiteral("C")));
    QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));
    const QString oldKey = today.unitKey();
    const QString oldRange = today.unitRangeLabel();
    QCOMPARE(oldKey, day1.toString(Qt::ISODate));

    // 第 4 天才打开：逾期 → ReviewViewModel 构造后自动强制结算
    QVERIFY(today.setTodayForTests(day4));
    QVERIFY(today.overdue());
    QVERIFY(today.todayOrdinalText().isEmpty());

    ReviewViewModel review(&today, &settings);
    QVERIFY(review.overdue());
    // v0.30：配了模型且逾期时绝不自动调 AI，等用户在复盘处理卡上点「生成 AI 日报」；这里模拟用户点按钮。
    QTest::qWait(300);
    QCOMPARE(server.requests().size(), 0);
    QCOMPARE(today.total(), 3);
    QVERIFY(!review.hasLog());
    review.generateOverdueAiReport();
    QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && !review.generating(), 8000);
    QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
    QVERIFY(review.hasClosed());
    QVERIFY(!review.canRetry());
    QCOMPARE(review.closedReason(), QStringLiteral("overdue"));
    QCOMPARE(review.closedRangeLabel(), oldRange);
    QCOMPARE(review.logText(), overdueReport);
    QVERIFY(review.logModelLabel().contains(QStringLiteral("DeepSeek API")));
    QVERIFY(review.logModelLabel().contains(QStringLiteral("demo-model")));

    // 请求：逾期提示 + 明确写出做了/没做；不再告诉 AI 未完成项会带到新周期
    QCOMPARE(server.requests().size(), 1);
    const QByteArray req = server.requests().at(0);
    QVERIFY(req.contains("A（完成于 1st）"));
    QVERIFY(req.contains("B"));
    QVERIFY(req.contains("C"));
    QVERIFY(req.contains("结算方式：逾期强制结算"));
    QVERIFY(req.contains("已完成 1 条，未完成 2 条"));
    QVERIFY(req.contains("1st 完成 1 条，2nd 完成 0 条"));
    QVERIFY(req.contains("未完成项不能省略或含糊带过"));
    QVERIFY(req.contains("必须明确写出哪些任务完成了"));
    QVERIFY(req.contains("结算后任务清单不保留"));

    // 新周期：从第 4 天起算；活跃任务全部清除（B、C 不带到新周期），但 3 条都归档在 cycle_archive；只留 AI 日报
    QVERIFY(!today.overdue());
    QCOMPARE(today.unitStart(), day4);
    QCOMPARE(today.unitEnd(), day4.addDays(2));
    QCOMPARE(today.todayOrdinalText(), QStringLiteral("1st"));
    QVERIFY(today.unitKey() != oldKey);
    QVERIFY(today.unitKey().startsWith(day4.toString(Qt::ISODate) + QStringLiteral("#")));
    QCOMPARE(today.total(), 0);
    QCOMPARE(today.done(), 0);
    QVERIFY(today.tasks().isEmpty());
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 3);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key = '")
                                   + oldKey + QStringLiteral("'")),
             3);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key = '")
                                   + oldKey + QStringLiteral("' AND done = 1")),
             1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key = '")
                                   + oldKey + QStringLiteral("' AND done = 0")),
             2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key = '")
                                   + oldKey + QStringLiteral("' AND title IN ('B', 'C')")),
             2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs WHERE unit_key = '")
                                   + oldKey + QStringLiteral("'")),
             1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs WHERE content LIKE '%本地汇总%'")), 0);
}

// 逾期但没配模型：不调 AI，程序按任务清单整理简单日报（完成/未完成都列出），然后照常归档、清任务、开新周期。
void ReviewTest::overdueWithoutModelUsesLocalReportAndArchives()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));

    SettingsViewModel settings(settingsPath, dbPath); // 未配置任何 Key
    QVERIFY(settings.activeProviderId().isEmpty());

    const QDate day1 = QDate::currentDate();
    const QDate day4 = day1.addDays(3);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(day1));
    QVERIFY(today.addTask(QStringLiteral("完成第一章")));
    QVERIFY(today.addTask(QStringLiteral("写习题")));
    QVERIFY(today.addTask(QStringLiteral("整理错题")));
    QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));
    const QString oldKey = today.unitKey();

    QVERIFY(today.setTodayForTests(day4));
    ReviewViewModel review(&today, &settings);
    QVERIFY(!review.aiConfigured());
    QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && !review.generating(), 8000);
    QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
    QVERIFY(review.hasClosed());
    QCOMPARE(review.closedReason(), QStringLiteral("overdue"));
    QVERIFY(!review.canRetry());
    QVERIFY(review.logModelLabel().contains(QStringLiteral("本地简单日报")));
    QVERIFY(review.logModelLabel().contains(QStringLiteral("未配置模型")));
    // 简单日报：总数 + 完成/未完成 + 每一条都点名；多行标题仍算一条。
    QVERIFY2(review.logText().contains(QStringLiteral("共 3 条：完成 1 条，未完成 2 条。")),
             qPrintable(review.logText()));
    QVERIFY2(review.logText().contains(QStringLiteral("✓ 完成第一章（1st）")), qPrintable(review.logText()));
    QVERIFY2(review.logText().contains(QStringLiteral("○ 写习题")), qPrintable(review.logText()));
    QVERIFY2(review.logText().contains(QStringLiteral("○ 整理错题")), qPrintable(review.logText()));
    QVERIFY2(review.logText().contains(QStringLiteral("未完成（2 条）：")), qPrintable(review.logText()));
    QVERIFY2(review.logText().contains(QStringLiteral("不是 AI 写的")), qPrintable(review.logText()));
    QCOMPARE(review.historyTotal(), 1);
    QVERIFY(review.history().at(0).toMap().value(QStringLiteral("modelLabel")).toString()
            == review.logModelLabel());
    QVERIFY(today.unitKey() != oldKey);
    QVERIFY(!today.overdue());
    QCOMPARE(today.total(), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 3);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key = '")
                                   + oldKey + QStringLiteral("'")),
             3);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs WHERE unit_key = '")
                                   + oldKey + QStringLiteral("'")),
             1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs WHERE model_label = '本地简单日报（未配置模型）'")), 1);
}

// 逾期 + 401 失败后：只刷新设置列表（打开设置页/模型页）不能重复调 API；真的改了模型配置才自动重试。
void ReviewTest::settingsRefreshDoesNotAutoRetryOverdue()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));

    const QString report = QStringLiteral("这三天完成了 A，B 和 C 还没有做完。");
    MockChatServer server({
            MockChatServer::Reply{401, httpError(401, QStringLiteral("invalid api key"))},
            MockChatServer::Reply{200, chatOk(report)},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    SettingsViewModel settings(settingsPath, dbPath);
    QVERIFY(configureDeepSeek(settings, port, QStringLiteral("demo-model")));

    const QDate day1 = QDate::currentDate();
    const QDate day4 = day1.addDays(3);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(day1));
    QVERIFY(today.addTask(QStringLiteral("A")));
    QVERIFY(today.addTask(QStringLiteral("B")));
    QVERIFY(today.addTask(QStringLiteral("C")));
    QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));
    const QString oldKey = today.unitKey();

    QVERIFY(today.setTodayForTests(day4));
    ReviewViewModel review(&today, &settings);
    // v0.30：配了模型时逾期不会自动发请求；用户点「生成 AI 日报」才发一次（这里先触发 401 失败）。
    QTest::qWait(250);
    QCOMPARE(server.requests().size(), 0);
    review.generateOverdueAiReport();
    QTRY_VERIFY_WITH_TIMEOUT(!review.generating() && !review.error().isEmpty(), 8000);
    QVERIFY2(review.error().contains(QStringLiteral("HTTP 401")), qPrintable(review.error()));
    QCOMPARE(server.requests().size(), 1);
    QVERIFY(review.canRetry());
    QCOMPARE(today.total(), 3);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 0);

    // 打开设置页 / 模型页会调 Settings.refresh() → providersChanged；配置没变，不能再次请求
    settings.refresh();
    settings.refresh();
    QTest::qWait(200);
    QCOMPARE(server.requests().size(), 1);
    QVERIFY(review.error().contains(QStringLiteral("HTTP 401")));
    QVERIFY(review.canRetry());
    QVERIFY(!review.generating());
    QCOMPARE(today.total(), 3);
    QVERIFY(today.unitKey() == oldKey);

    // 真的改了模型名（当前配置变化）→ 新规则下也不会自动调 AI，仍由用户点「生成 AI 日报」再试；成功后结算。
    QVERIFY(configureDeepSeek(settings, port, QStringLiteral("demo-model-2")));
    QTest::qWait(250);
    QCOMPARE(server.requests().size(), 1);
    review.generateOverdueAiReport();
    QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && !review.generating(), 8000);
    QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
    QCOMPARE(review.closedReason(), QStringLiteral("overdue"));
    QCOMPARE(review.logText(), report);
    QCOMPARE(server.requests().size(), 2);
    QVERIFY(server.requests().at(1).contains("\"model\":\"demo-model-2\""));
    QVERIFY(!review.canRetry());
    QVERIFY(today.unitKey() != oldKey);
    QCOMPARE(today.total(), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key = '")
                                   + oldKey + QStringLiteral("'")),
             3);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 1);
}

// 全部完成但没主动结束 → 逾期照样强制调 AI 生成；成功后任务清空、开新周期。
void ReviewTest::allDoneButNotEndedIsForcedAtOverdue()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));

    const QString report = QStringLiteral("这三天把背单词和做阅读都做完了，没有剩下未完成的任务。");
    MockChatServer server({MockChatServer::Reply{200, chatOk(report)}});
    const quint16 port = server.start();
    QVERIFY(port != 0);
    SettingsViewModel settings(settingsPath, dbPath);
    QVERIFY(configureDeepSeek(settings, port));

    const QDate day1 = QDate::currentDate();
    const QDate day4 = day1.addDays(3);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(day1));
    QVERIFY(today.addTask(QStringLiteral("背单词")));
    QVERIFY(today.addTask(QStringLiteral("做阅读")));
    QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));
    QVERIFY(today.toggleTask(today.tasks().at(1).toMap().value(QStringLiteral("id")).toInt()));
    QCOMPARE(today.done(), 2);
    QCOMPARE(today.total(), 2);

    // 用户完成了全部任务，但没有主动点“结束本周期” → 逾期后自动强制生成
    QVERIFY(today.setTodayForTests(day4));
    ReviewViewModel review(&today, &settings);
    QVERIFY(review.aiConfigured());
    // v0.30：配了模型时逾期不会自动调 AI（全部完成但没主动结束也一样）；模拟用户点「生成 AI 日报」。
    QTest::qWait(300);
    QCOMPARE(server.requests().size(), 0);
    QCOMPARE(today.total(), 2);
    review.generateOverdueAiReport();
    QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && !review.generating(), 8000);
    QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
    QVERIFY(review.hasClosed());
    QCOMPARE(review.closedReason(), QStringLiteral("overdue"));
    QCOMPARE(review.logText(), report);
    QCOMPARE(server.requests().size(), 1);
    const QByteArray req = server.requests().at(0);
    QVERIFY(req.contains("已完成 2 条，未完成 0 条"));
    QVERIFY(req.contains("结算方式：逾期强制结算"));
    // 全部完成但未主动结束：不能再自称“未全部完成”，也不能要求 AI 点名未完成项/还剩哪些没做
    QVERIFY(req.contains("用户没有主动结束本周期，但全部任务已完成"));
    QVERIFY(req.contains("并明确说明没有未完成的任务"));
    QVERIFY2(!req.contains("未全部完成"), req.constData());
    QVERIFY2(!req.contains("还剩哪些没做"), req.constData());
    QVERIFY2(!req.contains("未完成的任务要逐一点名"), req.constData());

    // 活跃任务清空、归档保留、开新周期
    QCOMPARE(today.total(), 0);
    QCOMPARE(today.unitStart(), day4);
    QCOMPARE(today.todayOrdinalText(), QStringLiteral("1st"));
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 1);
}

void ReviewTest::manualEndRequiresAllDone()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate::currentDate()));
    QVERIFY(today.addTask(QStringLiteral("A")));
    QVERIFY(today.addTask(QStringLiteral("B")));
    QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));

    ReviewViewModel review(&today, &settings);
    QVERIFY(review.hasTasks());
    QVERIFY(!review.allDone());
    QVERIFY(!review.hasClosed());
    review.endCycle();
    QVERIFY(!review.generating());
    QVERIFY(!review.hasClosed());
    QVERIFY(!review.hasLog());
    QVERIFY(!review.canRetry()); // 条件不满足不是“生成失败”，不给重试按钮
    QVERIFY(review.error().contains(QStringLiteral("全部完成")));
    QCOMPARE(today.total(), 2);
    QCOMPARE(today.done(), 1);
    QVERIFY(today.unitKey() == QDate::currentDate().toString(Qt::ISODate));

    // 把 B 也做完 → 可以结束；没配模型：程序整理简单日报，照常归档、清任务、开新周期
    QVERIFY(today.toggleTask(today.tasks().at(1).toMap().value(QStringLiteral("id")).toInt()));
    QVERIFY(review.allDone());
    QVERIFY(review.error().isEmpty()); // 条件已满足，旧的“还有未完成”提示自动消失
    review.endCycle();
    QVERIFY(!review.generating());
    QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
    QVERIFY(review.hasClosed());
    QVERIFY(review.hasLog());
    QVERIFY(!review.canRetry());
    QCOMPARE(review.closedReason(), QStringLiteral("manual"));
    QVERIFY(review.logModelLabel().contains(QStringLiteral("本地简单日报")));
    QVERIFY(review.logText().contains(QStringLiteral("共 2 条：完成 2 条，未完成 0 条。")));
    QVERIFY(review.logText().contains(QStringLiteral("✓ A（1st）")));
    QVERIFY(review.logText().contains(QStringLiteral("✓ B（1st）")));
    QVERIFY(review.logText().contains(QStringLiteral("未完成（0 条）：\n（无）")));
    QCOMPARE(today.total(), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 1);

    // 空单：不能手动结束
    QTemporaryDir dir2;
    QVERIFY(dir2.isValid());
    const QString db2 = dir2.filePath(QStringLiteral("pose2.db"));
    TodayViewModel emptyToday(db2);
    QVERIFY(emptyToday.setTodayForTests(QDate::currentDate()));
    SettingsViewModel settings2(dir2.filePath(QStringLiteral("settings2.json")), db2);
    ReviewViewModel emptyReview(&emptyToday, &settings2);
    QVERIFY(!emptyReview.hasTasks());
    emptyReview.endCycle();
    QVERIFY(!emptyReview.generating());
    QVERIFY(!emptyReview.hasClosed());
    QVERIFY(emptyReview.error().contains(QStringLiteral("还没有任务")));
    QVERIFY(!emptyReview.canRetry());
}

// 手动结束但没配模型：程序按任务清单整理简单日报，然后归档、清任务、开新周期。
void ReviewTest::manualEndWithoutModelUsesLocalReportAndArchives()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate::currentDate()));
    QVERIFY(today.addTask(QStringLiteral("整理笔记\n补一句")));
    QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));
    const QString oldKey = today.unitKey();
    const QString oldRange = today.unitRangeLabel();

    ReviewViewModel review(&today, &settings);
    QVERIFY(review.allDone());
    QVERIFY(!review.aiConfigured());
    review.endCycle();
    QVERIFY(!review.generating());
    QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
    QVERIFY(review.hasLog());
    QVERIFY(review.hasClosed());
    QVERIFY(!review.canRetry());
    QCOMPARE(review.closedReason(), QStringLiteral("manual"));
    {
        const QDate startDay = QDate::fromString(oldKey.left(10), Qt::ISODate);
        QCOMPARE(review.closedRangeLabel(),
                 QStringLiteral("%1/%2 – %3/%4").arg(startDay.month()).arg(startDay.day())
                     .arg(startDay.month()).arg(startDay.day()));
    }
    QCOMPARE(review.logModelLabel(), QStringLiteral("本地简单日报（未配置模型）"));
    QVERIFY(review.logText().contains(QStringLiteral("三日任务清单（")));
    QVERIFY(review.logText().contains(QStringLiteral("共 1 条：完成 1 条，未完成 0 条。")));
    QVERIFY2(review.logText().contains(QStringLiteral("✓ 整理笔记\n  补一句（1st）")),
             qPrintable(review.logText()));
    QVERIFY(review.logText().contains(QStringLiteral("未完成（0 条）：\n（无）")));
    QVERIFY(review.logText().contains(QStringLiteral("由 POSE 直接按任务清单整理，不是 AI 写的")));
    QVERIFY(!review.logGeneratedLabel().isEmpty());
    QCOMPARE(review.historyTotal(), 1);
    QCOMPARE(review.history().at(0).toMap().value(QStringLiteral("modelLabel")).toString(),
             review.logModelLabel());
    QCOMPARE(today.total(), 0);
    QVERIFY(today.unitKey() != oldKey);
    QCOMPARE(today.todayOrdinalText(), QStringLiteral("1st"));
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key = '")
                                   + oldKey + QStringLiteral("' AND title = '整理笔记\n补一句'")),
             1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs WHERE unit_key = '")
                                   + oldKey + QStringLiteral("' AND content LIKE '%整理笔记%' AND model_label = '本地简单日报（未配置模型）'")),
             1);
}

// AI 失败（HTTP 401 / 返回空 choices）：不本地兜底、不结算、任务保留；
// 每次失败都可重试，直到 AI 成功才清任务、归档、开新周期。
void ReviewTest::manualAiFailureKeepsTasksAndAllowsRetry()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    const QString aiReport = QStringLiteral("这三天完成了做一套题，没有剩下未完成的任务。");
    MockChatServer server({
            MockChatServer::Reply{401, httpError(401, QStringLiteral("invalid api key"))},
            MockChatServer::Reply{200, QByteArrayLiteral("{\"choices\":[]}")},
            MockChatServer::Reply{200, chatOk(aiReport)},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    SettingsViewModel settings(settingsPath, dbPath);
    QVERIFY(configureDeepSeek(settings, port));
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate::currentDate()));
    QVERIFY(today.addTask(QStringLiteral("做一套题")));
    QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));
    const QString oldKey = today.unitKey();

    ReviewViewModel review(&today, &settings);
    QVERIFY(review.aiConfigured());
    QVERIFY(review.allDone());

    // 第 1 次：401 → 不结算、不兜底
    review.endCycle();
    QTRY_VERIFY_WITH_TIMEOUT(!review.generating() && !review.error().isEmpty(), 8000);
    QVERIFY2(review.error().contains(QStringLiteral("AI 日报生成失败")), qPrintable(review.error()));
    QVERIFY2(review.error().contains(QStringLiteral("API Key 无效或无权限")), qPrintable(review.error()));
    QVERIFY2(review.error().contains(QStringLiteral("HTTP 401")), qPrintable(review.error()));
    QVERIFY(!review.hasLog());
    QVERIFY(!review.hasClosed());
    QVERIFY(review.canRetry());
    QCOMPARE(today.total(), 1);
    QVERIFY(today.unitKey() == oldKey);
    QVERIFY(!today.settling());
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 0);
    QCOMPARE(server.requests().size(), 1);
    QVERIFY(server.requests().at(0).contains("Authorization: Bearer sk-review-test"));

    // 第 2 次：200 但 choices 为空 → 也算失败，不保存空报告
    review.retryGeneration();
    QTRY_VERIFY_WITH_TIMEOUT(!review.generating()
                                     && review.error().contains(QStringLiteral("模型没有返回内容")),
                             8000);
    QVERIFY(!review.hasLog());
    QVERIFY(!review.hasClosed());
    QVERIFY(review.canRetry());
    QCOMPARE(today.total(), 1);
    QVERIFY(today.unitKey() == oldKey);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 0);
    QCOMPARE(server.requests().size(), 2);

    // 第 3 次：成功 → 才清任务、开新周期、存 AI 报告
    review.retryGeneration();
    QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && !review.generating(), 8000);
    QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
    QVERIFY(review.hasClosed());
    QCOMPARE(review.closedReason(), QStringLiteral("manual"));
    QCOMPARE(review.logText(), aiReport);
    QVERIFY(review.logModelLabel().contains(QStringLiteral("DeepSeek API")));
    QVERIFY(review.logModelLabel().contains(QStringLiteral("demo-model")));
    QVERIFY(!review.canRetry());
    QCOMPARE(server.requests().size(), 3);
    QCOMPARE(today.total(), 0);
    QVERIFY(today.unitKey() != oldKey);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key = '")
                                   + oldKey + QStringLiteral("' AND title = '做一套题'")),
             1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs WHERE unit_key = '")
                                   + oldKey + QStringLiteral("' AND content = '")
                                   + aiReport + QStringLiteral("'")),
             1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs WHERE content LIKE '%本地汇总%'")), 0);
}

// 结算被拒（在途任务变了）后：Today 必须重新读库，Review 不能拿过期 allDone 允许 manual 重试。
// 另一连接在请求在途时把 A 撤销完成（条数不变）；旧快照被拒后立即 retryGeneration 不应再请求或结算。
void ReviewTest::staleSnapshotRejectionRefreshesStateAndBlocksManualRetry()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    const QString report = QStringLiteral("A 和 B 都完成了，没有未完成的任务。");
    MockChatServer server({MockChatServer::Reply{200, chatOk(report), 800}});
    const quint16 port = server.start();
    QVERIFY(port != 0);
    SettingsViewModel settings(settingsPath, dbPath);
    QVERIFY(configureDeepSeek(settings, port));

    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate::currentDate()));
    QVERIFY(today.addTask(QStringLiteral("A")));
    QVERIFY(today.addTask(QStringLiteral("B")));
    QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));
    QVERIFY(today.toggleTask(today.tasks().at(1).toMap().value(QStringLiteral("id")).toInt()));
    QCOMPARE(today.done(), 2);
    QCOMPARE(today.total(), 2);
    const QString oldKey = today.unitKey();

    ReviewViewModel review(&today, &settings);
    QVERIFY(review.allDone());
    review.endCycle();
    QVERIFY(review.generating());
    QVERIFY(today.settling());
    // 等请求到达 mock（此时快照已取、回包延迟 400ms 在途），再用第二连接把 A 撤销完成
    QTRY_VERIFY_WITH_TIMEOUT(server.requests().size() == 1, 3000);
    QVERIFY(execRaw(dbPath, QStringLiteral(
        "UPDATE tasks SET done_at = NULL, done_day = NULL WHERE title = 'A'")));

    QTRY_VERIFY_WITH_TIMEOUT(!review.generating(), 8000);
    QVERIFY(!today.settling());
    // 旧快照被拒：没有日志、没有归档、没有结算；Today 缓存刷新为真实 done=1
    QVERIFY(!review.hasLog());
    QVERIFY(!review.hasClosed());
    QVERIFY(!review.allDone());
    QVERIFY(!review.canRetry()); // 已不满足 manual 条件：不提供“按全部完成重试”
    QVERIFY(!review.overdue());
    QCOMPARE(today.total(), 2);
    QCOMPARE(today.done(), 1);
    QVERIFY2(today.error().contains(QStringLiteral("发生了变化")), qPrintable(today.error()));
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 2);
    QVERIFY(today.unitKey() == oldKey);

    // 立即点重试：不满足条件，不应再发请求，更不能把未完成当“全部完成”结算
    review.retryGeneration();
    QTest::qWait(300);
    QCOMPARE(server.requests().size(), 1);
    QVERIFY(!review.generating());
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 0);
    QCOMPARE(today.total(), 2);
    QCOMPARE(today.done(), 1);
    QVERIFY(today.unitKey() == oldKey);
    QVERIFY(!review.hasLog());
}

// 逾期但本周期没有任务：不调 AI、不出报告，只把周期起点滚到今天。
void ReviewTest::overdueEmptyCycleRollsWithoutAi()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    MockChatServer server({}); // 不应该被调用
    const quint16 port = server.start();
    QVERIFY(port != 0);
    SettingsViewModel settings(settingsPath, dbPath);
    QVERIFY(configureDeepSeek(settings, port));

    const QDate day1 = QDate::currentDate();
    const QDate day4 = day1.addDays(3);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(day1));
    const QString oldKey = today.unitKey();
    QVERIFY(today.setTodayForTests(day4));
    QVERIFY(today.overdue());
    QCOMPARE(today.total(), 0);

    ReviewViewModel review(&today, &settings);
    QVERIFY(review.overdue());
    QTRY_VERIFY_WITH_TIMEOUT(!today.overdue(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!review.generating(), 3000);
    QVERIFY(today.unitKey() != oldKey);
    QCOMPARE(today.unitStart(), day4);
    QCOMPARE(today.todayOrdinalText(), QStringLiteral("1st"));
    QVERIFY(!review.hasLog());
    QVERIFY(!review.hasClosed());
    QVERIFY(review.error().isEmpty());
    QVERIFY(!review.canRetry());
    QCOMPARE(today.total(), 0);
    QCOMPARE(server.requests().size(), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
}

// v0.14：往期日报列表（只读）——两次结算后 history 有 2 条；点选可看该周期日报全文与归档任务；不改周期状态。
void ReviewTest::historyListsClosedCyclesAndArchivedTasks()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    const QString report1 = QStringLiteral("第一份 AI 日报：都做完了。");
    const QString report2 = QStringLiteral("第二份 AI 日报：也做完了。");
    const QString report3 = QStringLiteral("第三份 AI 日报：三天三连。");
    MockChatServer server({
            MockChatServer::Reply{200, chatOk(report1)},
            MockChatServer::Reply{200, chatOk(report2)},
            MockChatServer::Reply{200, chatOk(report3)},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    SettingsViewModel settings(settingsPath, dbPath);
    QVERIFY(configureDeepSeek(settings, port));

    TodayViewModel today(dbPath);
    const QDate d1 = QDate::currentDate();
    QVERIFY(today.setTodayForTests(d1)); // store 初始化把 anchor 设为当前日期；同日结束 → key d1 与 d1#1
    QVERIFY(today.addTask(QStringLiteral("A1")));
    QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));
    ReviewViewModel review(&today, &settings);
    QVERIFY(!review.hasHistory());
    QCOMPARE(review.historyCount(), 0);
    review.endCycle();
    QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && !review.generating(), 8000);
    QVERIFY(review.error().isEmpty());
    QCOMPARE(review.historyCount(), 1); // 只有一个已结束周期 → 不显示「往期」（需要 >1）

    // 第二个周期（同一天再结束一次 → key 2026-12-17#1）
    QVERIFY(today.addTask(QStringLiteral("B1")));
    QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));
    QVERIFY(review.allDone());
    review.endCycle();
    QTRY_VERIFY_WITH_TIMEOUT(review.generating() == false && server.requests().size() == 2 && review.logText() == report2, 8000);
    QVERIFY(review.error().isEmpty());
    QCOMPARE(review.historyCount(), 2);
    QVERIFY(review.hasHistory());
    // 最新在前：第一项是第二次（report2）
    QVariantList hist = review.history();
    QCOMPARE(hist.at(0).toMap().value(QStringLiteral("key")).toString(), today.lastClosedKey());
    QCOMPARE(hist.at(1).toMap().value(QStringLiteral("key")).toString(), d1.toString(Qt::ISODate));
    QVERIFY(hist.at(0).toMap().value(QStringLiteral("summary")).toString().contains(QStringLiteral("第二份")));
    // 未选中任何项时
    QVERIFY(!review.hasSelectedHistory());
    QVERIFY(review.selectedHistoryText().isEmpty());
    // 选中第 2 条（旧周期，「2026-12-17」）→ 看到 report1 与归档任务 A1（已完成 1st）
    review.selectHistory(2);
    QVERIFY(review.hasSelectedHistory());
    QCOMPARE(review.selectedHistoryKey(), d1.toString(Qt::ISODate));
    QCOMPARE(review.selectedHistoryText(), report1);
    QVERIFY(review.selectedHistoryRangeLabel().contains(QStringLiteral(" – ")));
    QVERIFY(review.selectedHistoryModelLabel().contains(QStringLiteral("demo-model")));
    QVERIFY(!review.selectedHistoryGeneratedLabel().isEmpty());
    QCOMPARE(review.selectedHistoryTasks().size(), 1);
    QVERIFY(review.selectedHistoryTasks().at(0).toMap().value(QStringLiteral("done")).toBool());
    QCOMPARE(review.selectedHistoryTasks().at(0).toMap().value(QStringLiteral("tag")).toString(), QStringLiteral("1st"));
    // 选中第 1 条 → report2 与 B1
    review.selectHistory(1);
    QCOMPARE(review.selectedHistoryText(), report2);
    QCOMPARE(review.selectedHistoryTasks().size(), 1);
    QCOMPARE(review.selectedHistoryTasks().at(0).toMap().value(QStringLiteral("title")).toString(), QStringLiteral("B1"));
    // 刷新后仍保留选中的 key（重建列表不丢）
    review.refresh();
    QVERIFY(review.hasSelectedHistory());
    QCOMPARE(review.selectedHistoryText(), report2);
    // 越界 / 0 → 取消选择
    review.selectHistory(99);
    QVERIFY(!review.hasSelectedHistory());
    review.selectHistory(1);
    review.selectHistory(0);
    QVERIFY(!review.hasSelectedHistory());
    // 只读：历史查询不改变当前周期状态与数据库计数
    QCOMPARE(today.total(), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 2);

    // 选中旧周期（id=2，key=d1）后再结算一个新周期 → 新日报排在最前，旧选中 id 漂到 3 且 key 保持、全文仍是 report1。
    QVERIFY(today.addTask(QStringLiteral("C1")));
    QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));
    review.selectHistory(2);
    QCOMPARE(review.selectedHistoryKey(), d1.toString(Qt::ISODate));
    review.endCycle();
    QTRY_VERIFY_WITH_TIMEOUT(!review.generating() && server.requests().size() == 3, 8000);
    QCOMPARE(review.historyCount(), 3);
    QVERIFY(review.hasSelectedHistory());
    QCOMPARE(review.selectedHistoryId(), 3);
    QCOMPARE(review.selectedHistoryKey(), d1.toString(Qt::ISODate));
    QCOMPARE(review.selectedHistoryText(), report1);

    // 纯空白 content 的 unit_logs 行不进列表；同 generated_at 时按 unit_key 倒序（#2 在 #1 前）。
    QVERIFY(execRaw(dbPath, QStringLiteral(
        "INSERT INTO unit_logs(unit_key,content,model_label,generated_at,source_sig) VALUES('2026-12-10','   \n ','x','2030-01-01T00:00:00Z','')")));
    QVERIFY(execRaw(dbPath, QStringLiteral(
        "INSERT INTO unit_logs(unit_key,content,model_label,generated_at,source_sig) VALUES('2026-12-11','同日较早','x','2030-02-02T00:00:00Z','')")));
    QVERIFY(execRaw(dbPath, QStringLiteral(
        "INSERT INTO unit_logs(unit_key,content,model_label,generated_at,source_sig) VALUES('2026-12-11#2','同日较新','x','2030-02-02T00:00:00Z','')")));
    review.refresh();
    QCOMPARE(review.historyCount(), 5); // 原 3 + 2（空白那条不算）
    QVariantList h2 = review.history();
    QCOMPARE(h2.at(0).toMap().value(QStringLiteral("key")).toString(), QStringLiteral("2026-12-11#2"));
    QCOMPARE(h2.at(1).toMap().value(QStringLiteral("key")).toString(), QStringLiteral("2026-12-11"));
    for (const QVariant &v : h2)
        QVERIFY(v.toMap().value(QStringLiteral("key")).toString() != QStringLiteral("2026-12-10"));
}

// v0.20：往期日报增强——每条带完成数/总数；搜索匹配日报正文或归档任务标题；归档行记来源（助手生成）。
void ReviewTest::historySearchStatsAndSource()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    const QString report1 = QStringLiteral("第一份 AI 日报：开局不错。");
    const QString report2 = QStringLiteral("第二份 AI 日报：继续推进。");
    const QString report3 = QStringLiteral("第三份 AI 日报：逾期收尾。");
    MockChatServer server({
            MockChatServer::Reply{200, chatOk(report1)},
            MockChatServer::Reply{200, chatOk(report2)},
            MockChatServer::Reply{200, chatOk(report3)},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    SettingsViewModel settings(settingsPath, dbPath);
    QVERIFY(configureDeepSeek(settings, port));
    TodayViewModel today(dbPath);
    const QDate d1 = QDate::currentDate();
    QVERIFY(today.setTodayForTests(d1));

    auto completeAll = [&today]() {
        for (const QVariant &v : today.tasks()) {
            const QVariantMap m = v.toMap();
            if (!m.value(QStringLiteral("done")).toBool()) {
                if (!today.toggleTask(m.value(QStringLiteral("id")).toInt()))
                    return false;
            }
        }
        return true;
    };

    // 周期 1：手写「背单词」+ 助手「AI 建议：做一套阅读」→ 全部完成 → 结束
    QVERIFY(today.addTask(QStringLiteral("背单词")));
    QCOMPARE(today.addAssistantTasks(QStringList{QStringLiteral("AI 建议：做一套阅读")}), 1);
    QVERIFY(completeAll());
    ReviewViewModel review(&today, &settings);
    review.endCycle();
    QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && !review.generating() && server.requests().size() == 1, 8000);
    QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
    const QString key1 = review.history().value(0).toMap().value(QStringLiteral("key")).toString();
    QVERIFY(!key1.isEmpty());

    // 周期 2：手写「写作」+ 助手「AI 建议：刷题」→ 全部完成 → 结束
    QVERIFY(today.addTask(QStringLiteral("写作")));
    QCOMPARE(today.addAssistantTasks(QStringList{QStringLiteral("AI 建议：刷题")}), 1);
    QVERIFY(completeAll());
    review.endCycle();
    QTRY_VERIFY_WITH_TIMEOUT(!review.generating() && server.requests().size() == 2 && review.logText() == report2, 8000);
    QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
    const QString key2 = review.history().value(0).toMap().value(QStringLiteral("key")).toString();
    QVERIFY(!key2.isEmpty() && key2 != key1);

    QCOMPARE(review.historyTotal(), 2);
    QCOMPARE(review.historyCount(), 2);
    QVariantMap h0 = review.history().at(0).toMap();
    QVariantMap h1 = review.history().at(1).toMap();
    QCOMPARE(h0.value(QStringLiteral("key")).toString(), key2);
    QCOMPARE(h1.value(QStringLiteral("key")).toString(), key1);
    QCOMPARE(h0.value(QStringLiteral("doneCount")).toInt(), 2);
    QCOMPARE(h0.value(QStringLiteral("totalCount")).toInt(), 2);
    QCOMPARE(h1.value(QStringLiteral("doneCount")).toInt(), 2);
    QCOMPARE(h1.value(QStringLiteral("totalCount")).toInt(), 2);

    // 归档行记来源：2 条 assistant + 2 条 manual；旧行（无来源）不会出现在这里
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE source = 'assistant'")), 2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE source = 'manual'")), 2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE source = ''")), 0);

    // 选中旧周期 → 归档任务带 assistant 标志（助手生成 / 手写可区分）
    review.selectHistory(2);
    QVERIFY(review.hasSelectedHistory());
    QCOMPARE(review.selectedHistoryKey(), key1);
    const QVariantList t1 = review.selectedHistoryTasks();
    QCOMPARE(t1.size(), 2);
    bool sawAssistant = false;
    bool sawManual = false;
    for (const QVariant &v : t1) {
        const QVariantMap m = v.toMap();
        const bool asst = m.value(QStringLiteral("assistant")).toBool();
        if (m.value(QStringLiteral("title")).toString().contains(QStringLiteral("AI 建议"))) {
            QVERIFY(asst);
            QCOMPARE(m.value(QStringLiteral("source")).toString(), QStringLiteral("assistant"));
            sawAssistant = true;
        } else {
            QVERIFY(!asst);
            QCOMPARE(m.value(QStringLiteral("source")).toString(), QStringLiteral("manual"));
            sawManual = true;
        }
    }
    QVERIFY(sawAssistant && sawManual);

    // 搜归档任务标题：「阅读」只命中周期 1；选中的 key 还在就保留
    review.setHistoryQuery(QStringLiteral("阅读"));
    QCOMPARE(review.historyQuery(), QStringLiteral("阅读"));
    QCOMPARE(review.historyTotal(), 2);
    QCOMPARE(review.historyCount(), 1);
    QCOMPARE(review.history().at(0).toMap().value(QStringLiteral("key")).toString(), key1);
    QVERIFY(review.hasSelectedHistory());
    QCOMPARE(review.selectedHistoryKey(), key1);
    // 搜日报正文：「继续推进」只命中周期 2；选中项被过滤掉 → 不选
    review.setHistoryQuery(QStringLiteral("继续推进"));
    QCOMPARE(review.historyCount(), 1);
    QCOMPARE(review.history().at(0).toMap().value(QStringLiteral("key")).toString(), key2);
    QVERIFY(!review.hasSelectedHistory());
    // 首尾空格会 trim；无匹配 → 0 条，但总数仍是 2
    review.setHistoryQuery(QStringLiteral("  阅读  "));
    QCOMPARE(review.historyQuery(), QStringLiteral("阅读"));
    QCOMPARE(review.historyCount(), 1);
    review.setHistoryQuery(QStringLiteral("不存在的关键词"));
    QCOMPARE(review.historyCount(), 0);
    QCOMPARE(review.historyTotal(), 2);
    QVERIFY(!review.hasHistory());
    // 清空搜索 → 全部回来
    review.setHistoryQuery(QStringLiteral(""));
    QCOMPARE(review.historyCount(), 2);
    QCOMPARE(review.historyTotal(), 2);
    // v0.22 修复：日期也能搜——两轮都覆盖今天（d1），所以搜今天的「几号 / 月/日 / 年月日」都该出 2 条；
    // 不在周期里的完整日期 → 0 条。
    {
        const QString dayNum = QString::number(d1.day());
        review.setHistoryQuery(dayNum);
        QCOMPARE(review.historyCount(), 2);
        review.setHistoryQuery(d1.toString(QStringLiteral("M/d")));
        QCOMPARE(review.historyCount(), 2);
        review.setHistoryQuery(d1.toString(QStringLiteral("M月d日")));
        QCOMPARE(review.historyCount(), 2);
        review.setHistoryQuery(d1.toString(Qt::ISODate));
        QCOMPARE(review.historyCount(), 2);
        review.setHistoryQuery(d1.addDays(10).toString(QStringLiteral("M/d")));
        QCOMPARE(review.historyCount(), 0);
        review.setHistoryQuery(QStringLiteral(""));
        QCOMPARE(review.historyCount(), 2);
    }
    // 只读：搜索/查看不改变当前周期与数据
    QCOMPARE(today.total(), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 4);

    // 周期 3：1 条做完 + 1 条没做 → 到第 4 天逾期自动结算 → doneCount=1 / totalCount=2
    QVERIFY(today.addTask(QStringLiteral("做完的事")));
    QVERIFY(today.addTask(QStringLiteral("没做完的事")));
    for (const QVariant &v : today.tasks()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("title")).toString() == QStringLiteral("做完的事"))
            QVERIFY(today.toggleTask(m.value(QStringLiteral("id")).toInt()));
    }
    QVERIFY(today.setTodayForTests(d1.addDays(3)));
    // v0.30：配了模型时逾期不会自动调 AI；模拟用户在复盘页点「生成 AI 日报」。
    QTest::qWait(250);
    QCOMPARE(server.requests().size(), 2);
    QCOMPARE(today.total(), 2);
    review.generateOverdueAiReport();
    QTRY_VERIFY_WITH_TIMEOUT(server.requests().size() == 3 && !review.generating() && review.hasLog()
                                     && review.logText() == report3, 8000);
    QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
    QCOMPARE(review.historyTotal(), 3);
    const QVariantMap hNew = review.history().value(0).toMap();
    QCOMPARE(hNew.value(QStringLiteral("summary")).toString().contains(QStringLiteral("第三份")), true);
    QCOMPARE(hNew.value(QStringLiteral("doneCount")).toInt(), 1);
    QCOMPARE(hNew.value(QStringLiteral("totalCount")).toInt(), 2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE source = 'assistant'")), 2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE source = 'manual'")), 4);
}

void ReviewTest::aiTruncatedReportNeverSettles()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));

    QList<MockChatServer::Reply> replies;
    // 1) 推理模型非空但半截（finish_reason=length）→ 绝不能结算清任务。
    replies.append({200, chatWithFinish(QStringLiteral("这三天只把任务 A 做完了一半，关于 B"), QStringLiteral("length"))});
    // 2) 推理吃光 max_tokens 导致正文为空 + length → 也不结算，提示额度/截断。
    replies.append({200, chatWithFinish(QString(), QStringLiteral("length"))});
    // 3) 重试成功。
    const QString goodReport = QStringLiteral("这三天把 A 和 B 都做完了，第一天完成一部分，第二天收尾，没有剩下的任务。");
    replies.append({200, chatOk(goodReport)});
    MockChatServer server(replies);
    const quint16 port = server.start();
    QVERIFY(port != 0);

    SettingsViewModel settings(settingsPath, dbPath);
    QVERIFY(configureDeepSeek(settings, port));
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    QVERIFY(today.addTask(QStringLiteral("任务A")));
    QVERIFY(today.addTask(QStringLiteral("任务B")));
    for (const QVariant &v : today.tasks())
        QVERIFY(today.toggleTask(v.toMap().value(QStringLiteral("id")).toInt()));
    QCOMPARE(today.done(), 2);

    ReviewViewModel review(&today, &settings);
    review.endCycle();
    QTRY_VERIFY_WITH_TIMEOUT(server.requests().size() == 1 && review.canRetry() && !review.generating(), 8000);
    QVERIFY(review.error().contains(QStringLiteral("截断")));
    QVERIFY(review.error().contains(QStringLiteral("未结算")));
    QCOMPARE(today.total(), 2);
    QVERIFY(!today.settling());
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 0);

    const QByteArray firstReq = server.requests().first();
    const QByteArray headers = firstReq.left(firstReq.indexOf("\r\n\r\n")).toLower();
    QVERIFY(headers.contains(("user-agent: " + PoseVersion::userAgent().toLower()).toUtf8()));
    QCOMPARE(requestJsonObject(firstReq).value(QStringLiteral("max_tokens")).toInt(), 3000);

    review.retryGeneration();
    QTRY_VERIFY_WITH_TIMEOUT(server.requests().size() == 2 && review.canRetry() && !review.generating(), 8000);
    QVERIFY(review.error().contains(QStringLiteral("max_tokens")));
    QCOMPARE(today.total(), 2);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 0);

    review.retryGeneration();
    QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && today.total() == 0 && review.logText() == goodReport, 8000);
    QVERIFY(!review.canRetry());
    QVERIFY(review.error().isEmpty());
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 2);
}

void ReviewTest::purposeFlowsIntoPromptLocalReportAndArchive()
{
    // A) 配模型路径：AI 提示词用有效标题（purpose 优先）+ 多行压成一行；归档/往期带上 purpose。
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
        const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
        MockChatServer server({{200, chatOk(QStringLiteral("今天的日报正文。"))}});
        const quint16 port = server.start();
        QVERIFY(port != 0);
        SettingsViewModel settings(settingsPath, dbPath);
        QVERIFY(configureDeepSeek(settings, port));
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
        QVERIFY(today.addTask(QStringLiteral("手抄三遍代码模板")));
        QVERIFY(today.addTask(QStringLiteral("整理\n错题本")));
        const int id1 = today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt();
        QVERIFY(today.setTaskPurpose(id1, QStringLiteral("记住这份代码模板")));
        for (const QVariant &v : today.tasks())
            QVERIFY(today.toggleTask(v.toMap().value(QStringLiteral("id")).toInt()));

        ReviewViewModel review(&today, &settings);
        review.endCycle();
        QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && today.total() == 0, 8000);
        QCOMPARE(server.requests().size(), 1);
        const QJsonObject reqObj = requestJsonObject(server.requests().first());
        const QString userPrompt = reqObj.value(QStringLiteral("messages")).toArray()
                .at(1).toObject().value(QStringLiteral("content")).toString();
        QVERIFY(userPrompt.contains(QStringLiteral("记住这份代码模板")));
        QVERIFY(!userPrompt.contains(QStringLiteral("手抄三遍代码模板")));
        QVERIFY(userPrompt.contains(QStringLiteral("整理 / 错题本")));
        QVERIFY(!userPrompt.contains(QStringLiteral("整理\n错题本")));

        const QVector<PoseTask> archived = today.archivedTasksForKey(today.lastClosedKey());
        QCOMPARE(archived.size(), 2);
        bool sawPurpose = false;
        for (const PoseTask &t : archived) {
            if (t.purpose == QStringLiteral("记住这份代码模板")) {
                sawPurpose = true;
                QCOMPARE(t.title, QStringLiteral("手抄三遍代码模板"));
            }
        }
        QVERIFY(sawPurpose);

        review.selectHistory(1);
        bool sawDisplay = false;
        for (const QVariant &v : review.selectedHistoryTasks()) {
            if (v.toMap().value(QStringLiteral("displayTitle")).toString() == QStringLiteral("记住这份代码模板"))
                sawDisplay = true;
        }
        QVERIFY(sawDisplay);
    }

    // B) 未配模型本地简单日报：主文字同样用 purpose，照常归档并记 purpose。
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("local.db"));
        const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
        SettingsViewModel settings(settingsPath, dbPath);
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
        QVERIFY(today.addTask(QStringLiteral("手抄三遍代码模板")));
        const int id1 = today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt();
        QVERIFY(today.setTaskPurpose(id1, QStringLiteral("记住这份代码模板")));
        QVERIFY(today.toggleTask(id1));

        ReviewViewModel review(&today, &settings);
        review.endCycle();
        QVERIFY(review.hasLog());
        QCOMPARE(review.logModelLabel(), QStringLiteral("本地简单日报（未配置模型）"));
        QVERIFY(review.logText().contains(QStringLiteral("✓ 记住这份代码模板")));
        QVERIFY(!review.logText().contains(QStringLiteral("✓ 手抄三遍代码模板")));
        const QVector<PoseTask> archived = today.archivedTasksForKey(today.lastClosedKey());
        QCOMPARE(archived.size(), 1);
        QCOMPARE(archived.first().purpose, QStringLiteral("记住这份代码模板"));
        QCOMPARE(archived.first().title, QStringLiteral("手抄三遍代码模板"));
    }
}

void ReviewTest::actualRangeSearchAndReasonLabels()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 17)));
    QVERIFY(today.addTask(QStringLiteral("背词")));
    QVERIFY(today.addTask(QStringLiteral("阅读")));
    for (const QVariant &v : today.tasks())
        QVERIFY(today.toggleTask(v.toMap().value(QStringLiteral("id")).toInt()));

    // 第 2 天（12/18）提前结束 → 实际覆盖 12/17–12/18；12/19 不在真实区间内，不该被日期搜索命中。
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 18)));
    ReviewViewModel review(&today, &settings);
    review.endCycle();
    QVERIFY(review.hasLog());
    QCOMPARE(review.closedRangeLabel(), QStringLiteral("12/17 – 12/18"));
    QCOMPARE(review.closedReason(), QStringLiteral("manual"));

    review.setHistoryQuery(QStringLiteral("12/19"));
    QCOMPARE(review.historyCount(), 0);
    review.setHistoryQuery(QStringLiteral("12/18"));
    QCOMPARE(review.historyCount(), 1);
    review.setHistoryQuery(QStringLiteral("17"));
    QCOMPARE(review.historyCount(), 1);
    review.setHistoryQuery(QString());

    // 第二个周期到第 4 天（12/21）逾期自动本地结算：真实覆盖末日仍记名义第 3 天（12/20），reason=overdue。
    QVERIFY(today.addTask(QStringLiteral("第二轮任务")));
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 21)));
    QTRY_VERIFY_WITH_TIMEOUT(review.historyTotal() == 2 && !review.generating(), 8000);
    QCOMPARE(review.closedRangeLabel(), QStringLiteral("12/18 – 12/20"));
    QCOMPARE(review.closedReason(), QStringLiteral("overdue"));
    const QVariantMap h0 = review.history().value(0).toMap();
    QCOMPARE(h0.value(QStringLiteral("rangeLabel")).toString(), QStringLiteral("12/18 – 12/20"));
    QCOMPARE(h0.value(QStringLiteral("reasonLabel")).toString(), QStringLiteral("逾期强制"));
    int firstCycleId = 0;
    for (const QVariant &v : review.history()) {
        if (v.toMap().value(QStringLiteral("rangeLabel")).toString() == QStringLiteral("12/17 – 12/18"))
            firstCycleId = v.toMap().value(QStringLiteral("id")).toInt();
    }
    QVERIFY(firstCycleId > 0);
    review.selectHistory(firstCycleId);
    QCOMPARE(review.selectedHistoryReasonLabel(), QStringLiteral("主动结束"));
    QCOMPARE(review.selectedHistoryRangeLabel(), QStringLiteral("12/17 – 12/18"));

    // 成就也只按真实区间显示：直接验证第一轮（day1..day1+1 手动）在 unit_logs 里的起止正确。
    const UnitLog firstLog = today.unitLog(QStringLiteral("2026-12-17"));
    QCOMPARE(firstLog.startDate, QStringLiteral("2026-12-17"));
    QCOMPARE(firstLog.endDate, QStringLiteral("2026-12-18"));
    QCOMPARE(firstLog.reason, QStringLiteral("manual"));
}

void ReviewTest::manualFallbackAfterAiFailure()
{
    // 1) manual：AI 401 失败 → 默认不结算；用户主动点 endWithLocalReport → 按简单清单日报结算。
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
        const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
        MockChatServer server({{401, httpError(401, QStringLiteral("bad key"))}});
        const quint16 port = server.start();
        QVERIFY(port != 0);
        SettingsViewModel settings(settingsPath, dbPath);
        QVERIFY(configureDeepSeek(settings, port));
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
        QVERIFY(today.addTask(QStringLiteral("手动结束任务")));
        QVERIFY(today.toggleTask(today.tasks().first().toMap().value(QStringLiteral("id")).toInt()));

        ReviewViewModel review(&today, &settings);
        review.endCycle();
        QTRY_VERIFY_WITH_TIMEOUT(review.canRetry() && !review.generating(), 8000);
        QCOMPARE(today.total(), 1);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 0);

        review.endWithLocalReport();
        QVERIFY(review.hasLog() && !review.canRetry());
        QVERIFY(review.error().isEmpty());
        QCOMPARE(today.total(), 0);
        QCOMPARE(review.closedReason(), QStringLiteral("manual"));
        QCOMPARE(review.logModelLabel(), QStringLiteral("本地简单日报（模型失败后手动改用）"));
        QVERIFY(review.logText().contains(QStringLiteral("✓ 手动结束任务")));
        QVERIFY(review.logText().contains(QStringLiteral("你选择了不用 AI")));
        QVERIFY(review.logText().contains(QStringLiteral("不是 AI 写的")));
        QVERIFY(!review.logText().contains(QStringLiteral("未配 AI 模型")));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 1);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 1);

        // 非失败挂起态再调是空操作：不重复写报告。
        review.endWithLocalReport();
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 1);
        QCOMPARE(server.requests().size(), 1);
    }

    // 2) overdue：逾期自动调 AI 401 失败 → 手动改用本地简单日报，reason 仍记 overdue。
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
        const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
        MockChatServer server({{401, httpError(401, QStringLiteral("bad key"))}});
        const quint16 port = server.start();
        QVERIFY(port != 0);
        SettingsViewModel settings(settingsPath, dbPath);
        QVERIFY(configureDeepSeek(settings, port));
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 17)));
        QVERIFY(today.addTask(QStringLiteral("逾期没做完的任务")));

        QVERIFY(today.setTodayForTests(QDate(2026, 12, 21))); // 第 4 天逾期
        QVERIFY(today.overdue());
        ReviewViewModel review(&today, &settings);
        // v0.30：配了模型时逾期不会自动调 AI；模拟用户点「生成 AI 日报」触发这次 401 失败。
        QTest::qWait(250);
        QCOMPARE(server.requests().size(), 0);
        review.generateOverdueAiReport();
        QTRY_VERIFY_WITH_TIMEOUT(review.canRetry() && !review.generating(), 8000);
        QCOMPARE(today.total(), 1);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 0);

        review.endWithLocalReport();
        QVERIFY(review.hasLog() && !review.canRetry());
        QCOMPARE(today.total(), 0);
        QCOMPARE(review.closedReason(), QStringLiteral("overdue"));
        QCOMPARE(review.closedRangeLabel(), QStringLiteral("12/17 – 12/19"));
        QCOMPARE(review.logModelLabel(), QStringLiteral("本地简单日报（模型失败后手动改用）"));
        QVERIFY(review.logText().contains(QStringLiteral("○ 逾期没做完的任务")));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 1);
    }
}

// v0.28（J6 方案 1）：AI 日报请求在途跨午夜不硬结算，任务保留、可重试，重试按新日期区间成功结算。
void ReviewTest::reviewCrossMidnightRefusesStaleRangeAndCanRetry()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    MockChatServer server({
        {200, chatOk(QStringLiteral("跨午夜前按旧区间生成的日报正文")), 600},
        {200, chatOk(QStringLiteral("新日期区间生成的日报正文")), 0},
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    SettingsViewModel settings(settingsPath, dbPath);
    QVERIFY(configureDeepSeek(settings, port));

    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 24)));
    QVERIFY(today.addTask(QStringLiteral("任务甲")));
    const int tid = today.tasks().first().toMap().value(QStringLiteral("id")).toInt();
    QVERIFY(today.toggleTask(tid));
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 25))); // 第 2 天

    ReviewViewModel review(&today, &settings);
    QVERIFY(review.allDone());
    review.endCycle();
    QVERIFY(review.generating());
    QTest::qWait(80);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 26))); // 回包前跨到第 3 天（尚未逾期）
    QTRY_VERIFY_WITH_TIMEOUT(!review.generating(), 8000);

    QVERIFY(!review.hasLog());
    QCOMPARE(today.total(), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 0);
    QVERIFY(review.canRetry());
    QVERIFY(review.error().contains(QStringLiteral("日期已跨到新的一天，请重新生成日报")));
    QVERIFY(!today.settling());

    review.retryGeneration();
    QTRY_VERIFY_WITH_TIMEOUT(!review.generating(), 8000);
    QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
    QVERIFY(review.hasLog());
    QCOMPARE(today.total(), 0);
    QCOMPARE(scalarCount(dbPath, QStringLiteral(
        "SELECT COUNT(*) FROM unit_logs WHERE start_date='2026-12-24' AND end_date='2026-12-26'"
        " AND content='新日期区间生成的日报正文'")), 1);
    QCOMPARE(server.requests().size(), 2);
}

// v0.30：手动提前结束（含未完成）——AI 日报提示词诚实性 + 统一标签；未配模型本地简单日报也如实注明提前结束。
void ReviewTest::manualEarlyEndArchivesAndTruthfulReport()
{
    // A) 配了模型：mock AI 检查提示词（必须写「提前结束」并点名未完成项、不得写成全部完成），结算与标签正确。
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
        const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
        const QString earlyReport = QStringLiteral("本轮提前结束：做完了 A；B、C 还没做完。");
        const QString allDoneReport = QStringLiteral("新一轮都做完了。");
        MockChatServer server({
            MockChatServer::Reply{200, chatOk(earlyReport)},
            MockChatServer::Reply{200, chatOk(allDoneReport)},
        });
        const quint16 port = server.start();
        QVERIFY(port != 0);
        SettingsViewModel settings(settingsPath, dbPath);
        QVERIFY(configureDeepSeek(settings, port));

        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 24)));
        QVERIFY(today.addTask(QStringLiteral("做完的任务A")));
        QVERIFY(today.addTask(QStringLiteral("没做完的任务B")));
        QVERIFY(today.addTask(QStringLiteral("没做完的任务C")));
        int idA = 0;
        int idB = 0;
        for (const QVariant &v : today.tasks()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("title")).toString() == QStringLiteral("做完的任务A"))
                idA = m.value(QStringLiteral("id")).toInt();
            if (m.value(QStringLiteral("title")).toString() == QStringLiteral("没做完的任务B"))
                idB = m.value(QStringLiteral("id")).toInt();
        }
        QVERIFY(today.toggleTask(idA));
        QVERIFY(today.setTaskPurpose(idB, QStringLiteral("复习第二章")));
        const QString oldKey = today.unitKey();

        ReviewViewModel review(&today, &settings);
        QVERIFY(review.hasTasks());
        QVERIFY(!review.allDone());
        QVERIFY(!review.overdue());
        review.endCycleConfirmed();
        QVERIFY(review.generating());
        QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && !review.generating(), 8000);
        QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
        QCOMPARE(server.requests().size(), 1);

        const QJsonObject reqObj = requestJsonObject(server.requests().first());
        const QString userPrompt = reqObj.value(QStringLiteral("messages")).toArray()
                .at(1).toObject().value(QStringLiteral("content")).toString();
        QVERIFY2(userPrompt.contains(QStringLiteral("结算方式：用户主动提前结束本周期（未全部完成）")), qPrintable(userPrompt));
        QVERIFY(userPrompt.contains(QStringLiteral("提前结束")));
        QVERIFY(userPrompt.contains(QStringLiteral("已完成 1 条，未完成 2 条")));
        QVERIFY(userPrompt.contains(QStringLiteral("做完的任务A")));
        QVERIFY(userPrompt.contains(QStringLiteral("复习第二章"))); // 有目的句用目的句
        QVERIFY(userPrompt.contains(QStringLiteral("没做完的任务C")));
        QVERIFY2(!userPrompt.contains(QStringLiteral("本周期任务已全部完成")), qPrintable(userPrompt));
        QVERIFY2(!userPrompt.contains(QStringLiteral("用户主动结束本周期\\n")), qPrintable(userPrompt));

        // 结算结果：unit_logs reason=manual、end_date 为实际结束日；cycle_archive 完成+未完成全在；新周期从今天起。
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 1);
        QCOMPARE(scalarCount(dbPath, QStringLiteral(
            "SELECT COUNT(*) FROM unit_logs WHERE unit_key='%1' AND reason='manual'"
            " AND end_date='2026-12-24' AND content='%2'").arg(oldKey, earlyReport)), 1);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key='%1'").arg(oldKey)), 3);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key='%1' AND done=1").arg(oldKey)), 1);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key='%1' AND done=0").arg(oldKey)), 2);
        QCOMPARE(today.total(), 0);
        QCOMPARE(today.unitStart(), QDate(2026, 12, 24));
        QVERIFY(today.unitKey() != oldKey);
        QCOMPARE(review.closedReason(), QStringLiteral("manual"));
        QCOMPARE(review.closedReasonLabel(), QStringLiteral("主动提前结束"));
        QCOMPARE(review.history().value(0).toMap().value(QStringLiteral("reasonLabel")).toString(),
                 QStringLiteral("主动提前结束"));
        review.selectHistory(1);
        QCOMPARE(review.selectedHistoryReasonLabel(), QStringLiteral("主动提前结束"));
        QVERIFY(!review.closedReasonLabel().contains(QStringLiteral("manual")));
        QVERIFY(review.closedReasonLabel() != QStringLiteral("主动结束"));

        // 全完成的新一轮用 endCycleConfirmed：标签回到「主动结束」。
        QVERIFY(today.addTask(QStringLiteral("新一轮做完")));
        QVERIFY(today.toggleTask(today.tasks().first().toMap().value(QStringLiteral("id")).toInt()));
        review.endCycleConfirmed();
        QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && !review.generating()
                                 && review.historyTotal() == 2, 8000);
        QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
        QCOMPARE(server.requests().size(), 2);
        QCOMPARE(review.closedReasonLabel(), QStringLiteral("主动结束"));
        QCOMPARE(review.history().value(0).toMap().value(QStringLiteral("reasonLabel")).toString(),
                 QStringLiteral("主动结束"));
    }

    // B) 未配模型：本地简单日报必须写明「主动提前结束（含未完成任务）」，完成/未完成照常完整列出。
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("settings.json")), dbPath); // 无 Key
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 24)));
        QVERIFY(today.addTask(QStringLiteral("做完的甲")));
        QVERIFY(today.addTask(QStringLiteral("没做完的乙")));
        const int id甲 = today.tasks().first().toMap().value(QStringLiteral("id")).toInt();
        QVERIFY(today.toggleTask(id甲));
        const QString oldKey = today.unitKey();

        ReviewViewModel review(&today, &settings);
        QVERIFY(!review.aiConfigured());
        QVERIFY(!review.allDone());
        review.endCycleConfirmed();
        QVERIFY(!review.generating());
        QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
        QVERIFY(review.hasLog());
        QCOMPARE(review.logModelLabel(), QStringLiteral("本地简单日报（未配置模型）"));
        QVERIFY2(review.logText().contains(QStringLiteral("本轮为主动提前结束（含未完成任务）")), qPrintable(review.logText()));
        QVERIFY(review.logText().contains(QStringLiteral("✓ 做完的甲（1st）")));
        QVERIFY(review.logText().contains(QStringLiteral("○ 没做完的乙")));
        QVERIFY(review.logText().contains(QStringLiteral("共 2 条：完成 1 条，未完成 1 条。")));
        QCOMPARE(review.closedReason(), QStringLiteral("manual"));
        QCOMPARE(review.closedReasonLabel(), QStringLiteral("主动提前结束"));
        QCOMPARE(review.history().value(0).toMap().value(QStringLiteral("reasonLabel")).toString(),
                 QStringLiteral("主动提前结束"));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs WHERE unit_key='%1' AND reason='manual'").arg(oldKey)), 1);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key='%1'").arg(oldKey)), 2);
        QCOMPARE(today.total(), 0);
    }
}

// v0.30：配了模型时逾期绝不自动调 AI；用户点「生成 AI 日报」才调；用户选「用简单清单日报结束」则 0 AI 且如实标注；
// 未配模型时逾期仍照旧自动本地简单日报结算。
void ReviewTest::configuredOverdueNoAutoAiAndCardChoices()
{
    // A) 配了模型 + 逾期任务：构造/刷新后等 600ms 也不发请求；显式调 generateOverdueAiReport() 才发 1 次并结算。
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
        const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
        const QString report = QStringLiteral("这三天只做了 A；B、C 没做完。");
        MockChatServer server({MockChatServer::Reply{200, chatOk(report)}});
        const quint16 port = server.start();
        QVERIFY(port != 0);
        SettingsViewModel settings(settingsPath, dbPath);
        QVERIFY(configureDeepSeek(settings, port));
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 17)));
        QVERIFY(today.addTask(QStringLiteral("A")));
        QVERIFY(today.addTask(QStringLiteral("B")));
        QVERIFY(today.addTask(QStringLiteral("C")));
        QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));
        const QString oldKey = today.unitKey();
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 21))); // 第 4 天：逾期

        ReviewViewModel review(&today, &settings);
        QVERIFY(review.aiConfigured());
        QVERIFY(review.overdue());
        QVERIFY(review.hasTasks());
        review.refresh();
        QTest::qWait(600);
        QCOMPARE(server.requests().size(), 0); // 绝不自动发 AI 请求
        QVERIFY(!review.generating());
        QCOMPARE(today.total(), 3);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 0);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive")), 0);
        QVERIFY(today.unitKey() == oldKey);

        review.generateOverdueAiReport();
        QVERIFY(review.generating());
        QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && !review.generating(), 8000);
        QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
        QCOMPARE(server.requests().size(), 1);
        QCOMPARE(review.closedReason(), QStringLiteral("overdue"));
        QCOMPARE(review.closedReasonLabel(), QStringLiteral("逾期强制"));
        QCOMPARE(review.history().value(0).toMap().value(QStringLiteral("reasonLabel")).toString(),
                 QStringLiteral("逾期强制"));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs WHERE unit_key='%1' AND reason='overdue'").arg(oldKey)), 1);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key='%1'").arg(oldKey)), 3);
        QCOMPARE(today.total(), 0);
    }

    // B) 配了模型 + 逾期任务：用户选「用简单清单日报结束」→ 0 次 AI 请求、成功归档，来源与页脚如实写「未调用 AI」。
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
        const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
        MockChatServer server({});
        const quint16 port = server.start();
        QVERIFY(port != 0);
        SettingsViewModel settings(settingsPath, dbPath);
        QVERIFY(configureDeepSeek(settings, port));
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 17)));
        QVERIFY(today.addTask(QStringLiteral("逾期没做完的")));
        const QString oldKey = today.unitKey();
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 21)));

        ReviewViewModel review(&today, &settings);
        QTest::qWait(500);
        QCOMPARE(server.requests().size(), 0);
        review.endWithLocalReportDirect();
        QVERIFY(!review.generating());
        QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
        QVERIFY(review.hasLog());
        QCOMPARE(review.closedReason(), QStringLiteral("overdue"));
        QCOMPARE(review.logModelLabel(), QStringLiteral("本地简单日报（未调用 AI）"));
        QVERIFY2(review.logText().contains(QStringLiteral("（未调用 AI：这份日报由 POSE 按本轮任务清单直接整理。）")),
                 qPrintable(review.logText()));
        QVERIFY(review.logText().contains(QStringLiteral("○ 逾期没做完的")));
        QVERIFY(!review.logText().contains(QStringLiteral("模型调用未成功")));
        QVERIFY(!review.logText().contains(QStringLiteral("模型失败后")));
        QCOMPARE(server.requests().size(), 0); // 一次 AI 都没调
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs WHERE unit_key='%1' AND model_label='本地简单日报（未调用 AI）'").arg(oldKey)), 1);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key='%1'").arg(oldKey)), 1);
        QCOMPARE(today.total(), 0);
    }

    // C) 未配模型 + 逾期：保持旧规则——自动用本地简单日报结算，不调 AI、不花钱。
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("settings.json")), dbPath); // 无 Key
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 17)));
        QVERIFY(today.addTask(QStringLiteral("完成一件")));
        QVERIFY(today.addTask(QStringLiteral("没做完一件")));
        QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 21)));
        ReviewViewModel review(&today, &settings);
        QVERIFY(!review.aiConfigured());
        QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && !review.generating(), 5000);
        QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
        QCOMPARE(review.closedReason(), QStringLiteral("overdue"));
        QCOMPARE(review.logModelLabel(), QStringLiteral("本地简单日报（未配置模型）"));
        QVERIFY(review.logText().contains(QStringLiteral("○ 没做完一件")));
        QCOMPARE(today.total(), 0);
    }
}

// v0.30：提前结束失败后可重试（记得允许未完成）；旧 endCycle() 带未完成仍拒绝；失败后改用本地日报也如实写提前结束。
void ReviewTest::earlyEndRetryAndConfirmGuards()
{
    // A) 提前结束 AI 第一次 401 失败 → canRetry=true（任务没变）；retryGeneration() 仍按提前结束成功结算。
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
        const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
        const QString report = QStringLiteral("提前结束：做完了 A，B 没做。");
        MockChatServer server({
            MockChatServer::Reply{401, httpError(401, QStringLiteral("bad key"))},
            MockChatServer::Reply{200, chatOk(report)},
        });
        const quint16 port = server.start();
        QVERIFY(port != 0);
        SettingsViewModel settings(settingsPath, dbPath);
        QVERIFY(configureDeepSeek(settings, port));
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
        QVERIFY(today.addTask(QStringLiteral("做完A")));
        QVERIFY(today.addTask(QStringLiteral("没做B")));
        QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));
        const QString oldKey = today.unitKey();

        ReviewViewModel review(&today, &settings);
        // 旧 endCycle() 带未完成仍拒绝（旧入口默认行为保留，不发请求）。
        review.endCycle();
        QVERIFY(!review.generating());
        QVERIFY(!review.hasLog());
        QVERIFY(review.error().contains(QStringLiteral("全部完成")));
        QCOMPARE(server.requests().size(), 0);
        QCOMPARE(today.total(), 2);

        // 统一确认入口：允许提前结束 → 第一次 AI 失败。
        review.endCycleConfirmed();
        QTRY_VERIFY_WITH_TIMEOUT(review.canRetry() && !review.generating(), 8000);
        QVERIFY(review.error().contains(QStringLiteral("HTTP 401")));
        QCOMPARE(server.requests().size(), 1);
        QCOMPARE(today.total(), 2);
        QVERIFY(!review.allDone());
        QVERIFY(review.canRetry()); // 提前结束的重试资格不能被「未全部完成」清掉
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs")), 0);

        review.retryGeneration();
        QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && !review.generating(), 8000);
        QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
        QCOMPARE(server.requests().size(), 2);
        QCOMPARE(review.closedReason(), QStringLiteral("manual"));
        QCOMPARE(review.closedReasonLabel(), QStringLiteral("主动提前结束"));
        const QJsonObject reqObj = requestJsonObject(server.requests().at(1));
        const QString userPrompt = reqObj.value(QStringLiteral("messages")).toArray()
                .at(1).toObject().value(QStringLiteral("content")).toString();
        QVERIFY(userPrompt.contains(QStringLiteral("结算方式：用户主动提前结束本周期（未全部完成）")));
        QVERIFY(userPrompt.contains(QStringLiteral("没做B")));
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM unit_logs WHERE unit_key='%1' AND reason='manual'").arg(oldKey)), 1);
        QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key='%1'").arg(oldKey)), 2);
        QCOMPARE(today.total(), 0);
    }

    // B) 提前结束 AI 失败后改用本地简单日报：仍算提前结束，页脚是「模型失败后手动改用」原文案，报告注明提前结束。
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
        const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
        MockChatServer server({MockChatServer::Reply{500, httpError(500, QStringLiteral("server down"))}});
        const quint16 port = server.start();
        QVERIFY(port != 0);
        SettingsViewModel settings(settingsPath, dbPath);
        QVERIFY(configureDeepSeek(settings, port));
        TodayViewModel today(dbPath);
        QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
        QVERIFY(today.addTask(QStringLiteral("做完甲")));
        QVERIFY(today.addTask(QStringLiteral("没做乙")));
        QVERIFY(today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt()));

        ReviewViewModel review(&today, &settings);
        review.endCycleConfirmed();
        QTRY_VERIFY_WITH_TIMEOUT(review.canRetry() && !review.generating(), 8000);
        QVERIFY(review.canRetry());
        review.endWithLocalReport();
        QVERIFY(review.hasLog());
        QVERIFY(review.error().isEmpty());
        QCOMPARE(review.closedReason(), QStringLiteral("manual"));
        QCOMPARE(review.closedReasonLabel(), QStringLiteral("主动提前结束"));
        QCOMPARE(review.logModelLabel(), QStringLiteral("本地简单日报（模型失败后手动改用）"));
        QVERIFY2(review.logText().contains(QStringLiteral("本轮为主动提前结束（含未完成任务）")), qPrintable(review.logText()));
        QVERIFY(review.logText().contains(QStringLiteral("○ 没做乙")));
        QVERIFY(review.logText().contains(QStringLiteral("你选择了不用 AI")));
        QCOMPARE(today.total(), 0);
    }
}

void ReviewTest::serverEchoedKeyRedactedInReviewError()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString marker = QStringLiteral("sk-MARKER-REDACT-REVIEW-12345");
    const QByteArray body = QByteArray("{\"error\":{\"message\":\"bad api key ")
                            + marker.toUtf8() + QByteArray(" provided\"}}");
    MockChatServer server(QList<MockChatServer::Reply>() << MockChatServer::Reply{401, body, 0});
    const quint16 port = server.start();
    QVERIFY(port != 0);

    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 20)));
    QVERIFY(today.addTask(QStringLiteral("任务A")));
    today.toggleTask(today.tasks().at(0).toMap().value(QStringLiteral("id")).toInt());
    today.setTodayForTests(QDate(2026, 12, 21));

    SettingsViewModel settings(dir.filePath(QStringLiteral("settings.json")), dbPath);
    settings.beginEdit(QStringLiteral("deepseek"));
    settings.setEditingBaseUrl(QStringLiteral("http://127.0.0.1:%1/v1").arg(port));
    settings.setEditingModel(QStringLiteral("demo-model"));
    settings.setEditingKey(marker);
    QVERIFY(settings.saveEdit());

    ReviewViewModel review(&today, &settings);
    review.endCycleConfirmed();
    QTRY_VERIFY_WITH_TIMEOUT(review.canRetry(), 3000);
    QVERIFY(!review.error().contains(marker));
    QVERIFY(review.error().contains(QStringLiteral("******")));
}

QTEST_GUILESS_MAIN(ReviewTest)
#include "tst_review.moc"
