#include "ReviewViewModel.h"
#include "AppVersion.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStringList>
#include <QTimer>
#include <QUrl>

namespace {

constexpr int kMaxListed = 80;      // 提示词里每组最多逐条列出多少条任务
constexpr int kMaxLogChars = 6000;  // 防御：模型异常输出过长时截断

QString utcNowIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}

QString formatLocalTime(const QString &utcIso)
{
    if (utcIso.isEmpty())
        return QString();
    const QDateTime dt = QDateTime::fromString(utcIso, Qt::ISODate);
    return dt.isValid() ? dt.toLocalTime().toString(QStringLiteral("M月d日 HH:mm")) : utcIso;
}

QString providerSignature(const ProviderConfig &p)
{
    // 仅内存中比较；不写日志/不落盘。包含 Key 是为了换 Key 后能触发逾期自动重试。
    return QStringList{p.id, p.name, p.baseUrl, p.model, p.apiKey}.join(QChar(0x1f));
}

QString rangeTextFor(const QDate &start, const QDate &end)
{
    if (!start.isValid() || !end.isValid())
        return QString();
    return QStringLiteral("%1/%2 – %3/%4")
            .arg(start.month()).arg(start.day())
            .arg(end.month()).arg(end.day());
}

// v0.30：标签在所有位置一致——逾期强制 / 主动结束（全完成）/ 主动提前结束（手动含未完成）。
QString historyReasonText(const QString &reason, int doneCount, int total)
{
    if (reason == QStringLiteral("overdue"))
        return QStringLiteral("逾期强制");
    if (reason == QStringLiteral("manual")) {
        if (total > 0 && doneCount < total)
            return QStringLiteral("主动提前结束");
        return QStringLiteral("主动结束");
    }
    return QString();
}

} // namespace

ReviewViewModel::ReviewViewModel(TodayViewModel *today, SettingsViewModel *settings,
                                 QObject *parent)
    : QObject(parent)
    , m_today(today)
    , m_settings(settings)
    , m_net(new QNetworkAccessManager(this))
{
    connect(m_today, &TodayViewModel::changed, this, &ReviewViewModel::refresh);
    // 只有当前使用的提供商配置真的变了（保存/切换生效）才允许逾期自动再试一次；
    // 仅打开设置页/刷新模型列表（Settings.refresh 也会发 providersChanged）不复位，
    // 否则每次看设置都会拿同一份错误配置重复调 API。
    m_providerSignature = providerSignature(m_settings->activeProviderConfig());
    connect(m_settings, &SettingsViewModel::providersChanged, this, [this]() {
        const QString signature = providerSignature(m_settings->activeProviderConfig());
        if (signature != m_providerSignature) {
            m_providerSignature = signature;
            m_autoAttempted = false;
        }
        refresh();
    });
    refresh();
}

ReviewViewModel::~ReviewViewModel()
{
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
}

QString ReviewViewModel::truncate(const QString &text, int maxLen)
{
    const QString clean = text.simplified();
    if (clean.size() <= maxLen)
        return clean;
    return clean.left(maxLen) + QStringLiteral("…");
}

