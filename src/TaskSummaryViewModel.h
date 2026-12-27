#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QJsonObject>

class QNetworkAccessManager;
class QNetworkReply;
class SettingsViewModel;
class TodayViewModel;

// v0.21（B3）：任务总结 / AI 简化目的（opt-in）。
// 流程：任务页「任务总结」按钮 → AI 简化目的（调用 1：目的 + 清楚? + 澄清问题）
//      → 清楚：向用户提问确认（使用 AI 总结 / 保留原写法）；不清楚：先澄清（可跳过/自定义）→ 二次总结 → 确认
//      → 采用：写 tasks.purpose（显示目的句、原句留底、可撤销）；保留原写法：不改。
// 不点按钮不调 AI；待确认草稿落 meta（重开还在）；任务改/删 → 该条作废。
class TaskSummaryViewModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString state READ state NOTIFY changed)          // idle | requesting | clarify | confirming
    Q_PROPERTY(QVariantList items READ items NOTIFY changed)     // [{id, original, purpose}]
    Q_PROPERTY(QVariantList questions READ questions NOTIFY changed)
    Q_PROPERTY(int serial READ serial NOTIFY changed)
    Q_PROPERTY(int eligibleCount READ eligibleCount NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(QString notice READ notice NOTIFY changed)

public:
    TaskSummaryViewModel(SettingsViewModel *settings, TodayViewModel *today, const QString &dbPath,
                         QObject *parent = nullptr);
    ~TaskSummaryViewModel() override;

    QString state() const { return m_state; }
    QVariantList items() const { return m_items; }
    QVariantList questions() const { return m_questions; }
    int serial() const { return m_serial; }
    int eligibleCount() const { return m_eligibleCount; }
    QString error() const { return m_error; }
    QString notice() const { return m_notice; }

    Q_INVOKABLE int start();
    Q_INVOKABLE bool submitAnswers(const QVariantMap &answers);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE bool revertPurpose(int taskId);
    Q_INVOKABLE void clearMessages();

signals:
    void changed();

private:
    struct TaskInfo { qint64 id = 0; QString title; };
    QVector<TaskInfo> eligibleTasks() const;
    void updateEligible();
    void setState(const QString &s);
    void fail(const QString &message);
    QVariantList buildConfirmQuestions() const;
    void saveDraft();
    void clearDraft();
    void loadDraft();
    bool postRequest(const QString &kind, const QString &userPrompt, const QString &systemPrompt);
    void onReplyFinished();
    void finishCall1(const QString &content);
    void finishCall2(const QString &content);
    void afterCall1Parsed(const QVariantList &parsedItems);
    void buildClarifyQuestions();

    SettingsViewModel *m_settings = nullptr;
    TodayViewModel *m_today = nullptr;
    QString m_dbPath;
    QString m_connName;
    bool m_draftOpen = false;
    bool m_applying = false;

    QString m_state = QStringLiteral("idle");
    QVariantList m_items;
    QVariantList m_questions;
    QVariantList m_clarifyQuestions; // 仅 clarify 阶段：原样问题（含 taskId）
    QString m_clarifyQa;
    int m_serial = 0;
    int m_eligibleCount = 0;
    QString m_error;
    QString m_notice;
    QString m_requestKind; // call1 | call2
    QNetworkAccessManager *m_net = nullptr;
    QNetworkReply *m_reply = nullptr;
};
