#include <QtTest>
#include <QDate>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSharedPointer>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>

#include "AppVersion.h"
#include "SettingsViewModel.h"
#include "TaskSummaryViewModel.h"
#include "TodayViewModel.h"

// 最小 OpenAI 兼容 /chat/completions mock（与 tst_goals 同一套思路）。
class SummaryMockServer : public QObject
{
    Q_OBJECT

public:
    struct Reply { int status = 200; QByteArray body; };
    explicit SummaryMockServer(const QList<Reply> &replies) : m_replies(replies) {}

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
                    socket->write(response);
                    socket->flush();
                    socket->disconnectFromHost();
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
    root.insert(QStringLiteral("id"), QStringLiteral("chatcmpl-summary-test"));
    root.insert(QStringLiteral("object"), QStringLiteral("chat.completion"));
    root.insert(QStringLiteral("choices"), choices);
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

static bool configureDeepSeek(SettingsViewModel &settings, quint16 port)
{
    settings.beginEdit(QStringLiteral("deepseek"));
    settings.setEditingBaseUrl(QStringLiteral("http://127.0.0.1:%1/v1/").arg(port));
    settings.setEditingModel(QStringLiteral("demo-model"));
    settings.setEditingKey(QStringLiteral("sk-summary-test"));
    return settings.saveEdit();
}

static QString requestBodyText(const QByteArray &request)
{
    const int idx = request.indexOf("\r\n\r\n");
    if (idx < 0)
        return QString();
    return QString::fromUtf8(request.mid(idx + 4));
}

static QVariantMap answerMap(const QStringList &selected, const QString &custom = QString())
{
    QVariantMap a;
    a.insert(QStringLiteral("selected"), selected);
    a.insert(QStringLiteral("custom"), custom);
    return a;
}

static QVariantMap taskById(TodayViewModel &today, int id)
{
    for (const QVariant &v : today.tasks()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toInt() == id)
            return m;
    }
    return QVariantMap();
}

class TaskSummaryTest : public QObject
{
    Q_OBJECT

private slots:
    void noButtonNoAiCallAndEligibleCount();
    void clearPathConfirmAdoptAndRevert();
    void unclearPathClarifySkipThenConfirm();
    void clarifyAnswersReachCall2();
    void keepOriginalDraftRestoreAndCancel();
    void badReplyKeepsTasks();
    void truncatedAndMultilineAndSettlingGuard();
    void taskSummaryInFlightTaskChangeInvalidatesReply();
};

void TaskSummaryTest::noButtonNoAiCallAndEligibleCount()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));

    SummaryMockServer server({});
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    TaskSummaryViewModel summary(&settings, &today, dbPath);

    // 空库：没有可总结任务；start 直接报错、不发请求
    QCOMPARE(summary.eligibleCount(), 0);
    QCOMPARE(summary.start(), 0);
    QVERIFY(summary.error().contains(QStringLiteral("没有可以总结")));
    QCOMPARE(summary.state(), QStringLiteral("idle"));
    QCOMPARE(server.requests().size(), 0);

    // 加手写任务 + 助手任务 + 一条已完成手写 → 只数「未完成、手写、没总结过」的
    QVERIFY(today.addTask(QStringLiteral("手抄三遍代码模板")));
    QVERIFY(today.addTask(QStringLiteral("背 50 个单词")));
    QCOMPARE(today.addAssistantTasks(QStringList{QStringLiteral("AI 助手任务")}), 1);
    QVERIFY(today.addTask(QStringLiteral("已经做完的手写任务")));
    const int doneId = [&today]() {
        for (const QVariant &v : today.tasks()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("title")).toString() == QStringLiteral("已经做完的手写任务"))
                return m.value(QStringLiteral("id")).toInt();
        }
        return 0;
    }();
    QVERIFY(doneId > 0);
    QVERIFY(today.toggleTask(doneId));
    QCOMPARE(summary.eligibleCount(), 2); // 两条未完成的手写任务（助手任务不算、已完成的也不算）

    // 不点按钮 → 不调 AI（等一小会儿，仍是 0 个请求）
    QTest::qWait(250);
    QCOMPARE(server.requests().size(), 0);
    QCOMPARE(summary.state(), QStringLiteral("idle"));
}