void ReviewViewModel::refresh()
{
    const ProviderConfig provider = m_settings->activeProviderConfig();

    m_hasTasks = m_today->total() > 0;
    m_allDone = m_hasTasks && m_today->done() == m_today->total();
    m_aiConfigured = !provider.id.isEmpty() && !provider.apiKey.isEmpty();
    m_overdue = m_today->overdue();
    m_currentRange = m_today->unitRangeLabel();
    m_currentOrdinal = m_today->todayOrdinalText();

    // 最近一次已结束周期的 AI 日报（没有结束过则 hasClosed=false）
    m_hasClosed = !m_today->lastClosedKey().isEmpty();
    m_closedKey = m_today->lastClosedKey();

    const UnitLog log = m_today->unitLog(m_closedKey);
    const QDate logStart = QDate::fromString(log.startDate, Qt::ISODate);
    const QDate logEnd = QDate::fromString(log.endDate, Qt::ISODate);
    m_closedRange = (logStart.isValid() && logEnd.isValid())
            ? rangeTextFor(logStart, logEnd)
            : m_today->lastClosedRange();
    m_closedReason = !log.reason.isEmpty() ? log.reason : m_today->lastClosedReason();
    if (m_closedReason == QStringLiteral("overdue")) {
        m_closedReasonLabel = QStringLiteral("逾期强制");
    } else if (m_closedReason == QStringLiteral("manual")) {
        const QVector<PoseTask> closedTasks = m_today->archivedTasksForKey(m_closedKey);
        int closedDone = 0;
        for (const PoseTask &t : closedTasks) {
            if (t.done)
                ++closedDone;
        }
        m_closedReasonLabel = historyReasonText(QStringLiteral("manual"), closedDone, closedTasks.size());
    } else {
        m_closedReasonLabel = m_closedReason;
    }
    m_hasLog = m_hasClosed && log.valid();
    m_logText = log.content;
    m_logModelLabel = log.modelLabel;
    m_logGeneratedLabel = formatLocalTime(log.generatedAt);

    // 任务状态变了之后，按原来原因已无法重试（例如失败后用户又撤销了完成）。
    // v0.30：手动提前结束（allowUnfinished）只要还有任务就仍可重试；全完成结束仍要求 allDone。
    if (m_retryReason == QStringLiteral("manual")
        && ((!m_allDone && !m_retryAllowUnfinished) || !m_hasTasks)) {
        m_retryReason.clear();
        m_retryAllowUnfinished = false;
        m_error.clear();
    }
    if (m_retryReason == QStringLiteral("overdue") && !m_overdue) {
        m_retryReason.clear();
        m_retryAllowUnfinished = false;
        m_error.clear();
    }
    // 不在逾期状态时复位自动尝试标记：同一个会话里跨过多个三天周期也能各自自动结算/滚动。
    if (!m_overdue && !m_generating)
        m_autoAttempted = false;
    // 前置条件类提示在条件消失后不必继续挂在页面上。
    if (m_retryReason.isEmpty() && !m_generating) {
        if (m_error.startsWith(QStringLiteral("还有未完成的任务")) && (m_allDone || !m_hasTasks))
            m_error.clear();
        if (m_error.startsWith(QStringLiteral("这张单还没有任务")) && m_hasTasks)
            m_error.clear();
    }

    rebuildHistory();
    emit stateChanged();

    // v0.30：
    //  - 未配模型：逾期空单只滚周期（不调 AI）；有任务自动用本地简单日报结算（不调 AI、不花钱），保持旧规则。
    //  - 已配置模型：有任务逾期绝不自动发起 AI 请求，只刷新状态；由复盘页常驻处理卡等用户点
    //    「生成 AI 日报」或「用简单清单日报结束」。空单仍自动滚周期。
    if (!m_generating && m_today->overdue()) {
        if (m_today->total() == 0) {
            if (!m_autoAttempted) {
                m_autoAttempted = true;
                QTimer::singleShot(0, this, [this]() {
                    if (!m_generating && m_today->overdue() && m_today->total() == 0)
                        m_today->rolloverEmptyOverdueCycle();
                });
            }
        } else if (!m_aiConfigured && !m_autoAttempted) {
            m_autoAttempted = true;
            QTimer::singleShot(0, this, [this]() {
                if (!m_generating && m_today->overdue() && !m_aiConfigured)
                    beginSettlement(QStringLiteral("overdue"), false);
            });
        }
    }
}

void ReviewViewModel::endCycle()
{
    if (m_generating)
        return;
    if (!m_hasTasks) {
        m_error = QStringLiteral("这张单还没有任务，先写几条再说。");
        emit stateChanged();
        return;
    }
    if (!m_allDone) {
        m_error = QStringLiteral("还有未完成的任务。全部完成后才能结束本周期；若逾期，会自动强制生成日报。");
        emit stateChanged();
        return;
    }
    beginSettlement(QStringLiteral("manual"), false);
}

// v0.30：统一结算卡的非逾期确认按钮——全完成或提前结束（含未完成）都走这里。
void ReviewViewModel::endCycleConfirmed()
{
    if (m_generating)
        return;
    if (!m_hasTasks) {
        m_error = QStringLiteral("这张单还没有任务，先写几条再说。");
        emit stateChanged();
        return;
    }
    if (m_overdue) {
        m_error = QStringLiteral("本周期已逾期，请在处理卡上选择生成 AI 日报或用简单清单日报结束。");
        emit stateChanged();
        return;
    }
    beginSettlement(QStringLiteral("manual"), true);
}

// v0.30：逾期处理卡上用户主动点「生成 AI 日报」。
void ReviewViewModel::generateOverdueAiReport()
{
    if (m_generating)
        return;
    if (!m_overdue) {
        m_error = QStringLiteral("当前周期没有逾期，不需要生成逾期日报。");
        emit stateChanged();
        return;
    }
    if (!m_hasTasks) {
        m_error = QStringLiteral("这张单还没有任务，不需要生成日报。");
        emit stateChanged();
        return;
    }
    beginSettlement(QStringLiteral("overdue"), false);
}

// v0.30：用户主动选择用简单清单日报结束（未经 AI 失败；不写成「模型失败后」）。
// 适用于逾期处理卡上的「用简单清单日报结束」，也适用于未配模型的手动结束确认。
void ReviewViewModel::endWithLocalReportDirect()
{
    if (m_generating)
        return;
    if (!m_hasTasks) {
        m_error = QStringLiteral("这张单还没有任务，先写几条再说。");
        emit stateChanged();
        return;
    }
    const bool overdue = m_overdue;
    if (!overdue && m_aiConfigured) {
        m_error = QStringLiteral("已配好模型：请点「确认结束并生成日报」让 AI 写；如果 AI 失败，再选择用简单清单日报结束。");
        emit stateChanged();
        return;
    }
    const QString reason = overdue ? QStringLiteral("overdue") : QStringLiteral("manual");
    settleLocally(reason,
                  QStringLiteral("本地简单日报（未调用 AI）"),
                  QStringLiteral("（未调用 AI：这份日报由 POSE 按本轮任务清单直接整理。）"),
                  !overdue);
}

