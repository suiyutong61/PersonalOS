#pragma once

#include <QObject>
#include <QString>

#include "SettingsViewModel.h"
#include "TodayViewModel.h"

class QNetworkAccessManager;
class QNetworkReply;

// 「复盘」模块的视图模型：一张三日周期 → 一份「三日日报」。
//
// 规则（v0.22，12-21 改）：
//  1) 本周期任务全部完成 → 用户点「结束本周期」：调 AI 生成日报；成功后原子结算
//     （存报告、清空本周期全部任务、开启新周期）。
//  2) 逾期（过了第 3 天仍未结束）→ 自动强制结算并生成（全部完成但没主动结束也一样）。
//  3) 未配置模型（没有可用的提供商/Key）→ 不调 AI，由程序直接按当前任务清单整理一份
//     简单日报（列出已完成/未完成），然后照常归档、清任务、开新周期。
//  4) 已配置模型但调用失败 / 返回为空 → 不偷偷用本地报告替代，不结算，任务原样保留，
//     页面显示失败原因，可点「重试生成 AI 日报」。
//  5) 逾期但本周期没有任何任务 → 不调 AI、不出报告，只把周期起点滚到今天。
class ReviewViewModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString logText READ logText NOTIFY stateChanged)
    Q_PROPERTY(QString logModelLabel READ logModelLabel NOTIFY stateChanged)
    Q_PROPERTY(QString logGeneratedLabel READ logGeneratedLabel NOTIFY stateChanged)
    Q_PROPERTY(bool hasLog READ hasLog NOTIFY stateChanged)
    Q_PROPERTY(bool generating READ generating NOTIFY stateChanged)
    Q_PROPERTY(QString generatingLabel READ generatingLabel NOTIFY stateChanged)
    Q_PROPERTY(bool aiConfigured READ aiConfigured NOTIFY stateChanged)
    Q_PROPERTY(bool hasTasks READ hasTasks NOTIFY stateChanged)
    Q_PROPERTY(bool allDone READ allDone NOTIFY stateChanged)
    Q_PROPERTY(bool overdue READ overdue NOTIFY stateChanged)
    Q_PROPERTY(bool canRetry READ canRetry NOTIFY stateChanged)
    Q_PROPERTY(bool hasClosed READ hasClosed NOTIFY stateChanged)
    Q_PROPERTY(QString closedRangeLabel READ closedRangeLabel NOTIFY stateChanged)
    Q_PROPERTY(QString closedReason READ closedReason NOTIFY stateChanged)
    // v0.30：最近一次结束方式的中文标签（逾期强制 / 主动结束 / 主动提前结束），页面各处统一用它。
    Q_PROPERTY(QString closedReasonLabel READ closedReasonLabel NOTIFY stateChanged)
    Q_PROPERTY(QString currentRangeLabel READ currentRangeLabel NOTIFY stateChanged)
    Q_PROPERTY(QString currentOrdinalText READ currentOrdinalText NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)
    // v0.14：往期日报列表（只读、来自 unit_logs；不改变“只显示最近一次日报”的既有语义）。
    Q_PROPERTY(QVariantList history READ history NOTIFY historyChanged)
    Q_PROPERTY(bool hasHistory READ hasHistory NOTIFY historyChanged)
    Q_PROPERTY(int historyCount READ historyCount NOTIFY historyChanged)
    // v0.20：往期日报增强——总数（不受搜索影响）、搜索词（匹配日报正文或归档任务标题）、
    // 每条的完成数 doneCount / 总数 totalCount；归档任务带 source/assistant。
    Q_PROPERTY(int historyTotal READ historyTotal NOTIFY historyChanged)
    Q_PROPERTY(QString historyQuery READ historyQuery NOTIFY historyChanged)
    Q_PROPERTY(int selectedHistoryId READ selectedHistoryId NOTIFY historyChanged)
    Q_PROPERTY(QString selectedHistoryKey READ selectedHistoryKey NOTIFY historyChanged)
    Q_PROPERTY(QString selectedHistoryRangeLabel READ selectedHistoryRangeLabel NOTIFY historyChanged)
    Q_PROPERTY(QString selectedHistoryText READ selectedHistoryText NOTIFY historyChanged)
    Q_PROPERTY(QString selectedHistoryModelLabel READ selectedHistoryModelLabel NOTIFY historyChanged)
    Q_PROPERTY(QString selectedHistoryReasonLabel READ selectedHistoryReasonLabel NOTIFY historyChanged)
    Q_PROPERTY(QString selectedHistoryGeneratedLabel READ selectedHistoryGeneratedLabel NOTIFY historyChanged)
    Q_PROPERTY(QVariantList selectedHistoryTasks READ selectedHistoryTasks NOTIFY historyChanged)
    Q_PROPERTY(bool hasSelectedHistory READ hasSelectedHistory NOTIFY historyChanged)