void TaskSummaryTest::clearPathConfirmAdoptAndRevert()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    QVERIFY(today.addTask(QStringLiteral("手抄三遍代码模板")));
    QVERIFY(today.addTask(QStringLiteral("背 50 个单词")));
    int id1 = 0, id2 = 0;
    for (const QVariant &v : today.tasks()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("title")).toString() == QStringLiteral("手抄三遍代码模板"))
            id1 = m.value(QStringLiteral("id")).toInt();
        if (m.value(QStringLiteral("title")).toString() == QStringLiteral("背 50 个单词"))
            id2 = m.value(QStringLiteral("id")).toInt();
    }
    QVERIFY(id1 > 0 && id2 > 0);

    const QString call1 = QStringLiteral(
        "{\"items\":[{\"id\":%1,\"purpose\":\"记住这份代码模板\",\"clear\":true,\"questions\":[]},"
        "{\"id\":%2,\"purpose\":\"记住 50 个单词\",\"clear\":true,\"questions\":[]}]}").arg(id1).arg(id2);
    SummaryMockServer server({SummaryMockServer::Reply{200, chatOk(call1)}});
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    TaskSummaryViewModel summary(&settings, &today, dbPath);

    QCOMPARE(summary.eligibleCount(), 2);
    QCOMPARE(summary.start(), 2);
    QTRY_VERIFY_WITH_TIMEOUT(summary.state() == QStringLiteral("confirming"), 8000);
    QVERIFY2(summary.error().isEmpty(), qPrintable(summary.error()));
    QCOMPARE(server.requests().size(), 1);
    QVERIFY(requestBodyText(server.requests().first()).contains(QStringLiteral("手抄三遍代码模板")));
    QCOMPARE(summary.items().size(), 2);
    QCOMPARE(summary.questions().size(), 2);
    const QVariantMap q1 = summary.questions().at(0).toMap();
    QCOMPARE(q1.value(QStringLiteral("id")).toString(), QStringLiteral("confirm_%1").arg(id1));
    QVERIFY(q1.value(QStringLiteral("question")).toString().contains(QStringLiteral("记住这份代码模板")));
    const QVariantList opts = q1.value(QStringLiteral("options")).toList();
    QCOMPARE(opts.size(), 2);
    QCOMPARE(opts.at(0).toMap().value(QStringLiteral("label")).toString(), QStringLiteral("使用 AI 总结（推荐）"));
    QCOMPARE(opts.at(0).toMap().value(QStringLiteral("recommended")).toBool(), true);

    // 确认：第 1 条采用 AI 总结；第 2 条保留原写法
    QVariantMap answers;
    answers.insert(QStringLiteral("confirm_%1").arg(id1), answerMap({QStringLiteral("使用 AI 总结（推荐）")}));
    answers.insert(QStringLiteral("confirm_%2").arg(id2), answerMap({QStringLiteral("保留原写法")}));
    QVERIFY(summary.submitAnswers(answers));
    QCOMPARE(summary.state(), QStringLiteral("idle"));
    QVERIFY(summary.notice().contains(QStringLiteral("1 条任务")));
    QVERIFY(summary.items().isEmpty());
    QCOMPARE(server.requests().size(), 1); // 确认不再调 AI

    QVariantMap t1 = taskById(today, id1);
    QCOMPARE(t1.value(QStringLiteral("purpose")).toString(), QStringLiteral("记住这份代码模板"));
    QCOMPARE(t1.value(QStringLiteral("title")).toString(), QStringLiteral("手抄三遍代码模板")); // 原句保留
    QCOMPARE(t1.value(QStringLiteral("done")).toBool(), false);
    QVariantMap t2 = taskById(today, id2);
    QCOMPARE(t2.value(QStringLiteral("purpose")).toString(), QString());

    // 已总结的不再算可总结任务
    QCOMPARE(summary.eligibleCount(), 1);

    // 撤销总结 → 恢复原句；可再次被总结
    QVERIFY(summary.revertPurpose(id1));
    QVERIFY(summary.notice().contains(QStringLiteral("撤销")));
    t1 = taskById(today, id1);
    QCOMPARE(t1.value(QStringLiteral("purpose")).toString(), QString());
    QCOMPARE(t1.value(QStringLiteral("title")).toString(), QStringLiteral("手抄三遍代码模板"));
    QCOMPARE(summary.eligibleCount(), 2);
}