void ReviewViewModel::retryGeneration()
{
    if (m_generating || m_retryReason.isEmpty())
        return;
    const QString reason = m_retryReason;
    if (reason == QStringLiteral("manual")
        && ((!m_allDone && !m_retryAllowUnfinished) || !m_hasTasks)) {
        m_retryReason.clear();
        m_retryAllowUnfinished = false;
        m_error.clear();
        emit stateChanged();
        return;
    }
    const bool allowUnfinished = (reason == QStringLiteral("manual") && m_retryAllowUnfinished);
    beginSettlement(reason, allowUnfinished);
}

void ReviewViewModel::setHistoryQuery(const QString &query)
{
    const QString q = query.trimmed();
    if (q == m_historyQuery)
        return;
    m_historyQuery = q;
    rebuildHistory();
}

void ReviewViewModel::rebuildHistory()
{
    // v0.14：往期日报来自 unit_logs（所有有 AI 日报的已结束周期）；只读，不改结算/重试逻辑。
    // v0.20：每条带完成数/总数；可按日报正文或归档任务标题搜索（只过滤列表，不动数据）。
    // v0.22 修复：日期也能搜——周期覆盖的 3 天（如 12/18、12月18日、2026-12-18、12-18）里
    // 任一种写法含关键词即算命中；这样搜「18」两轮覆盖 12/18 的周期都会出来（原来只搜正文和任务标题）。
    const QVector<ClosedCycleSummary> logs = m_today->closedCycleLogs();
    const QString keepKey = m_selectedHistoryId > 0 && m_selectedHistoryId <= m_historyEntries.size()
            ? m_historyEntries.at(m_selectedHistoryId - 1).key
            : QString();
    m_historyEntries.clear();
    m_history.clear();
    m_historyTotal = logs.size();
    const QString query = m_historyQuery.trimmed();
    int idx = 0;
    for (const ClosedCycleSummary &log : logs) {
        const QVector<PoseTask> tasks = m_today->archivedTasksForKey(log.key);
        // v0.24：范围优先读 unit_logs 的真实 start_date/end_date；旧行缺列值时回退 key 前 10 天 +2。
        QDate start = QDate::fromString(log.startDate, Qt::ISODate);
        if (!start.isValid())
            start = QDate::fromString(log.key.left(10), Qt::ISODate);
        QDate end = QDate::fromString(log.endDate, Qt::ISODate);
        if (!end.isValid() || (start.isValid() && end < start))
            end = start.addDays(2);
        int doneCount = 0;
        bool taskMatch = false;
        for (const PoseTask &t : tasks) {
            if (t.done)
                ++doneCount;
            if (!query.isEmpty() && (t.title.contains(query, Qt::CaseInsensitive)
                                     || t.purpose.contains(query, Qt::CaseInsensitive)))
                taskMatch = true;
        }
        bool dateMatch = false;
        if (!query.isEmpty() && start.isValid()) {
            const int spanDays = qBound(0, start.daysTo(end), 62);
            for (int d = 0; d <= spanDays && !dateMatch; ++d) {
                const QDate day = start.addDays(d);
                const QStringList forms = {
                    day.toString(QStringLiteral("M/d")),
                    day.toString(QStringLiteral("M月d日")),
                    day.toString(QStringLiteral("yyyy-MM-dd")),
                    day.toString(QStringLiteral("yyyy/M/d")),
                    day.toString(QStringLiteral("M-d")),
                    day.toString(QStringLiteral("yyyyMMdd")),
                };
                for (const QString &f : forms) {
                    if (f.contains(query, Qt::CaseInsensitive)) {
                        dateMatch = true;
                        break;
                    }
                }
            }
        }
        if (!query.isEmpty() && !log.content.contains(query, Qt::CaseInsensitive) && !taskMatch && !dateMatch)
            continue;
        HistoryEntry e;
        e.key = log.key;
        e.content = log.content;
        e.modelLabel = log.modelLabel;
        e.generatedAt = log.generatedAt;
        e.reasonLabel = historyReasonText(log.reason, doneCount, tasks.size());
        e.rangeLabel = start.isValid() ? rangeTextFor(start, end) : log.key;
        m_historyEntries.push_back(e);
        QVariantMap item;
        item.insert(QStringLiteral("id"), ++idx);
        item.insert(QStringLiteral("key"), log.key);
        item.insert(QStringLiteral("rangeLabel"), e.rangeLabel);
        item.insert(QStringLiteral("reasonLabel"), e.reasonLabel);
        item.insert(QStringLiteral("modelLabel"), log.modelLabel);
        item.insert(QStringLiteral("generatedLabel"), formatLocalTime(log.generatedAt));
        item.insert(QStringLiteral("summary"), truncate(log.content, 80));
        item.insert(QStringLiteral("doneCount"), doneCount);
        item.insert(QStringLiteral("totalCount"), tasks.size());
        m_history.push_back(item);
    }
    // 保持之前选中（若还在）；否则不选。
    m_selectedHistoryId = 0;
    m_selectedHistoryKey.clear();
    m_selectedHistoryTasks.clear();
    if (!keepKey.isEmpty()) {
        for (int i = 0; i < m_historyEntries.size(); ++i) {
            if (m_historyEntries.at(i).key == keepKey) {
                m_selectedHistoryId = i + 1;
                m_selectedHistoryKey = keepKey;
                for (const PoseTask &t : m_today->archivedTasksForKey(keepKey)) {
                    QVariantMap m;
                    m.insert(QStringLiteral("title"), t.title);
                    m.insert(QStringLiteral("purpose"), t.purpose);
                    m.insert(QStringLiteral("displayTitle"), t.purpose.trimmed().isEmpty() ? t.title : t.purpose);
                    m.insert(QStringLiteral("done"), t.done);
                    m.insert(QStringLiteral("tag"), t.tag);
                    m.insert(QStringLiteral("day"), t.day);
                    m.insert(QStringLiteral("source"), t.source);
                    m.insert(QStringLiteral("assistant"), t.source == QStringLiteral("assistant"));
                    m_selectedHistoryTasks.push_back(m);
                }
                break;
            }
        }
    }
    emit historyChanged();
}

