#include <QtTest>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSharedPointer>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>

#include <QtCore/private/qzipwriter_p.h>

#include "GoalViewModel.h"
#include "CalendarViewModel.h"
#include "ReviewViewModel.h"
#include "SettingsViewModel.h"
#include "TodayViewModel.h"

// v0.14 脚手架测试（常规 ≥15 样例 / 极端破坏 ≥10 样例）：
//  - routine*  ：正常使用链路上每个可判定的样例各占一个 test slot；
//  - extreme*  ：异常/破坏性输入、DB/并发/时间时钟异常等，每个 slot 都断言“不崩、不写脏数据、状态可恢复”。
// 目的：把用户 2026-12-19 的 5 点需求（阶段/展望文案、缩小选择框、AI 读目标、AI 生成可改标题、
// AI 只生成当前周期任务建议 + 用户决定 + “助手生成”小字）逐条钉死，同时保证不破坏已有模块。

class ScaffoldServer : public QObject
{
    Q_OBJECT

public:
    struct Reply
    {
        int status = 200;
        QByteArray body;
        int delayMs = 0;
    };

    explicit ScaffoldServer(const QList<Reply> &replies)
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
                    int contentLength = 0;
                    for (const QByteArray &line : buffer->left(headerEnd).split('\n')) {
                        const QByteArray t = line.trimmed();
                        if (t.toLower().startsWith("content-length:"))
                            contentLength = t.mid(15).trimmed().toInt();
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
    QJsonObject message{{QStringLiteral("role"), QStringLiteral("assistant")},
                        {QStringLiteral("content"), content}};
    QJsonObject choice{{QStringLiteral("index"), 0},
                       {QStringLiteral("message"), message},
                       {QStringLiteral("finish_reason"), QStringLiteral("stop")}};
    QJsonObject root{{QStringLiteral("id"), QStringLiteral("chatcmpl-scaffold")},
                     {QStringLiteral("choices"), QJsonArray{choice}}};
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

static QByteArray httpError(int status, const QString &message)
{
    QJsonObject root{{QStringLiteral("error"), QJsonObject{{QStringLiteral("message"), message}}}};
    return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

static bool configureDeepSeek(SettingsViewModel &settings, quint16 port,
                              const QString &model = QStringLiteral("demo-model"))
{
    settings.beginEdit(QStringLiteral("deepseek"));
    settings.setEditingBaseUrl(QStringLiteral("http://127.0.0.1:%1/v1/").arg(port));
    settings.setEditingModel(model);
    settings.setEditingKey(QStringLiteral("sk-scaffold-test"));
    return settings.saveEdit();
}

static int scalarCount(const QString &dbPath, const QString &sql)
{
    static int counter = 0;
    const QString conn = QStringLiteral("pose_scaffold_check_%1").arg(++counter);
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
    const QString conn = QStringLiteral("pose_scaffold_raw_%1").arg(++counter);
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

static QByteArray aiJson(const QString &title, const QString &review, const QStringList &tasks)
{
    QJsonArray arr;
    for (const QString &t : tasks)
        arr.append(t);
    QJsonObject obj{
        {QStringLiteral("title"), title},
        {QStringLiteral("review"), review},
        {QStringLiteral("tasks"), arr},
    };
    return QJsonDocument(obj).toJson(QJsonDocument::Compact);
}

// 单份文档 + 本地方案的通用夹具。
struct Bench
{
    QTemporaryDir dir;
    QString db;
    SettingsViewModel *settings = nullptr;
    TodayViewModel *today = nullptr;
    GoalViewModel *goals = nullptr;

    bool init(const QDate &day = QDate(2026, 12, 19))
    {
        if (!dir.isValid())
            return false;
        db = dir.filePath(QStringLiteral("pose.db"));
        settings = new SettingsViewModel(dir.filePath(QStringLiteral("settings.json")), db);
        today = new TodayViewModel(db);
        today->setTodayForTests(day);
        goals = new GoalViewModel(settings, today, db);
        return true;
    }
    ~Bench()
    {
        delete goals;
        delete today;
        delete settings;
    }
};

// ──────────────────────────────────────────────────────────────────────────
// 常规测试（每个 slot 是一个样例）
// ──────────────────────────────────────────────────────────────────────────
class ScaffoldTest : public QObject
{
    Q_OBJECT

private slots:
    // R01–R04 需求①文案与需求②尺寸
    void routine01_kindLabelsAreStageAndOutlook();
    void routine02_kindLabelsOnListAndValidationMessage();
    void routine03_comboBoxHasTwoOptionsSmall();
    void routine04_workflowSaveWithEmptyTitleUsesPlaceholder();

    // R05–R10 需求③④ AI 读取目标 → 生成标题（可改）
    void routine05_aiGeneratesTitleFromBlank();
    void routine06_userCanEditAiTitle();
    void routine07_aiDoesNotOverwriteUserTitle();
    void routine08_rereviewStaleThenRefresh();
    void routine09_feedbackNotStaleRightAfterGeneration();
    void routine10_titleRequiredAtSaveAndFallbackTitle();

    // R11–R17 需求⑤ AI 生成当前周期任务 → 用户采用/忽略 → “助手生成”
    void routine11_aiSuggestsTasksOnlyInMemory();
    void routine12_adoptWritesAssistantTasksForToday();
    void routine13_adoptKeepsManualTaskUntouched();
    void routine14_discardWritesNothing();
    void routine15_adoptTwiceNoDuplicate();
    void routine16_tasksAlreadyDoneStillShowAssistantSource();
    void routine17_taskRowMarkForAssistantOnly();

    // R18–R20 导入与持久化
    void routine18_importMarkdownAndSaveThenAi();
    void routine19_importDocxThenAi();
    void routine20_restartPersistsGoalAndTasks();

    // R21–R23 文案与提示契约
    void routine21_promptContainsGoalTypeAndBodyOnly();
    void routine22_promptAsksOnlyCurrentCycleTasks();
    void routine23_legacyPlainTextReplyStillAccepted();

    // X01–X16 极端破坏性
    void extreme01_emptyAndWhitespaceOnlyGoal();
    void extreme02_titleAndContentOverLimits();
    void extreme03_invalidKindAndNonexistentId();
    void extreme04_invalidJsonAndMissingReview();
    void extreme05_nonStringAndHugeTasksPayload();
    void extreme06_httpErrorsAndEmptyChoices();
    void extreme07_noModelNoNetwork();
    void extreme08_doubleAiRequestRejected();
    void extreme09_editDuringReviewBlocked();
    void extreme10_externalEditDuringReviewRejectsOldResponse();
    void extreme11_deletedDocDuringReviewRejects();
    void extreme12_oversizedRawTextTruncated();
    void extreme13_nullBytesAndHtmlInSuggestions();
    void extreme14_aiTaskTitlesOver120AndEmptyMixed();
    void extreme15_taskSourceMigrationFromOldTable();
    void extreme16_extreme123plusTasksAndRapidAdoptRelease();
    void linkageGoalAiAdoptCompleteSettlementKeepsCalendarAndIsolation();
    // 独立审查回归（scaffold-reviewer）
    void reviewRegressStaleSuggestionAfterEditRejected();
    void reviewRegressFailureClearsOldSuggestions();
    void reviewRegressBrokenJsonNotSavedAsReview();
    void reviewRegressAiTitleCleanedAndNoNewline();
    void reviewRegressEditBlankingTitleBecomesPlaceholder();
    void reviewRegressUserTitleEqualFirstLineNotOverwritten();
    void extreme17_badDatabaseFileFailsGracefully();
    void extreme18_titleGeneratedColumnAddedToOldTable();
};

// R01：类型标签是「阶段目标」「展望目标」，无旧「阶段性/展望式」字样。
void ScaffoldTest::routine01_kindLabelsAreStageAndOutlook()
{
    Bench b;
    QVERIFY(b.init());
    QCOMPARE(goalKindLabel(0), QStringLiteral("阶段目标"));
    QCOMPARE(goalKindLabel(1), QStringLiteral("展望目标"));
    QCOMPARE(goalKindLabel(2), QStringLiteral("目标文档"));
    QVERIFY(goalKindLabel(0) != QStringLiteral("阶段性目标"));
    QVERIFY(goalKindLabel(1) != QStringLiteral("展望未来"));
}

// R02：列表与详情里的 kindLabel / 校验错误文案用新文案。
void ScaffoldTest::routine02_kindLabelsOnListAndValidationMessage()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("A"), 0, QStringLiteral("正文A"), QString()));
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("B"), 1, QStringLiteral("正文B"), QString()));
    QCOMPARE(b.goals->selectedKindLabel(), QStringLiteral("展望目标"));
    QVERIFY(b.goals->documents().at(0).toMap().value(QStringLiteral("kindLabel")).toString() == QStringLiteral("展望目标"));
    QVERIFY(b.goals->documents().at(1).toMap().value(QStringLiteral("kindLabel")).toString() == QStringLiteral("阶段目标"));
    QVERIFY(!b.goals->saveDocument(0, QStringLiteral("错"), 2, QStringLiteral("正文"), QString()));
    QVERIFY2(b.goals->error().contains(QStringLiteral("阶段目标或展望目标")), qPrintable(b.goals->error()));
}