void TaskSummaryTest::unclearPathClarifySkipThenConfirm()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    QVERIFY(today.addTask(QStringLiteral("复习高数")));
    const int id = today.tasks().first().toMap().value(QStringLiteral("id")).toInt();

    const QString call1 = QStringLiteral(
        "{\"items\":[{\"id\":%1,\"purpose\":\"把高数复习完\",\"clear\":false,\"questions\":["
        "{\"id\":\"q1\",\"header\":\"复习范围\",\"question\":\"你说的复习是指什么？\",\"options\":["
        "{\"label\":\"过一遍课本\",\"description\":\"从头看\",\"recommended\":true},"
        "{\"label\":\"刷错题\",\"description\":\"只做错题\"}],\"multi_select\":false}]}]}").arg(id);
    const QString call2 = QStringLiteral(
        "{\"items\":[{\"id\":%1,\"purpose\":\"把高数错题刷完\"}]}").arg(id);
    SummaryMockServer server({SummaryMockServer::Reply{200, chatOk(call1)}, SummaryMockServer::Reply{200, chatOk(call2)}});
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    TaskSummaryViewModel summary(&settings, &today, dbPath);

    QCOMPARE(summary.start(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(summary.state() == QStringLiteral("clarify"), 8000);
    QVERIFY2(summary.error().isEmpty(), qPrintable(summary.error()));
    QCOMPARE(summary.questions().size(), 1);
    const QVariantMap q = summary.questions().at(0).toMap();
    QCOMPARE(q.value(QStringLiteral("qid")).toString(), QStringLiteral("t%1_q1").arg(id));
    QCOMPARE(q.value(QStringLiteral("question")).toString(), QStringLiteral("你说的复习是指什么？"));
    QCOMPARE(q.value(QStringLiteral("options")).toList().size(), 2);

    // 跳过（空答案）→ 仍然可以继续总结（第二次调用带「（跳过）」）
    QVariantMap skip;
    QVERIFY(summary.submitAnswers(skip));
    QTRY_VERIFY_WITH_TIMEOUT(summary.state() == QStringLiteral("confirming"), 8000);
    QVERIFY2(summary.error().isEmpty(), qPrintable(summary.error()));
    QCOMPARE(server.requests().size(), 2);
    const QString body2 = requestBodyText(server.requests().at(1));
    QVERIFY(body2.contains(QStringLiteral("（跳过）")));
    QCOMPARE(summary.questions().size(), 1);
    const QVariantMap qc = summary.questions().at(0).toMap();
    QCOMPARE(qc.value(QStringLiteral("id")).toString(), QStringLiteral("confirm_%1").arg(id));
    QVERIFY(qc.value(QStringLiteral("question")).toString().contains(QStringLiteral("把高数错题刷完")));

    QVariantMap ans;
    ans.insert(QStringLiteral("confirm_%1").arg(id), answerMap({QStringLiteral("使用 AI 总结（推荐）")}));
    QVERIFY(summary.submitAnswers(ans));
    QCOMPARE(summary.state(), QStringLiteral("idle"));
    QCOMPARE(taskById(today, id).value(QStringLiteral("purpose")).toString(), QStringLiteral("把高数错题刷完"));
    QCOMPARE(taskById(today, id).value(QStringLiteral("title")).toString(), QStringLiteral("复习高数"));
}

// 复核 P1-1 回归：澄清题作答（选中选项 + 自定义补充）必须真的传给第二次调用（不能被当成“跳过”丢掉）。
void TaskSummaryTest::clarifyAnswersReachCall2()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    QVERIFY(today.addTask(QStringLiteral("复习高数")));
    const int id = today.tasks().first().toMap().value(QStringLiteral("id")).toInt();
    const QString call1 = QStringLiteral(
        "{\"items\":[{\"id\":%1,\"purpose\":\"把高数复习完\",\"clear\":false,\"questions\":["
        "{\"id\":\"q1\",\"header\":\"复习范围\",\"question\":\"你说的复习是指什么？\",\"options\":["
        "{\"label\":\"过一遍课本\",\"description\":\"从头看\",\"recommended\":true},"
        "{\"label\":\"刷错题\",\"description\":\"只做错题\"}],\"multi_select\":false},"
        "{\"id\":\"q2\",\"header\":\"程度\",\"question\":\"要做到什么程度？\",\"options\":["
        "{\"label\":\"能独立做对\",\"description\":\"按考试要求\"},{\"label\":\"看懂就行\",\"description\":\"先过一遍\"}],\"multi_select\":false}]}]}").arg(id);
    const QString call2 = QStringLiteral("{\"items\":[{\"id\":%1,\"purpose\":\"把高数错题刷完并独立做对\"}]}").arg(id);
    SummaryMockServer server({SummaryMockServer::Reply{200, chatOk(call1)}, SummaryMockServer::Reply{200, chatOk(call2)}});
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    TaskSummaryViewModel summary(&settings, &today, dbPath);

    QCOMPARE(summary.start(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(summary.state() == QStringLiteral("clarify"), 8000);
    QCOMPARE(summary.questions().size(), 2);
    const QString qid1 = summary.questions().at(0).toMap().value(QStringLiteral("qid")).toString();
    const QString qid2 = summary.questions().at(1).toMap().value(QStringLiteral("qid")).toString();
    QVERIFY(qid1.startsWith(QStringLiteral("t%1_q").arg(id)));
    QVERIFY(qid1 != qid2);

    // 按 QML 的 key（qid）提交：第 1 题选「刷错题」+ 补充「只刷错题」；第 2 题选「能独立做对」
    QVariantMap answers;
    answers.insert(qid1, answerMap({QStringLiteral("刷错题")}, QStringLiteral("只刷错题")));
    answers.insert(qid2, answerMap({QStringLiteral("能独立做对")}));
    QVERIFY(summary.submitAnswers(answers));
    QTRY_VERIFY_WITH_TIMEOUT(summary.state() == QStringLiteral("confirming"), 8000);
    QVERIFY2(summary.error().isEmpty(), qPrintable(summary.error()));
    QCOMPARE(server.requests().size(), 2);
    const QString body2 = requestBodyText(server.requests().at(1));
    QVERIFY2(body2.contains(QStringLiteral("刷错题")), qPrintable(body2.right(600)));
    QVERIFY2(body2.contains(QStringLiteral("只刷错题")), qPrintable(body2.right(600)));
    QVERIFY2(body2.contains(QStringLiteral("能独立做对")), qPrintable(body2.right(600)));
    QVERIFY2(!body2.contains(QStringLiteral("（跳过）")), qPrintable(body2.right(600)));

    QVariantMap ans;
    ans.insert(QStringLiteral("confirm_%1").arg(id), answerMap({QStringLiteral("使用 AI 总结（推荐）")}));
    QVERIFY(summary.submitAnswers(ans));
    QCOMPARE(summary.state(), QStringLiteral("idle"));
    QCOMPARE(taskById(today, id).value(QStringLiteral("purpose")).toString(), QStringLiteral("把高数错题刷完并独立做对"));
}

void TaskSummaryTest::keepOriginalDraftRestoreAndCancel()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    QVERIFY(today.addTask(QStringLiteral("写实验报告")));
    const int id = today.tasks().first().toMap().value(QStringLiteral("id")).toInt();
    const QString call1 = QStringLiteral(
        "{\"items\":[{\"id\":%1,\"purpose\":\"完成实验报告\",\"clear\":true,\"questions\":[]}]}").arg(id);
    SummaryMockServer server({SummaryMockServer::Reply{200, chatOk(call1)}, SummaryMockServer::Reply{200, chatOk(call1)}});
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));

    {
        TaskSummaryViewModel summary(&settings, &today, dbPath);
        QCOMPARE(summary.start(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(summary.state() == QStringLiteral("confirming"), 8000);
        QCOMPARE(summary.questions().size(), 1);
    }
    // 关掉重开：待确认草稿还在（没有重新调 AI）
    {
        TaskSummaryViewModel reopened(&settings, &today, dbPath);
        QCOMPARE(reopened.state(), QStringLiteral("confirming"));
        QCOMPARE(reopened.questions().size(), 1);
        QVERIFY(reopened.error().isEmpty());
        QCOMPARE(server.requests().size(), 1);
        // 选「保留原写法」→ 不改任务；草稿清掉
        QVariantMap ans;
        ans.insert(QStringLiteral("confirm_%1").arg(id), answerMap({QStringLiteral("保留原写法")}));
        QVERIFY(reopened.submitAnswers(ans));
        QCOMPARE(reopened.state(), QStringLiteral("idle"));
        QVERIFY(reopened.notice().contains(QStringLiteral("保留原写法")));
        QCOMPARE(taskById(today, id).value(QStringLiteral("purpose")).toString(), QString());
    }
    {
        // 再开始一次 → 出卡；取消 → 草稿清掉
        TaskSummaryViewModel again(&settings, &today, dbPath);
        QCOMPARE(again.state(), QStringLiteral("idle"));
        QCOMPARE(again.start(), 1);
        QTRY_VERIFY_WITH_TIMEOUT(again.state() == QStringLiteral("confirming"), 8000);
        QCOMPARE(again.questions().size(), 1);
        again.cancel();
        QCOMPARE(again.state(), QStringLiteral("idle"));
        QVERIFY(again.notice().contains(QStringLiteral("取消")));
    }
    {
        TaskSummaryViewModel afterCancel(&settings, &today, dbPath);
        QCOMPARE(afterCancel.state(), QStringLiteral("idle")); // 取消后草稿不再恢复
    }
    QCOMPARE(server.requests().size(), 2);
    QCOMPARE(taskById(today, id).value(QStringLiteral("purpose")).toString(), QString());
}

void TaskSummaryTest::badReplyKeepsTasks()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    QVERIFY(today.addTask(QStringLiteral("整理笔记")));
    const int id = today.tasks().first().toMap().value(QStringLiteral("id")).toInt();

    SummaryMockServer server({SummaryMockServer::Reply{200, chatOk(QStringLiteral("这不是 JSON"))}});
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    TaskSummaryViewModel summary(&settings, &today, dbPath);

    QCOMPARE(summary.start(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(summary.state() == QStringLiteral("idle"), 8000);
    QVERIFY(summary.error().contains(QStringLiteral("任务总结失败")));
    QCOMPARE(server.requests().size(), 1);
    QCOMPARE(taskById(today, id).value(QStringLiteral("purpose")).toString(), QString());
    QCOMPARE(taskById(today, id).value(QStringLiteral("title")).toString(), QStringLiteral("整理笔记"));
    QCOMPARE(summary.eligibleCount(), 1); // 失败后还能再试
}

static QByteArray chatWithFinishSummary(const QString &content, const QString &finishReason)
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

void TaskSummaryTest::truncatedAndMultilineAndSettlingGuard()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    QVERIFY(today.addTask(QStringLiteral("手抄\n代码模板")));
    const int id = today.tasks().first().toMap().value(QStringLiteral("id")).toInt();

    const QString okCall1 = QStringLiteral(
        "{\"items\":[{\"id\":%1,\"purpose\":\"记住代码模板\",\"clear\":true,\"questions\":[]}]}").arg(id);
    SummaryMockServer server({
        SummaryMockServer::Reply{200, chatWithFinishSummary(
            QStringLiteral("{\"items\":[{\"id\":%1,\"pur").arg(id), QStringLiteral("length"))},
        SummaryMockServer::Reply{200, chatOk(okCall1)}
    });
    const quint16 port = server.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));
    TaskSummaryViewModel summary(&settings, &today, dbPath);

    // 1) finish_reason=length 半截 JSON → 按截断失败处理，不写任务、可重试。
    QCOMPARE(summary.start(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(summary.state() == QStringLiteral("idle")
                                     && summary.error().contains(QStringLiteral("截断")), 8000);
    QCOMPARE(summary.state(), QStringLiteral("idle"));
    QCOMPARE(taskById(today, id).value(QStringLiteral("purpose")).toString(), QString());
    QCOMPARE(server.requests().size(), 1);

    // 2) 重试成功；请求里多行任务压成一行（不污染任务列表行数）、max_tokens=4000、UA 统一。
    QCOMPARE(summary.start(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(summary.state() == QStringLiteral("confirming"), 8000);
    QCOMPARE(server.requests().size(), 2);
    const QByteArray req2 = server.requests().at(1);
    const QByteArray hdrs = req2.left(req2.indexOf("\r\n\r\n")).toLower();
    QVERIFY(hdrs.contains(("user-agent: " + PoseVersion::userAgent().toLower()).toUtf8()));
    const QJsonObject body2 = QJsonDocument::fromJson(req2.mid(req2.indexOf("\r\n\r\n") + 4)).object();
    QCOMPARE(body2.value(QStringLiteral("max_tokens")).toInt(), 4000);
    const QString userPrompt = body2.value(QStringLiteral("messages")).toArray().at(1).toObject()
            .value(QStringLiteral("content")).toString();
    QVERIFY(userPrompt.contains(QStringLiteral("手抄 / 代码模板")));
    QVERIFY(!userPrompt.contains(QStringLiteral("手抄\n代码模板")));

    // 3) 确认时若进入 settling，采用被拦且草稿还在；解除后可正常采用。
    QVariantMap answers;
    answers.insert(QStringLiteral("confirm_%1").arg(id), answerMap({QStringLiteral("使用 AI 总结（推荐）")}));
    today.setSettling(true);
    QVERIFY(!summary.submitAnswers(answers));
    QVERIFY(summary.error().contains(QStringLiteral("正在结算")));
    QCOMPARE(summary.state(), QStringLiteral("confirming"));
    today.setSettling(false);
    summary.clearMessages();
    QVERIFY(summary.submitAnswers(answers));
    QCOMPARE(taskById(today, id).value(QStringLiteral("purpose")).toString(), QStringLiteral("记住代码模板"));

    // 4) 逾期时撤销总结被拦（revertPurpose 也走同一守卫）。
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 23)));
    QVERIFY(today.overdue());
    QVERIFY(!summary.revertPurpose(id));
    QCOMPARE(taskById(today, id).value(QStringLiteral("purpose")).toString(), QStringLiteral("记住代码模板"));
}

