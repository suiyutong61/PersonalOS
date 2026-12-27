#pragma once

#include <QSet>
#include <QSqlDatabase>
#include <QString>
#include <QVector>

// 「目标」的本地持久层：用户写的长期目标文档（阶段目标 / 展望未来）。
// 独立于三日任务与日历；增删改不碰 tasks / meta / unit_logs / cycle_archive / important_dates。
// AI「过目」反馈存在同一行（最新一份），用 kind+title+content 的签名判断是否已过时。
struct GoalDocument
{
    qint64 id = 0;
    QString title;
    int kind = 0;            // 0 阶段目标 / 1 展望未来
    QString content;
    QString sourceName;      // 从文件导入时的文件名（不含路径）；手写为空
    QString createdAt;       // UTC ISO
    QString updatedAt;       // UTC ISO
    bool titleGenerated = false; // v0.14：当前标题是否由 AI 生成、等用户确认（用户改标题后清掉）
    QString aiReview;        // 最近一次 AI 过目反馈正文
    QString aiModelLabel;    // 提供商名 · 模型名
    QString aiReviewedAt;    // UTC ISO
    QString aiReviewSig;     // 生成反馈时的文档签名
    int revision = 1;        // 每次保存 +1；AI 反馈按 revision 乐观锁写回
    // v0.15：阶段完成判定（AI 起草 + 用户确认）。completionJson 存 {criteria:[...],timeKind,timeDate}；
    // 用户对提问的回答只进第二次提示词，不持久化。
    QString completionJson;
    bool completionConfirmed = false;
    QString timeKind;        // exam / checkpoint / none（空=none）
    QString timeDate;        // ISO 日期（exam/checkpoint 的节点）；空=无
    bool timeManual = false; // v0.27：时间节点由用户在「时间节点」卡手动保存；旧行默认 0（非手动/来源未知）
    QString completedAt;     // v0.18：用户点「标记本阶段已完成」的时间（UTC ISO）；空=未完成
    QString pendingSuggestionsJson; // v0.19：待决定的任务建议草稿 JSON {tasks,sig,model,at}（重开还呈现）
    QString flowJson;        // v0.19：完成判定进行中的草稿 JSON {draft,questions,answers}（重开继续答）
    QString archivedAt;      // v0.20：到达 deadline 自动归档的时间（UTC ISO）；空=仍在「目标」列表里
    QString lastTasksJson;   // v0.21（B2）：上次 AI 为这份目标生成的任务集 {tasks,sig,model,at}（差分对比的 N）
    QString pendingDiffJson; // v0.21（B2）：待用户确认的差分卡草稿 {oldTasks,newTasks,matches,review,sig,at}
    int autoArchiveHold = 0; // v0.22（A1）：取消归档后暂时不再自动归档；手动归档 / 重新判定写时间节点时归 0
    QString archiveMode;     // v0.22（复核 P2-1）：auto / manual；旧数据为空 → ViewModel 回退按日期推断
    int calendarDismissed = 0;      // v0.25：考试日日历提议「暂不标记」落库（重启不再反复问；改考试日/重走判定清 0）
    QString referenceText;          // v0.25：「增强」确认并入的旧目标参考文本（拼进 AI 提示词，不改当前目标正文）
    int similarPendingId = 0;       // v0.25：待回答的相似已归档目标 id（0 = 无待回答提问）
    QString similarPendingReason;   // v0.25：AI 给出的相似理由（一句话）
    QString similarHandledIds;      // 相似核对状态 JSON：{"user":[...],"auto":[...]}；兼容旧纯数组（视为 user）
};

// 相似目标处理记录：user = 用户在提问卡三选一拍板过的 id（改内容也不丢）；autoIds = AI 自动核对过的缓存 id（改内容可重核）。
struct SimilarHandledIds
{
    QSet<int> user;
    QSet<int> autoIds;
};
SimilarHandledIds parseSimilarHandledIds(const QString &json);
QString serializeSimilarHandledIds(const QSet<int> &user, const QSet<int> &autoIds);

// 反馈对应的文档签名：类型、标题或正文任一变了，旧反馈就标为「可能过时」。
QString goalReviewSignature(int kind, const QString &title, const QString &content);
QString goalKindLabel(int kind);

class GoalStore
{
public:
    explicit GoalStore(const QString &dbPath);
    ~GoalStore();

    GoalStore(const GoalStore &) = delete;
    GoalStore &operator=(const GoalStore &) = delete;

    bool open(QString *error = nullptr);
    void close();
    bool isOpen() const { return m_open; }
    QString lastError() const { return m_lastError; }

