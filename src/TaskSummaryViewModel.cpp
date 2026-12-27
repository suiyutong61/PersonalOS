#include "TaskSummaryViewModel.h"
#include "AppVersion.h"

#include <QDate>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUrl>

#include "SettingsViewModel.h"
#include "TodayViewModel.h"

namespace {

QString oneLineText(const QString &raw)
{
    QString t = raw;
    t.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    t.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    t.replace(QLatin1Char('\n'), QStringLiteral(" / "));
    return t.simplified();
}

constexpr int kMaxTasksPerRun = 12;
const QString kDraftKey = QStringLiteral("task_summary_draft_v021");

QString nowUtcIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}

QString extractJsonObject(const QString &content)
{
    QString c = content.trimmed();
    const int first = c.indexOf(QLatin1Char('{'));
    const int last = c.lastIndexOf(QLatin1Char('}'));
    if (first >= 0 && last > first)
        return c.mid(first, last - first + 1);
    return c;
}

QString friendlyHttpError(int status, const QByteArray &body)
{
    if (status == 401 || status == 403)
        return QStringLiteral("模型服务拒绝了请求（API Key 无效或没有权限）");
    if (status == 404)
        return QStringLiteral("模型地址或模型名不对（404）");
    if (status == 429)
        return QStringLiteral("模型服务限流了（429），稍后再试");
    if (status >= 500)
        return QStringLiteral("模型服务暂时不可用（%1）").arg(status);
    const QString snippet = QString::fromUtf8(body.left(160)).simplified();
    return status > 0 ? QStringLiteral("模型返回错误 %1%2").arg(status).arg(snippet.isEmpty() ? QString() : QStringLiteral("：") + snippet)
                      : QString();
}

// 解析一道提问（DSH 式）：{header, question, options:[{label, description, recommended}], multi_select}
QVariantMap parseQuestion(const QJsonObject &o, int idx)
{
    QVariantMap q;
    q.insert(QStringLiteral("id"), o.value(QStringLiteral("id")).toString().isEmpty()
            ? QStringLiteral("q%1").arg(idx + 1) : o.value(QStringLiteral("id")).toString());
    q.insert(QStringLiteral("header"), o.value(QStringLiteral("header")).toString().trimmed());
    q.insert(QStringLiteral("question"), o.value(QStringLiteral("question")).toString().trimmed());
    QVariantList opts;
    for (const QJsonValue &v : o.value(QStringLiteral("options")).toArray()) {
        const QJsonObject oo = v.toObject();
        const QString label = oo.value(QStringLiteral("label")).toString().trimmed();
        if (label.isEmpty() || label.size() > 60 || opts.size() >= 6)
            continue;
        QVariantMap opt;
        opt.insert(QStringLiteral("label"), label);
        opt.insert(QStringLiteral("description"), oo.value(QStringLiteral("description")).toString().trimmed());
        opt.insert(QStringLiteral("recommended"), oo.value(QStringLiteral("recommended")).toBool(false));
        opts.append(opt);
    }
    q.insert(QStringLiteral("options"), opts);
    q.insert(QStringLiteral("multiSelect"), o.value(QStringLiteral("multi_select")).toBool(false));
    return q;
}

} // namespace

TaskSummaryViewModel::TaskSummaryViewModel(SettingsViewModel *settings, TodayViewModel *today,
                                           const QString &dbPath, QObject *parent)
    : QObject(parent)
    , m_settings(settings)
    , m_today(today)
    , m_dbPath(dbPath)
    , m_net(new QNetworkAccessManager(this))
{
    m_connName = QStringLiteral("pose_task_summary_%1").arg(reinterpret_cast<quintptr>(this), 0, 16);
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connName);
        db.setDatabaseName(m_dbPath);
        if (db.open()) {
            QSqlQuery pragma(db);
            pragma.exec(QStringLiteral("PRAGMA busy_timeout=3000"));
        }
    }
    if (m_today) {
        connect(m_today, &TodayViewModel::changed, this, [this]() { updateEligible(); });
    }
    updateEligible();
    loadDraft();
}

TaskSummaryViewModel::~TaskSummaryViewModel()
{
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    {
        QSqlDatabase db = QSqlDatabase::database(m_connName, false);
        if (db.isOpen())
            db.close();
    }
    QSqlDatabase::removeDatabase(m_connName);
}