QString ReviewViewModel::selectedHistoryRangeLabel() const
{
    if (m_selectedHistoryId <= 0 || m_selectedHistoryId > m_historyEntries.size())
        return QString();
    return m_historyEntries.at(m_selectedHistoryId - 1).rangeLabel;
}

QString ReviewViewModel::selectedHistoryKey() const
{
    return m_selectedHistoryKey;
}

QString ReviewViewModel::selectedHistoryReasonLabel() const
{
    if (m_selectedHistoryId <= 0 || m_selectedHistoryId > m_historyEntries.size())
        return QString();
    return m_historyEntries.at(m_selectedHistoryId - 1).reasonLabel;
}

QString ReviewViewModel::selectedHistoryText() const
{
    if (m_selectedHistoryId <= 0 || m_selectedHistoryId > m_historyEntries.size())
        return QString();
    return m_historyEntries.at(m_selectedHistoryId - 1).content;
}

QString ReviewViewModel::selectedHistoryModelLabel() const
{
    if (m_selectedHistoryId <= 0 || m_selectedHistoryId > m_historyEntries.size())
        return QString();
    return m_historyEntries.at(m_selectedHistoryId - 1).modelLabel;
}

QString ReviewViewModel::selectedHistoryGeneratedLabel() const
{
    if (m_selectedHistoryId <= 0 || m_selectedHistoryId > m_historyEntries.size())
        return QString();
    return formatLocalTime(m_historyEntries.at(m_selectedHistoryId - 1).generatedAt);
}

QVariantList ReviewViewModel::selectedHistoryTasks() const
{
    return m_selectedHistoryTasks;
}

bool ReviewViewModel::hasSelectedHistory() const
{
    return m_selectedHistoryId > 0 && m_selectedHistoryId <= m_historyEntries.size();
}

void ReviewViewModel::selectHistory(int id)
{
    if (id == m_selectedHistoryId && m_selectedHistoryId > 0)
        return;
    if (id <= 0 || id > m_historyEntries.size()) {
        m_selectedHistoryId = 0;
        m_selectedHistoryKey.clear();
        m_selectedHistoryTasks.clear();
        emit historyChanged();
        return;
    }
    m_selectedHistoryId = id;
    m_selectedHistoryKey = m_historyEntries.at(id - 1).key;
    m_selectedHistoryTasks.clear();
    for (const PoseTask &t : m_today->archivedTasksForKey(m_selectedHistoryKey)) {
        QVariantMap m;
        m.insert(QStringLiteral("title"), t.title);
        m.insert(QStringLiteral("purpose"), t.purpose);
        m.insert(QStringLiteral("displayTitle"), t.purpose.trimmed().isEmpty() ? t.title : t.purpose);
        m.insert(QStringLiteral("done"), t.done);
        m.insert(QStringLiteral("tag"), t.tag);
        m.insert(QStringLiteral("day"), t.day);
        m.insert(QStringLiteral("source"), t.source);
        m.insert(QStringLiteral("assistant"), t.source == QStringLiteral("assistant"));
        m_selectedHistoryTasks.push_back(m);
    }
    emit historyChanged();
}

void ReviewViewModel::endWithLocalReport()
{
    if (m_generating || m_retryReason.isEmpty())
        return;
    const QString reason = m_retryReason;
    if (reason == QStringLiteral("manual")
        && ((!m_allDone && !m_retryAllowUnfinished) || !m_hasTasks)) {
        m_retryReason.clear();
        m_retryAllowUnfinished = false;
        m_error.clear();
        emit stateChanged();
        return;
    }
    if (reason == QStringLiteral("overdue") && !m_overdue) {
        m_retryReason.clear();
        m_retryAllowUnfinished = false;
        m_error.clear();
        emit stateChanged();
        return;
    }
    settleLocally(reason,
                  QStringLiteral("本地简单日报（模型失败后手动改用）"),
                  QStringLiteral("（模型调用未成功，你选择了不用 AI：这份日报由 POSE 按任务清单直接整理，不是 AI 写的。）"),
                  reason == QStringLiteral("manual") && m_retryAllowUnfinished);
}

