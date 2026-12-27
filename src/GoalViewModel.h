#pragma once

#include <QObject>
#include <QDate>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QSet>
#include <QVector>
#include <QJsonObject>

#include "GoalStore.h"

class QNetworkAccessManager;
class QNetworkReply;
class QJsonObject;
class SettingsViewModel;
class TodayViewModel;
class CalendarViewModel;
class MemoryViewModel;

// 「目标」模块的视图模型（v0.14）：
//  - 文档：用户在「阶段目标 / 展望目标」里写的较长文字，长期保存在 pose.db 的 goal_documents 表；
//    也可以从 .txt / .md / .docx 直接导入（只取文字），再保存成同一张表里的文档；
//  - AI 过目：用户点「让 AI 读取 / 让 AI 过目」时，用设置里当前启用的模型读这份文档，一次返回：
//      1) 一段反馈（现状判断 / 含糊处 / 建议问题）；
//      2) 一个标题（新建时留空→由 AI 生成，用户之后可改；已有标题保留）；
//      3) 3–6 条「只面向当前三日周期」的任务建议（不写库，等用户采用/忽略）。
//    没有本地兜底：未配模型 / 请求失败 / 空返回 → 文档原样保留，只显示错误，可重试；
//  - 采用/忽略建议任务：采用 → 通过 TodayViewModel::addAssistantTasks 写入当前周期 tasks（source=assistant，
//    任务行小字「助手生成」）；忽略 → 丢弃建议，不写任何任务。
class GoalViewModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList documents READ documents NOTIFY changed)
    Q_PROPERTY(int documentCount READ documentCount NOTIFY changed)
    Q_PROPERTY(int selectedId READ selectedId NOTIFY changed)
    Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY changed)
    Q_PROPERTY(QString selectedTitle READ selectedTitle NOTIFY changed)
    Q_PROPERTY(bool selectedTitleGenerated READ selectedTitleGenerated NOTIFY changed)
    Q_PROPERTY(bool selectedTitleExplicit READ selectedTitleExplicit NOTIFY changed)
    Q_PROPERTY(int selectedKind READ selectedKind NOTIFY changed)
    Q_PROPERTY(QString selectedKindLabel READ selectedKindLabel NOTIFY changed)
    Q_PROPERTY(QString selectedContent READ selectedContent NOTIFY changed)
    Q_PROPERTY(QString selectedSourceName READ selectedSourceName NOTIFY changed)
    Q_PROPERTY(QString selectedCreatedLabel READ selectedCreatedLabel NOTIFY changed)
    Q_PROPERTY(QString selectedUpdatedLabel READ selectedUpdatedLabel NOTIFY changed)
    Q_PROPERTY(int selectedCharCount READ selectedCharCount NOTIFY changed)
    Q_PROPERTY(bool selectedHasReview READ selectedHasReview NOTIFY changed)
    Q_PROPERTY(QString selectedAiReview READ selectedAiReview NOTIFY changed)
    Q_PROPERTY(QString selectedAiModelLabel READ selectedAiModelLabel NOTIFY changed)
    Q_PROPERTY(QString selectedAiReviewedLabel READ selectedAiReviewedLabel NOTIFY changed)
    Q_PROPERTY(bool selectedReviewStale READ selectedReviewStale NOTIFY changed)
    Q_PROPERTY(bool reviewing READ reviewing NOTIFY changed)
    Q_PROPERTY(int reviewingId READ reviewingId NOTIFY changed)
    Q_PROPERTY(bool selectedReviewing READ selectedReviewing NOTIFY changed)
    // v0.14：AI 生成的当前周期任务建议。
    Q_PROPERTY(QVariantList selectedSuggestedTasks READ selectedSuggestedTasks NOTIFY changed)
    Q_PROPERTY(bool selectedHasTaskSuggestions READ selectedHasTaskSuggestions NOTIFY changed)
    // 有建议待决定时非空：如「最近一次 AI 给出的任务建议，尚未采用」；空=当前没有待决定的建议。
    Q_PROPERTY(QString selectedSuggestionHint READ selectedSuggestionHint NOTIFY changed)
    // v0.14：每换一批建议（新的 AI 读取 / 采用 / 忽略 / 作废 / 删除文档）就 +1；QML 用它判断“该重置勾选为全选”。
    Q_PROPERTY(int suggestionSerial READ suggestionSerial NOTIFY changed)
    // v0.15：阶段完成判定 flow（idle→questions→done）。
    Q_PROPERTY(QString stageFlowState READ stageFlowState NOTIFY changed)
    Q_PROPERTY(bool stageFlowActive READ stageFlowActive NOTIFY changed)
    Q_PROPERTY(QVariantList stageQuestions READ stageQuestions NOTIFY changed)
    Q_PROPERTY(bool stageHasQuestions READ stageHasQuestions NOTIFY changed)
    Q_PROPERTY(QVariantMap stageCompletion READ stageCompletion NOTIFY changed)
    Q_PROPERTY(bool stageCompletionConfirmed READ stageCompletionConfirmed NOTIFY changed)
    Q_PROPERTY(bool stageDispatchStopped READ stageDispatchStopped NOTIFY changed)
    // v0.16：AI 提议把考试日标记到日历（只增不删；需用户同意）。空 map=无提议。
    Q_PROPERTY(QVariantMap stageCalendarProposal READ stageCalendarProposal NOTIFY changed)
    // v0.18：阶段目标由用户直接点击确认「本阶段已完成」（非考试类同样适用，不强制标准/证据）。
    Q_PROPERTY(bool selectedCompleted READ selectedCompleted NOTIFY changed)
    Q_PROPERTY(QString selectedCompletedLabel READ selectedCompletedLabel NOTIFY changed)
    // v0.20：到期自动归档的目标数（从「目标」列表移到「记忆」里；列表底部据此提示）。
    Q_PROPERTY(int archivedCount READ archivedCount NOTIFY changed)
    // v0.22（A1）：设置 → 归档目标 的只读快照（已归档阶段目标，按归档时间倒序）。
    Q_PROPERTY(QVariantList archivedGoals READ archivedGoals NOTIFY changed)
    // v0.21（B2）：改目标差分（待确认的差分卡）。
    Q_PROPERTY(bool hasPendingDiff READ hasPendingDiff NOTIFY changed)
    Q_PROPERTY(QVariantList diffItems READ diffItems NOTIFY changed)
    Q_PROPERTY(QString diffSummary READ diffSummary NOTIFY changed)
    Q_PROPERTY(int diffSerial READ diffSerial NOTIFY changed)
    Q_PROPERTY(bool stageHasCompletion READ stageHasCompletion NOTIFY changed)
    Q_PROPERTY(bool stageCompletionSkipped READ stageCompletionSkipped NOTIFY changed)
    // v0.19：重开时把未完成的回答带给 QML（qid -> {selected:[],custom:""}）；以及已确认后供回看的问答列表。
    Q_PROPERTY(QVariantMap stageSavedAnswers READ stageSavedAnswers NOTIFY changed)
    Q_PROPERTY(QVariantList stageAnsweredQA READ stageAnsweredQA NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString notice READ notice NOTIFY changed)
    // v0.24：任务页快捷「AI 给建议」——独立于详情页建议卡的状态（只面向当前三日周期，用户勾选确认后才写 tasks）。
    Q_PROPERTY(bool quickSuggesting READ quickSuggesting NOTIFY changed)
    Q_PROPERTY(QVariantList quickSuggestions READ quickSuggestions NOTIFY changed)
    Q_PROPERTY(bool hasQuickSuggestions READ hasQuickSuggestions NOTIFY changed)
    Q_PROPERTY(QString quickGoalTitle READ quickGoalTitle NOTIFY changed)
    Q_PROPERTY(int quickSerial READ quickSerial NOTIFY changed)
    Q_PROPERTY(QString quickError READ quickError NOTIFY changed)
    Q_PROPERTY(QString quickNotice READ quickNotice NOTIFY changed)
    // v0.25：手动时间节点 / 撞已归档「重新来过或增强」/ 并入参考块
    Q_PROPERTY(QString selectedTimeKind READ selectedTimeKind NOTIFY changed)
    Q_PROPERTY(QString selectedTimeDate READ selectedTimeDate NOTIFY changed)
    Q_PROPERTY(QString selectedTimeNodeLabel READ selectedTimeNodeLabel NOTIFY changed)
    Q_PROPERTY(QVariantMap selectedSimilarPrompt READ selectedSimilarPrompt NOTIFY changed)
    Q_PROPERTY(QString selectedReferenceText READ selectedReferenceText NOTIFY changed)
    Q_PROPERTY(bool hasEnhancePreview READ hasEnhancePreview NOTIFY changed)
    Q_PROPERTY(QString enhancePreviewText READ enhancePreviewText NOTIFY changed)