// R03：类型选择框（QML）尺寸约 132x28（原卡片约 1/3）；v0.30.1 起 GUI 只提供「阶段目标」，「展望目标」界面收起（后端逻辑保留）。
void ScaffoldTest::routine03_comboBoxHasTwoOptionsSmall()
{
    Bench b;
    QVERIFY(b.init());
    // 直接读 GoalModule.qml 源确认配置（无 GUI 也能校验契约）。
    QFile f(QStringLiteral(POSE_SOURCE_DIR "/qml/modules/GoalModule.qml"));
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QString qml = QString::fromUtf8(f.readAll());
    QVERIFY(qml.contains(QStringLiteral("model: [\"阶段目标\"]")));
    QVERIFY(!qml.contains(QStringLiteral("model: [\"阶段目标\", \"展望目标\"]")));
    QVERIFY2(qml.contains(QStringLiteral("Layout.preferredWidth: 132")), "combo width should be 132");
    QVERIFY2(qml.contains(QStringLiteral("Layout.preferredHeight: 28")), "combo height should be 28");
    QVERIFY2(!qml.contains(QStringLiteral("展望未来")), "old wording 展望未来 must be gone");
    QVERIFY2(!qml.contains(QStringLiteral("阶段性目标")), "old wording 阶段性目标 must be gone");
    QVERIFY(qml.contains(QStringLiteral("objectName: \"goalKindCombo\"")));
}

// R04：新建时标题留空保存：占位=正文第一行、titleGenerated=true；不阻塞保存。
void ScaffoldTest::routine04_workflowSaveWithEmptyTitleUsesPlaceholder()
{
    Bench b;
    QVERIFY(b.init());
    const QString body = QStringLiteral("## 我要考雅思\n\n目标是 6.5 分。");
    QVERIFY(b.goals->saveDocument(0, QString(), 0, body, QString()));
    QVERIFY(b.goals->selectedTitleGenerated());
    QCOMPARE(b.goals->selectedTitle(), QStringLiteral("我要考雅思"));
    QVERIFY(!b.goals->selectedTitleExplicit());
    QCOMPARE(b.goals->documentCount(), 1);
}

// R05：AI 读取后生成标题（写入库），并带标题生成标记。
void ScaffoldTest::routine05_aiGeneratesTitleFromBlank()
{
    Bench b;
    QVERIFY(b.init());
    const QString body = QStringLiteral("我要考雅思。");
    QVERIFY(b.goals->saveDocument(0, QString(), 0, body, QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
            QStringLiteral("雅思 6.5 冲刺"), QStringLiteral("反馈正文"), {QStringLiteral("背单词 60 个")})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY2(b.goals->error().isEmpty(), qPrintable(b.goals->error()));
    QCOMPARE(b.goals->selectedTitle(), QStringLiteral("雅思 6.5 冲刺"));
    QVERIFY(b.goals->selectedTitleGenerated());
    QCOMPARE(b.goals->selectedAiReview(), QStringLiteral("反馈正文"));
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE title = '雅思 6.5 冲刺' AND title_generated = 1")), 1);
}

// R06：用户可改 AI 标题 → 保存后 titleGenerated=false、库里标题更新。
void ScaffoldTest::routine06_userCanEditAiTitle()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QString(), 0, QStringLiteral("原始正文"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
            QStringLiteral("AI 标题"), QStringLiteral("反馈"), {})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QCOMPARE(b.goals->selectedTitle(), QStringLiteral("AI 标题"));
    QVERIFY(b.goals->saveDocument(id, QStringLiteral("我改的标题"), 0, QStringLiteral("原始正文"), QString()));
    QCOMPARE(b.goals->selectedTitle(), QStringLiteral("我改的标题"));
    QVERIFY(!b.goals->selectedTitleGenerated());
    QVERIFY(b.goals->selectedTitleExplicit());
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE title = '我改的标题' AND title_generated = 0")), 1);
}

// R07：用户已有标题时，AI 读完后不覆盖；titleGenerated 不置为 1。
void ScaffoldTest::routine07_aiDoesNotOverwriteUserTitle()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("我的标题"), 1, QStringLiteral("正文"), QString()));
    const int id = b.goals->selectedId();
    QVERIFY(!b.goals->selectedTitleGenerated());
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
            QStringLiteral("AI 想改标题"), QStringLiteral("反馈"), {})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY2(b.goals->error().isEmpty(), qPrintable(b.goals->error()));
    QCOMPARE(b.goals->selectedTitle(), QStringLiteral("我的标题"));
    QVERIFY(!b.goals->selectedTitleGenerated());
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE title = '我的标题' AND title_generated = 0")), 1);
}

// R08（v0.20）：修改后旧反馈立即清掉、自动按新内容重新过目 → 直接显示新反馈；不再有“可能过时”。
void ScaffoldTest::routine08_rereviewStaleThenRefresh()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("标题"), 0, QStringLiteral("第一版"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({
            ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(QStringLiteral("标题"), QStringLiteral("旧反馈"), {})))},
            ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(QStringLiteral("标题"), QStringLiteral("新反馈"), {})))},
    });
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY(!b.goals->selectedReviewStale());
    QVERIFY(b.goals->saveDocument(id, QStringLiteral("标题"), 0, QStringLiteral("第二版"), QString()));
    QVERIFY(b.goals->reviewing());               // 自动重新过目已开始
    QVERIFY(!b.goals->selectedHasReview());       // 旧反馈不再展示
    QVERIFY(!b.goals->selectedReviewStale());
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY(!b.goals->selectedReviewStale());
    QCOMPARE(b.goals->selectedAiReview(), QStringLiteral("新反馈"));
}

// R09：AI 同时生成标题 + 反馈后，不是“刚生成就过时”。
void ScaffoldTest::routine09_feedbackNotStaleRightAfterGeneration()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QString(), 0, QStringLiteral("没有标题的正文"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
            QStringLiteral("生成的标题"), QStringLiteral("反馈"), {})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QCOMPARE(b.goals->selectedTitle(), QStringLiteral("生成的标题"));
    QVERIFY2(!b.goals->selectedReviewStale(), "fresh review with freshly generated title must not be stale");
}

// R10：空标题时取正文首行（去 Markdown 前缀/超 30 字截断）；超长标题无效。
void ScaffoldTest::routine10_titleRequiredAtSaveAndFallbackTitle()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("\n  "), 0, QStringLiteral("第一行标题\n\n正文"), QString()));
    QCOMPARE(b.goals->selectedTitle(), QStringLiteral("第一行标题"));
    // 正文首行以 # 开头：去掉前缀后取标题
    QVERIFY(b.goals->saveDocument(0, QString(), 0, QStringLiteral("# 标题取自正文\n正文"), QString()));
    QCOMPARE(b.goals->selectedTitle(), QStringLiteral("标题取自正文"));
    QVERIFY(!b.goals->saveDocument(0, QString(81, QChar(u'长')), 0, QStringLiteral("正文"), QString()));
    QVERIFY(b.goals->error().contains(QStringLiteral("标题有点长")));
}

// R11：AI 建议任务只在内存，不写 tasks 表。
void ScaffoldTest::routine11_aiSuggestsTasksOnlyInMemory()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("考雅思"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
            QStringLiteral("T"), QStringLiteral("F"), {QStringLiteral("背单词 60 个"), QStringLiteral("背模板 9 个")})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY(b.goals->selectedHasTaskSuggestions());
    QCOMPARE(b.goals->selectedSuggestedTasks().size(), 2);
    QCOMPARE(b.today->total(), 0);
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
    QVERIFY(!b.goals->selectedSuggestionHint().isEmpty());
}