bool ReviewViewModel::settleLocally(const QString &reason, const QString &modelLabel,
                                    const QString &footerNote, bool allowUnfinishedManual)
{
    const bool overdue = reason == QStringLiteral("overdue");
    m_generating = true;
    m_generatingLabel = overdue
            ? QStringLiteral("本周期已逾期，正在整理简单日报并归档…")
            : QStringLiteral("正在整理简单日报并归档…");
    m_error.clear();
    m_retryReason.clear();
    emit stateChanged();

    CycleSettlement snapshot;
    if (!m_today->snapshotCurrentCycle(&snapshot)) {
        failSettlement(QStringLiteral("读取本周期任务失败：") + m_today->lastStoreError(), reason);
        return false;
    }
    if (snapshot.total == 0) {
        failSettlement(QStringLiteral("本周期没有任务，无法生成日报。"), reason);
        return false;
    }
    const bool allowUnfinished = reason == QStringLiteral("manual") && allowUnfinishedManual;
    m_pendingAllowUnfinished = allowUnfinished;
    if (reason == QStringLiteral("manual") && snapshot.done != snapshot.total && !allowUnfinished) {
        failSettlement(QStringLiteral("本周期还有未完成的任务，不能按全部完成结束。"), reason);
        return false;
    }
    snapshot.closedReason = reason;
    const QString localReport = buildLocalReport(snapshot, footerNote);
    const bool localSaved = m_today->finishSettlement(snapshot, reason, localReport, modelLabel,
                                                      utcNowIso(), allowUnfinished);
    if (!localSaved) {
        const QString detail = m_today->lastStoreError();
        failSettlement(QStringLiteral("本地简单日报未保存：")
                               + (detail.isEmpty() ? QStringLiteral("未知错误") : detail),
                       reason);
        return false;
    }
    m_generating = false;
    m_generatingLabel.clear();
    m_error.clear();
    m_retryReason.clear();
    m_retryAllowUnfinished = false;
    m_pendingAllowUnfinished = false;
    m_autoAttempted = false;
    emit stateChanged();
    return true;
}

void ReviewViewModel::beginSettlement(const QString &reason, bool allowUnfinishedManual)
{
    if (m_generating)
        return;
    const bool overdue = reason == QStringLiteral("overdue");
    const bool allowUnfinished = reason == QStringLiteral("manual") && allowUnfinishedManual;
    if (overdue)
        m_autoAttempted = true;
    m_pendingAllowUnfinished = allowUnfinished;

    m_generating = true;
    m_generatingLabel = overdue
            ? QStringLiteral("本周期已逾期，正在生成 AI 日报（说明哪些做了、哪些没做）…")
            : QStringLiteral("正在结束本周期并生成 AI 日报…");
    m_error.clear();
    m_retryReason.clear();
    emit stateChanged();

    const ProviderConfig provider = m_settings->activeProviderConfig();
    if (provider.id.isEmpty() || provider.apiKey.isEmpty()) {
        // 没配模型：不调 AI，用程序把当前任务清单整理成一份简单日报（完成/未完成都列出），然后照常归档。
        // 这是“未配置模型”的路径，不是“AI 调用失败”的自动兜底；已配置模型但失败时默认仍保留任务等重试
        // （用户也可在失败卡上主动点 endWithLocalReport 手动改用）。
        settleLocally(reason, QStringLiteral("本地简单日报（未配置模型）"), QString(), allowUnfinished);
        return;
    }

    QString baseUrl = provider.baseUrl.trimmed();
    while (baseUrl.endsWith(QLatin1Char('/')))
        baseUrl.chop(1);
    if (baseUrl.endsWith(QStringLiteral("/chat/completions")))
        baseUrl.chop(QStringLiteral("/chat/completions").size());
    const QUrl url(baseUrl + QStringLiteral("/chat/completions"));
    if (!url.isValid() || url.host().isEmpty()) {
        failSettlement(QStringLiteral("模型地址无效：请到「设置 → 模型」检查 API 地址（应以 http:// 或 https:// 开头）。"),
                       reason);
        return;
    }

    m_today->refreshIfDayChanged();
    CycleSettlement snapshot;
    if (!m_today->snapshotCurrentCycle(&snapshot)) {
        failSettlement(QStringLiteral("读取本周期任务失败：") + m_today->lastStoreError(), reason);
        return;
    }
    if (snapshot.total == 0) {
        failSettlement(QStringLiteral("本周期没有任务，无法生成 AI 日报。"), reason);
        return;
    }
    if (reason == QStringLiteral("manual") && snapshot.done != snapshot.total && !allowUnfinished) {
        failSettlement(QStringLiteral("本周期还有未完成的任务，不能按全部完成结束。"), reason);
        return;
    }
    snapshot.closedReason = reason;
    m_pendingRequestDate = m_today->today();
    m_pendingSnapshot = snapshot;
    m_pendingReason = reason;
    m_pendingModelLabel = provider.name + QStringLiteral(" · ") + provider.model;
    m_pendingAllowUnfinished = allowUnfinished;

    QJsonObject systemMessage;
    systemMessage.insert(QStringLiteral("role"), QStringLiteral("system"));
    systemMessage.insert(
        QStringLiteral("content"),
        QStringLiteral("你是一个克制、如实的个人学习助理。根据用户给出的三日周期任务清单写一份简短的「三日日报」；"
                       "只写清单里的事实，不编造、不猜测原因，不评价、不鼓励、不用口号，不称呼用户；"
                       "不要列清单、不要标题、不要 Markdown；用中文写成 2–3 段连贯的短文字，约 100–200 字。"
                       "如果是逾期结算，必须明确写出哪些任务做了、哪些没做；有未完成的任务时，未完成项不能省略或含糊带过。"));
    QJsonObject userMessage;
    userMessage.insert(QStringLiteral("role"), QStringLiteral("user"));
    userMessage.insert(QStringLiteral("content"), buildPrompt(m_pendingSnapshot));
    QJsonArray messages;
    messages.append(systemMessage);
    messages.append(userMessage);

    QJsonObject body;
    body.insert(QStringLiteral("model"), provider.model);
    body.insert(QStringLiteral("messages"), messages);
    body.insert(QStringLiteral("temperature"), 0.4);
    // deepseek-flash 等推理模型把 reasoning_tokens 计入 max_tokens，700 曾被推理吃光导致空回包/截断。
    body.insert(QStringLiteral("max_tokens"), 3000);
    body.insert(QStringLiteral("stream"), false);

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Authorization", "Bearer " + provider.apiKey.toUtf8());
    if (!provider.apiKey.trimmed().isEmpty()) {
        m_requestApiKeys.removeAll(provider.apiKey.trimmed());
        m_requestApiKeys.prepend(provider.apiKey.trimmed());
        while (m_requestApiKeys.size() > 5)
            m_requestApiKeys.removeLast();
    }
    request.setRawHeader("Accept", "application/json");
    request.setHeader(QNetworkRequest::UserAgentHeader, PoseVersion::userAgent());
    request.setTransferTimeout(90000);

    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    // 从发请求起到 AI 成功写入/失败解锁为止，锁住任务增删改，保证快照与报告一致。
    m_today->setSettling(true);
    m_reply = m_net->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(m_reply, &QNetworkReply::finished, this, &ReviewViewModel::onReplyFinished);
}