public:
    enum GoalKind {
        StageGoal = 0,   // 阶段目标：一段时间内要达成的具体结果
        OutlookGoal = 1  // 展望目标：未来几年的长期方向与展望
    };
    Q_ENUM(GoalKind)

    GoalViewModel(SettingsViewModel *settings, TodayViewModel *today, const QString &dbPath,
                  CalendarViewModel *calendar = nullptr, MemoryViewModel *memory = nullptr,
                  QObject *parent = nullptr);
    ~GoalViewModel() override;

    QVariantList documents() const { return m_documents; }
    int documentCount() const { return m_documents.size(); }
    int archivedCount() const { return m_archivedCount; }
    QVariantList archivedGoals() const { return m_archivedGoals; }
    int selectedId() const { return static_cast<int>(m_selectedId); }
    bool hasSelection() const { return m_selectedId > 0 && findRow(m_selectedId) != nullptr; }
    QString selectedTitle() const;
    // v0.14：当前标题是不是 AI 生成的（用户改过后为 false）。
    bool selectedTitleGenerated() const;
    // 用户是否明确写过标题（新建时留空标题 → false：“等 AI 生成标题”）。
    bool selectedTitleExplicit() const;
    int selectedKind() const;
    QString selectedKindLabel() const;
    QString selectedContent() const;
    QString selectedSourceName() const;
    QString selectedCreatedLabel() const;
    QString selectedUpdatedLabel() const;
    int selectedCharCount() const;
    bool selectedHasReview() const;
    QString selectedAiReview() const;
    QString selectedAiModelLabel() const;
    QString selectedAiReviewedLabel() const;
    bool selectedReviewStale() const;
    bool reviewing() const { return m_reviewing; }
    int reviewingId() const { return static_cast<int>(m_reviewingId); }
    bool selectedReviewing() const { return m_reviewing && m_reviewingId == m_selectedId; }
    QVariantList selectedSuggestedTasks() const;
    bool selectedHasTaskSuggestions() const;
    QString selectedSuggestionHint() const;
    int suggestionSerial() const { return m_suggestionSerial; }
    bool hasPendingDiff() const { return m_hasPendingDiff && m_selectedId > 0 && m_diffDocId == m_selectedId; }
    QVariantList diffItems() const { return m_diffItems; }
    QString diffSummary() const { return m_diffSummary; }
    int diffSerial() const { return m_diffSerial; }
    QString stageFlowState() const { return m_stageFlowState; }
    bool stageFlowActive() const { return m_stageFlowState == QStringLiteral("questions") && m_stageQuestionsDocId > 0 && m_stageQuestionsDocId == m_selectedId; }
    QVariantList stageQuestions() const;
    bool stageHasQuestions() const;
    QVariantMap stageCompletion() const;
    bool stageCompletionConfirmed() const;
    bool stageDispatchStopped() const;
    QVariantMap stageCalendarProposal() const;
    bool selectedCompleted() const;
    QString selectedCompletedLabel() const;
    bool stageHasCompletion() const;
    bool stageCompletionSkipped() const;
    QVariantMap stageSavedAnswers() const;
    QVariantList stageAnsweredQA() const;
    QString error() const;
    QString notice() const { return m_notice; }
    bool quickSuggesting() const { return m_quickSuggesting; }
    QVariantList quickSuggestions() const { return m_quickTasks; }
    bool hasQuickSuggestions() const { return !m_quickTasks.isEmpty(); }
    QString quickGoalTitle() const { return m_quickGoalTitle; }
    int quickSerial() const { return m_quickSerial; }
    QString quickError() const { return m_quickError; }
    QString quickNotice() const { return m_quickNotice; }
    QString selectedTimeKind() const;
    QString selectedTimeDate() const;
    QString selectedTimeNodeLabel() const;
    QVariantMap selectedSimilarPrompt() const;
    QString selectedReferenceText() const;
    bool hasEnhancePreview() const { return !m_enhancePreviewText.isEmpty(); }
    QString enhancePreviewText() const { return m_enhancePreviewText; }

    Q_INVOKABLE void refresh();
    Q_INVOKABLE bool archiveSelected();
    // v0.22（A1）：取消归档 → 回「目标」列表；auto_archive_hold=1（改截止日前不再自动归档）。
    Q_INVOKABLE bool unarchiveGoal(int id);
    Q_INVOKABLE bool applyDiffSelected(const QVariantList &indices);
    Q_INVOKABLE void discardDiff();
    // v0.22（M1）：设置 → 记忆管理 的「AI 现在能看到什么」预览（与 buildMemoryDigest 同源）。
    // 返回 {text, includedIds, nonDateCount, dateCount, chars}。
    Q_INVOKABLE QVariantMap memoryDigestPreview() const;
    // 选中一份文档（详情页用）；不存在返回 false，不改变选中。
    Q_INVOKABLE bool selectDocument(int id);
    Q_INVOKABLE void clearSelection();
    // id==0 新建；id>0 修改。标题可为空（空白标题：用正文第一行作为占位标题，AI 读完后再生成正式标题）。
    Q_INVOKABLE bool saveDocument(int id, const QString &title, int kind,
                                  const QString &content, const QString &sourceName);
    Q_INVOKABLE bool removeDocument(int id);
    // 让当前模型读这份文档：写回反馈（+ 若标题为空则写入 AI 生成标题）+ 生成当前周期任务建议（待用户决定）。
    // 同一时间只允许一份文档在过目。
    Q_INVOKABLE bool requestReview(int id);
    // v0.15：阶段目标第一步——AI 先产出「怎样算完成」的标准草案 + ≤4 个有界确认问题（不给任务）。
    Q_INVOKABLE bool requestStageCompletion(int id);
    // v0.15：用户答完一轮问题后提交 → AI 第二次调用产出最终标准 + 反馈 + 当前周期任务建议。
    Q_INVOKABLE bool submitStageAnswers(const QVariantMap &answers);
    // v0.15：用户确认完成标准（写 completion_confirmed=1）。
    Q_INVOKABLE bool confirmStageCompletion();
    // v0.18：用户直接确认本阶段已完成（写 completed_at）。
    Q_INVOKABLE bool completeStage();
    // v0.18：自定义完成标准（每行一条，≤8 条 / 每条≤80 字；保存即视为已确认）。
    Q_INVOKABLE bool saveCustomCompletion(const QString &text);
    // v0.18：跳过标准 → 空标准（criteria=[]）；是否完成由用户自己判断。
    Q_INVOKABLE bool skipStageCompletion();
    // v0.19：每答一题存一题（qid → selected/custom）；重开还呈现。
    Q_INVOKABLE bool saveStageAnswer(const QString &qid, const QVariantList &selected, const QString &custom);
    // v0.19：对已生成标准的目标，打开「重新回答」：载入上次的问题与答案，改完重新生成。
    Q_INVOKABLE bool reopenStageAnswers();
    // v0.16：用户同意后把考试日加入日历（只增不删；已存在同日期同名则不重复加）。
    Q_INVOKABLE bool markStageCalendar();
    Q_INVOKABLE void dismissStageCalendar();
    // v0.14：采用 AI 建议任务 → 写入当前三日周期（source=assistant，任务页小字「助手生成」）。
    // 返回实际加入的条数（0 失败/无建议）。采用后清空建议。
    Q_INVOKABLE int adoptSuggestedTasks();
    // v0.14：只采用选中的几条建议（indices 是 selectedSuggestedTasks 的下标，0 起；去重、保序）。
    // 下标越界/为空 → 报错返回 0；成功后清空整批建议（未被选中的也一并丢弃）。
    Q_INVOKABLE int adoptSuggestedTasks(const QVariantList &indices);
    // v0.14：忽略 AI 建议任务（不写任何任务）。
    Q_INVOKABLE void discardSuggestedTasks();
    // 读取本地文件并解码为 UTF-8 文本（.txt/.md/.markdown/.docx）；返回 { ok, error, title, content, fileName, charCount }。
    Q_INVOKABLE QVariantMap readDocumentFile(const QString &pathOrUrl);
    Q_INVOKABLE void clearMessages();
    // v0.24：任务页快捷 AI 建议。goalId<=0 时取最近更新的一份未归档目标。
    // 只写独立 quick 状态，不改动目标 ai_review；采用经 addAssistantTasks 写入并标「助手生成」。
    Q_INVOKABLE bool requestQuickSuggestions(int goalId);
    Q_INVOKABLE int adoptQuickSuggestions(const QVariantList &indices);
    Q_INVOKABLE void discardQuickSuggestions();
    // v0.25：手动时间节点（阶段目标，kind: "none"|"checkpoint"|"exam"；不经过 AI）。
    Q_INVOKABLE bool setTimeNode(const QString &timeKind, const QString &timeDate);
    // v0.25：新目标撞已归档「重新来过 / 增强（预览→确认并入）/ 不用，这是新目标」。
    Q_INVOKABLE bool chooseSimilarRestart();
    Q_INVOKABLE bool openEnhancePreview();
    Q_INVOKABLE bool confirmEnhance();
    Q_INVOKABLE void cancelEnhancePreview();
    Q_INVOKABLE bool dismissSimilarGoal();
    Q_INVOKABLE bool removeSelectedReference();