QVector<TaskSummaryViewModel::TaskInfo> TaskSummaryViewModel::eligibleTasks() const
{
    QVector<TaskInfo> out;
    if (!m_today)
        return out;
    for (const QVariant &v : m_today->tasks()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("done")).toBool())
            continue;
        if (m.value(QStringLiteral("source")).toString() != QStringLiteral("manual"))
            continue;
        if (!m.value(QStringLiteral("purpose")).toString().isEmpty())
            continue;
        const QString title = m.value(QStringLiteral("title")).toString().trimmed();
        if (title.isEmpty())
            continue;
        TaskInfo t;
        t.id = m.value(QStringLiteral("id")).toLongLong();
        t.title = title;
        out.append(t);
    }
    return out;
}

void TaskSummaryViewModel::updateEligible()
{
    const int c = eligibleTasks().size();
    const bool countChanged = c != m_eligibleCount;
    if (countChanged)
        m_eligibleCount = c;
    // 复核 P2-4：跨午夜 / 任务被完成或删除 / 改了原句 → 待确认的总结作废（别对旧任务写 purpose）。
    if (!m_applying && (m_state == QStringLiteral("clarify") || m_state == QStringLiteral("confirming"))
        && !m_items.isEmpty()) {
        QHash<int, QVariantMap> cur;
        if (m_today) {
            for (const QVariant &v : m_today->tasks()) {
                const QVariantMap m = v.toMap();
                cur.insert(m.value(QStringLiteral("id")).toInt(), m);
            }
        }
        bool stillValid = true;
        for (const QVariant &iv : m_items) {
            const QVariantMap it = iv.toMap();
            const int id = it.value(QStringLiteral("id")).toInt();
            const QVariantMap m = cur.value(id);
            if (m.isEmpty() || m.value(QStringLiteral("done")).toBool()
                || m.value(QStringLiteral("source")).toString() != QStringLiteral("manual")
                || !m.value(QStringLiteral("purpose")).toString().isEmpty()
                || m.value(QStringLiteral("title")).toString() != it.value(QStringLiteral("original")).toString()) {
                stillValid = false;
                break;
            }
        }
        if (!stillValid) {
            m_state = QStringLiteral("idle");
            m_items.clear();
            m_questions.clear();
            m_clarifyQuestions.clear();
            m_clarifyQa.clear();
            clearDraft();
            ++m_serial;
            m_error = QStringLiteral("任务清单变了（有任务被完成 / 删除 / 改过），这次任务总结作废，请重新点「任务总结」。");
            m_notice.clear();
            emit changed();
            return;
        }
    }
    if (countChanged)
        emit changed();
}

void TaskSummaryViewModel::setState(const QString &s)
{
    m_state = s;
    emit changed();
}

void TaskSummaryViewModel::clearMessages()
{
    if (m_error.isEmpty() && m_notice.isEmpty())
        return;
    m_error.clear();
    m_notice.clear();
    emit changed();
}

void TaskSummaryViewModel::fail(const QString &message)
{
    m_error = message;
    m_notice.clear();
    emit changed();
}