QString ReviewViewModel::buildPrompt(const CycleSettlement &s) const
{
    auto oneLine = [](const QString &raw) {
        QString t = raw;
        t.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        t.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        t.replace(QLatin1Char('\n'), QStringLiteral(" / "));
        return t.simplified();
    };
    QStringList completed;
    QStringList pending;
    int c1 = 0, c2 = 0, c3 = 0;
    for (const PoseTask &task : s.tasks) {
        const QString displayTitle = task.purpose.trimmed().isEmpty() ? task.title : task.purpose;
        if (task.done) {
            if (task.tag == QStringLiteral("1st"))
                ++c1;
            else if (task.tag == QStringLiteral("2nd"))
                ++c2;
            else if (task.tag == QStringLiteral("3rd"))
                ++c3;
            if (completed.size() < kMaxListed)
                completed << QStringLiteral("- %1（完成于 %2）")
                                 .arg(oneLine(displayTitle), task.tag.isEmpty() ? QStringLiteral("未知") : task.tag);
        } else {
            if (pending.size() < kMaxListed)
                pending << QStringLiteral("- %1").arg(oneLine(displayTitle));
        }
    }
    const int total = s.total;
    const int done = s.done;
    const int pendingCount = total - done;
    const bool overdue = s.closedReason == QStringLiteral("overdue");
    const bool allDone = pendingCount == 0;
    const bool overdueAllDone = overdue && allDone; // 全部完成但用户没主动结束，拖到逾期强制生成

    QString prompt;
    prompt += QStringLiteral("周期日期范围：%1（本周期实际覆盖日期，共 %2 条任务）\n")
                  .arg(s.closedRange)
                  .arg(total);
    if (overdueAllDone) {
        prompt += QStringLiteral("结算方式：逾期强制结算（周期已超过第 3 天；用户没有主动结束本周期，但全部任务已完成）\n");
    } else if (overdue) {
        prompt += QStringLiteral("结算方式：逾期强制结算（周期已超过第 3 天，未全部完成）\n");
    } else if (allDone) {
        prompt += QStringLiteral("结算方式：本周期任务已全部完成，用户主动结束本周期\n");
    } else {
        prompt += QStringLiteral("结算方式：用户主动提前结束本周期（未全部完成）\n");
    }
    prompt += QStringLiteral("完成情况：已完成 %1 条，未完成 %2 条。\n")
                  .arg(done)
                  .arg(pendingCount);
    prompt += QStringLiteral("完成日分布：1st 完成 %1 条，2nd 完成 %2 条，3rd 完成 %3 条。\n\n")
                  .arg(c1)
                  .arg(c2)
                  .arg(c3);

    prompt += QStringLiteral("已完成的任务：\n");
    if (completed.isEmpty()) {
        prompt += QStringLiteral("（没有完成的任务）\n");
    } else {
        prompt += completed.join(QLatin1Char('\n')) + QLatin1Char('\n');
        if (done > completed.size())
            prompt += QStringLiteral("（其余 %1 条已完成任务未列出）\n").arg(done - completed.size());
    }
    prompt += QStringLiteral("\n未完成的任务：\n");
    if (pending.isEmpty()) {
        prompt += QStringLiteral("（没有未完成的任务）\n");
    } else {
        prompt += pending.join(QLatin1Char('\n')) + QLatin1Char('\n');
        if (pendingCount > pending.size())
            prompt += QStringLiteral("（其余 %1 条未完成任务未列出）\n")
                          .arg(pendingCount - pending.size());
    }

    if (overdue && !allDone) {
        prompt += QStringLiteral(
            "\n请写一份简短的「三日日报」（中文）。这是逾期强制结算：必须明确写出哪些任务完成了、"
            "哪些没有完成；未完成的任务要逐一点名或清楚概括，不能省略、不能含糊带过。"
            "只写清单里有的事实，不编造、不猜测原因，不评价、不空泛鼓励、不用口号，不称呼用户；"
            "不要列表、不要标题、不要 Markdown；写成 2–3 段连贯的短文字，约 100–200 字。"
            "先概括做成了什么（结合 1st/2nd/3rd 的完成节奏），再明确说明还剩哪些没做。"
            "结算后任务清单不保留，不要写「带到新周期」之类清单去向。\n");
    } else if (overdueAllDone) {
        prompt += QStringLiteral(
            "\n请写一份简短的「三日日报」（中文）。这是逾期强制结算：用户没有主动结束本周期，但任务已全部完成："
            "概括这三天主要完成了什么（结合 1st/2nd/3rd 的完成节奏），并明确说明没有未完成的任务（未完成 0 条）。"
            "只写清单里有的事实，不编造、不猜测原因，不评价、不空泛鼓励、不用口号，不称呼用户；"
            "不要列表、不要标题、不要 Markdown；写成 2–3 段连贯的短文字，约 100–200 字。\n");
    } else if (allDone) {
        prompt += QStringLiteral(
            "\n请写一份简短的「三日日报」（中文）。本周期任务已全部完成：概括这三天主要完成了什么"
            "（结合 1st/2nd/3rd 的完成节奏），并说明没有未完成的任务。"
            "只写清单里有的事实，不编造、不猜测原因，不评价、不空泛鼓励、不用口号，不称呼用户；"
            "不要列表、不要标题、不要 Markdown；写成 2–3 段连贯的短文字，约 100–200 字。\n");
    } else {
        // v0.30：用户主动提前结束（未全部完成）——诚实性红线：必须如实点名未完成项，绝不可写成全部完成。
        prompt += QStringLiteral(
            "\n请写一份简短的「三日日报」（中文）。这是用户主动提前结束本周期（未全部完成）："
            "先如实概括已完成的部分（结合 1st/2nd/3rd 的完成节奏），"
            "再逐项点名或清楚概括未完成的任务——未完成项不得省略、不得含糊带过，绝不可写成全部完成。"
            "只写清单里有的事实，不编造原因、不评价、不空泛鼓励、不用口号，不称呼用户；"
            "不要列表、不要标题、不要 Markdown；写成 2–3 段连贯的短文字，约 100–200 字。"
            "末尾说明本轮已结束，不要写「带到新周期」等清单去向。\n");
    }
    return prompt;
}