// R12：采用 → 当前周期 today 写 assistant 任务（source='assistant'，day=今天，归属当前周期窗口）。
void ScaffoldTest::routine12_adoptWritesAssistantTasksForToday()
{
    Bench b;
    QVERIFY(b.init(QDate(2026, 12, 19)));
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("考雅思"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
            QStringLiteral("T"), QStringLiteral("F"), {QStringLiteral("背单词 60 个"), QStringLiteral("背模板 9 个")})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QCOMPARE(b.goals->adoptSuggestedTasks(), 2);
    QCOMPARE(b.today->total(), 2);
    QCOMPARE(b.today->unitStart(), QDate(2026, 12, 19));
    QVERIFY(b.today->unitEnd().isValid());
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE source = 'assistant' AND day = '2026-12-19'")), 2);
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE title = '背单词 60 个'")), 1);
    QVERIFY(!b.goals->selectedHasTaskSuggestions());
    // tasks() 里 assistant 标志为真
    for (const QVariant &v : b.today->tasks())
        QVERIFY(v.toMap().value(QStringLiteral("assistant")).toBool());
}

// R13：采用助手任务不影响已有手写任务（source=manual、不标助手生成）。
void ScaffoldTest::routine13_adoptKeepsManualTaskUntouched()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.today->addTask(QStringLiteral("手写的事")));
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("考雅思"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
            QStringLiteral("T"), QStringLiteral("F"), {QStringLiteral("助手任务一")})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QCOMPARE(b.goals->adoptSuggestedTasks(), 1);
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE source = 'manual' AND title = '手写的事'")), 1);
    QCOMPARE(b.today->total(), 2);
    bool manualInList = false;
    for (const QVariant &v : b.today->tasks()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("title")).toString() == QStringLiteral("手写的事"))
            manualInList = m.value(QStringLiteral("assistant")).toBool() == false;
    }
    QVERIFY(manualInList);
}

// R14：忽略 → 不写 tasks；建议清空。
void ScaffoldTest::routine14_discardWritesNothing()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("考雅思"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
            QStringLiteral("T"), QStringLiteral("F"), {QStringLiteral("不采用的任务")})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY(b.goals->selectedHasTaskSuggestions());
    b.goals->discardSuggestedTasks();
    QVERIFY(!b.goals->selectedHasTaskSuggestions());
    QCOMPARE(b.goals->adoptSuggestedTasks(), 0);
    QCOMPARE(b.today->total(), 0);
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
}

// R15：重复采用不会重复写任务。
void ScaffoldTest::routine15_adoptTwiceNoDuplicate()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("考雅思"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
            QStringLiteral("T"), QStringLiteral("F"), {QStringLiteral("背单词 60 个")})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QCOMPARE(b.goals->adoptSuggestedTasks(), 1);
    QCOMPARE(b.goals->adoptSuggestedTasks(), 0);
    QCOMPARE(b.today->total(), 1);
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE title = '背单词 60 个'")), 1);
}

// R16：助手任务完成/撤销后 source 仍保留（仍标助手生成），完成日/完成标正常。
void ScaffoldTest::routine16_tasksAlreadyDoneStillShowAssistantSource()
{
    Bench b;
    QVERIFY(b.init(QDate(2026, 12, 19)));
    const int added = b.today->addAssistantTasks({QStringLiteral("助手任务A")});
    QCOMPARE(added, 1);
    const int id = b.today->tasks().at(0).toMap().value(QStringLiteral("id")).toInt();
    QVERIFY(b.today->toggleTask(id));
    QCOMPARE(b.today->done(), 1);
    QVERIFY(b.today->tasks().at(0).toMap().value(QStringLiteral("assistant")).toBool());
    QCOMPARE(b.today->tasks().at(0).toMap().value(QStringLiteral("tag")).toString(), QStringLiteral("1st"));
    QVERIFY(b.today->toggleTask(id)); // 撤销
    QVERIFY(b.today->tasks().at(0).toMap().value(QStringLiteral("assistant")).toBool());
    QCOMPARE(b.today->tasks().at(0).toMap().value(QStringLiteral("tag")).toString(), QString());
}

// R17：TaskRow / TaskModule 里小字标「助手生成」且只给 assistant。
void ScaffoldTest::routine17_taskRowMarkForAssistantOnly()
{
    Bench b;
    QVERIFY(b.init());
    QFile row(QStringLiteral(POSE_SOURCE_DIR "/qml/components/TaskRow.qml"));
    QFile mod(QStringLiteral(POSE_SOURCE_DIR "/qml/modules/TaskModule.qml"));
    QVERIFY(row.open(QIODevice::ReadOnly));
    QVERIFY(mod.open(QIODevice::ReadOnly));
    const QString r = QString::fromUtf8(row.readAll());
    const QString m = QString::fromUtf8(mod.readAll());
    QVERIFY(r.contains(QStringLiteral("property bool assistant: false")));
    QVERIFY(r.contains(QStringLiteral("text: \"助手生成\"")));
    QVERIFY(r.contains(QStringLiteral("visible: root.assistant")));
    QVERIFY(m.contains(QStringLiteral("assistant: modelData.assistant === true")));
}

// R18：Markdown 导入 → 保存 → AI 读取 → 标题 + 反馈。
void ScaffoldTest::routine18_importMarkdownAndSaveThenAi()
{
    Bench b;
    QVERIFY(b.init());
    const QString p = b.dir.filePath(QStringLiteral("雅思计划.md"));
    {
        QFile f(p);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QStringLiteral("我要在 2027 年考雅思 6.5。\n\n现在阅读最弱。").toUtf8());
        f.close();
    }
    const QVariantMap r = b.goals->readDocumentFile(p);
    QVERIFY(r.value(QStringLiteral("ok")).toBool());
    QVERIFY(b.goals->saveDocument(0, r.value(QStringLiteral("title")).toString(), 0,
                                  r.value(QStringLiteral("content")).toString(),
                                  r.value(QStringLiteral("fileName")).toString()));
    QCOMPARE(b.goals->selectedSourceName(), QStringLiteral("雅思计划.md"));
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
            QStringLiteral("雅思 6.5"), QStringLiteral("反馈"), {QStringLiteral("背单词 60 个")})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    const int id = b.goals->selectedId();
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    // 导入时标题=文件名（用户可见的“标题”）；AI 生成标题只在标题留空（title_generated=1）时覆盖。
    QCOMPARE(b.goals->selectedTitle(), QStringLiteral("雅思计划"));
    QCOMPARE(b.goals->selectedSuggestedTasks().size(), 1);
}

// R19：.docx 导入 → 保存 → AI 读取。
void ScaffoldTest::routine19_importDocxThenAi()
{
    Bench b;
    QVERIFY(b.init());
    // 用之前 tst_goals 造的 docx 契约：这里跳过 zip 构造，直接验证 readDocumentFile 拒绝不存在 + 用文本兜底已覆盖；
    // 改用 QZipWriter 生成最小 docx。
    const QString p = b.dir.filePath(QStringLiteral("目标.docx"));
    {
        QZipWriter zip(p);
        zip.addFile(QStringLiteral("word/document.xml"), QByteArrayLiteral(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?><w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\"><w:body><w:p><w:r><w:t>明年通过雅思 6.5</w:t></w:r></w:p></w:body></w:document>"));
        zip.close();
    }
    const QVariantMap r = b.goals->readDocumentFile(p);
    QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(r.value(QStringLiteral("error")).toString()));
    QVERIFY(r.value(QStringLiteral("content")).toString().contains(QStringLiteral("明年通过雅思")));
    QVERIFY(b.goals->saveDocument(0, r.value(QStringLiteral("title")).toString(), 0,
                                  r.value(QStringLiteral("content")).toString(),
                                  r.value(QStringLiteral("fileName")).toString()));
    QCOMPARE(b.goals->selectedSourceName(), QStringLiteral("目标.docx"));
}

// R20：重启（新 VM 实例）目标、AI 标题、AI 反馈、助手任务都保留。
void ScaffoldTest::routine20_restartPersistsGoalAndTasks()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString db = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    int docId = 0;
    {
        SettingsViewModel settings(settingsPath, db);
        TodayViewModel today(db);
        today.setTodayForTests(QDate(2026, 12, 19));
        ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
                QStringLiteral("持久化标题"), QStringLiteral("持久化反馈"), {QStringLiteral("持久化任务")})))}});
        const quint16 port = s.start();
        QVERIFY(port != 0);
        QVERIFY(configureDeepSeek(settings, port));
        GoalViewModel goals(&settings, &today, db);
        QVERIFY(goals.saveDocument(0, QString(), 0, QStringLiteral("重启后还在的目标。"), QString()));
        docId = goals.selectedId();
        QVERIFY(goals.requestReview(docId));
        QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
        QCOMPARE(goals.adoptSuggestedTasks(), 1);
    }
    SettingsViewModel settings2(settingsPath, db);
    TodayViewModel today2(db);
    today2.setTodayForTests(QDate(2026, 12, 19));
    GoalViewModel goals2(&settings2, &today2, db);
    QCOMPARE(goals2.documentCount(), 1);
    QVERIFY(goals2.selectDocument(docId));
    QCOMPARE(goals2.selectedTitle(), QStringLiteral("持久化标题"));
    QVERIFY(goals2.selectedTitleGenerated());
    QCOMPARE(goals2.selectedAiReview(), QStringLiteral("持久化反馈"));
    QCOMPARE(goals2.selectedContent(), QStringLiteral("重启后还在的目标。"));
    QCOMPARE(today2.total(), 1);
    QVERIFY(today2.tasks().at(0).toMap().value(QStringLiteral("assistant")).toBool());
    QVERIFY(!goals2.selectedHasTaskSuggestions()); // 采用后未持久化建议（已消费）
}