int TaskSummaryViewModel::start()
{
    if (m_state != QStringLiteral("idle") || m_reply) {
        if (m_state != QStringLiteral("idle"))
            return 0;
    }
    if (!m_today)
        return 0;
    if (m_today->settling()) {
        fail(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候再总结任务。"));
        return 0;
    }
    QVector<TaskInfo> tasks = eligibleTasks();
    if (tasks.isEmpty()) {
        fail(QStringLiteral("当前没有可以总结的手写任务（未完成、还没总结过的手写任务才需要总结）。"));
        return 0;
    }
    if (tasks.size() > kMaxTasksPerRun)
        tasks.resize(kMaxTasksPerRun);
    m_items.clear();
    for (const TaskInfo &t : tasks) {
        QVariantMap item;
        item.insert(QStringLiteral("id"), static_cast<int>(t.id));
        item.insert(QStringLiteral("original"), t.title);
        item.insert(QStringLiteral("purpose"), QString());
        m_items.append(item);
    }
    m_questions.clear();
    m_clarifyQuestions.clear();
    m_clarifyQa.clear();
    m_error.clear();
    m_notice.clear();
    m_state = QStringLiteral("requesting");
    ++m_serial;
    emit changed();

    QStringList lines;
    for (int i = 0; i < tasks.size(); ++i)
        lines << QStringLiteral("%1. id=%2 ｜ %3").arg(i + 1).arg(tasks.at(i).id).arg(oneLineText(tasks.at(i).title));
    const QString system = QStringLiteral(
        "你是一个克制、如实的任务理解助手。用户会给你几条他自己写的「任务」（可能是学习/生活里接下来三天要做的事）。\n"
        "你要做的：把每条任务总结成一句「目的」——他做这件事到底想达成什么（目的 + 对象），不写做法（不写手抄/背/敲/看几遍）。\n"
        "不要编造用户没写的信息；不奉承、不称呼用户、不用 Markdown。\n"
        "只输出一个 JSON 对象（不要解释、不要代码围栏），格式：\n"
        "{\"items\":[{\"id\":123,\"purpose\":\"一句话目的，≤30 字\",\"clear\":true,\"questions\":[]}]}\n"
        "要求：\n"
        "- id：原样带回用户任务里的 id（整数）。每条任务都要有一项。\n"
        "- purpose：≤30 字，只写「目的 + 对象」；例如「手抄 3 遍代码模板」→「记住这份代码模板」；「背 50 个单词」→「记住 50 个单词」。\n"
        "- clear：如果从原句 + 目的已经能确定他想要什么 → true、questions 给空数组 []。\n"
        "  如果他自己的目的可能没说清（对象/范围/做到什么程度不明）→ false，并给 1–3 个澄清问题。\n"
        "- questions：只在 clear=false 时给；每项 {\"id\":\"q1\",\"header\":\"短标题\",\"question\":\"问题\",\"options\":[{\"label\":\"选项\",\"description\":\"说明\",\"recommended\":true|false}],\"multi_select\":false}。\n"
        "  问题只问用户自己的想法/偏好/边界（不是知识题、不考他）；每个问题给 2–4 个选项，可标 1 个 recommended；界面上用户可跳过、可写自己的答案。");
    const QString user = QStringLiteral("请帮我把下面 %1 条任务总结成「目的」，并判断目的清不清楚：\n\n%2")
            .arg(tasks.size()).arg(lines.join(QLatin1Char('\n')));
    if (!postRequest(QStringLiteral("call1"), user, system)) {
        m_state = QStringLiteral("idle");
        emit changed();
        return 0;
    }
    return tasks.size();
}

bool TaskSummaryViewModel::submitAnswers(const QVariantMap &answers)
{
    if (m_state == QStringLiteral("clarify")) {
        if (m_clarifyQuestions.isEmpty())
            return false;
        QStringList qa;
        for (const QVariant &qv : m_clarifyQuestions) {
            const QVariantMap q = qv.toMap();
            const QString qid = q.value(QStringLiteral("qid")).toString();
            // QML 用 qid 作 key；兼容只带 AI 原始 id 的调用方（复核 P1-1）。
            QVariantMap a = answers.value(qid).toMap();
            if (a.isEmpty())
                a = answers.value(q.value(QStringLiteral("id")).toString()).toMap();
            QStringList sel;
            for (const QVariant &sv : a.value(QStringLiteral("selected")).toList())
                sel << sv.toString();
            const QString custom = a.value(QStringLiteral("custom")).toString().trimmed();
            QString ans = sel.join(QStringLiteral("、"));
            if (!custom.isEmpty())
                ans += (ans.isEmpty() ? QString() : QStringLiteral("；")) + QStringLiteral("补充：") + custom;
            if (ans.isEmpty())
                ans = QStringLiteral("（跳过）");
            qa << QStringLiteral("问：%1\n答：%2").arg(q.value(QStringLiteral("question")).toString(), ans);
        }
        m_clarifyQa = qa.join(QStringLiteral("\n\n"));
        QStringList lines;
        for (const QVariant &iv : m_items) {
            const QVariantMap it = iv.toMap();
            lines << QStringLiteral("id=%1 ｜ 原句：%2 ｜ 初版目的：%3")
                         .arg(it.value(QStringLiteral("id")).toInt())
                         .arg(oneLineText(it.value(QStringLiteral("original")).toString()),
                              oneLineText(it.value(QStringLiteral("purpose")).toString()));
        }
        const QString system = QStringLiteral(
            "你是一个克制、如实的任务理解助手。用户已经回答了你对「任务目的」的澄清问题（有些可能被跳过）。\n"
            "请根据原句、初版目的和用户的回答，为每条任务给出最终的一句「目的」（≤30 字，只写目的 + 对象，不写做法）。\n"
            "不要编造；用户跳过的部分按原句 + 初版目的合理总结即可。不奉承、不称呼用户、不用 Markdown。\n"
            "只输出一个 JSON 对象（不要解释、不要代码围栏）：{\"items\":[{\"id\":123,\"purpose\":\"...\"}]}；每条任务都要有一项。");
        const QString user = QStringLiteral("任务与初版目的：\n%1\n\n用户对澄清问题的回答：\n%2\n\n请输出最终的一句目的。")
                .arg(lines.join(QLatin1Char('\n')), m_clarifyQa);
        m_error.clear();
        m_notice.clear();
        m_state = QStringLiteral("requesting");
        emit changed();
        if (!postRequest(QStringLiteral("call2"), user, system)) {
            m_state = QStringLiteral("clarify");
            emit changed();
            return false;
        }
        return true;
    }
    if (m_state == QStringLiteral("confirming")) {
        if (!m_today)
            return false;
        // v0.23：确认落库前也查结算锁与逾期（不依赖 start 时的检查）；拦住时保留草稿可稍后再试。
        if (m_today->settling() || m_today->overdue()) {
            fail(QStringLiteral("当前周期正在结算或已逾期，暂时不能采用或撤销任务总结；原句和选择都已保留。"));
            return false;
        }
        // 复核 P2-2：逐条按「还在当前周期 + 未完成 + 手写 + 原句没变 + purpose 仍空」复核，变了就跳过并说明。
        QHash<int, QVariantMap> cur;
        for (const QVariant &v : m_today->tasks()) {
            const QVariantMap m = v.toMap();
            cur.insert(m.value(QStringLiteral("id")).toInt(), m);
        }
        int adopted = 0;
        int skipped = 0;
        m_applying = true;
        for (const QVariant &iv : m_items) {
            const QVariantMap it = iv.toMap();
            const int id = it.value(QStringLiteral("id")).toInt();
            const QString purpose = it.value(QStringLiteral("purpose")).toString();
            if (purpose.isEmpty())
                continue;
            const QVariantMap a = answers.value(QStringLiteral("confirm_%1").arg(id)).toMap();
            QStringList sel;
            for (const QVariant &sv : a.value(QStringLiteral("selected")).toList())
                sel << sv.toString();
            bool use = false;
            for (const QString &s : sel) {
                if (s.contains(QStringLiteral("使用 AI 总结"))) {
                    use = true;
                    break;
                }
            }
            if (!use)
                continue;
            const QVariantMap m = cur.value(id);
            if (m.isEmpty() || m.value(QStringLiteral("done")).toBool()
                || m.value(QStringLiteral("source")).toString() != QStringLiteral("manual")
                || !m.value(QStringLiteral("purpose")).toString().isEmpty()
                || m.value(QStringLiteral("title")).toString() != it.value(QStringLiteral("original")).toString()) {
                ++skipped;
                continue;
            }
            if (m_today->setTaskPurpose(id, purpose))
                ++adopted;
            else
                ++skipped;
        }
        m_applying = false;
        m_items.clear();
        m_questions.clear();
        m_clarifyQuestions.clear();
        m_clarifyQa.clear();
        clearDraft();
        m_state = QStringLiteral("idle");
        ++m_serial;
        m_error.clear();
        if (adopted > 0)
            m_notice = QStringLiteral("已把 %1 条任务显示为 AI 总结的「目的」；原句保留，可随时撤销。").arg(adopted)
                    + (skipped > 0 ? QStringLiteral("（另有 %1 条任务已变或已完成，没有改。）").arg(skipped) : QString());
        else if (skipped > 0)
            m_notice = QStringLiteral("有 %1 条任务已经变了（完成 / 删除 / 改过），没有可应用的目的，请重新总结。").arg(skipped);
        else
            m_notice = QStringLiteral("已保留原写法，任务没有改。");
        emit changed();
        return true;
    }
    return false;
}

void TaskSummaryViewModel::cancel()
{
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    if (m_state == QStringLiteral("idle"))
        return;
    m_state = QStringLiteral("idle");
    m_items.clear();
    m_questions.clear();
    m_clarifyQuestions.clear();
    m_clarifyQa.clear();
    clearDraft();
    ++m_serial;
    m_error.clear();
    m_notice = QStringLiteral("已取消这次任务总结。");
    emit changed();
}

bool TaskSummaryViewModel::revertPurpose(int taskId)
{
    if (!m_today)
        return false;
    if (m_today->settling() || m_today->overdue()) {
        fail(QStringLiteral("当前周期正在结算或已逾期，暂时不能撤销总结。"));
        return false;
    }
    if (!m_today->clearTaskPurpose(taskId)) {
        fail(m_today->error());
        return false;
    }
    m_error.clear();
    m_notice = QStringLiteral("已撤销总结，任务恢复原句。");
    emit changed();
    return true;
}

// ───────────────────────── 草稿（meta 键 task_summary_draft_v021）─────────────────────────

void TaskSummaryViewModel::saveDraft()
{
    QSqlDatabase db = QSqlDatabase::database(m_connName, false);
    if (!db.isOpen() || m_items.isEmpty())
        return;
    QJsonObject o;
    o.insert(QStringLiteral("stage"), m_state == QStringLiteral("clarify") ? QStringLiteral("clarify") : QStringLiteral("confirming"));
    o.insert(QStringLiteral("items"), QJsonArray::fromVariantList(m_items));
    o.insert(QStringLiteral("clarify"), QJsonArray::fromVariantList(m_clarifyQuestions));
    QSqlQuery q(db);
    q.prepare(QStringLiteral("INSERT OR REPLACE INTO meta(key, value) VALUES(?, ?)"));
    q.addBindValue(kDraftKey);
    q.addBindValue(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
    q.exec();
    m_draftOpen = true;
}

void TaskSummaryViewModel::clearDraft()
{
    QSqlDatabase db = QSqlDatabase::database(m_connName, false);
    if (db.isOpen()) {
        QSqlQuery q(db);
        q.prepare(QStringLiteral("DELETE FROM meta WHERE key = ?"));
        q.addBindValue(kDraftKey);
        q.exec();
    }
    m_draftOpen = false;
}

void TaskSummaryViewModel::loadDraft()
{
    QSqlDatabase db = QSqlDatabase::database(m_connName, false);
    if (!db.isOpen())
        return;
    QSqlQuery q(db);
    q.prepare(QStringLiteral("SELECT value FROM meta WHERE key = ?"));
    q.addBindValue(kDraftKey);
    if (!q.exec() || !q.next())
        return;
    const QJsonObject o = QJsonDocument::fromJson(q.value(0).toString().toUtf8()).object();
    const QJsonArray itemsA = o.value(QStringLiteral("items")).toArray();
    if (itemsA.isEmpty()) {
        clearDraft();
        return;
    }
    // 草稿里的任务必须还在当前周期、未完成、手写、原句没变、purpose 还空着；否则作废。
    QHash<qint64, QString> current;
    for (const QVariant &v : (m_today ? m_today->tasks() : QVariantList())) {
        const QVariantMap m = v.toMap();
        if (!m.value(QStringLiteral("done")).toBool()
            && m.value(QStringLiteral("source")).toString() == QStringLiteral("manual")
            && m.value(QStringLiteral("purpose")).toString().isEmpty())
            current.insert(m.value(QStringLiteral("id")).toLongLong(), m.value(QStringLiteral("title")).toString());
    }
    QVariantList items;
    for (const QJsonValue &v : itemsA) {
        const QJsonObject io = v.toObject();
        const qint64 id = io.value(QStringLiteral("id")).toInteger();
        const QString original = io.value(QStringLiteral("original")).toString();
        const QString purpose = io.value(QStringLiteral("purpose")).toString();
        if (!current.contains(id) || current.value(id) != original || purpose.isEmpty()) {
            clearDraft();
            return;
        }
        QVariantMap it;
        it.insert(QStringLiteral("id"), static_cast<int>(id));
        it.insert(QStringLiteral("original"), original);
        it.insert(QStringLiteral("purpose"), purpose);
        items.append(it);
    }
    m_items = items;
    m_clarifyQuestions.clear();
    m_questions.clear();
    for (const QJsonValue &v : o.value(QStringLiteral("clarify")).toArray())
        m_clarifyQuestions.append(v.toObject().toVariantMap());
    if (o.value(QStringLiteral("stage")).toString() == QStringLiteral("clarify") && !m_clarifyQuestions.isEmpty()) {
        m_state = QStringLiteral("clarify");
        m_questions = m_clarifyQuestions;
    } else {
        m_state = QStringLiteral("confirming");
        m_questions = buildConfirmQuestions();
    }
    m_draftOpen = true;
    ++m_serial;
}

// ───────────────────────── 向用户提问：确认卡（每题一条任务）─────────────────────────

QVariantList TaskSummaryViewModel::buildConfirmQuestions() const
{
    QVariantList qs;
    for (const QVariant &iv : m_items) {
        const QVariantMap it = iv.toMap();
        const int id = it.value(QStringLiteral("id")).toInt();
        const QString original = it.value(QStringLiteral("original")).toString();
        const QString purpose = it.value(QStringLiteral("purpose")).toString();
        if (purpose.isEmpty())
            continue;
        QVariantMap q;
        q.insert(QStringLiteral("id"), QStringLiteral("confirm_%1").arg(id));
        q.insert(QStringLiteral("header"), original.size() > 24 ? original.left(24) + QStringLiteral("…") : original);
        q.insert(QStringLiteral("question"), QStringLiteral("AI 把「%1」总结成目的：「%2」。用这个目的吗？").arg(original, purpose));
        QVariantList opts;
        QVariantMap a;
        a.insert(QStringLiteral("label"), QStringLiteral("使用 AI 总结（推荐）"));
        a.insert(QStringLiteral("description"), QStringLiteral("任务显示为这句目的；原句保留，可随时撤销"));
        a.insert(QStringLiteral("recommended"), true);
        opts.append(a);
        QVariantMap b;
        b.insert(QStringLiteral("label"), QStringLiteral("保留原写法"));
        b.insert(QStringLiteral("description"), QStringLiteral("不改这条任务"));
        b.insert(QStringLiteral("recommended"), false);
        opts.append(b);
        q.insert(QStringLiteral("options"), opts);
        q.insert(QStringLiteral("multiSelect"), false);
        qs.append(q);
    }
    return qs;
}

void TaskSummaryViewModel::buildClarifyQuestions()
{
    m_questions.clear();
    for (const QVariant &v : m_clarifyQuestions)
        m_questions.append(v);
}

// ───────────────────────── 网络请求 ─────────────────────────

bool TaskSummaryViewModel::postRequest(const QString &kind, const QString &userPrompt, const QString &systemPrompt)
{
    if (!m_settings) {
        fail(QStringLiteral("设置不可用，无法调用 AI。"));
        return false;
    }
    const ProviderConfig provider = m_settings->activeProviderConfig();
    if (provider.id.isEmpty() || provider.apiKey.isEmpty()) {
        fail(QStringLiteral("还没有可用的模型：请先到「设置 → 模型」添加并启用一个提供商（含 API Key），再用任务总结。"));
        return false;
    }
    QString baseUrl = provider.baseUrl.trimmed();
    while (baseUrl.endsWith(QLatin1Char('/')))
        baseUrl.chop(1);
    if (baseUrl.endsWith(QStringLiteral("/chat/completions")))
        baseUrl.chop(QStringLiteral("/chat/completions").size());
    const QUrl url(baseUrl + QStringLiteral("/chat/completions"));
    if (!url.isValid() || url.host().isEmpty()) {
        fail(QStringLiteral("模型地址无效：请到「设置 → 模型」检查 API 地址（应以 http:// 或 https:// 开头）。"));
        return false;
    }
    m_requestKind = kind;
    QJsonArray messages;
    QJsonObject sys;
    sys.insert(QStringLiteral("role"), QStringLiteral("system"));
    sys.insert(QStringLiteral("content"), systemPrompt);
    QJsonObject usr;
    usr.insert(QStringLiteral("role"), QStringLiteral("user"));
    usr.insert(QStringLiteral("content"), userPrompt);
    messages.append(sys);
    messages.append(usr);
    QJsonObject body;
    body.insert(QStringLiteral("model"), provider.model);
    body.insert(QStringLiteral("messages"), messages);
    body.insert(QStringLiteral("temperature"), 0.4);
    // 推理模型的 reasoning_tokens 计入 max_tokens，给 4000 余量；截断时按失败处理、不改任务。
    body.insert(QStringLiteral("max_tokens"), 4000);
    body.insert(QStringLiteral("stream"), false);
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Authorization", "Bearer " + provider.apiKey.toUtf8());
    request.setRawHeader("Accept", "application/json");
    request.setHeader(QNetworkRequest::UserAgentHeader, PoseVersion::userAgent());
    request.setTransferTimeout(90000);
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    m_error.clear();
    m_reply = m_net->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(m_reply, &QNetworkReply::finished, this, &TaskSummaryViewModel::onReplyFinished);
    return true;
}

void TaskSummaryViewModel::onReplyFinished()
{
    QNetworkReply *reply = m_reply;
    m_reply = nullptr;
    if (!reply)
        return;
    const QString kind = m_requestKind;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    const QString netError = reply->errorString();
    const bool netFailed = reply->error() != QNetworkReply::NoError;
    reply->deleteLater();

    QString failure;
    QString content;
    if (status >= 200 && status < 300) {
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        if (doc.isObject()) {
            const QJsonArray choices = doc.object().value(QStringLiteral("choices")).toArray();
            QString finishReason;
            if (!choices.isEmpty()) {
                const QJsonObject choice = choices.at(0).toObject();
                finishReason = choice.value(QStringLiteral("finish_reason")).toString();
                content = choice.value(QStringLiteral("message")).toObject()
                        .value(QStringLiteral("content")).toString().trimmed();
            }
            if (finishReason == QStringLiteral("length"))
                failure = QStringLiteral("模型返回被 max_tokens 截断（推理或内容过长），请重试");
            else if (content.isEmpty())
                failure = QStringLiteral("模型没有返回内容");
        } else {
            failure = QStringLiteral("模型返回格式异常");
        }
    } else {
        failure = friendlyHttpError(status, body);
        if (failure.isEmpty()) {
            failure = netFailed ? (netError.isEmpty() ? QStringLiteral("网络不可达") : QStringLiteral("连接失败：") + netError.left(160))
                                : QStringLiteral("模型返回了空响应");
        }
    }
    if (!failure.isEmpty()) {
        if (kind == QStringLiteral("call2") && m_state == QStringLiteral("requesting")) {
            m_state = QStringLiteral("clarify");
            updateEligible();
            if (m_state == QStringLiteral("clarify") && !m_items.isEmpty())
                saveDraft();
        } else if (kind == QStringLiteral("call1")) {
            m_state = QStringLiteral("idle");
        }
        fail(QStringLiteral("AI 任务总结失败：") + failure);
        return;
    }
    if (kind == QStringLiteral("call1"))
        finishCall1(content);
    else
        finishCall2(content);
}

void TaskSummaryViewModel::finishCall1(const QString &content)
{
    const QJsonDocument doc = QJsonDocument::fromJson(extractJsonObject(content).toUtf8());
    if (!doc.isObject()) {
        m_state = QStringLiteral("idle");
        fail(QStringLiteral("AI 任务总结失败：模型返回格式异常（不是完整的 JSON），请重试。"));
        return;
    }
    const QJsonArray arr = doc.object().value(QStringLiteral("items")).toArray();
    QHash<int, QJsonObject> byId;
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        byId.insert(o.value(QStringLiteral("id")).toInt(), o);
    }
    QVariantList newItems;
    QVariantList clarify;
    for (const QVariant &iv : m_items) {
        const QVariantMap in = iv.toMap();
        const int id = in.value(QStringLiteral("id")).toInt();
        if (!byId.contains(id))
            continue;
        const QJsonObject o = byId.value(id);
        QString purpose = o.value(QStringLiteral("purpose")).toString().simplified();
        if (purpose.isEmpty())
            continue;
        if (purpose.size() > 60)
            purpose = purpose.left(60);
        const bool clear = o.value(QStringLiteral("clear")).toBool(true);
        QJsonArray qarr = clear ? QJsonArray() : o.value(QStringLiteral("questions")).toArray();
        QVariantList qs;
        for (int i = 0; i < qarr.size() && qs.size() < 3; ++i) {
            const QJsonObject qo = qarr.at(i).toObject();
            QVariantMap q = parseQuestion(qo, i);
            if (q.value(QStringLiteral("question")).toString().isEmpty()
                || q.value(QStringLiteral("options")).toList().isEmpty())
                continue;
            const QString qid = QStringLiteral("t%1_q%2").arg(id).arg(i + 1);
            q.insert(QStringLiteral("qid"), qid);
            q.insert(QStringLiteral("taskId"), id);
            if (q.value(QStringLiteral("header")).toString().isEmpty()) {
                QString orig = in.value(QStringLiteral("original")).toString();
                if (orig.size() > 24)
                    orig = orig.left(24) + QStringLiteral("…");
                q.insert(QStringLiteral("header"), orig);
            }
            qs.append(q);
        }
        QVariantMap item;
        item.insert(QStringLiteral("id"), id);
        item.insert(QStringLiteral("original"), in.value(QStringLiteral("original")).toString());
        item.insert(QStringLiteral("purpose"), purpose);
        item.insert(QStringLiteral("clear"), qs.isEmpty() ? true : clear);
        newItems.append(item);
        for (const QVariant &qv : qs)
            clarify.append(qv);
    }
    if (newItems.isEmpty()) {
        m_state = QStringLiteral("idle");
        fail(QStringLiteral("AI 任务总结失败：模型没有返回可用的目的，请重试。"));
        return;
    }
    m_items = newItems;
    m_clarifyQuestions = clarify;
    m_error.clear();
    m_notice.clear();
    if (!m_clarifyQuestions.isEmpty()) {
        m_state = QStringLiteral("clarify");
        buildClarifyQuestions();
    } else {
        m_state = QStringLiteral("confirming");
        m_questions = buildConfirmQuestions();
    }
    ++m_serial;
    updateEligible();
    if ((m_state == QStringLiteral("clarify") || m_state == QStringLiteral("confirming")) && !m_items.isEmpty())
        saveDraft();
    emit changed();
}

void TaskSummaryViewModel::finishCall2(const QString &content)
{
    const QJsonDocument doc = QJsonDocument::fromJson(extractJsonObject(content).toUtf8());
    if (!doc.isObject()) {
        m_state = QStringLiteral("clarify");
        fail(QStringLiteral("AI 任务总结失败：模型返回格式异常（不是完整的 JSON），可以再提交一次回答重试。"));
        return;
    }
    QHash<int, QString> byId;
    for (const QJsonValue &v : doc.object().value(QStringLiteral("items")).toArray()) {
        const QJsonObject o = v.toObject();
        const int id = o.value(QStringLiteral("id")).toInt();
        QString purpose = o.value(QStringLiteral("purpose")).toString().simplified();
        if (!purpose.isEmpty()) {
            if (purpose.size() > 60)
                purpose = purpose.left(60);
            byId.insert(id, purpose);
        }
    }
    int updated = 0;
    for (QVariant &iv : m_items) {
        QVariantMap it = iv.toMap();
        const int id = it.value(QStringLiteral("id")).toInt();
        if (byId.contains(id)) {
            it.insert(QStringLiteral("purpose"), byId.value(id));
            ++updated;
        }
        iv = it;
    }
    if (updated == 0) {
        m_state = QStringLiteral("clarify");
        fail(QStringLiteral("AI 任务总结失败：没有返回最终目的，可以再提交一次回答重试。"));
        return;
    }
    m_clarifyQuestions.clear();
    m_clarifyQa.clear();
    m_error.clear();
    m_notice.clear();
    m_state = QStringLiteral("confirming");
    m_questions = buildConfirmQuestions();
    ++m_serial;
    updateEligible();
    if (m_state == QStringLiteral("confirming") && !m_items.isEmpty())
        saveDraft();
    emit changed();
}