    // 按最近更新时间倒序（同一秒内新建的按 id 倒序）。
    QVector<GoalDocument> all(QString *error = nullptr) const;
    bool get(qint64 id, GoalDocument *out, QString *error = nullptr) const;
    qint64 create(const GoalDocument &doc, QString *error = nullptr);
    bool update(qint64 id, const QString &title, int kind, const QString &content,
                const QString &sourceName, QString *error = nullptr, bool titleGenerated = false);
    bool remove(qint64 id, QString *error = nullptr);
    // 仅当文档仍是 expectedRevision 时写入 AI 反馈；被外部修改/删除则不覆盖。
    bool saveReview(qint64 id, int expectedRevision, const QString &review,
                    const QString &modelLabel, const QString &reviewedAt,
                    const QString &signature, QString *error = nullptr,
                    bool titleGenerated = false);
    // v0.14：仅当仍是 expectedRevision 时写入「AI 生成的标题」（新建后标题留空→AI 读完生成）；
    // 标题变化不 bump revision（它是 AI 对当前内容的命名，不是用户改文档），也不改 updated_at。
    bool saveGeneratedTitle(qint64 id, int expectedRevision, const QString &title,
                            QString *error = nullptr);
    // v0.14：一次「写回标题 + 反馈」在同一个事务里完成；任一步失败（含外部修改/删除）整笔回滚。
    // newTitle 非空时把标题改成 newTitle 并置 title_generated=1；reviewSignature 必须是按新标题算出的签名。
    bool saveReviewWithGeneratedTitle(qint64 id, int expectedRevision, const QString &newTitle,
                                      const QString &review, const QString &modelLabel,
                                      const QString &reviewedAt, const QString &reviewSignature,
                                      QString *error = nullptr);
    // v0.15：写回阶段完成判定（标准 JSON + 是否已确认 + 时间节点）。仅 revision 匹配才写；不 bump revision。
    bool saveCompletion(qint64 id, int expectedRevision, const QString &completionJson,
                        bool confirmed, const QString &timeKind, const QString &timeDate,
                        QString *error = nullptr);
    // v0.18：用户直接确认「本阶段已完成」→ 记完成时间（UTC ISO）。
    bool markCompleted(qint64 id, const QString &completedAt, QString *error = nullptr);
    // v0.19：待确认草稿落库（空串=清除）。
    bool savePendingSuggestions(qint64 id, const QString &json, QString *error = nullptr);
    bool saveFlow(qint64 id, const QString &flowJson, QString *error = nullptr);
    // v0.20：改目标后清掉旧的 AI 派生内容（反馈 / 完成标准+问答 / 待决定建议 / 流程草稿）；不 bump revision。
    // v0.27：仅保留未归档阶段目标的手动时间节点（time_manual=1 且 kind=0），含同日期 calendar_dismissed。
    // v0.28：similar_handled_ids 只保留 user 集合、清掉 auto 缓存，写回 {"user":[...],"auto":[]}。
    bool clearDerived(qint64 id, QString *error = nullptr);
    // v0.20：到期归档（只记归档时间，不 bump revision、不删行）。
    // v0.22（A1）：hold=true 表示「取消归档后暂时不再自动归档」。
    bool setArchived(qint64 id, const QString &archivedAt, bool hold = false,
                     const QString &archiveMode = QString(), QString *error = nullptr);
    // v0.21（B2）：存「上次 AI 任务集」/「待确认差分卡」草稿（不 bump revision）。
    bool saveLastTasks(qint64 id, const QString &json, QString *error = nullptr);
    bool savePendingDiff(qint64 id, const QString &json, QString *error = nullptr);
    // v0.25：用户直接设置/修改时间节点（不经过 AI）。写 time_kind/time_date（并标 time_manual=1）与同步后的 completionJson，
    // 不动 completion_confirmed；时间类型或日期真变 → auto_archive_hold 归 0、calendar_dismissed 归 0。
    bool saveTimeNode(qint64 id, int expectedRevision, const QString &completionJson,
                      const QString &timeKind, const QString &timeDate, QString *error = nullptr);
    bool setCalendarDismissed(qint64 id, bool dismissed, QString *error = nullptr);
    // v0.25：一次原子 UPDATE 写「参考文本 + 相似提问待答状态 + 已处理旧归档 id 集」，不 bump revision。
    bool saveGoalContextState(qint64 id, const QString &referenceText, int pendingArchiveId,
                              const QString &pendingReason, const QString &handledIdsJson,
                              QString *error = nullptr);

private:
    bool ensureSchema(QString *error);
    bool fail(const QString &message, QString *error);

    QString m_dbPath;
    QString m_connectionName;
    QSqlDatabase m_db;
    bool m_open = false;
    QString m_lastError;
};