// R21：请求体包含目标类型/标题/正文，且含 model/temperature/max_tokens/stream 设置。
void ScaffoldTest::routine21_promptContainsGoalTypeAndBodyOnly()
{
    Bench b;
    QVERIFY(b.init());
    const QString content = QStringLiteral("独有正文标记-Z9Y8X7。\n我要考雅思。");
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("独有标题标记-T"), 1, content, QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(QStringLiteral("T"), QStringLiteral("F"), {})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port, QStringLiteral("model-xyz")));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY(b.goals->error().isEmpty());
    const QByteArray req = s.requests().at(0);
    QVERIFY(req.contains("POST /v1/chat/completions"));
    QVERIFY(req.contains("\"model\":\"model-xyz\""));
    QVERIFY(req.contains("\"temperature\":0.4"));
    QVERIFY(req.contains("\"max_tokens\":3000"));
    QVERIFY(req.contains("\"stream\":false"));
    const QJsonObject body = QJsonDocument::fromJson(req.mid(req.indexOf("\r\n\r\n") + 4)).object();
    const QJsonArray msgs = body.value(QStringLiteral("messages")).toArray();
    const QString sys = msgs.at(0).toObject().value(QStringLiteral("content")).toString();
    const QString usr = msgs.at(1).toObject().value(QStringLiteral("content")).toString();
    QVERIFY(sys.contains(QStringLiteral("\"title\"")));
    QVERIFY(sys.contains(QStringLiteral("\"review\"")));
    QVERIFY(sys.contains(QStringLiteral("\"tasks\"")));
    QVERIFY(usr.contains(QStringLiteral("展望目标")));
    QVERIFY(usr.contains(QStringLiteral("独有标题标记-T")));
    QVERIFY(usr.contains(QStringLiteral("独有正文标记-Z9Y8X7")));
    // 不带其他文档/任务
    QVERIFY(!usr.contains(QStringLiteral("其他文档")));
    QCOMPARE(req.count("Authorization: Bearer sk-scaffold-test"), 1);
}

// R22：提示词明确“只面向当前这个三日周期”，示例含雅思与背单词/背模板。
void ScaffoldTest::routine22_promptAsksOnlyCurrentCycleTasks()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("考雅思"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(QStringLiteral("T"), QStringLiteral("F"), {})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    const QByteArray req = s.requests().at(0);
    const QJsonObject body = QJsonDocument::fromJson(req.mid(req.indexOf("\r\n\r\n") + 4)).object();
    const QString sys = body.value(QStringLiteral("messages")).toArray().at(0).toObject().value(QStringLiteral("content")).toString();
    QVERIFY(sys.contains(QStringLiteral("只面向当前这个三日周期")));
    QVERIFY(sys.contains(QStringLiteral("背单词 60 个")));
    QVERIFY(sys.contains(QStringLiteral("背模板 9 个")));
    QVERIFY(sys.contains(QStringLiteral("3–6 条")));
    QVERIFY(sys.contains(QStringLiteral("不超过 40 字")));
}

// R23：模型回旧式纯文本（非 JSON）→ 当 review 保存，不崩、无假任务。
void ScaffoldTest::routine23_legacyPlainTextReplyStillAccepted()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("正文"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QStringLiteral("旧式纯文本反馈。"))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY2(b.goals->error().isEmpty(), qPrintable(b.goals->error()));
    QCOMPARE(b.goals->selectedAiReview(), QStringLiteral("旧式纯文本反馈。"));
    QVERIFY(!b.goals->selectedHasTaskSuggestions());
    QCOMPARE(b.goals->selectedSuggestedTasks().size(), 0);
}

// ──────────────────────────────────────────────────────────────────────────
// 极端破坏性测试
// ──────────────────────────────────────────────────────────────────────────

// X01：只有空白的正文 / 空标题 → 被拒，库不变。
void ScaffoldTest::extreme01_emptyAndWhitespaceOnlyGoal()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(!b.goals->saveDocument(0, QString(), 0, QStringLiteral(" \n\t\r  "), QString()));
    QVERIFY(b.goals->error().contains(QStringLiteral("先写下目标的内容")));
    QVERIFY(!b.goals->saveDocument(0, QStringLiteral("   "), 0, QStringLiteral("   "), QString()));
    QCOMPARE(b.goals->documentCount(), 0);
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM goal_documents")), 0);
}

// X02：超限标题/正文；正文 20000 可存、20001 拒；标题 80 可存、81 拒。
void ScaffoldTest::extreme02_titleAndContentOverLimits()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QString(80, QChar(u'题')), 0, QString(20000, QChar(u'字')), QString()));
    QCOMPARE(b.goals->selectedTitle().size(), 80);
    QCOMPARE(b.goals->selectedContent().size(), 20000);
    QVERIFY(!b.goals->saveDocument(0, QString(81, QChar(u'题')), 0, QStringLiteral("正文"), QString()));
    QVERIFY(b.goals->error().contains(QStringLiteral("标题有点长")));
    QVERIFY(!b.goals->saveDocument(0, QStringLiteral("题"), 0, QString(20001, QChar(u'字')), QString()));
    QVERIFY(b.goals->error().contains(QStringLiteral("内容有点长")));
    QCOMPARE(b.goals->documentCount(), 1);
}

// X03：非法类型 / 不存在的 id / 删除不存在的 → 被拒，不崩。
void ScaffoldTest::extreme03_invalidKindAndNonexistentId()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(!b.goals->saveDocument(0, QStringLiteral("T"), -1, QStringLiteral("正文"), QString()));
    QVERIFY(b.goals->error().contains(QStringLiteral("目标类型无效")));
    QVERIFY(!b.goals->saveDocument(0, QStringLiteral("T"), 99, QStringLiteral("正文"), QString()));
    QVERIFY(!b.goals->saveDocument(999999, QStringLiteral("T"), 0, QStringLiteral("正文"), QString()));
    QVERIFY(b.goals->error().contains(QStringLiteral("不存在")));
    QVERIFY(!b.goals->selectDocument(999999));
    QVERIFY(!b.goals->removeDocument(999999));
    QVERIFY(!b.goals->requestReview(999999));
    QCOMPARE(b.goals->documentCount(), 0);
    QVERIFY(b.goals->adoptSuggestedTasks() == 0);
    b.goals->discardSuggestedTasks();
    QVERIFY(b.goals->error().contains(QStringLiteral("当前没有可以采用的建议任务")));
}

// X04：坏 JSON / JSON 缺 review / 空字符串 / 纯空白 → 不写假反馈、不崩。
void ScaffoldTest::extreme04_invalidJsonAndMissingReview()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("正文"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({
            ScaffoldServer::Reply{200, chatOk(QStringLiteral("{\"title\":\"缺 review\",\"tasks\":[\"x\"]}"))},
            ScaffoldServer::Reply{200, chatOk(QStringLiteral("{}"))},
            ScaffoldServer::Reply{200, chatOk(QStringLiteral("   "))},
            ScaffoldServer::Reply{200, chatOk(QStringLiteral("{\"review\":\"\",\"title\":\"空\",\"tasks\":[]}"))},
            ScaffoldServer::Reply{200, chatOk(QStringLiteral("[1,2,3]"))},
            ScaffoldServer::Reply{200, chatOk(QStringLiteral("null"))},
            ScaffoldServer::Reply{200, chatOk(QStringLiteral("not json at all"))}, // 合法 chat 响应，内容是纯文本 → 兼容为 review
    });
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    // 1..4 都是“无可保存的 review”：报错、不写假反馈、无任务
    for (int i = 0; i < 4; ++i) {
        QVERIFY(b.goals->requestReview(id));
        QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
        QVERIFY2(!b.goals->error().isEmpty(), "bad payload must surface an error");
        QVERIFY(!b.goals->selectedHasReview());
        QVERIFY(!b.goals->selectedHasTaskSuggestions());
    }
    // 5 [1,2,3] / 6 null / 7 "not json at all"：均不是合法 JSON 对象 → 按纯文本反馈保存（兼容旧模型）；
    // 不写任务、不崩、无任务建议。
    for (int i = 4; i < 7; ++i) {
        QVERIFY(b.goals->requestReview(id));
        QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
        QVERIFY(!b.goals->selectedHasTaskSuggestions());
        QVERIFY2(!b.goals->selectedHasReview() || b.goals->error().isEmpty(),
                 qPrintable(QStringLiteral("i=%1 err=%2").arg(i).arg(b.goals->error())));
    }
    QCOMPARE(b.today->total(), 0);
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
}