signals:
    void changed();

private:
    const GoalDocument *findRow(qint64 id) const;
    void rebuildDocuments();
    void setError(const QString &message);
    void setNotice(const QString &message);
    void onReplyFinished();
    QString buildReviewPrompt(const GoalDocument &doc) const;
    static QString friendlyHttpError(int status, const QByteArray &body);
    static QString truncate(const QString &text, int maxLen);
    static QString formatLocalTime(const QString &utcIso);
    static QString summaryOf(const QString &content, int maxLen);
    static QString deriveTitle(const QString &content);
    static bool reviewStale(const GoalDocument &doc);
    // v0.20：到期归档 + 长期记忆同步（用户手写/决定/完成/归档只来自用户实际给过的内容）。
    QDate todayDate() const;
    int archiveDueGoals();
    void syncGoalMemories(const GoalDocument &doc, const QDate &archiveDay = QDate(), bool manualArchive = false);
    // v0.21（A3）：重要日期 ↔ memories 的「日期」条目同步（增/改/删/回填一次）；摘要日期改从 memories 取。
    void syncDateMemories();
    static QString criteriaTextOf(const GoalDocument &doc);
    static QString qaTextOf(const GoalDocument &doc);
    static QString goalExcerptOf(const GoalDocument &doc, int maxChars = 1000);
    QString buildMemoryDigest() const;
    QVariantMap memoryDigestParts() const;
    // v0.15：统一发送 AI 请求（mode=review|completion|finalize），设置 m_reviewing* 并 post。
    bool postAi(const GoalDocument &doc, const QString &mode,
                const QString &systemPrompt, const QString &userPrompt);
    void onQuickReplyFinished();
    void clearQuickSuggestions();
    void clearEnhancePreview();
    bool dispatchStoppedFor(const GoalDocument &doc) const;
    static QVariantMap parseCompletion(const QJsonObject &obj);
    static QVariantList parseQuestions(const QJsonObject &obj);
    // v0.14：这份文档当前是不是“标题留空、等 AI 读完生成”的状态（标题仍是占位/空，且用户没写过答案）。

    GoalStore m_store;
    SettingsViewModel *m_settings = nullptr;
    TodayViewModel *m_today = nullptr;
    CalendarViewModel *m_calendar = nullptr;
    MemoryViewModel *m_memory = nullptr;
    QNetworkAccessManager *m_net = nullptr;
    QNetworkReply *m_reply = nullptr;
    QNetworkReply *m_quickReply = nullptr;
    bool m_quickSuggesting = false;
    qint64 m_quickGoalId = 0;
    QString m_quickGoalTitle;
    QString m_quickSignature;
    QVariantList m_quickTasks;
    int m_quickSerial = 0;
    QString m_quickError;
    QString m_quickNotice;
    QVector<int> m_reviewingSimilarIds;
    QString m_enhancePreviewText;
    qint64 m_enhancePreviewArchiveId = 0;

    QVector<GoalDocument> m_rows;
    QVariantList m_documents;
    qint64 m_selectedId = 0;
    QString m_error;
    QString m_notice;
    QString m_storageError;
    QStringList m_requestApiKeys; // v0.30.2：错误提示脱敏用的最近请求 Key

    bool m_reviewing = false;
    qint64 m_reviewingId = 0;
    int m_reviewingRevision = 0;
    bool m_reviewingTitleWasEmpty = false;
    QString m_reviewingSignature;
    QString m_reviewingModelLabel;
    QString m_reviewMode = QStringLiteral("review");
    QVariantList m_reviewingCompletionQuestions; // finalize 发起时的提问快照，回包写 completion_json 专用
    QVariantMap m_reviewingCompletionAnswers;    // finalize 发起时的回答快照，回包写 completion_json 专用
    // v0.20
    int m_archivedCount = 0;
    QVariantList m_archivedGoals;
    bool m_archiving = false;
    qint64 m_clearedCompletionDoc = 0; // 刚因改目标被清掉完成标准 → 过目完成后在提示里说明
    qint64 m_keptManualTimeDoc = 0;    // 刚因改目标保留了手动时间节点 → 完成提示里补一句保留说明
    // v0.19
    void loadPendingFor(qint64 id);
    QJsonObject buildFlowJson(qint64 docId) const;
    void clearSuggestionMemory();
    // v0.21（B2）：差分流程。
    bool startDiffFlow(qint64 id);
    QString buildDiffPrompt(const GoalDocument &doc, const QStringList &oldTasks) const;
    void finishDiffReply(qint64 docId, int expectedRevision, const QString &signature,
                         const QString &modelLabel, const QString &reviewText,
                         const QStringList &newTasks, const QJsonObject &resultObj);
    void loadDiffFromDoc(const GoalDocument &doc, const QString &signature);
    void setDiffFromJson(const QJsonObject &diff);
    void clearDiffState();
    void rememberLastTasks(qint64 id, const QStringList &tasks, const QString &signature,
                           const QString &modelLabel);
    // v0.21（B2）状态
    bool m_hasPendingDiff = false;
    QVariantList m_diffItems;
    QString m_diffSummary;
    QJsonObject m_diffJson;
    qint64 m_diffDocId = 0;
    int m_diffSerial = 0;
    QStringList m_reviewingOldTasks;

    // v0.15：阶段完成判定 flow。
    QString m_stageFlowState = QStringLiteral("idle"); // idle|questions|done
    qint64 m_stageQuestionsDocId = 0;
    QVariantList m_stageQuestions;      // [{text, options:[...]}]
    QVariantMap m_completionDraft;      // {criteria:[...], timeKind, timeDate}
    QVariantMap m_stageAnswers;         // 下标字符串 → 回答文本
    QSet<qint64> m_calendarDismissed;   // 用户「暂不」标记提议的文档

    // v0.14：AI 给出的当前周期任务建议（全局一份，属于 m_suggestionDocId 这份文档）。
    qint64 m_suggestionDocId = 0;
    QStringList m_suggestedTasks;
    QString m_suggestionModelLabel;
    QString m_suggestionAt;
    QString m_suggestionSignature;
    int m_suggestionSerial = 0;
    // v0.14：新建时标题留空（用户没主动写标题）的文档集合：AI 读完前标题显示占位，不当作真正的答案。
    // 为简单：用派生状态 title_generated 表达；这里只需记录当前正在过目的结论即可。
};