QString ReviewViewModel::buildLocalReport(const CycleSettlement &s, const QString &footerNote) const
{
    QStringList completed;
    QStringList pending;
    for (const PoseTask &task : s.tasks) {
        // 有 purpose 时与任务行一致显示目的句；多行任务在清单里续行缩进，仍然只算一条任务。
        QString title = task.purpose.trimmed().isEmpty() ? task.title : task.purpose;
        title.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        title.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        title.replace(QLatin1Char('\n'), QStringLiteral("\n  "));
        if (task.done) {
            const QString tag = task.tag.isEmpty() ? QString() : QStringLiteral("（%1）").arg(task.tag);
            completed << QStringLiteral("✓ %1%2").arg(title, tag);
        } else {
            pending << QStringLiteral("○ %1").arg(title);
        }
    }
    const int pendingCount = s.total - s.done;
    QStringList lines;
    lines << QStringLiteral("三日任务清单（%1）").arg(s.closedRange);
    if (s.closedReason == QStringLiteral("manual") && s.done < s.total)
        lines << QStringLiteral("本轮为主动提前结束（含未完成任务）");
    lines << QStringLiteral("共 %1 条：完成 %2 条，未完成 %3 条。").arg(s.total).arg(s.done).arg(pendingCount);
    lines << QString();
    lines << QStringLiteral("已完成（%1 条）：").arg(completed.size());
    if (completed.isEmpty())
        lines << QStringLiteral("（无）");
    else
        lines << completed;
    lines << QString();
    lines << QStringLiteral("未完成（%1 条）：").arg(pending.size());
    if (pending.isEmpty())
        lines << QStringLiteral("（无）");
    else
        lines << pending;
    lines << QString();
    lines << (footerNote.isEmpty()
                  ? QStringLiteral("（未配 AI 模型：这份日报由 POSE 直接按任务清单整理，不是 AI 写的。）")
                  : footerNote);
    return lines.join(QLatin1Char('\n'));
}