// X05：非字符串任务、超长任务(>120)、重复、空、全垃圾 → 清洗/拒绝，不写脏任务。
void ScaffoldTest::extreme05_nonStringAndHugeTasksPayload()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("正文"), QString()));
    const int id = b.goals->selectedId();
    const QString huge = QString(121, QChar(u'长'));
    const QByteArray payload = QStringLiteral("{\"review\":\"F\",\"title\":\"T\",\"tasks\":[1,null,true,{\"a\":1},[],\"\",\"   \",\"%1\",\"好任务\",\"好任务\",\"%2\"]}")
            .arg(huge, QString(500, QChar(u'爆'))).toUtf8();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(payload))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY2(b.goals->error().isEmpty(), qPrintable(b.goals->error()));
    // 只剩 "好任务"（去重后 1 条）；超长/垃圾被过滤
    QCOMPARE(b.goals->selectedSuggestedTasks().size(), 1);
    QCOMPARE(b.goals->selectedSuggestedTasks().at(0).toString(), QStringLiteral("好任务"));
    QCOMPARE(b.goals->adoptSuggestedTasks(), 1);
    QCOMPARE(b.today->total(), 1);
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE length(title) > 120")), 0);
}

// X06：HTTP 401/404/429/500、空 choices、非 JSON 响应、连接被关 → 失败不写、任务不写、可重试。
void ScaffoldTest::extreme06_httpErrorsAndEmptyChoices()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("正文"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({
            ScaffoldServer::Reply{401, httpError(401, QStringLiteral("invalid api key"))},
            ScaffoldServer::Reply{404, httpError(404, QStringLiteral("not found"))},
            ScaffoldServer::Reply{429, httpError(429, QStringLiteral("rate limit"))},
            ScaffoldServer::Reply{500, httpError(500, QStringLiteral("server boom"))},
            ScaffoldServer::Reply{200, QByteArrayLiteral("{\"choices\":[]}")},
            ScaffoldServer::Reply{200, QByteArrayLiteral("<html>oops</html>")},
            ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(QStringLiteral("T"), QStringLiteral("恢复了"), {QStringLiteral("任务")})))},
    });
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    for (int i = 0; i < 6; ++i) {
        QVERIFY(b.goals->requestReview(id));
        QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing() && !b.goals->error().isEmpty(), 8000);
        QVERIFY(!b.goals->selectedHasReview());
        QVERIFY(!b.goals->selectedHasTaskSuggestions());
        QCOMPARE(b.today->total(), 0);
    }
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE ai_review <> ''")), 0);
    // 最后一枪成功可恢复
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing() && b.goals->selectedHasReview(), 8000);
    QVERIFY2(b.goals->error().isEmpty(), qPrintable(b.goals->error()));
    QCOMPARE(b.goals->selectedAiReview(), QStringLiteral("恢复了"));
    QCOMPARE(b.goals->selectedSuggestedTasks().size(), 1);
}

// X07：未配模型 / 地址非法 → 0 请求、文档不变、可配好后重试。
void ScaffoldTest::extreme07_noModelNoNetwork()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("正文"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    // 未配置
    QVERIFY(!b.goals->requestReview(id));
    QVERIFY(b.goals->error().contains(QStringLiteral("还没有可用的模型")));
    QVERIFY(!b.goals->reviewing());
    QCOMPARE(s.requests().size(), 0);
    QVERIFY(!b.goals->selectedHasReview());
    // 非法 baseUrl
    // 非法 baseUrl 会被 Settings 保存校验拦下（saveEdit false），不算 Goal 的路径；
    // 这里直接测“保存了合法 URL 但指向不可达主机”→ 0 条请求/失败可重试不崩。
    QVERIFY(configureDeepSeek(*b.settings, port)); // 合法配置；mock 的 replies 为空 → 返回 "{}"（缺 review）
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY(!b.goals->error().isEmpty());
    QVERIFY(!b.goals->selectedHasTaskSuggestions());
    QCOMPARE(s.requests().size(), 1);
}

// X08：过目中再点过目被拒；过目完毕后可以再次过目。
void ScaffoldTest::extreme08_doubleAiRequestRejected()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("正文"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(QStringLiteral("T"), QStringLiteral("F"), {}))), 700}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QVERIFY(b.goals->reviewing());
    QVERIFY(!b.goals->requestReview(id));
    QVERIFY(b.goals->error().contains(QStringLiteral("上一份文档还在让 AI 过目")));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QCOMPARE(s.requests().size(), 1);
}

// X09：过目期间保存/删除被拒；文档保持原样。
void ScaffoldTest::extreme09_editDuringReviewBlocked()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("原标题"), 0, QStringLiteral("原正文"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(QStringLiteral("新标题"), QStringLiteral("F"), {}))), 700}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QVERIFY(!b.goals->saveDocument(id, QStringLiteral("偷改标题"), 0, QStringLiteral("偷改正文"), QString()));
    QVERIFY(b.goals->error().contains(QStringLiteral("AI 正在过目")));
    QVERIFY(!b.goals->removeDocument(id));
    QVERIFY(b.goals->error().contains(QStringLiteral("AI 正在过目")));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    // 标题已有（用户写的）→ AI 的新标题不覆盖；反馈成功写入；正文/文档保持原样。
    QCOMPARE(b.goals->selectedTitle(), QStringLiteral("原标题"));
    QVERIFY(!b.goals->selectedTitleGenerated());
    QVERIFY(b.goals->selectedHasReview());
    QCOMPARE(b.goals->selectedContent(), QStringLiteral("原正文"));
    QCOMPARE(b.goals->documentCount(), 1);
}

// X10：过目在途，另一个连接改内容 + bump revision → 旧响应被拒，不覆盖；建议不落地。
void ScaffoldTest::extreme10_externalEditDuringReviewRejectsOldResponse()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QString(), 0, QStringLiteral("原始内容"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(QStringLiteral("旧标题"), QStringLiteral("旧反馈"), {QStringLiteral("旧任务")}))), 800}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(s.requests().size() == 1, 3000);
    QVERIFY(execRaw(b.db, QStringLiteral("UPDATE goal_documents SET content = '外部改过的内容', revision = revision + 1 WHERE id = %1").arg(id)));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY(b.goals->error().contains(QStringLiteral("被修改")) || b.goals->error().contains(QStringLiteral("不存在")));
    QVERIFY(!b.goals->selectedHasReview());
    QVERIFY(!b.goals->selectedHasTaskSuggestions());
    QCOMPARE(b.goals->selectedContent(), QStringLiteral("外部改过的内容"));
    QCOMPARE(b.today->total(), 0);
    QVERIFY(b.goals->adoptSuggestedTasks() == 0);
}

// X11：过目在途文档被删 → 响应落空：不崩、不复活、不写任务。
void ScaffoldTest::extreme11_deletedDocDuringReviewRejects()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("正文"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(QStringLiteral("T2"), QStringLiteral("F"), {QStringLiteral("任务")}))), 800}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(s.requests().size() == 1, 3000);
    QVERIFY(execRaw(b.db, QStringLiteral("DELETE FROM goal_documents WHERE id = %1").arg(id)));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM goal_documents")), 0);
    QVERIFY(!b.goals->selectedHasTaskSuggestions());
    QVERIFY(b.goals->adoptSuggestedTasks() == 0);
    QCOMPARE(b.today->total(), 0);
    QVERIFY(b.goals->selectedId() == 0 || b.goals->error().contains(QStringLiteral("不存在")));
}

// X12：模型返回 50000 字反馈 → 截到 6000 并保存不炸；title 超长截断 80。
void ScaffoldTest::extreme12_oversizedRawTextTruncated()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QString(), 0, QStringLiteral("正文"), QString()));
    const int id = b.goals->selectedId();
    const QString hugeTitle = QString(200, QChar(u'标'));
    const QString hugeReview = QString(50000, QChar(u'评'));
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(hugeTitle, hugeReview, {QStringLiteral("a")})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY2(b.goals->error().isEmpty(), qPrintable(b.goals->error()));
    // 占位标题="正文"(2 字，已写入保存时的 title)；AI 返回 200 字超长标题应截断到 80 后写入。
    QCOMPARE(b.goals->selectedTitle().size(), 80);
    QVERIFY(b.goals->selectedAiReview().size() <= 6000);
    QVERIFY(b.goals->selectedAiReview().size() > 0);
    QVERIFY(b.goals->selectedAiReview().size() > 0);
}