// v0.28（J5）：任务总结 AI 请求在途时任务被删，回包立即作废并清草稿；call2 失败退回 clarify 也同样复查。
void TaskSummaryTest::taskSummaryInFlightTaskChangeInvalidatesReply()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    int connCounter = 0;
    auto draftRows = [&connCounter](const QString &dbPath) {
        const QString conn = QStringLiteral("task_summary_j5_%1").arg(++connCounter);
        int n = -1;
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
            db.setDatabaseName(dbPath);
            if (db.open()) {
                QSqlQuery q(db);
                if (q.exec(QStringLiteral("SELECT COUNT(*) FROM meta WHERE key='task_summary_draft_v021'")) && q.next())
                    n = q.value(0).toInt();
                db.close();
            }
        }
        QSqlDatabase::removeDatabase(conn);
        return n;
    };

    // 1) call1 在途删一条任务 → 合法回包也应立即作废成 idle，不写草稿。
    {
        const QString dbPath = dir.filePath(QStringLiteral("s1.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("s1.json")), dbPath);
        TodayViewModel today(dbPath);
        today.setTodayForTests(QDate(2026, 12, 26));
        QVERIFY(today.addTask(QStringLiteral("手抄三遍代码模板")));
        QVERIFY(today.addTask(QStringLiteral("看一节高数课")));
        int idA = 0, idB = 0;
        for (const QVariant &v : today.tasks()) {
            const QVariantMap m = v.toMap();
            if (m.value(QStringLiteral("title")).toString() == QStringLiteral("手抄三遍代码模板"))
                idA = m.value(QStringLiteral("id")).toInt();
            else
                idB = m.value(QStringLiteral("id")).toInt();
        }
        QJsonObject itemA{{QStringLiteral("id"), idA}, {QStringLiteral("purpose"), QStringLiteral("记住代码模板")},
                          {QStringLiteral("clear"), true}, {QStringLiteral("questions"), QJsonArray()}};
        QJsonObject itemB{{QStringLiteral("id"), idB}, {QStringLiteral("purpose"), QStringLiteral("理解高数知识")},
                          {QStringLiteral("clear"), true}, {QStringLiteral("questions"), QJsonArray()}};
        QJsonObject body{{QStringLiteral("items"), QJsonArray{itemA, itemB}}};
        SummaryMockServer server({{200, chatOk(QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Compact)))}});
        const quint16 port = server.start();
        QVERIFY(port != 0);
        QVERIFY(configureDeepSeek(settings, port));
        TaskSummaryViewModel summary(&settings, &today, dbPath);

        QCOMPARE(summary.start(), 2);
        QCOMPARE(summary.state(), QStringLiteral("requesting"));
        // 同一轮事件循环内立刻删任务：今天.changed 发出时仍是 requesting，随后处理 mock 回包。
        QVERIFY(today.removeTask(idA));
        QTRY_VERIFY_WITH_TIMEOUT(summary.state() != QStringLiteral("requesting"), 8000);
        QCOMPARE(summary.state(), QStringLiteral("idle"));
        QVERIFY(summary.items().isEmpty());
        QCOMPARE(draftRows(dbPath), 0);
        QVERIFY(summary.error().contains(QStringLiteral("任务清单变了")));
    }

    // 2) call2 在途任务已变，随后 mock 返回 500 失败回退 clarify：也要立即作废且不保留 meta 草稿。
    {
        const QString dbPath = dir.filePath(QStringLiteral("s2.db"));
        SettingsViewModel settings(dir.filePath(QStringLiteral("s2.json")), dbPath);
        TodayViewModel today(dbPath);
        today.setTodayForTests(QDate(2026, 12, 26));
        QVERIFY(today.addTask(QStringLiteral("手抄两遍笔记")));
        const int idA = today.tasks().first().toMap().value(QStringLiteral("id")).toInt();
        QJsonObject qOpt1{{QStringLiteral("label"), QStringLiteral("甲")}, {QStringLiteral("description"), QStringLiteral("")}};
        QJsonObject qOpt2{{QStringLiteral("label"), QStringLiteral("乙")}, {QStringLiteral("description"), QStringLiteral("")}};
        QJsonObject question{{QStringLiteral("id"), QStringLiteral("q1")}, {QStringLiteral("question"), QStringLiteral("重点是什么？")},
                             {QStringLiteral("options"), QJsonArray{qOpt1, qOpt2}}, {QStringLiteral("multi_select"), false}};
        QJsonObject item{{QStringLiteral("id"), idA}, {QStringLiteral("purpose"), QStringLiteral("理解笔记")},
                         {QStringLiteral("clear"), false}, {QStringLiteral("questions"), QJsonArray{question}}};
        QJsonObject body{{QStringLiteral("items"), QJsonArray{item}}};
        SummaryMockServer server({
            {200, chatOk(QString::fromUtf8(QJsonDocument(body).toJson(QJsonDocument::Compact)))},
            {500, QByteArrayLiteral("{\"error\":{\"message\":\"mock call2 failed\"}}")},
        });
        const quint16 port = server.start();
        QVERIFY(port != 0);
        QVERIFY(configureDeepSeek(settings, port));
        TaskSummaryViewModel summary(&settings, &today, dbPath);

        summary.start();
        QTRY_VERIFY_WITH_TIMEOUT(summary.state() == QStringLiteral("clarify"), 8000);
        QCOMPARE(draftRows(dbPath), 1);
        QVERIFY(summary.submitAnswers(QVariantMap())); // 跳过澄清问题 → 发起 call2，state 变 requesting
        QCOMPARE(summary.state(), QStringLiteral("requesting"));
        QVERIFY(today.removeTask(idA)); // call2 在途删除任务
        QTRY_VERIFY_WITH_TIMEOUT(summary.state() == QStringLiteral("idle"), 8000);
        QVERIFY(summary.items().isEmpty());
        QCOMPARE(draftRows(dbPath), 0);
    }
}

QTEST_GUILESS_MAIN(TaskSummaryTest)
#include "tst_task_summary.moc"