QString ReviewViewModel::friendlyHttpError(int status, const QByteArray &body)
{
    QString reason;
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (doc.isObject()) {
        const QJsonObject root = doc.object();
        const QJsonValue err = root.value(QStringLiteral("error"));
        if (err.isObject())
            reason = err.toObject().value(QStringLiteral("message")).toString();
        else if (err.isString())
            reason = err.toString();
        if (reason.isEmpty())
            reason = root.value(QStringLiteral("message")).toString();
    }
    reason = truncate(reason, 120);
    QString head;
    if (status == 401 || status == 403)
        head = QStringLiteral("API Key 无效或无权限（HTTP %1）").arg(status);
    else if (status == 404)
        head = QStringLiteral("接口地址不对，或该服务不支持 /chat/completions（HTTP 404）");
    else if (status == 429)
        head = QStringLiteral("请求太频繁或额度不足（HTTP 429）");
    else if (status >= 500)
        head = QStringLiteral("模型服务暂时出错（HTTP %1）").arg(status);
    else if (status > 0)
        head = QStringLiteral("模型返回错误（HTTP %1）").arg(status);
    else
        return QString();
    if (!reason.isEmpty())
        head += QStringLiteral("：") + reason;
    return head;
}

QString ReviewViewModel::error() const
{
    QStringList keys = m_requestApiKeys;
    if (m_settings) {
        const QString cur = m_settings->activeProviderConfig().apiKey.trimmed();
        if (!cur.isEmpty() && !keys.contains(cur))
            keys.append(cur);
    }
    return redactApiKeysForUi(m_error, keys);
}

void ReviewViewModel::failSettlement(const QString &message, const QString &reason)
{
    m_generating = false;
    m_generatingLabel.clear();
    m_retryReason = reason;
    m_retryAllowUnfinished = (reason == QStringLiteral("manual") && m_pendingAllowUnfinished);
    m_error = message;
    m_reply = nullptr;
    m_today->setSettling(false);
    // 重新同步状态：若失败原因是任务已变化 / 已不满足 manual 条件，refresh 会清掉重试标记，
    // 避免 UI 留着一个点了也无效（或不该发请求）的重试按钮。
    refresh();
}

void ReviewViewModel::onReplyFinished()
{
    QNetworkReply *reply = m_reply;
    m_reply = nullptr;
    if (!reply)
        return;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    const QString netError = reply->errorString();
    const bool netFailed = reply->error() != QNetworkReply::NoError;
    reply->deleteLater();

    QString failure;
    QString content;
    if (status >= 200 && status < 300) {
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        if (!doc.isObject()) {
            failure = QStringLiteral("模型返回格式异常");
        } else {
            const QJsonArray choices = doc.object().value(QStringLiteral("choices")).toArray();
            QString finishReason;
            if (!choices.isEmpty()) {
                const QJsonObject choice = choices.at(0).toObject();
                finishReason = choice.value(QStringLiteral("finish_reason")).toString();
                const QJsonObject message = choice.value(QStringLiteral("message")).toObject();
                content = message.value(QStringLiteral("content")).toString().trimmed();
            }
            // finish_reason=length 说明输出被 max_tokens 截断：半截文字绝不能当成日报结算清任务。
            if (finishReason == QStringLiteral("length")) {
                failure = content.isEmpty()
                        ? QStringLiteral("推理用完了输出额度（max_tokens），没有写出日报正文；请重试")
                        : QStringLiteral("模型返回的日报没写完（被 max_tokens 截断），未结算；请重试");
            } else if (content.isEmpty()) {
                failure = QStringLiteral("模型没有返回内容");
            }
        }
    } else {
        failure = friendlyHttpError(status, body);
        if (failure.isEmpty()) {
            if (netFailed) {
                const QString detail = truncate(netError, 160);
                failure = detail.isEmpty() ? QStringLiteral("网络不可达")
                                           : QStringLiteral("连接失败：") + detail;
            } else {
                failure = QStringLiteral("模型返回了空响应");
            }
        }
    }

    // 已配置模型但 AI 失败：不偷偷用本地简单日报替代，不结算、不存报告，任务原样保留，界面给出原因 + 重试。
    if (!failure.isEmpty()) {
        failSettlement(QStringLiteral("AI 日报生成失败：") + failure, m_pendingReason);
        return;
    }

    m_today->refreshIfDayChanged();
    if (m_today->today() != m_pendingRequestDate) {
        failSettlement(QStringLiteral("日期已跨到新的一天，请重新生成日报"), m_pendingReason);
        return;
    }

    if (content.size() > kMaxLogChars)
        content = content.left(kMaxLogChars).trimmed();
    const bool saved = m_today->finishSettlement(m_pendingSnapshot, m_pendingReason, content,
                                                 m_pendingModelLabel, utcNowIso(),
                                                 m_pendingAllowUnfinished);
    if (!saved) {
        const QString detail = m_today->lastStoreError();
        failSettlement(QStringLiteral("AI 日报已生成，但写入/结算失败：")
                               + (detail.isEmpty() ? QStringLiteral("未知错误") : detail),
                       m_pendingReason);
        return;
    }

    m_generating = false;
    m_generatingLabel.clear();
    m_error.clear();
    m_retryReason.clear();
    m_retryAllowUnfinished = false;
    m_pendingAllowUnfinished = false;
    m_autoAttempted = false;
    emit stateChanged();
}