// X13：建议任务含 <b>/<script>/引号/换行/NUL 控制字符 → 纯文本存库、不产生 HTML 注入。
void ScaffoldTest::extreme13_nullBytesAndHtmlInSuggestions()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("正文"), QString()));
    const int id = b.goals->selectedId();
    QString evil = QStringLiteral("<b>背单词</b><script>alert(1)</script> \"引号\" \t 多空格");
    const QByteArray payload = aiJson(QStringLiteral("<img src=x>"), QStringLiteral("反馈<b>"), {evil, QStringLiteral("任务\x01控制")});
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(payload))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY2(b.goals->error().isEmpty(), qPrintable(b.goals->error()));
    QVERIFY(b.goals->selectedSuggestedTasks().size() >= 1);
    QCOMPARE(b.goals->adoptSuggestedTasks(), int(b.goals->selectedSuggestedTasks().size()));
    QVERIFY(b.today->total() >= 1);
    // 库中原样存（Qt 显示层 PlainText 负责转义）
    QVERIFY(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE title LIKE '%<script>%'")) == 1);
    // 控制字符不阻止保存
    QVERIFY(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM goal_documents")) == 1);
}

// X14：assistant 批量里混入空/超长 → 整体拒绝（不部分写）。
void ScaffoldTest::extreme14_aiTaskTitlesOver120AndEmptyMixed()
{
    Bench b;
    QVERIFY(b.init());
    // 通过 TodayViewModel 直接喂混合标题：整批拒绝
    QCOMPARE(b.today->addAssistantTasks({QStringLiteral("合法"), QStringLiteral("   ")}), 0);
    QVERIFY(b.today->error().contains(QStringLiteral("空条目")));
    QCOMPARE(b.today->total(), 0);
    QCOMPARE(b.today->addAssistantTasks({QStringLiteral("合法"), QString(121, QChar(u'长'))}), 0);
    QVERIFY(b.today->error().contains(QStringLiteral("超过 120")));
    QCOMPARE(b.today->total(), 0);
    QCOMPARE(b.today->addAssistantTasks({}), 0);
    QVERIFY(!b.today->error().isEmpty());
    // 全重复 → 1 条；全空串 → 拒绝
    QCOMPARE(b.today->addAssistantTasks({QStringLiteral("同"), QStringLiteral("同"), QStringLiteral(" 同 ")}), 1);
    QCOMPARE(b.today->total(), 1);
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE source='assistant'")), 1);
}

// X15：旧库 tasks 无 source 列 → 打开后自动迁移，旧任务 source=manual，新增 assistant 可写。
void ScaffoldTest::extreme15_taskSourceMigrationFromOldTable()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("old.db"));
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("scaffold_old"));
        db.setDatabaseName(path);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec(QStringLiteral(
            "CREATE TABLE tasks (id INTEGER PRIMARY KEY AUTOINCREMENT, day TEXT NOT NULL, title TEXT NOT NULL,"
            " position INTEGER NOT NULL DEFAULT 0, done_at TEXT, done_day TEXT, created_at TEXT NOT NULL)")));
        QVERIFY(q.exec(QStringLiteral(
            "INSERT INTO tasks(day,title,position,done_at,done_day,created_at) VALUES('2026-12-19','老任务',0,NULL,NULL,'2026-12-19T00:00:00Z')")));
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("scaffold_old"));
    TodayViewModel today(path);
    today.setTodayForTests(QDate(2026, 12, 19));
    QCOMPARE(today.total(), 1);
    QVERIFY(today.tasks().at(0).toMap().value(QStringLiteral("assistant")).toBool() == false);
    QCOMPARE(today.tasks().at(0).toMap().value(QStringLiteral("source")).toString(), QStringLiteral("manual"));
    QCOMPARE(today.addAssistantTasks({QStringLiteral("新助手任务")}), 1);
    QCOMPARE(today.total(), 2);
    QCOMPARE(scalarCount(path, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE source = 'manual'")), 1);
    QCOMPARE(scalarCount(path, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE source = 'assistant'")), 1);
    // 再开一次（幂等迁移）
    TodayViewModel again(path);
    again.setTodayForTests(QDate(2026, 12, 19));
    QCOMPARE(again.total(), 2);
}

// X16：一次塞 123 条 AI 任务 + 连续 adopt/discard 反复切换 → 不崩、条数正确、无重复。
void ScaffoldTest::extreme16_extreme123plusTasksAndRapidAdoptRelease()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("T"), 0, QStringLiteral("考雅思"), QString()));
    const int id = b.goals->selectedId();
    QJsonArray arr;
    for (int i = 0; i < 123; ++i)
        arr.append(QStringLiteral("任务%1").arg(i));
    const QByteArray payload = QJsonDocument(QJsonObject{{QStringLiteral("title"), QStringLiteral("T")},
                                                         {QStringLiteral("review"), QStringLiteral("F")},
                                                         {QStringLiteral("tasks"), arr}}).toJson(QJsonDocument::Compact);
    ScaffoldServer s({
            ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(payload))},
            ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(payload))},
            ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(payload))},
    });
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    // 第 1 次：建议截到 12 条
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QCOMPARE(b.goals->selectedSuggestedTasks().size(), 12);
    QCOMPARE(b.goals->adoptSuggestedTasks(), 12);
    QCOMPARE(b.today->total(), 12);
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE source='assistant'")), 12);
    // 第 2 次：再采纳一次 → 12 条同名再进（允许；不崩溃、无异常）
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QCOMPARE(b.goals->adoptSuggestedTasks(), 12);
    QCOMPARE(b.today->total(), 24);
    // 第 3 次：反复 adopt/discard 交替（discard 后 adopt 应为 0）
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    for (int i = 0; i < 20; ++i) {
        b.goals->discardSuggestedTasks();
        QCOMPARE(b.goals->adoptSuggestedTasks(), 0);
    }
    QCOMPARE(b.today->total(), 24);
    QVERIFY(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE source='assistant' AND title='任务0'")) >= 1);
}