public:
    ReviewViewModel(TodayViewModel *today, SettingsViewModel *settings, QObject *parent = nullptr);
    ~ReviewViewModel() override;

    QString logText() const { return m_logText; }
    QString logModelLabel() const { return m_logModelLabel; }
    QString logGeneratedLabel() const { return m_logGeneratedLabel; }
    bool hasLog() const { return m_hasLog; }
    bool generating() const { return m_generating; }
    QString generatingLabel() const { return m_generatingLabel; }
    bool aiConfigured() const { return m_aiConfigured; }
    bool hasTasks() const { return m_hasTasks; }
    bool allDone() const { return m_allDone; }
    bool overdue() const { return m_overdue; }
    bool canRetry() const { return !m_retryReason.isEmpty(); }
    bool hasClosed() const { return m_hasClosed; }
    QString closedRangeLabel() const { return m_closedRange; }
    QString closedReason() const { return m_closedReason; }
    QString closedReasonLabel() const { return m_closedReasonLabel; }
    QString currentRangeLabel() const { return m_currentRange; }
    QString currentOrdinalText() const { return m_currentOrdinal; }
    QString error() const;
    QVariantList history() const { return m_history; }
    bool hasHistory() const { return !m_history.isEmpty(); }
    int historyCount() const { return m_history.size(); }
    int historyTotal() const { return m_historyTotal; }
    QString historyQuery() const { return m_historyQuery; }
    int selectedHistoryId() const { return m_selectedHistoryId; }
    QString selectedHistoryKey() const;
    QString selectedHistoryRangeLabel() const;
    QString selectedHistoryText() const;
    QString selectedHistoryModelLabel() const;
    QString selectedHistoryReasonLabel() const;
    QString selectedHistoryGeneratedLabel() const;
    QVariantList selectedHistoryTasks() const;
    bool hasSelectedHistory() const;

    Q_INVOKABLE void refresh();
    // 本周期任务全部完成时，用户主动结束本周期（调 AI 生成日报；成功后清任务、开新周期）。旧入口保留默认行为。
    Q_INVOKABLE void endCycle();
    // v0.30：用户确认手动结束本周期（全完成或含未完成都走这里；旧 endCycle 仍只收全完成）。
    Q_INVOKABLE void endCycleConfirmed();
    // v0.30：逾期处理卡上用户主动点「生成 AI 日报」（不要求先失败过）。
    Q_INVOKABLE void generateOverdueAiReport();
    // v0.30：用户明确选择「用简单清单日报结束」（未调用 AI，不写成「模型失败后」）。
    Q_INVOKABLE void endWithLocalReportDirect();
    // 上一次结束/逾期生成失败后，按同一原因重试（任务未动，仍在库里）。
    Q_INVOKABLE void retryGeneration();
    // v0.24：配了模型但调用失败后，用户主动点「改用简单清单日报结束」——不是偷偷自动降级，
    // 只有 canRetry（失败挂起）时才允许执行；报告与页面明确标注不是 AI 写的。
    Q_INVOKABLE void endWithLocalReport();
    // v0.14：在往期列表里选中一项（id = 1..N；0 = 不选）。只读，不改任何任务/周期状态。
    Q_INVOKABLE void selectHistory(int id);
    // v0.20：搜索往期日报（空 = 不过滤）。只影响往期列表，不动结算状态。
    Q_INVOKABLE void setHistoryQuery(const QString &query);

signals:
    void stateChanged();
    void historyChanged();

private:
    void beginSettlement(const QString &reason, bool allowUnfinishedManual = false);
    bool settleLocally(const QString &reason, const QString &modelLabel, const QString &footerNote,
                       bool allowUnfinishedManual = false);
    void failSettlement(const QString &message, const QString &reason);
    void onReplyFinished();
    QString buildPrompt(const CycleSettlement &snapshot) const;
    QString buildLocalReport(const CycleSettlement &snapshot, const QString &footerNote = QString()) const;
    static QString friendlyHttpError(int status, const QByteArray &body);
    static QString truncate(const QString &text, int maxLen);

    TodayViewModel *m_today = nullptr;
    SettingsViewModel *m_settings = nullptr;
    QNetworkAccessManager *m_net = nullptr;
    QNetworkReply *m_reply = nullptr;

    bool m_generating = false;
    QString m_generatingLabel;
    bool m_aiConfigured = false;
    bool m_hasTasks = false;
    bool m_allDone = false;
    bool m_overdue = false;
    bool m_hasClosed = false;
    QString m_closedRange;
    QString m_closedReason;
    QString m_closedReasonLabel;
    QString m_closedKey;
    QString m_logText;
    QString m_logModelLabel;
    QString m_logGeneratedLabel;
    bool m_hasLog = false;
    QString m_currentRange;
    QString m_currentOrdinal;
    QString m_error;
    // v0.30.2：最近几次请求用过的 Key（用于错误提示脱敏，即使请求后用户换了 Key 也能把旧 Key 隐去）。
    QStringList m_requestApiKeys;
    // 当前使用提供商配置的指纹：只有它真的变了（保存/切换生效）才复位自动重试标记，
    // 避免仅打开设置页/刷新列表就重复调用 API。
    QString m_providerSignature;
    // 失败后待重试的原因（"manual" / "overdue"）；空 = 没有待重试项。
    QString m_retryReason;
    // v0.30：本次失败前是否允许「手动提前结束（含未完成）」；重试 / 失败后改用本地日报都要记得。
    bool m_retryAllowUnfinished = false;
    // 逾期自动尝试只在本 VM 实例里自动发起一次；失败后由用户点「重试」或改设置再触发。
    bool m_autoAttempted = false;

    // 进行中的结算（调 AI 期间锁住被结束周期的任务快照）
    CycleSettlement m_pendingSnapshot;
    QString m_pendingReason;
    QString m_pendingModelLabel;
    bool m_pendingAllowUnfinished = false;
    QDate m_pendingRequestDate; // AI 日报请求发起当天的日期（回包若已跨午夜则拒绝结算、保留重试）

    // v0.14：往期日报（unit_logs 所有非空记录，按生成时间倒序）+ 目前选中项的归档任务。
    void rebuildHistory();
    struct HistoryEntry
    {
        QString key;
        QString content;
        QString modelLabel;
        QString generatedAt;
        QString rangeLabel;
        QString reasonLabel;
    };
    QVector<HistoryEntry> m_historyEntries;
    QVariantList m_history;
    int m_historyTotal = 0;
    QString m_historyQuery;
    int m_selectedHistoryId = 0;
    QString m_selectedHistoryKey;
    QVariantList m_selectedHistoryTasks;
};