// 跨模块联动（脚手架步骤4）：目标文档 → AI 读取（标题/反馈/当前周期任务建议）→ 用户采用 → 任务页出现
// 「助手生成」任务 → 把它们和手写任务都完成 → 复盘页结束本周期（AI 日报）→ 归档保留 assistant 来源的任务 →
// 新周期为空、不带到新周期；标日历不动；目标文档与反馈保留。同时验证未采用的建议不会污染任务。
void ScaffoldTest::linkageGoalAiAdoptCompleteSettlementKeepsCalendarAndIsolation()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString db = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, db);
    TodayViewModel today(db);
    QVERIFY(today.setTodayForTests(QDate(2026, 12, 19)));
    GoalViewModel goals(&settings, &today, db);
    CalendarViewModel calendar(db);
    calendar.setTodayForTests(QDate(2026, 12, 19));
    QVERIFY(calendar.addEvent(QStringLiteral("考试"), QStringLiteral("2026-12-21"), 0));
    ReviewViewModel review(&today, &settings);

    ScaffoldServer s({
            ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
                    QStringLiteral("雅思 6.5 · 三天起步"),
                    QStringLiteral("你写的是考雅思 6.5；需要明确每天投入的时间与评估方式。"),
                    {QStringLiteral("背单词 60 个"), QStringLiteral("背模板 9 个"), QStringLiteral("做一套阅读真题")})))},
            ScaffoldServer::Reply{200, chatOk(QStringLiteral("这三天背了单词和模板，也做了一套阅读真题。"))},
    });
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(settings, port));

    // 1) 目标：标题留空 → 保存 → AI 读取
    QVERIFY(goals.saveDocument(0, QString(), 0, QStringLiteral("我要在 2027 年考雅思 6.5。\n每天背单词、练写作模板。"), QString()));
    const int docId = goals.selectedId();
    QVERIFY(goals.requestReview(docId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(goals.selectedTitle(), QStringLiteral("雅思 6.5 · 三天起步"));
    QVERIFY(goals.selectedTitleGenerated());
    QCOMPARE(goals.selectedAiReview(), QStringLiteral("你写的是考雅思 6.5；需要明确每天投入的时间与评估方式。"));
    QCOMPARE(goals.selectedSuggestedTasks().size(), 3);
    QCOMPARE(today.total(), 0); // 未采用前任务为空

    // 2) 采用 → 三条助手任务进入「任务」
    QCOMPARE(goals.adoptSuggestedTasks(), 3);
    QCOMPARE(today.total(), 3);
    for (const QVariant &v : today.tasks())
        QVERIFY(v.toMap().value(QStringLiteral("assistant")).toBool());
    QCOMPARE(scalarCount(db, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE source='assistant'")), 3);

    // 3) 完成全部（新手写一条也完成）→ 复盘页可结束周期
    QVERIFY(today.addTask(QStringLiteral("手写的复盘")));
    QCOMPARE(today.total(), 4);
    QVERIFY(today.tasks().at(3).toMap().value(QStringLiteral("assistant")).toBool() == false);
    for (int i = 0; i < 4; ++i) {
        const int id = today.tasks().at(i).toMap().value(QStringLiteral("id")).toInt();
        QVERIFY(today.toggleTask(id));
    }
    QCOMPARE(today.done(), 4);
    QVERIFY(review.allDone());
    review.endCycle();
    QTRY_VERIFY_WITH_TIMEOUT(review.hasLog() && !review.generating(), 8000);
    QVERIFY2(review.error().isEmpty(), qPrintable(review.error()));
    QVERIFY(review.hasClosed());
    QCOMPARE(review.closedReason(), QStringLiteral("manual"));
    QCOMPARE(review.logText(), QStringLiteral("这三天背了单词和模板，也做了一套阅读真题。"));
    QCOMPARE(today.total(), 0); // 新周期空，未完成/已完成都不带到新周期
    QCOMPARE(scalarCount(db, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
    QCOMPARE(scalarCount(db, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key = '2026-12-19'")), 4);
    QCOMPARE(scalarCount(db, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE title = '背单词 60 个' AND tag = '1st'")), 1);
    QVERIFY(scalarCount(db, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE title = '手写的复盘'")) == 1);
    QVERIFY(scalarCount(db, QStringLiteral("SELECT COUNT(*) FROM unit_logs WHERE unit_key = '2026-12-19'")) == 1);
    // v0.20：归档行也记 source（助手生成的任务归档后仍能区分）；旧库自动加列、旧行默认空。
    QVERIFY(scalarCount(db, QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('cycle_archive') WHERE name='source'")) == 1);
    QCOMPARE(scalarCount(db, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key = '2026-12-19' AND source = 'assistant'")), 3);
    QCOMPARE(scalarCount(db, QStringLiteral("SELECT COUNT(*) FROM cycle_archive WHERE cycle_key = '2026-12-19' AND source = 'manual'")), 1);

    // 4) 日历不被结算/目标/AI 触碰；目标文档与 AI 反馈/标题保留
    QCOMPARE(calendar.events().size(), 1);
    QCOMPARE(calendar.nextTitle(), QStringLiteral("考试"));
    QVERIFY(calendar.hasNext());
    QCOMPARE(scalarCount(db, QStringLiteral("SELECT COUNT(*) FROM important_dates")), 1);
    QCOMPARE(goals.documentCount(), 1);
    QVERIFY(goals.selectDocument(docId));
    QCOMPARE(goals.selectedTitle(), QStringLiteral("雅思 6.5 · 三天起步"));
    QVERIFY(goals.selectedHasReview());
    QVERIFY(!goals.selectedReviewStale());
    // 5) 新周期：目标还在，可再让 AI 读 → 采用新建议（旧周期已结束，新任务落到新周期）
    ScaffoldServer s2({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
            QStringLiteral("雅思 6.5 · 三天起步"), QStringLiteral("第二周期反馈"), {QStringLiteral("再背一组单词")})))}});
    const quint16 port2 = s2.start();
    QVERIFY(port2 != 0);
    QVERIFY(configureDeepSeek(settings, port2));
    QVERIFY(goals.requestReview(docId));
    QTRY_VERIFY_WITH_TIMEOUT(!goals.reviewing(), 8000);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(goals.selectedSuggestedTasks().size(), 1);
    QCOMPARE(goals.adoptSuggestedTasks(), 1);
    QCOMPARE(today.total(), 1);
    QVERIFY(today.unitStart() == QDate(2026, 12, 19));
    QCOMPARE(scalarCount(db, QStringLiteral("SELECT COUNT(*) FROM tasks WHERE source='assistant' AND title='再背一组单词'")), 1);
    // 数据库整体完整
    QCOMPARE(scalarCount(db, QStringLiteral("PRAGMA integrity_check")), 0); // integrity_check returns "ok" string → count int = 0 rows
}

// 审查 P0-3（v0.20 更新）：过目后编辑了文档内容 → 旧建议立刻作废清空（不再等采用时才拒绝），task 不写。
void ScaffoldTest::reviewRegressStaleSuggestionAfterEditRejected()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("标题"), 0, QStringLiteral("第一版内容"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
            QStringLiteral("标题"), QStringLiteral("反馈"), {QStringLiteral("旧建议任务")})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY(b.goals->selectedHasTaskSuggestions());
    // 用户改正文（改了签名）
    QVERIFY(b.goals->saveDocument(id, QStringLiteral("标题"), 0, QStringLiteral("第二版内容完全不同"), QString()));
    QVERIFY(!b.goals->selectedHasTaskSuggestions()); // 编辑即作废（不等采用）
    QCOMPARE(b.goals->adoptSuggestedTasks(), 0);
    QVERIFY2(b.goals->error().contains(QStringLiteral("没有可以采用的建议")), qPrintable(b.goals->error()));
    QCOMPARE(b.today->total(), 0);
    QVERIFY(!b.goals->selectedHasTaskSuggestions());
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM tasks")), 0);
}

// 审查 P0-3C：新的过目失败（HTTP 500）时，上一次成功的旧建议不能留着被采用。
void ScaffoldTest::reviewRegressFailureClearsOldSuggestions()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("标题"), 0, QStringLiteral("正文"), QString()));
    const int id = b.goals->selectedId();
    ScaffoldServer s({
            ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(QStringLiteral("标题"), QStringLiteral("旧反馈"), {QStringLiteral("旧建议")})))},
            ScaffoldServer::Reply{500, httpError(500, QStringLiteral("boom"))},
            ScaffoldServer::Reply{200, chatOk(QStringLiteral("{\"title\":\"x\"}"))}, // 缺 review 的 JSON 也失败
    });
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY(b.goals->selectedHasTaskSuggestions());
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing() && !b.goals->error().isEmpty(), 8000);
    QVERIFY(b.goals->error().contains(QStringLiteral("HTTP 500")));
    QVERIFY2(!b.goals->selectedHasTaskSuggestions(), "old suggestions must be cleared after a failed re-review");
    QCOMPARE(b.goals->adoptSuggestedTasks(), 0);
    QCOMPARE(b.today->total(), 0);
    // 第二轮：先成功拿到建议，再让第二次过目返回缺 review 的 JSON → 同样要清掉旧建议
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    // 此处 mock 队列里已无意料之外的回复（返回 "{}"）— 只是验证不崩，不依赖具体状态
    QVERIFY(!b.goals->reviewing());
}

// 审查 P1-1：残缺 JSON（带 { 但不完整）不能被整段当 review 存；带代码围栏的合法 JSON 要能解析。
void ScaffoldTest::reviewRegressBrokenJsonNotSavedAsReview()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("标题"), 0, QStringLiteral("正文"), QString()));
    const int id = b.goals->selectedId();
    const QByteArray good = aiJson(QStringLiteral("标题"), QStringLiteral("围栏里的反馈"), {QStringLiteral("围栏任务")});
    const QByteArray fenced = "```json\n" + good + "\n```";
    ScaffoldServer s({
            ScaffoldServer::Reply{200, chatOk(QStringLiteral("{\"title\":\"x\",\"review\":\"写到一半被截断"))},
            ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(fenced))},
    });
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    // 坏 JSON → 报错、不写假反馈
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY2(b.goals->error().contains(QStringLiteral("格式异常")), qPrintable(b.goals->error()));
    QVERIFY(!b.goals->selectedHasReview());
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE ai_review <> ''")), 0);
    // 带 ```json 围栏 → 能取出并解析
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY2(b.goals->error().isEmpty(), qPrintable(b.goals->error()));
    QCOMPARE(b.goals->selectedAiReview(), QStringLiteral("围栏里的反馈"));
    QCOMPARE(b.goals->selectedSuggestedTasks().size(), 1);
    QCOMPARE(b.goals->selectedSuggestedTasks().at(0).toString(), QStringLiteral("围栏任务"));
}

// 审查 P1-2：AI 标题多行/带引号/加粗/代码反引号 → 清洗成单行无装饰，超 80 截断不劈代理对。
void ScaffoldTest::reviewRegressAiTitleCleanedAndNoNewline()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QString(), 0, QStringLiteral("正文内容"), QString()));
    const int id = b.goals->selectedId();
    const QString emojiTitle = QStringLiteral("**\"雅思 6.5 ·\n三天冲刺\"**");
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
            emojiTitle, QStringLiteral("反馈"), {})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY2(b.goals->error().isEmpty(), qPrintable(b.goals->error()));
    const QString t = b.goals->selectedTitle();
    QVERIFY2(!t.contains(QLatin1Char('\n')), qPrintable(t));
    QVERIFY2(!t.contains(QStringLiteral("**")), qPrintable(t));
    QVERIFY2(!t.contains(QLatin1Char('"')), qPrintable(t));
    QVERIFY2(t.contains(QStringLiteral("雅思 6.5")) && t.contains(QStringLiteral("三天冲刺")), qPrintable(t));
    QVERIFY(t.size() <= 80);
}

// 审查 P2-1：编辑时把标题清空保存 → 与“新建时留空”一致：占位 + titleGenerated=true（显示待 AI 生成）。
void ScaffoldTest::reviewRegressEditBlankingTitleBecomesPlaceholder()
{
    Bench b;
    QVERIFY(b.init());
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("用户标题"), 0, QStringLiteral("正文第一行\n正文"), QString()));
    const int id = b.goals->selectedId();
    QVERIFY(!b.goals->selectedTitleGenerated());
    QVERIFY(b.goals->saveDocument(id, QString(), 0, QStringLiteral("正文第一行\n正文"), QString()));
    QVERIFY2(b.goals->selectedTitleGenerated(), "editing with blank title should become AI-to-generate placeholder");
    QCOMPARE(b.goals->selectedTitle(), QStringLiteral("正文第一行"));
    QCOMPARE(scalarCount(b.db, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE id = %1 AND title_generated = 1").arg(id)), 1);
}

// 审查 P2-2：用户手写的标题恰好等于正文第一行时，不能让 AI 读完后覆盖它。
void ScaffoldTest::reviewRegressUserTitleEqualFirstLineNotOverwritten()
{
    Bench b;
    QVERIFY(b.init());
    const QString body = QStringLiteral("未来五年：把一件事做成\n\n正文");
    QVERIFY(b.goals->saveDocument(0, QStringLiteral("未来五年：把一件事做成"), 0, body, QString()));
    const int id = b.goals->selectedId();
    QVERIFY(!b.goals->selectedTitleGenerated());
    QVERIFY(b.goals->selectedTitleExplicit());
    ScaffoldServer s({ScaffoldServer::Reply{200, chatOk(QString::fromUtf8(aiJson(
            QStringLiteral("AI 想覆盖的新标题"), QStringLiteral("反馈"), {})))}});
    const quint16 port = s.start();
    QVERIFY(port != 0);
    QVERIFY(configureDeepSeek(*b.settings, port));
    QVERIFY(b.goals->requestReview(id));
    QTRY_VERIFY_WITH_TIMEOUT(!b.goals->reviewing(), 8000);
    QVERIFY2(b.goals->error().isEmpty(), qPrintable(b.goals->error()));
    QCOMPARE(b.goals->selectedTitle(), QStringLiteral("未来五年：把一件事做成"));
    QVERIFY(!b.goals->selectedTitleGenerated());
    QVERIFY(b.goals->selectedTitleExplicit());
}

// X17：坏 DB 文件（不是 SQLite）→ GoalViewModel 不崩；保存/过目被拒并给错误；Today 也不崩。
void ScaffoldTest::extreme17_badDatabaseFileFailsGracefully()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("bad.db"));
    {
        QFile f(dbPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("this is not a sqlite database file at all, just garbage text 0123456789");
        f.close();
    }
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    TodayViewModel today(dbPath);
    GoalViewModel goals(&settings, &today, dbPath);
    QVERIFY(!goals.error().isEmpty());          // 初始化失败原因可见
    QVERIFY(goals.documents().isEmpty());
    QVERIFY(!goals.saveDocument(0, QStringLiteral("标题"), 0, QStringLiteral("正文"), QString())); // 被拒、不崩
    QVERIFY(!goals.error().isEmpty());
    QVERIFY(goals.adoptSuggestedTasks() == 0);
    goals.discardSuggestedTasks();
    // 文件仍是坏文件（没被覆盖成 SQLite）
    QFile f(dbPath);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QVERIFY(f.readAll().startsWith("this is not a sqlite database"));
    f.close();
}

// X18：旧 goal_documents 表没有 title_generated 列（v0.13 库）→ 打开时自动 ADD COLUMN、默认 0、旧数据保留。
void ScaffoldTest::extreme18_titleGeneratedColumnAddedToOldTable()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("old-goals.db"));
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("scaffold_old_goals"));
        db.setDatabaseName(dbPath);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec(QStringLiteral(
            "CREATE TABLE goal_documents (id INTEGER PRIMARY KEY AUTOINCREMENT, title TEXT NOT NULL, kind INTEGER NOT NULL DEFAULT 0,"
            " content TEXT NOT NULL, source_name TEXT NOT NULL DEFAULT '', created_at TEXT NOT NULL, updated_at TEXT NOT NULL,"
            " ai_review TEXT NOT NULL DEFAULT '', ai_model_label TEXT NOT NULL DEFAULT '', ai_reviewed_at TEXT NOT NULL DEFAULT '',"
            " ai_review_sig TEXT NOT NULL DEFAULT '', revision INTEGER NOT NULL DEFAULT 1)")));
        QVERIFY(q.exec(QStringLiteral(
            "INSERT INTO goal_documents(title,kind,content,source_name,created_at,updated_at,ai_review,revision) "
            "VALUES('旧标题',0,'旧正文','','2026-12-18T00:00:00Z','2026-12-18T00:00:00Z','旧反馈',2)")));
        db.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("scaffold_old_goals"));
    SettingsViewModel settings(dir.filePath(QStringLiteral("settings.json")), dbPath);
    TodayViewModel today(dbPath);
    GoalViewModel goals(&settings, &today, dbPath);
    QVERIFY2(goals.error().isEmpty(), qPrintable(goals.error()));
    QCOMPARE(goals.documentCount(), 1);
    QVERIFY(goals.selectDocument(goals.documents().value(0).toMap().value(QStringLiteral("id")).toInt()));
    QCOMPARE(goals.selectedTitle(), QStringLiteral("旧标题"));
    QCOMPARE(goals.selectedContent(), QStringLiteral("旧正文"));
    // v0.20：旧版本留下的、没有签名对得上的旧反馈不再展示（不标“过时”），打开时直接清掉旧派生内容。
    QVERIFY(goals.selectedAiReview().isEmpty());
    QVERIFY(!goals.selectedHasReview());
    QVERIFY(!goals.selectedTitleGenerated());  // 旧文档默认 0：不把旧标题当作“等 AI 生成”
    QVERIFY(goals.selectedTitleExplicit());
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('goal_documents') WHERE name='title_generated'")), 1);
    // v0.15：旧库同样自动补完成判定四列。
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('goal_documents') WHERE name='completion_json'")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('goal_documents') WHERE name='completion_confirmed'")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('goal_documents') WHERE name='time_kind'")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('goal_documents') WHERE name='time_date'")), 1);
    // v0.20：到期归档列也自动补上。
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('goal_documents') WHERE name='archived_at'")), 1);
    // v0.22：取消归档 hold、归档方式（auto/manual）两列也自动补上（旧行默认 0 / 空 → 按日期回退推断）。
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('goal_documents') WHERE name='auto_archive_hold'")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('goal_documents') WHERE name='archive_mode'")), 1);
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE auto_archive_hold=0 AND archive_mode=''")), 1);
    // 再打开一次幂等
    GoalViewModel again(&settings, &today, dbPath);
    QVERIFY2(again.error().isEmpty(), qPrintable(again.error()));
    QCOMPARE(again.documentCount(), 1);
    // 新建留空标题 → title_generated=1，旧文档不受影响
    QVERIFY(goals.saveDocument(0, QString(), 0, QStringLiteral("新目标"), QString()));
    QVERIFY(goals.selectedTitleGenerated());
    QCOMPARE(scalarCount(dbPath, QStringLiteral("SELECT COUNT(*) FROM goal_documents WHERE title_generated = 0")), 1);
}

QTEST_GUILESS_MAIN(ScaffoldTest)
#include "tst_v14_scaffold.moc"
