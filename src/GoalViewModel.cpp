#include "GoalViewModel.h"
#include "AppVersion.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QUrl>
#include <QXmlStreamReader>
#include <QSet>

#include <algorithm>

#include <QtCore/private/qzipreader_p.h>

#include "SettingsViewModel.h"
#include "TodayViewModel.h"
#include "CalendarViewModel.h"
#include "MemoryViewModel.h"

namespace {

constexpr int kMaxTitleChars = 80;
constexpr int kMaxContentChars = 20000;
constexpr int kMaxReviewChars = 6000;
constexpr int kMaxSuggestedTasks = 12;  // v0.21（B2）：探针放开到 1–12 条；建议卡最多保留 12 条
constexpr qint64 kMaxImportFileBytes = 2 * 1024 * 1024;   // 纯文本文件上限 2 MB
constexpr qint64 kMaxDocxXmlBytes = 8 * 1024 * 1024;      // docx 里 document.xml 的解压上限

QString utcNowIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}

bool isTextSuffix(const QString &suffix)
{
    return suffix == QStringLiteral("txt") || suffix == QStringLiteral("md")
            || suffix == QStringLiteral("markdown") || suffix == QStringLiteral("text");
}

// v0.14：按文件头魔数识别常见二进制格式——防止把改了扩展名（如 PDF→.txt）的二进制当文本导入。
QString binaryFileKind(const QByteArray &head)
{
    if (head.startsWith("%PDF-"))
        return QStringLiteral("PDF 文档");
    if (head.startsWith("\x89PNG\r\n\x1a\n"))
        return QStringLiteral("PNG 图片");
    if (head.startsWith("\xFF\xD8\xFF"))
        return QStringLiteral("JPEG 图片");
    if (head.startsWith("GIF87a") || head.startsWith("GIF89a"))
        return QStringLiteral("GIF 图片");
    if (head.size() >= 12 && head.startsWith("RIFF") && head.mid(8, 4) == "WEBP")
        return QStringLiteral("WebP 图片");
    if (head.startsWith("PK\x03\x04"))
        return QStringLiteral("ZIP 压缩包");
    if (head.startsWith("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1"))
        return QStringLiteral("旧版 Office 二进制文档（.doc/.xls/.ppt）");
    if (head.startsWith("\x1F\x8B"))
        return QStringLiteral("gzip 压缩文件");
    if (head.startsWith("Rar!"))
        return QStringLiteral("RAR 压缩包");
    if (head.startsWith("7z\xBC\xAF\x27\x1C"))
        return QStringLiteral("7z 压缩包");
    if (head.startsWith("\x7F" "ELF"))
        return QStringLiteral("ELF 可执行文件");
    if (head.size() >= 10 && head.startsWith("BM") && head.mid(6, 4) == QByteArray(4, '\0'))
        return QStringLiteral("BMP 图片");
    return QString();
}

bool decodeTextBytes(const QByteArray &bytes, QString *out, QString *error)
{
    QString text;
    if (bytes.startsWith("\xFF\xFE")) { // UTF-16 LE BOM
        QStringDecoder decoder(QStringConverter::Utf16LE);
        text = decoder.decode(bytes.mid(2));
        if (decoder.hasError()) {
            *error = QStringLiteral("这个文件是 UTF-16 编码，但内容读不出来。");
            return false;
        }
    } else if (bytes.startsWith("\xFE\xFF")) { // UTF-16 BE BOM
        QStringDecoder decoder(QStringConverter::Utf16BE);
        text = decoder.decode(bytes.mid(2));
        if (decoder.hasError()) {
            *error = QStringLiteral("这个文件是 UTF-16 编码，但内容读不出来。");
            return false;
        }
    } else {
        // 非 UTF-16 的文本里出现 NUL，基本就是二进制文件（PDF/图片/压缩包）。
        if (bytes.contains('\0')) {
            *error = QStringLiteral("这个文件看起来不是纯文本文档。");
            return false;
        }
        QStringDecoder utf8(QStringConverter::Utf8);
        text = utf8.decode(bytes);
        if (utf8.hasError()) {
            // Windows 记事本保存的 ANSI 文本可能是本地代码页（GBK）。
            QStringDecoder local(QStringConverter::System);
            text = local.decode(bytes);
            if (local.hasError()) {
                *error = QStringLiteral("这个文件不是可读的文本编码，请另存为 UTF-8 后再导入。");
                return false;
            }
        }
    }
    if (text.startsWith(QChar(0xFEFF)))
        text.remove(0, 1);
    int controlChars = 0;
    for (const QChar ch : text) {
        const ushort u = ch.unicode();
        if (u < 0x20 && ch != QLatin1Char('\n') && ch != QLatin1Char('\r') && ch != QLatin1Char('\t'))
            ++controlChars;
    }
    if (controlChars > 10) {
        *error = QStringLiteral("这个文件看起来不是纯文本文档。");
        return false;
    }
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    *out = text;
    return true;
}

// .docx 本质是 ZIP：只取 word/document.xml 里的 w:t 文字（w:p 换段、run 内 w:tab -> \t、w:br/w:cr -> 换行）。
// 不保留字体/表格样式/图片 —— 目标是导入文字，不是还原 Word 排版。
// 两个易错点：
//  1) w:pPr/w:tabs 里的 w:tab 是“制表位定义”，不是正文里的 Tab，不能当成 \t 输出；
//     只有 run（w:r）内部的 w:tab/w:br/w:cr 才是真实字符。
//  2) mc:AlternateContent 的 mc:Choice 与 mc:Fallback 常含同一段文字（如文本框），
//     只读 Choice、跳过 Fallback，避免导入后文字重复。
QString extractDocxText(const QString &path, QString *error)
{
    QZipReader zip(path);
    if (!zip.isReadable() || zip.status() != QZipReader::NoError) {
        *error = QStringLiteral("这个 .docx 文件打不开或已损坏。");
        return QString();
    }
    qint64 xmlSize = -1;
    const QList<QZipReader::FileInfo> entries = zip.fileInfoList();
    for (const QZipReader::FileInfo &entry : entries) {
        if (entry.filePath == QStringLiteral("word/document.xml")) {
            xmlSize = entry.size;
            break;
        }
    }
    if (xmlSize < 0) {
        *error = QStringLiteral("这个 .docx 里没有找到正文（可能不是 Word 文档，或文件已损坏）。");
        return QString();
    }
    if (xmlSize > kMaxDocxXmlBytes) {
        *error = QStringLiteral("这份 Word 文档太大，正文超过 20000 字的上限，请精简后再导入。");
        return QString();
    }
    const QByteArray xml = zip.fileData(QStringLiteral("word/document.xml"));
    if (xml.isEmpty()) {
        *error = QStringLiteral("这个 .docx 里没有找到正文。");
        return QString();
    }
    QXmlStreamReader reader(xml);
    QString out;
    bool inText = false;
    int runDepth = 0;        // w:r 嵌套深度：只有 run 内的 tab/br/cr 才是真实字符
    int fallbackDepth = 0;   // mc:Fallback 子树深度：>0 时整段跳过，避免与 Choice 重复
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isStartElement()) {
            const auto name = reader.name();
            if (name == QStringLiteral("Fallback")) {
                ++fallbackDepth;
            } else if (fallbackDepth > 0) {
                // Fallback 内部一律忽略（含其中的 run/t/tab）。
            } else if (name == QStringLiteral("r")) {
                ++runDepth;
            } else if (name == QStringLiteral("t")) {
                inText = true;
            } else if (name == QStringLiteral("tab") && runDepth > 0) {
                out.append(QLatin1Char('\t'));
            } else if ((name == QStringLiteral("br") || name == QStringLiteral("cr")) && runDepth > 0) {
                out.append(QLatin1Char('\n'));
            }
        } else if (reader.isEndElement()) {
            const auto name = reader.name();
            if (name == QStringLiteral("Fallback")) {
                if (fallbackDepth > 0)
                    --fallbackDepth;
            } else if (name == QStringLiteral("r")) {
                if (runDepth > 0)
                    --runDepth;
            } else if (name == QStringLiteral("t")) {
                inText = false;
            } else if (name == QStringLiteral("p") && fallbackDepth == 0) {
                if (!out.isEmpty() && !out.endsWith(QLatin1Char('\n')))
                    out.append(QLatin1Char('\n'));
            }
        } else if (reader.isCharacters() && inText && fallbackDepth == 0) {
            out += reader.text().toString();
        }
    }
    if (reader.hasError()) {
        *error = QStringLiteral("读取 .docx 正文失败：%1").arg(reader.errorString());
        return QString();
    }
    if (out.trimmed().isEmpty()) {
        *error = QStringLiteral("这个 .docx 里没有可用的文字（可能只有图片）。");
        return QString();
    }
    return out;
}

QString normalizedSourceName(const QString &sourceName)
{
    const QString trimmed = sourceName.trimmed();
    // 注意：不要返回默认构造的 QString()（isNull），绑定进 NOT NULL 列会变成 SQL NULL。
    if (trimmed.isEmpty())
        return QStringLiteral("");
    QString name = QFileInfo(trimmed).fileName();
    if (name.isEmpty())
        name = trimmed;
    if (name.size() > 200)
        name = name.left(200);
    return name;
}

// v0.14：AI 返回的标题清洗：折叠换行/多空白为单空格，去掉首尾的引号/反引号/加粗星号，截断 80（不劈开代理对）。
QString cleanAiTitle(const QString &raw)
{
    QString t = raw.simplified().trimmed();
    auto stripEdge = [&t]() {
        while (t.size() > 1) {
            const QChar c = t.at(0);
            const QChar e = t.at(t.size() - 1);
            const bool pairQuote = (c == QLatin1Char('"') && e == QLatin1Char('"'))
                    || (c == QChar(0x201C) && e == QChar(0x201D))
                    || (c == QLatin1Char('\'') && e == QLatin1Char('\''))
                    || (c == QLatin1Char('`') && e == QLatin1Char('`'));
            if (pairQuote || (c == QLatin1Char('`') || c == QLatin1Char('*'))) {
                if (pairQuote) {
                    t = t.mid(1, t.size() - 2).trimmed();
                } else if (c == QLatin1Char('`')) {
                    t = t.mid(1).trimmed();
                } else if (c == QLatin1Char('*')) {
                    t = t.mid(1).trimmed();
                }
                continue;
            }
            if (e == QLatin1Char('`') || e == QLatin1Char('*')) {
                t = t.left(t.size() - 1).trimmed();
                continue;
            }
            break;
        }
    };
    stripEdge();
    if (t.size() > kMaxTitleChars) {
        int cut = kMaxTitleChars;
        if (t.at(cut - 1).isHighSurrogate())
            --cut;
        t = t.left(cut).trimmed();
    }
    return t;
}

// v0.25：本地轻量粗筛 token 集（CJK 二字组 + ASCII 单词），只在发送 AI 过目请求前筛出最像的 ≤2 篇已归档目标。
QSet<QString> similarityTokens(const QString &raw)
{
    const QString s = raw.toLower().left(6000);
    QSet<QString> tokens;
    QString cjkRun, asciiRun;
    auto flushCjk = [&]() {
        if (cjkRun.size() == 1)
            tokens.insert(cjkRun);
        for (int i = 0; i + 1 < cjkRun.size(); ++i)
            tokens.insert(cjkRun.mid(i, 2));
        cjkRun.clear();
    };
    auto flushAscii = [&]() {
        if (asciiRun.size() >= 2)
            tokens.insert(asciiRun);
        asciiRun.clear();
    };
    for (const QChar &ch : s) {
        const ushort u = ch.unicode();
        const bool isCjk = (u >= 0x4E00 && u <= 0x9FFF);
        const bool isAscii = ch.isLetterOrNumber() && u < 128;
        if (isCjk) {
            flushAscii();
            cjkRun.append(ch);
        } else if (isAscii) {
            flushCjk();
            asciiRun.append(ch);
        } else {
            flushCjk();
            flushAscii();
        }
    }
    flushCjk();
    flushAscii();
    return tokens;
}

double similarityOverlapScore(const QSet<QString> &a, const QSet<QString> &b, int &sharedOut)
{
    sharedOut = 0;
    if (a.isEmpty() || b.isEmpty())
        return 0.0;
    for (const QString &t : a) {
        if (b.contains(t))
            ++sharedOut;
    }
    return double(sharedOut) / double(qMin(a.size(), b.size()));
}

} // namespace

GoalViewModel::GoalViewModel(SettingsViewModel *settings, TodayViewModel *today,
                             const QString &dbPath, CalendarViewModel *calendar,
                             MemoryViewModel *memory, QObject *parent)
    : QObject(parent)
    , m_store(dbPath)
    , m_settings(settings)
    , m_today(today)
    , m_calendar(calendar)
    , m_memory(memory)
    , m_net(new QNetworkAccessManager(this))
{
    QString error;
    if (!m_store.open(&error))
        m_storageError = error;
    // v0.21（A3）：日历的标记（增/改/删）→ 立刻同步 memories 的「日期」条目。
    if (m_calendar)
        connect(m_calendar, &CalendarViewModel::changed, this, [this]() { syncDateMemories(); });
    refresh();
}

QDate GoalViewModel::todayDate() const
{
    // 测试/截图可用 TodayViewModel 注入的“今天”；没有就系统本地日期。
    return m_today ? m_today->today() : QDate::currentDate();
}

GoalViewModel::~GoalViewModel()
{
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    if (m_quickReply) {
        m_quickReply->disconnect(this);
        m_quickReply->abort();
        m_quickReply->deleteLater();
        m_quickReply = nullptr;
    }
}

void GoalViewModel::clearQuickSuggestions()
{
    m_quickTasks.clear();
    m_quickGoalId = 0;
    m_quickGoalTitle.clear();
    m_quickSignature.clear();
    ++m_quickSerial;
}

bool GoalViewModel::requestQuickSuggestions(int goalId)
{
    m_quickError.clear();
    m_quickNotice.clear();
    auto failEarly = [this](const QString &msg) {
        m_quickError = msg;
        clearQuickSuggestions();
        emit changed();
        return false;
    };

    if (m_quickSuggesting || m_reviewing || m_reply != nullptr || m_quickReply != nullptr)
        return failEarly(QStringLiteral("上一份 AI 请求还在进行，请稍候再试。"));
    if (!m_today)
        return failEarly(QStringLiteral("任务模块暂时不可用，请稍后再试。"));
    if (m_today->settling())
        return failEarly(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候再要建议。"));
    if (m_today->overdue())
        return failEarly(QStringLiteral("本周期已逾期，先去「复盘」结束这一轮再要新建议。"));

    const GoalDocument *found = nullptr;
    if (goalId > 0) {
        found = findRow(goalId);
        if (!found || !found->archivedAt.isEmpty())
            return failEarly(QStringLiteral("这份目标不存在或已经归档，请换一个进行中的目标。"));
    } else {
        for (const GoalDocument &row : m_rows) {
            if (row.archivedAt.isEmpty()) {
                found = &row;
                break;
            }
        }
        if (!found)
            return failEarly(QStringLiteral("还没有可选的目标文档：先去「目标」写一份目标，或直接手写任务。"));
    }
    const GoalDocument doc = *found;
    if (dispatchStoppedFor(doc))
        return failEarly(QStringLiteral("这份目标的考试日已过（%1），按规则不再分派新任务；如需继续备考，可修改考试日期或新建目标。")
                             .arg(doc.timeDate));

    const ProviderConfig provider = m_settings->activeProviderConfig();
    if (provider.id.isEmpty() || provider.apiKey.isEmpty())
        return failEarly(QStringLiteral("还没有可用的模型：请先到「设置 → 模型」配置 API Key，再让 AI 给建议。"));
    QString baseUrl = provider.baseUrl.trimmed();
    while (baseUrl.endsWith(QLatin1Char('/')))
        baseUrl.chop(1);
    if (baseUrl.endsWith(QStringLiteral("/chat/completions")))
        baseUrl.chop(QStringLiteral("/chat/completions").size());
    const QUrl url(baseUrl + QStringLiteral("/chat/completions"));
    if (!url.isValid() || url.host().isEmpty())
        return failEarly(QStringLiteral("模型地址无效：请到「设置 → 模型」检查 API 地址（应以 http:// 或 https:// 开头）。"));

    const QString systemPrompt = QStringLiteral(
        "你是一个克制的个人目标阅读助手。你是指导者（coach）不是教课老师：不提问、不考查用户的知识点，"
        "不生成自测题；只依据用户给的目标与记忆写任务建议，不编造用户没写的信息，不奉承、不用口号、不用 Markdown。\n"
        "只输出一个 JSON 对象（不要解释、不要代码围栏）：{\"tasks\":[\"...\",\"...\"]}。tasks 要求："
        "3–6 条、只面向当前这个三日周期（接下来三天）的具体任务，短小、可当天完成、动词开头，每条不超过 40 字；"
        "只写目的和对象，不要加编号、不要重复，也不要重复「当前清单已有的未完成任务」里列出的事。");

    QString avoidBlock = QStringLiteral("（当前清单还没有未完成任务）");
    QStringList existingLines;
    for (const QVariant &v : m_today->tasks()) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("done")).toBool())
            continue;
        QString t = m.value(QStringLiteral("title")).toString();
        t.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        t.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        t.replace(QLatin1Char('\n'), QStringLiteral(" / "));
        if (!t.trimmed().isEmpty() && existingLines.size() < 20)
            existingLines << QStringLiteral("- ") + t.simplified();
    }
    if (!existingLines.isEmpty())
        avoidBlock = existingLines.join(QLatin1Char('\n'));
    const QString userPrompt = buildReviewPrompt(doc)
            + QStringLiteral("\n\n当前三日周期已经在清单里、还没做完的任务（不要重复建议这些）：\n")
            + avoidBlock
            + QStringLiteral("\n\n请只为当前三日周期给出 3–6 条新任务建议，严格只输出一个含 tasks 数组的 JSON 对象。");

    QJsonObject sys;
    sys.insert(QStringLiteral("role"), QStringLiteral("system"));
    sys.insert(QStringLiteral("content"), systemPrompt);
    QJsonObject usr;
    usr.insert(QStringLiteral("role"), QStringLiteral("user"));
    usr.insert(QStringLiteral("content"), userPrompt);
    QJsonArray messages;
    messages.append(sys);
    messages.append(usr);
    QJsonObject body;
    body.insert(QStringLiteral("model"), provider.model);
    body.insert(QStringLiteral("messages"), messages);
    body.insert(QStringLiteral("temperature"), 0.4);
    body.insert(QStringLiteral("max_tokens"), 3000);
    body.insert(QStringLiteral("stream"), false);

    clearQuickSuggestions();
    m_quickGoalId = doc.id;
    m_quickGoalTitle = doc.title;
    m_quickSignature = goalReviewSignature(doc.kind, doc.title, doc.content);
    m_quickSuggesting = true;
    emit changed();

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
    m_quickReply = m_net->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(m_quickReply, &QNetworkReply::finished, this, &GoalViewModel::onQuickReplyFinished);
    return true;
}

void GoalViewModel::onQuickReplyFinished()
{
    QNetworkReply *reply = m_quickReply;
    m_quickReply = nullptr;
    if (!reply)
        return;
    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    const QString netError = reply->errorString();
    const bool netFailed = reply->error() != QNetworkReply::NoError;
    reply->deleteLater();
    m_quickSuggesting = false;

    auto failReply = [this](const QString &msg) {
        clearQuickSuggestions();
        m_quickNotice.clear();
        m_quickError = QStringLiteral("AI 给建议失败：") + msg;
        emit changed();
    };

    QString failure;
    QString content;
    QString finishReason;
    if (status >= 200 && status < 300) {
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        if (!doc.isObject()) {
            failure = QStringLiteral("模型返回格式异常");
        } else {
            const QJsonArray choices = doc.object().value(QStringLiteral("choices")).toArray();
            if (!choices.isEmpty()) {
                const QJsonObject choice = choices.at(0).toObject();
                finishReason = choice.value(QStringLiteral("finish_reason")).toString();
                content = choice.value(QStringLiteral("message")).toObject()
                              .value(QStringLiteral("content")).toString().trimmed();
            }
            if (finishReason == QStringLiteral("length"))
                failure = QStringLiteral("模型返回被 max_tokens 截断（推理或内容过长），未写入任务，请重试");
            else if (content.isEmpty())
                failure = QStringLiteral("模型没有返回内容");
        }
    } else {
        failure = friendlyHttpError(status, body);
        if (failure.isEmpty())
            failure = netFailed ? (netError.isEmpty() ? QStringLiteral("网络不可达")
                                                       : QStringLiteral("连接失败：") + netError.left(160))
                                : QStringLiteral("模型返回了空响应");
    }
    if (!failure.isEmpty()) {
        failReply(failure);
        return;
    }

    QJsonObject obj;
    const QJsonDocument direct = QJsonDocument::fromJson(content.toUtf8());
    if (direct.isObject()) {
        obj = direct.object();
    } else {
        const int firstBrace = content.indexOf(QLatin1Char('{'));
        const int lastBrace = content.lastIndexOf(QLatin1Char('}'));
        if (firstBrace >= 0 && lastBrace > firstBrace) {
            const QJsonDocument inner = QJsonDocument::fromJson(
                content.mid(firstBrace, lastBrace - firstBrace + 1).toUtf8());
            if (inner.isObject())
                obj = inner.object();
        }
    }
    QStringList cleaned;
    const QJsonArray arr = obj.value(QStringLiteral("tasks")).toArray();
    for (const QJsonValue &v : arr) {
        if (!v.isString())
            continue;
        const QString t = v.toString().simplified();
        if (t.isEmpty() || t.size() > 120 || cleaned.contains(t))
            continue;
        cleaned << t;
        if (cleaned.size() >= kMaxSuggestedTasks)
            break;
    }
    if (obj.isEmpty() || cleaned.isEmpty()) {
        failReply(QStringLiteral("模型这次没给出可用的任务建议（返回格式不对或 tasks 为空），请再试一次"));
        return;
    }

    const GoalDocument *cur = findRow(m_quickGoalId);
    if (!cur || !cur->archivedAt.isEmpty()) {
        failReply(QStringLiteral("这份目标已被删除或归档，这批建议作废，没有写入任务"));
        return;
    }
    if (goalReviewSignature(cur->kind, cur->title, cur->content) != m_quickSignature) {
        failReply(QStringLiteral("这份目标刚改过内容，这批建议已作废，请重新点「AI 给建议」"));
        return;
    }
    if (m_today && (m_today->settling() || m_today->overdue())) {
        failReply(QStringLiteral("当前周期正在结算或已逾期，这批建议作废，没有写入任务"));
        return;
    }
    if (dispatchStoppedFor(*cur)) {
        failReply(QStringLiteral("考试日已过，系统不再为该阶段分派新任务"));
        return;
    }

    QVariantList list;
    for (const QString &t : cleaned)
        list.append(t);
    m_quickTasks = list;
    m_quickGoalTitle = cur->title;
    m_quickError.clear();
    m_quickNotice = QStringLiteral("AI 按目标《%1》给了 %2 条当前三日周期建议，由你决定用哪些。")
                        .arg(cur->title).arg(cleaned.size());
    ++m_quickSerial;
    emit changed();
}

int GoalViewModel::adoptQuickSuggestions(const QVariantList &indices)
{
    if (m_quickTasks.isEmpty()) {
        m_quickError = QStringLiteral("当前没有可采用的快捷建议。");
        emit changed();
        return 0;
    }
    if (!m_today || m_today->settling() || m_today->overdue()) {
        m_quickError = !m_today ? QStringLiteral("任务模块暂时不可用。")
                      : (m_today->settling() ? QStringLiteral("正在生成 AI 日报并结束本周期，请稍候再采用。")
                                             : QStringLiteral("本周期已逾期，先去「复盘」结束这一轮再采用。"));
        emit changed();
        return 0;
    }
    const GoalDocument *cur = findRow(m_quickGoalId);
    if (!cur || !cur->archivedAt.isEmpty()
        || goalReviewSignature(cur->kind, cur->title, cur->content) != m_quickSignature) {
        clearQuickSuggestions();
        m_quickError = QStringLiteral("这份目标的内容已经变了或不存在了，这批建议作废；请重新让 AI 给建议。");
        m_quickNotice.clear();
        emit changed();
        return 0;
    }

    QSet<int> wanted;
    for (const QVariant &v : indices)
        wanted.insert(v.toInt());
    QStringList requested;
    for (int i = 0; i < m_quickTasks.size(); ++i) {
        if (wanted.contains(i) && !requested.contains(m_quickTasks.at(i).toString()))
            requested << m_quickTasks.at(i).toString();
    }
    if (requested.isEmpty()) {
        m_quickError = QStringLiteral("没有勾选任何建议；都不用的话请点「忽略」。");
        emit changed();
        return 0;
    }

    // v0.28：采用前现读清单里还没做完的同名任务，跳过不重复加；只影响任务页快捷建议路径。
    QSet<QString> existingUnfinishedTitles;
    for (const QVariant &v : m_today->tasks()) {
        const QVariantMap m = v.toMap();
        if (!m.value(QStringLiteral("done")).toBool())
            existingUnfinishedTitles.insert(m.value(QStringLiteral("title")).toString().trimmed());
    }
    QStringList chosen;
    for (const QString &t : requested) {
        if (!existingUnfinishedTitles.contains(t.trimmed()))
            chosen << t;
    }
    const int skippedExisting = requested.size() - chosen.size();
    if (chosen.isEmpty()) {
        clearQuickSuggestions();
        m_quickError.clear();
        m_quickNotice = QStringLiteral("这些建议在清单里已经有了，没有重复添加。");
        emit changed();
        return 0;
    }

    const int added = m_today->addAssistantTasks(chosen);
    if (added <= 0) {
        m_quickError = m_today->error().isEmpty()
                ? QStringLiteral("加入任务失败，请再试一次。") : m_today->error();
        emit changed();
        return 0;
    }
    clearQuickSuggestions();
    m_quickError.clear();
    m_quickNotice = QStringLiteral("已把 %1 条任务加入当前周期，标为「助手生成」。").arg(added)
            + (skippedExisting > 0 ? QStringLiteral("（有 %1 条清单里已有，已跳过）").arg(skippedExisting)
                                   : QString());
    emit changed();
    return added;
}

void GoalViewModel::discardQuickSuggestions()
{
    clearQuickSuggestions();
    m_quickError.clear();
    m_quickNotice.clear();
    emit changed();
}

const GoalDocument *GoalViewModel::findRow(qint64 id) const
{
    if (id <= 0)
        return nullptr;
    for (const GoalDocument &doc : m_rows) {
        if (doc.id == id)
            return &doc;
    }
    return nullptr;
}

QString GoalViewModel::formatLocalTime(const QString &utcIso)
{
    if (utcIso.isEmpty())
        return QString();
    const QDateTime dt = QDateTime::fromString(utcIso, Qt::ISODate);
    if (!dt.isValid())
        return utcIso;
    return dt.toLocalTime().toString(QStringLiteral("M月d日 HH:mm"));
}

QString GoalViewModel::summaryOf(const QString &content, int maxLen)
{
    const QString flat = content.simplified();
    if (flat.size() <= maxLen)
        return flat;
    return flat.left(maxLen) + QStringLiteral("…");
}

QString GoalViewModel::deriveTitle(const QString &content)
{
    const QStringList lines = content.split(QLatin1Char('\n'));
    for (QString line : lines) {
        line = line.trimmed();
        if (line.isEmpty())
            continue;
        // 跳过 Markdown 标题/引用/列表前缀，取第一行有内容的字。
        int prefix = 0;
        while (prefix < line.size()) {
            const QChar ch = line.at(prefix);
            if (ch == QLatin1Char('#') || ch == QLatin1Char('>') || ch == QLatin1Char('*')
                || ch == QLatin1Char('-') || ch == QLatin1Char('+') || ch.isSpace()) {
                ++prefix;
            } else {
                break;
            }
        }
        QString candidate = line.mid(prefix).simplified();
        if (candidate.isEmpty())
            continue;
        if (candidate.size() > 30)
            candidate = candidate.left(30) + QStringLiteral("…");
        return candidate;
    }
    return QStringLiteral("未命名目标");
}

bool GoalViewModel::reviewStale(const GoalDocument &doc)
{
    if (doc.aiReview.isEmpty())
        return false;
    return doc.aiReviewSig != goalReviewSignature(doc.kind, doc.title, doc.content);
}

void GoalViewModel::rebuildDocuments()
{
    m_documents.clear();
    m_archivedGoals.clear();
    m_archivedCount = 0;
    for (const GoalDocument &doc : m_rows) {
        if (!doc.archivedAt.isEmpty()) {
            ++m_archivedCount; // v0.20：到期归档的目标不再出现在「目标」列表里（在「记忆」里）
            // v0.22（A1）：设置 → 归档目标 的只读快照。
            const QDate deadline = QDate::fromString(doc.timeDate, Qt::ISODate);
            const QDateTime archivedDt = QDateTime::fromString(doc.archivedAt, Qt::ISODate);
            const bool hasDeadline = (doc.timeKind == QStringLiteral("exam")
                                      || doc.timeKind == QStringLiteral("checkpoint")) && deadline.isValid();
            // v0.22（复核 P2-1）：优先用归档时落库的 archive_mode（auto/manual）；
            // 旧数据没存（空）才按日期推断：自动归档只会在过了截止日之后发生，否则就是手动归档的。
            bool isAuto = false;
            if (doc.archiveMode == QStringLiteral("auto"))
                isAuto = true;
            else if (doc.archiveMode == QStringLiteral("manual"))
                isAuto = false;
            else
                isAuto = hasDeadline && archivedDt.isValid() && archivedDt.toLocalTime().date() > deadline;
            const bool completed = !doc.completedAt.isEmpty();
            QVariantMap a;
            a.insert(QStringLiteral("id"), doc.id);
            a.insert(QStringLiteral("title"), doc.title);
            a.insert(QStringLiteral("content"), doc.content);
            a.insert(QStringLiteral("kindLabel"), goalKindLabel(doc.kind));
            a.insert(QStringLiteral("completed"), completed);
            a.insert(QStringLiteral("statusLabel"), completed ? QStringLiteral("已完成") : QStringLiteral("未完成"));
            a.insert(QStringLiteral("completedLabel"), completed ? formatLocalTime(doc.completedAt) : QString());
            a.insert(QStringLiteral("deadlineLabel"),
                     deadline.isValid() ? deadline.toString(QStringLiteral("yyyy年M月d日")) : QString());
            a.insert(QStringLiteral("archivedAt"), doc.archivedAt);
            a.insert(QStringLiteral("archivedLabel"), formatLocalTime(doc.archivedAt));
            a.insert(QStringLiteral("archiveMode"), isAuto ? QStringLiteral("auto") : QStringLiteral("manual"));
            a.insert(QStringLiteral("archiveModeLabel"), isAuto ? QStringLiteral("到期归档") : QStringLiteral("手动归档"));
            a.insert(QStringLiteral("criteriaText"), criteriaTextOf(doc));
            a.insert(QStringLiteral("qaText"), qaTextOf(doc));
            m_archivedGoals.append(a);
            continue;
        }
        QVariantMap map;
        map.insert(QStringLiteral("id"), doc.id);
        map.insert(QStringLiteral("title"), doc.title);
        map.insert(QStringLiteral("kind"), doc.kind);
        map.insert(QStringLiteral("kindLabel"), goalKindLabel(doc.kind));
        map.insert(QStringLiteral("summary"), summaryOf(doc.content, 110));
        map.insert(QStringLiteral("sourceName"), doc.sourceName);
        map.insert(QStringLiteral("charCount"), doc.content.size());
        map.insert(QStringLiteral("updatedLabel"), formatLocalTime(doc.updatedAt));
        map.insert(QStringLiteral("hasReview"), !doc.aiReview.isEmpty());
        map.insert(QStringLiteral("reviewStale"), reviewStale(doc));
        map.insert(QStringLiteral("reviewing"), m_reviewing && m_reviewingId == doc.id);
        // v0.14：这份文档名下是否有尚未决定的 AI 任务建议（列表卡片据此显示「N 条任务建议待决定」）。
        int pendingSuggestions = 0;
        if (m_suggestionDocId == doc.id && m_suggestedTasks.size() > 0
            && goalReviewSignature(doc.kind, doc.title, doc.content) == m_suggestionSignature)
            pendingSuggestions = m_suggestedTasks.size();
        map.insert(QStringLiteral("pendingSuggestions"), pendingSuggestions);
        map.insert(QStringLiteral("completed"), !doc.completedAt.isEmpty());
        m_documents.append(map);
    }
    std::sort(m_archivedGoals.begin(), m_archivedGoals.end(), [](const QVariant &x, const QVariant &y) {
        const QVariantMap a = x.toMap();
        const QVariantMap b = y.toMap();
        const QString ax = a.value(QStringLiteral("archivedAt")).toString();
        const QString bx = b.value(QStringLiteral("archivedAt")).toString();
        if (ax != bx)
            return ax > bx;
        return a.value(QStringLiteral("id")).toInt() > b.value(QStringLiteral("id")).toInt();
    });
}

void GoalViewModel::refresh()
{
    QString error;
    const QVector<GoalDocument> rows = m_store.all(&error);
    if (!error.isEmpty()) {
        m_storageError = error;
    } else {
        m_storageError.clear();
        m_rows = rows;
    }
    // v0.20（用户口径：不要“过时”概念）：旧版本留下的、签名对不上的反馈不再展示——
    // 直接把这行的旧派生内容清掉（下次让 AI 过目就是按新内容重来），不显示任何“可能过时”。
    for (GoalDocument &doc : m_rows) {
        if (!doc.aiReview.isEmpty() && reviewStale(doc)) {
            const bool keepManualTime = doc.timeManual && doc.kind == StageGoal;
            const SimilarHandledIds similarBefore = parseSimilarHandledIds(doc.similarHandledIds);
            m_store.clearDerived(doc.id);
            doc.aiReview.clear();
            doc.aiModelLabel.clear();
            doc.aiReviewedAt.clear();
            doc.aiReviewSig.clear();
            doc.completionJson.clear();
            doc.completionConfirmed = false;
            if (!keepManualTime) {
                doc.timeKind.clear();
                doc.timeDate.clear();
                doc.calendarDismissed = 0;
                m_calendarDismissed.remove(doc.id);
            }
            doc.pendingSuggestionsJson.clear();
            doc.flowJson.clear();
            doc.pendingDiffJson.clear();
            doc.similarPendingId = 0;
            doc.similarPendingReason.clear();
            doc.similarHandledIds = serializeSimilarHandledIds(similarBefore.user, QSet<int>());
            if (m_diffDocId == doc.id) {
                clearDiffState();
                ++m_diffSerial;
            }
        }
    }
    // v0.25：若相似提问指向的旧归档已被彻底删除或取消归档回到活跃列表 → 自动清掉悬空的待答提问。
    for (GoalDocument &doc : m_rows) {
        if (doc.similarPendingId <= 0)
            continue;
        const GoalDocument *target = findRow(doc.similarPendingId);
        if (!target || target->archivedAt.isEmpty()) {
            m_store.saveGoalContextState(doc.id, doc.referenceText, 0, QString(), doc.similarHandledIds);
            doc.similarPendingId = 0;
            doc.similarPendingReason.clear();
        }
    }

    // v0.20：到 deadline 的阶段目标自动归档，并写进长期记忆库。
    syncDateMemories(); // v0.21（A3）：首次启动顺手回填已有重要日期（幂等）
    const int archivedNow = archiveDueGoals();
    if (archivedNow > 0) {
        m_notice = QStringLiteral("%1 个阶段目标已到期，已自动归档。")
                           .arg(archivedNow);
        m_error.clear();
    }
    if (m_selectedId > 0) {
        const GoalDocument *sel = findRow(m_selectedId);
        if (sel == nullptr || !sel->archivedAt.isEmpty())
            m_selectedId = 0;
    }
    rebuildDocuments();
    emit changed();
}

// v0.20：阶段目标的 deadline = timeKind(exam/checkpoint) + timeDate。
// v0.21（A2）：当天不归档；今天 > deadline（过了当天 23:59，次日 0 点后）才自动归档。
// 只归档阶段目标；归档只记 archived_at（行保留在库里），并把目标内容/标准/回答/完成情况写进长期记忆。
// 完成后不再属于「目标」的活跃列表；不会重复归档（archived_at 已非空就跳过）。
int GoalViewModel::archiveDueGoals()
{
    if (!m_memory || m_archiving || m_reviewing)
        return 0; // AI 在途时不自动归档；回包先把 m_reviewing 置回 false，下一次 refresh 会补做
    m_archiving = true;
    const QDate today = todayDate();
    int archivedNow = 0;
    for (GoalDocument &doc : m_rows) {
        if (!doc.archivedAt.isEmpty() || doc.kind != StageGoal)
            continue;
        if (doc.autoArchiveHold != 0)
            continue; // v0.22（A1）：取消归档后、还没重新设定截止日之前 → 不再自动归档
        if (doc.timeKind != QStringLiteral("exam") && doc.timeKind != QStringLiteral("checkpoint"))
            continue;
        const QDate deadline = QDate::fromString(doc.timeDate, Qt::ISODate);
        if (!deadline.isValid() || deadline >= today)
            continue;
        const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
        QString err;
        if (!m_store.setArchived(doc.id, now, false, QStringLiteral("auto"), &err))
            continue;
        doc.archivedAt = now;
        syncGoalMemories(doc, today);
        ++archivedNow;
        if (m_selectedId == doc.id)
            m_selectedId = 0;
    }
    m_archiving = false;
    return archivedNow;
}

// v0.21（A2）：手动归档（目标详情「归档」按钮，两步确认后调用）。只阶段目标、未归档；立即生效。
bool GoalViewModel::archiveSelected()
{
    if (m_reviewing) {
        setError(QStringLiteral("AI 正在过目文档，请稍候再归档。"));
        return false;
    }
    const GoalDocument *found = findRow(m_selectedId);
    if (found == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    if (found->kind != StageGoal) {
        setError(QStringLiteral("只有阶段目标可以归档。"));
        return false;
    }
    if (!found->archivedAt.isEmpty()) {
        setError(QStringLiteral("这份目标已经归档了。"));
        return false;
    }
    const qint64 id = found->id;
    const QString now = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    QString error;
    if (!m_store.setArchived(id, now, false, QStringLiteral("manual"), &error)) {
        setError(error);
        return false;
    }
    m_selectedId = 0;
    refresh();
    if (m_memory) {
        if (const GoalDocument *d = findRow(id))
            syncGoalMemories(*d, todayDate(), true);
    }
    m_error.clear();
    m_notice = QStringLiteral("已归档这份目标。");
    emit changed();
    return true;
}

// v0.22（A1）：取消归档（设置 → 归档目标）→ 回「目标」列表；hold=1，改截止日前不再自动归档。
bool GoalViewModel::unarchiveGoal(int id)
{
    if (m_reviewing) {
        setError(QStringLiteral("AI 正在过目文档，请稍候再取消归档。"));
        return false;
    }
    const GoalDocument *found = findRow(id);
    if (found == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    if (found->archivedAt.isEmpty()) {
        setError(QStringLiteral("这份目标没有归档。"));
        return false;
    }
    QString error;
    if (!m_store.setArchived(id, QStringLiteral(""), true, QString(), &error)) {
        setError(error);
        return false;
    }
    if (m_selectedId == id)
        m_selectedId = 0;
    refresh();
    if (m_memory) {
        // 未完成 → 移除「到期归档」记忆；已完成 → 保留「已完成」记录（沿用 syncGoalMemories 的规则）。
        if (const GoalDocument *d = findRow(id))
            syncGoalMemories(*d);
    }
    m_error.clear();
    m_notice = QStringLiteral("已取消归档，目标回到「目标」列表；修改截止日期前不会再自动归档。");
    emit changed();
    return true;
}

// v0.21（A3）：重要日期 → memories 的「日期」条目。
// 日历标记新增/修改/删除都会走到这里（connected to CalendarViewModel::changed），启动时也调用一次做回填。
// 幂等：只有 title/content/happenedAt 真变了才 upsertAuto；日历里已不存在的日期条目会被清掉。
void GoalViewModel::syncDateMemories()
{
    if (!m_memory || !m_calendar)
        return;
    QHash<qint64, MemoryEntry> existing;
    for (const MemoryEntry &e : m_memory->entries()) {
        if (!e.sourceKey.startsWith(QStringLiteral("date:")))
            continue;
        bool ok = false;
        const qint64 id = e.sourceKey.mid(5).toLongLong(&ok);
        if (ok)
            existing.insert(id, e);
    }
    QSet<qint64> seen;
    for (const QVariant &v : m_calendar->events()) {
        const QVariantMap m = v.toMap();
        const qint64 id = m.value(QStringLiteral("id")).toLongLong();
        if (id <= 0)
            continue;
        seen.insert(id);
        const QString title = m.value(QStringLiteral("title")).toString();
        const QString startDate = m.value(QStringLiteral("startDate")).toString();
        const int rk = m.value(QStringLiteral("repeatKind")).toInt();
        const QString repeat = rk == 1 ? QStringLiteral("每年重复")
                             : rk == 2 ? QStringLiteral("每月重复")
                             : rk == 3 ? QStringLiteral("每周重复") : QStringLiteral("不重复");
        const QString content = QStringLiteral("%1 · %2").arg(startDate, repeat);
        const auto it = existing.constFind(id);
        const bool same = it != existing.constEnd() && it->title == title
                && it->content == content && it->happenedAt == startDate;
        if (!same)
            m_memory->upsertAuto(QStringLiteral("date"), title, content,
                                 QStringLiteral("important_date"), 0,
                                 QStringLiteral("date:%1").arg(id), startDate);
    }
    for (auto it = existing.constBegin(); it != existing.constEnd(); ++it) {
        if (!seen.contains(it.key()))
            m_memory->removeAuto(QStringLiteral("date:%1").arg(it.key()));
    }
}

QString GoalViewModel::goalExcerptOf(const GoalDocument &doc, int maxChars)
{
    const QString text = doc.content.trimmed();
    if (text.size() <= maxChars)
        return text;
    int cut = maxChars;
    if (cut > 0 && text.at(cut - 1).isHighSurrogate())
        --cut;
    return text.left(cut) + QStringLiteral("\n…（正文较长，已保留前 %1 字）").arg(cut);
}

QString GoalViewModel::criteriaTextOf(const GoalDocument &doc)
{
    if (doc.completionJson.isEmpty())
        return QString();
    const QJsonObject obj = QJsonDocument::fromJson(doc.completionJson.toUtf8()).object();
    QStringList lines;
    for (const QJsonValue &v : obj.value(QStringLiteral("criteria")).toArray()) {
        const QString t = v.toString().simplified();
        if (!t.isEmpty())
            lines << QStringLiteral("· ") + t;
    }
    return lines.join(QLatin1Char('\n'));
}

QString GoalViewModel::qaTextOf(const GoalDocument &doc)
{
    if (doc.completionJson.isEmpty())
        return QString();
    const QJsonObject obj = QJsonDocument::fromJson(doc.completionJson.toUtf8()).object();
    const QJsonArray qs = obj.value(QStringLiteral("questions")).toArray();
    const QJsonObject as = obj.value(QStringLiteral("answers")).toObject();
    QStringList lines;
    for (const QJsonValue &v : qs) {
        const QJsonObject q = v.toObject();
        const QString qid = q.value(QStringLiteral("id")).toString();
        const QJsonObject a = as.value(qid).toObject();
        QStringList sel;
        for (const QJsonValue &sv : a.value(QStringLiteral("selected")).toArray())
            sel << sv.toString();
        QString txt = sel.join(QStringLiteral("、"));
        const QString custom = a.value(QStringLiteral("custom")).toString().trimmed();
        if (!custom.isEmpty())
            txt += (txt.isEmpty() ? QString() : QStringLiteral("；")) + QStringLiteral("补充：") + custom;
        const QString header = q.value(QStringLiteral("header")).toString();
        lines << QStringLiteral("问%1：%2\n答：%3")
                         .arg(header.isEmpty() ? QString() : QStringLiteral("（%1）").arg(header),
                              q.value(QStringLiteral("question")).toString(),
                              txt.isEmpty() ? QStringLiteral("（跳过）") : txt);
    }
    return lines.join(QLatin1Char('\n'));
}

// v0.20：把一份目标当前的状态同步进长期记忆（只整理用户自己给过的内容；自动增/改/删对应条目）。
//  - 完成判定问答 + 最终标准 → 决定类记忆（goal:<id>:answers）；没有就不再保留；
//  - 用户标记「本阶段已完成」→ 已完成记录（goal:<id>:completed）；
//  - 到期归档（且未标记完成）→ 目标类记忆（goal:<id>:archived）；已完成的目标只留完成记录，避免重复。
void GoalViewModel::syncGoalMemories(const GoalDocument &doc, const QDate &archiveDay, bool manualArchive)
{
    if (!m_memory)
        return;
    const QString keyBase = QStringLiteral("goal:%1:").arg(doc.id);
    const QString crit = criteriaTextOf(doc);
    const QString qa = qaTextOf(doc);
    const bool hasCompletion = !doc.completionJson.isEmpty();
    const QString updatedDay = doc.updatedAt.left(10);

    // 1) 决定 / 偏好（来自用户的回答与最终标准；自定义/跳过标准也是用户自己的决定）
    if (hasCompletion && (!qa.isEmpty() || !crit.isEmpty() || doc.completionConfirmed)) {
        QString content;
        if (!qa.isEmpty())
            content += QStringLiteral("【你对完成判定问题的回答】\n") + qa;
        if (!crit.isEmpty())
            content += (content.isEmpty() ? QString() : QStringLiteral("\n\n")) + QStringLiteral("【完成标准】\n") + crit;
        else if (doc.completionConfirmed)
            content += (content.isEmpty() ? QString() : QStringLiteral("\n\n"))
                    + QStringLiteral("【完成标准】\n（你跳过了标准：是否完成由你自己判断）");
        m_memory->upsertAuto(QStringLiteral("decision"),
                             QStringLiteral("完成标准与回答 · ") + doc.title, content,
                             QStringLiteral("goal_answers"), doc.id, keyBase + QStringLiteral("answers"),
                             updatedDay);
    } else {
        m_memory->removeAuto(keyBase + QStringLiteral("answers"));
    }

    // 2) 已完成记录
    if (!doc.completedAt.isEmpty()) {
        QString content = QStringLiteral("【目标】\n") + goalExcerptOf(doc);
        if (!crit.isEmpty())
            content += QStringLiteral("\n\n【完成标准】\n") + crit;
        content += QStringLiteral("\n\n【完成时间】") + formatLocalTime(doc.completedAt);
        m_memory->upsertAuto(QStringLiteral("record"), QStringLiteral("已完成 · ") + doc.title, content,
                             QStringLiteral("goal_complete"), doc.id, keyBase + QStringLiteral("completed"),
                             doc.completedAt.left(10));
    } else {
        m_memory->removeAuto(keyBase + QStringLiteral("completed"));
    }

    // 3) 到期归档
    if (!doc.archivedAt.isEmpty() && doc.completedAt.isEmpty()) {
        QString content = QStringLiteral("【目标】\n") + goalExcerptOf(doc);
        if (!crit.isEmpty())
            content += QStringLiteral("\n\n【完成标准】\n") + crit;
        if (!qa.isEmpty())
            content += QStringLiteral("\n\n【你的回答】\n") + qa;
        content += QStringLiteral("\n\n【结果】\n")
                + (manualArchive ? QStringLiteral("手动归档 · ") : QStringLiteral("到期归档 · "))
                + (archiveDay.isValid() ? archiveDay.toString(QStringLiteral("yyyy年M月d日"))
                                        : formatLocalTime(doc.archivedAt))
                + (manualArchive ? QStringLiteral("（用户主动归档）") : QStringLiteral("（到截止日时未标记完成）"));
        m_memory->upsertAuto(QStringLiteral("goal"), doc.title, content,
                             QStringLiteral("goal_archive"), doc.id, keyBase + QStringLiteral("archived"),
                             archiveDay.isValid() ? archiveDay.toString(Qt::ISODate)
                                                  : doc.archivedAt.left(10));
    } else {
        m_memory->removeAuto(keyBase + QStringLiteral("archived"));
    }
}

// v0.22（M1）：摘要构建单源——buildMemoryDigest() 与设置→记忆管理的预览都走这里。
// 返回 {text, includedIds, nonDateCount, dateCount, chars}；includedIds = 实际进摘要的 memories 行 id。
QVariantMap GoalViewModel::memoryDigestParts() const
{
    const int maxChars = 1400;
    QStringList blocks;
    QList<qint64> includedIds;
    int nonDateCount = 0;
    int dateCount = 0;
    if (m_memory) {
        // v0.21（A3）：非日期记忆（最新 ≤10 条）与「未到的日期」分别从 memories 取，不再直读日历，避免重复。
        QList<qint64> nonDateIds;
        const QString digest = m_memory->buildAiDigest(10, maxChars, true, &nonDateIds);
        if (!digest.isEmpty())
            blocks << digest;
        includedIds.append(nonDateIds);
        nonDateCount = nonDateIds.size();
        // 复核 P1-4：日期块只收日历自动条目（source=important_date）；手写「日期」仍在非日期记忆摘要里。
        // 重复标记必须看「下一次 occurrence」（来自日历），不能拿起始日 happenedAt 判断——否则起始日一过就漏。
        QHash<qint64, QPair<QDate, bool>> occ; // 日历 id → (下一次 occurrence, 是否未到)
        if (m_calendar) {
            for (const QVariant &v : m_calendar->events()) {
                const QVariantMap m = v.toMap();
                const qint64 id = m.value(QStringLiteral("id")).toLongLong();
                const QDate d = QDate::fromString(m.value(QStringLiteral("date")).toString(), Qt::ISODate);
                if (id > 0 && d.isValid())
                    occ.insert(id, qMakePair(d, m.value(QStringLiteral("upcoming")).toBool()));
            }
        }
        // v0.25：除「未来日期 ≤6 条」外，再带「近 30 天刚过去的一次性日期 ≤3 条」（标明已过，避免考完后 AI 不知道）。
        // 重复节点只取未来下一次 occurrence，不往已过块放，保证同一条记忆 id 只出现一次（includedIds 与界面「在摘要」一致）。
        struct DateRow { qint64 id; QDate day; QString iso; QString title; };
        QVector<DateRow> dates;
        QVector<DateRow> pastDates;
        const QDate today = todayDate();
        for (const MemoryEntry &e : m_memory->entries()) {
            if (e.kind != QStringLiteral("date") || e.source != QStringLiteral("important_date"))
                continue;
            QDate d;
            if (e.sourceKey.startsWith(QStringLiteral("date:"))) {
                bool ok = false;
                const qint64 id = e.sourceKey.mid(5).toLongLong(&ok);
                if (ok && occ.contains(id)) {
                    const auto &p = occ.value(id);
                    if (!p.second) {
                        // 已过的一次性标记：看原始日期是否落在近 30 天内。
                        const QDate original = QDate::fromString(e.happenedAt, Qt::ISODate);
                        if (original.isValid() && original < today && original.daysTo(today) <= 30)
                            pastDates.append({e.id, original, original.toString(Qt::ISODate), e.title});
                        continue;
                    }
                    d = p.first;
                }
            }
            if (!d.isValid())
                d = QDate::fromString(e.happenedAt, Qt::ISODate);
            if (!d.isValid() || d < today)
                continue;
            dates.append({e.id, d, d.toString(Qt::ISODate), e.title});
        }
        std::sort(dates.begin(), dates.end(), [](const DateRow &a, const DateRow &b) {
            if (a.day != b.day)
                return a.day < b.day;
            return a.title < b.title;
        });
        std::sort(pastDates.begin(), pastDates.end(), [](const DateRow &a, const DateRow &b) {
            if (a.day != b.day)
                return a.day > b.day; // 最近的已发生日期优先
            return a.title < b.title;
        });
        QStringList lines;
        for (const DateRow &r : dates) {
            if (lines.size() >= 6)
                break;
            lines << QStringLiteral("- [日期] %1 · %2").arg(r.iso, r.title);
            includedIds.append(r.id);
            ++dateCount;
        }
        int pastAdded = 0;
        for (const DateRow &r : pastDates) {
            if (pastAdded >= 3)
                break;
            lines << QStringLiteral("- [日期] %1 · %2（已过）").arg(r.iso, r.title);
            includedIds.append(r.id);
            ++dateCount;
            ++pastAdded;
        }
        if (!lines.isEmpty())
            blocks << lines.join(QLatin1Char('\n'));
    }
    QVariantMap out;
    out.insert(QStringLiteral("text"), blocks.join(QLatin1Char('\n')));
    QVariantList idList;
    for (const qint64 id : includedIds)
        idList.append(static_cast<int>(id));
    out.insert(QStringLiteral("includedIds"), idList);
    out.insert(QStringLiteral("nonDateCount"), nonDateCount);
    out.insert(QStringLiteral("dateCount"), dateCount);
    out.insert(QStringLiteral("chars"), out.value(QStringLiteral("text")).toString().size());
    return out;
}

QString GoalViewModel::buildMemoryDigest() const
{
    return memoryDigestParts().value(QStringLiteral("text")).toString();
}

QVariantMap GoalViewModel::memoryDigestPreview() const
{
    return memoryDigestParts();
}

QString GoalViewModel::error() const
{
    QStringList keys = m_requestApiKeys;
    if (m_settings) {
        const QString cur = m_settings->activeProviderConfig().apiKey.trimmed();
        if (!cur.isEmpty() && !keys.contains(cur))
            keys.append(cur);
    }
    return redactApiKeysForUi(m_error.isEmpty() ? m_storageError : m_error, keys);
}

void GoalViewModel::setError(const QString &message)
{
    m_error = message;
    m_notice.clear();
    emit changed();
}

void GoalViewModel::setNotice(const QString &message)
{
    m_notice = message;
    m_error.clear();
    emit changed();
}

void GoalViewModel::clearMessages()
{
    if (m_error.isEmpty() && m_notice.isEmpty())
        return;
    m_error.clear();
    m_notice.clear();
    emit changed();
}

void GoalViewModel::clearEnhancePreview()
{
    m_enhancePreviewText.clear();
    m_enhancePreviewArchiveId = 0;
}

QString GoalViewModel::selectedTimeKind() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    if (!doc)
        return QStringLiteral("none");
    if (doc->timeKind == QStringLiteral("exam") || doc->timeKind == QStringLiteral("checkpoint"))
        return doc->timeKind;
    return QStringLiteral("none");
}

QString GoalViewModel::selectedTimeDate() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? doc->timeDate : QString();
}

QString GoalViewModel::selectedTimeNodeLabel() const
{
    const QString k = selectedTimeKind();
    const QString d = selectedTimeDate();
    if (k == QStringLiteral("exam"))
        return QStringLiteral("考试日：") + (d.isEmpty() ? QStringLiteral("未填日期") : d);
    if (k == QStringLiteral("checkpoint"))
        return QStringLiteral("检查点：") + (d.isEmpty() ? QStringLiteral("未填日期") : d);
    return QStringLiteral("无固定日期（不会因到期自动归档）");
}

QVariantMap GoalViewModel::selectedSimilarPrompt() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    if (!doc || doc->similarPendingId <= 0)
        return QVariantMap();
    const GoalDocument *arch = findRow(doc->similarPendingId);
    if (!arch || arch->archivedAt.isEmpty())
        return QVariantMap();
    QVariantMap m;
    m.insert(QStringLiteral("archiveId"), static_cast<int>(arch->id));
    m.insert(QStringLiteral("title"), arch->title);
    m.insert(QStringLiteral("reason"), doc->similarPendingReason);
    return m;
}

QString GoalViewModel::selectedReferenceText() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? doc->referenceText : QString();
}

bool GoalViewModel::setTimeNode(const QString &timeKind, const QString &timeDate)
{
    if (m_reviewing) {
        setError(QStringLiteral("AI 正在过目文档，请稍候再改时间节点。"));
        return false;
    }
    const GoalDocument *found = findRow(m_selectedId);
    if (!found || !found->archivedAt.isEmpty()) {
        setError(QStringLiteral("请先打开一份未归档的目标文档，再设置时间节点。"));
        return false;
    }
    if (found->kind != StageGoal) {
        setError(QStringLiteral("时间节点只用于阶段目标。"));
        return false;
    }
    const QString cleanKind = timeKind.trimmed();
    if (cleanKind != QStringLiteral("none") && cleanKind != QStringLiteral("checkpoint")
        && cleanKind != QStringLiteral("exam")) {
        setError(QStringLiteral("时间节点类型无效：只能是 none、checkpoint 或 exam。"));
        return false;
    }
    QString cleanDate = timeDate.trimmed();
    if (cleanKind == QStringLiteral("none")) {
        cleanDate.clear();
    } else {
        const QDate d = QDate::fromString(cleanDate, Qt::ISODate);
        if (!d.isValid() || cleanDate.size() != 10) {
            setError(QStringLiteral("日期格式不对，请写成 2026-12-22 这样。"));
            return false;
        }
        if (d < todayDate()) {
            setError(QStringLiteral("这个时间点已经过去了（%1）。请填今天或以后的日期（当天不会归档，次日 0 点后归档）；想直接结束这份目标请点上方「归档」。")
                         .arg(cleanDate));
            return false;
        }
    }

    const GoalDocument doc = *found;
    QString cj = doc.completionJson;
    if (!cj.isEmpty()) {
        const QJsonObject obj = QJsonDocument::fromJson(cj.toUtf8()).object();
        if (!obj.isEmpty()) {
            QJsonObject updated = obj;
            updated.insert(QStringLiteral("timeKind"), cleanKind);
            updated.insert(QStringLiteral("timeDate"), cleanDate);
            cj = QString::fromUtf8(QJsonDocument(updated).toJson(QJsonDocument::Compact));
        }
    }
    QString error;
    if (!m_store.saveTimeNode(doc.id, doc.revision, cj, cleanKind, cleanDate, &error)) {
        setError(error);
        return false;
    }
    const QString oldNormKind = doc.timeKind.trimmed().isEmpty()
            ? QStringLiteral("none") : doc.timeKind.trimmed();
    if (oldNormKind != cleanKind || doc.timeDate != cleanDate)
        m_calendarDismissed.remove(doc.id);
    refresh();
    m_error.clear();
    if (cleanKind == QStringLiteral("none")) {
        m_notice = QStringLiteral("已改为无固定日期，这份目标不会再因到期自动归档。");
    } else {
        m_notice = QStringLiteral("时间节点已保存：%1。到截止日次日 0 点后自动归档（改了日期也会恢复自动归档检查）。")
                       .arg(cleanDate);
    }
    emit changed();
    return true;
}

bool GoalViewModel::chooseSimilarRestart()
{
    const GoalDocument *doc = findRow(m_selectedId);
    if (!doc || doc->similarPendingId <= 0 || m_reviewing) {
        setError(QStringLiteral("当前没有待回答的相似目标提问。"));
        return false;
    }
    SimilarHandledIds handled = parseSimilarHandledIds(doc->similarHandledIds);
    handled.user.insert(doc->similarPendingId);
    handled.autoIds.remove(doc->similarPendingId);
    const QString refText = doc->referenceText;
    const qint64 id = doc->id;
    QString error;
    if (!m_store.saveGoalContextState(id, refText, 0, QString(),
                                      serializeSimilarHandledIds(handled.user, handled.autoIds), &error)) {
        setError(error);
        return false;
    }
    clearEnhancePreview();
    refresh();
    m_error.clear();
    m_notice = QStringLiteral("已按「重新来过」处理：旧归档保持不动，这份目标从头推进；当前已有的任务建议仍由你决定是否采用。");
    emit changed();
    return true;
}

bool GoalViewModel::dismissSimilarGoal()
{
    const GoalDocument *doc = findRow(m_selectedId);
    if (!doc || doc->similarPendingId <= 0 || m_reviewing) {
        setError(QStringLiteral("当前没有待回答的相似目标提问。"));
        return false;
    }
    SimilarHandledIds handled = parseSimilarHandledIds(doc->similarHandledIds);
    handled.user.insert(doc->similarPendingId);
    handled.autoIds.remove(doc->similarPendingId);
    const QString refText = doc->referenceText;
    const qint64 id = doc->id;
    QString error;
    if (!m_store.saveGoalContextState(id, refText, 0, QString(),
                                      serializeSimilarHandledIds(handled.user, handled.autoIds), &error)) {
        setError(error);
        return false;
    }
    clearEnhancePreview();
    refresh();
    m_error.clear();
    m_notice = QStringLiteral("好的，这份目标按新目标处理；之后不会再拿它和这份旧归档提问。");
    emit changed();
    return true;
}

bool GoalViewModel::openEnhancePreview()
{
    const GoalDocument *doc = findRow(m_selectedId);
    if (!doc || doc->similarPendingId <= 0 || m_reviewing) {
        setError(QStringLiteral("当前没有可增强的相似目标提问。"));
        return false;
    }
    const GoalDocument *arch = findRow(doc->similarPendingId);
    if (!arch || arch->archivedAt.isEmpty()) {
        setError(QStringLiteral("找不到那份已归档旧目标，可能已经被删除了。"));
        return false;
    }
    QString body = arch->content.trimmed();
    if (body.size() > 3000)
        body = body.left(3000) + QStringLiteral("\n（正文较长，此处截取前 3000 字）");
    QString criteria = criteriaTextOf(*arch).trimmed();
    if (criteria.isEmpty())
        criteria = QStringLiteral("（没有记录完成标准）");
    QString qa = qaTextOf(*arch).trimmed();
    if (qa.isEmpty())
        qa = QStringLiteral("（没有问答记录）");
    if (qa.size() > 2000)
        qa = qa.left(2000) + QStringLiteral("…");

    QString text = QStringLiteral("参考自旧归档目标：《%1》（原截止日/考试日：%2）\n【原目标正文】\n%3\n【原完成标准】\n%4\n【原问答摘要】\n%5")
                       .arg(arch->title,
                            arch->timeDate.isEmpty() ? QStringLiteral("无") : arch->timeDate,
                            body, criteria, qa);
    if (text.size() > 6000)
        text = text.left(6000) + QStringLiteral("\n…（参考过长已截断）");
    m_enhancePreviewText = text;
    m_enhancePreviewArchiveId = arch->id;
    m_error.clear();
    emit changed();
    return true;
}

void GoalViewModel::cancelEnhancePreview()
{
    if (m_enhancePreviewText.isEmpty())
        return;
    clearEnhancePreview();
    emit changed();
}

bool GoalViewModel::confirmEnhance()
{
    const GoalDocument *doc = findRow(m_selectedId);
    if (!doc || doc->similarPendingId <= 0 || m_reviewing
        || m_enhancePreviewText.isEmpty() || m_enhancePreviewArchiveId != doc->similarPendingId) {
        setError(QStringLiteral("没有可确认的增强参考内容。"));
        return false;
    }
    SimilarHandledIds handled = parseSimilarHandledIds(doc->similarHandledIds);
    handled.user.insert(doc->similarPendingId);
    handled.autoIds.remove(doc->similarPendingId);
    QString error;
    if (!m_store.saveGoalContextState(doc->id, m_enhancePreviewText, 0, QString(),
                                      serializeSimilarHandledIds(handled.user, handled.autoIds), &error)) {
        setError(error);
        return false;
    }
    clearEnhancePreview();
    refresh();
    m_error.clear();
    m_notice = QStringLiteral("已把旧目标的正文、完成标准与问答并入参考（不改动你这份目标的正文）。之后「让 AI 过目 / 判定完成标准 / AI 给建议」都会带上这份参考。");
    emit changed();
    return true;
}

bool GoalViewModel::removeSelectedReference()
{
    const GoalDocument *doc = findRow(m_selectedId);
    if (!doc || m_reviewing) {
        setError(QStringLiteral("当前无法修改参考内容，请稍候再试。"));
        return false;
    }
    QString error;
    if (!m_store.saveGoalContextState(doc->id, QString(), doc->similarPendingId,
                                      doc->similarPendingReason, doc->similarHandledIds, &error)) {
        setError(error);
        return false;
    }
    refresh();
    m_error.clear();
    m_notice = QStringLiteral("已移除并入的旧目标参考。");
    emit changed();
    return true;
}

bool GoalViewModel::selectDocument(int id)
{
    if (m_selectedId == id)
        return true;
    const GoalDocument *doc = findRow(id);
    if (doc == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    if (!doc->archivedAt.isEmpty()) {
        setError(QStringLiteral("这份目标已归档，不能再打开。"));
        return false;
    }
    // 编辑保存后文档签名会变：如果这份文档上有旧建议，采用前会被签名校验拦下并作废；这里不提前清（用户可能取消编辑）。
    clearEnhancePreview();
    m_selectedId = id;
    m_error.clear();
    m_notice.clear();
    loadPendingFor(id); // v0.19：把待决定的建议 / 未答完的提问（含已答）从库里带回来，重开还呈现
    emit changed();
    return true;
}

void GoalViewModel::clearSelection()
{
    clearEnhancePreview();
    m_selectedId = 0;
    m_error.clear();
    m_notice.clear();
    emit changed();
}

QString GoalViewModel::selectedTitle() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? doc->title : QString();
}

bool GoalViewModel::selectedTitleGenerated() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? doc->titleGenerated : false;
}

bool GoalViewModel::selectedTitleExplicit() const
{
    // 用户明确写过标题：title_generated=0（titleGenerated=true 表示“标题留空/占位/等 AI 生成”）。
    // 不再用 title==deriveTitle(content) 推断：用户手写标题恰好等于首行时也被视为用户标题。
    const GoalDocument *doc = findRow(m_selectedId);
    if (!doc)
        return false;
    if (doc->titleGenerated)
        return false;
    return !doc->title.trimmed().isEmpty();
}

int GoalViewModel::selectedKind() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? doc->kind : 0;
}

QString GoalViewModel::selectedKindLabel() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? goalKindLabel(doc->kind) : QString();
}

QString GoalViewModel::selectedContent() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? doc->content : QString();
}

QString GoalViewModel::selectedSourceName() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? doc->sourceName : QString();
}

QString GoalViewModel::selectedCreatedLabel() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? formatLocalTime(doc->createdAt) : QString();
}

QString GoalViewModel::selectedUpdatedLabel() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? formatLocalTime(doc->updatedAt) : QString();
}

int GoalViewModel::selectedCharCount() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? doc->content.size() : 0;
}

bool GoalViewModel::selectedHasReview() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc && !doc->aiReview.isEmpty();
}

QString GoalViewModel::selectedAiReview() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? doc->aiReview : QString();
}

QString GoalViewModel::selectedAiModelLabel() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? doc->aiModelLabel : QString();
}

QString GoalViewModel::selectedAiReviewedLabel() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? formatLocalTime(doc->aiReviewedAt) : QString();
}

bool GoalViewModel::selectedReviewStale() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? reviewStale(*doc) : false;
}

QVariantList GoalViewModel::selectedSuggestedTasks() const
{
    QVariantList out;
    if (m_selectedId <= 0 || m_suggestionDocId != m_selectedId)
        return out;
    for (const QString &t : m_suggestedTasks)
        out.append(t);
    return out;
}

bool GoalViewModel::selectedHasTaskSuggestions() const
{
    return m_selectedId > 0 && m_suggestionDocId == m_selectedId && !m_suggestedTasks.isEmpty();
}

QString GoalViewModel::selectedSuggestionHint() const
{
    if (!selectedHasTaskSuggestions())
        return QString();
    const QString modelAt = m_suggestionModelLabel.isEmpty()
            ? QStringLiteral("AI")
            : m_suggestionModelLabel + (m_suggestionAt.isEmpty() ? QString() : QStringLiteral(" · ") + formatLocalTime(m_suggestionAt));
    return QStringLiteral("%1 建议的当前三日任务（%2 条），尚未采用；可以先让它为你做事，也可以忽略。")
            .arg(modelAt)
            .arg(m_suggestedTasks.size());
}

QVariantMap GoalViewModel::readDocumentFile(const QString &pathOrUrl)
{
    QVariantMap result;
    result.insert(QStringLiteral("ok"), false);
    result.insert(QStringLiteral("error"), QString());
    result.insert(QStringLiteral("title"), QString());
    result.insert(QStringLiteral("content"), QString());
    result.insert(QStringLiteral("fileName"), QString());
    result.insert(QStringLiteral("charCount"), 0);

    QString path = pathOrUrl.trimmed();
    if (path.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive)) {
        const QUrl url(path);
        if (url.isLocalFile())
            path = url.toLocalFile();
    }
    if (path.isEmpty()) {
        result.insert(QStringLiteral("error"), QStringLiteral("没有选择文件。"));
        return result;
    }
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        result.insert(QStringLiteral("error"), QStringLiteral("找不到这个文件。"));
        return result;
    }

    const QString suffix = info.suffix().toLower();
    QString text;
    QString error;
    if (suffix == QStringLiteral("docx")) {
        text = extractDocxText(path, &error);
    } else {
        // v0.14：先看文件头。改了扩展名的图片/PDF/压缩包等不能当文本导入
        // （此前一个不含 NUL 的 PDF 改名 .txt 会被当文本收进来）。
        QByteArray head;
        {
            QFile probe(path);
            if (probe.open(QIODevice::ReadOnly))
                head = probe.read(16);
        }
        const QString binary = binaryFileKind(head);
        if (!binary.isEmpty()) {
            const QString what = suffix.isEmpty() ? QStringLiteral("这个文件")
                                                  : QStringLiteral("这个 .%1 文件").arg(suffix);
            result.insert(QStringLiteral("error"),
                          QStringLiteral("%1实际是 %2，不是纯文本，无法当作文本导入；只支持 .txt / .md / .markdown / .docx 文档。")
                              .arg(what, binary));
            return result;
        }
        if (!isTextSuffix(suffix)) {
            const QString why = suffix.isEmpty()
                    ? QStringLiteral("这个文件没有扩展名，无法判断类型")
                    : QStringLiteral("不支持 .%1 文件").arg(suffix);
            result.insert(QStringLiteral("error"),
                          QStringLiteral("%1；只支持 .txt / .md / .markdown / .docx 文档（图片、PDF、压缩包等二进制文件不能导入）。")
                              .arg(why));
            return result;
        }
        if (info.size() > kMaxImportFileBytes) {
            result.insert(QStringLiteral("error"),
                          QStringLiteral("文件太大（最多 2 MB），请精简到 20000 字以内再导入。"));
            return result;
        }
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            result.insert(QStringLiteral("error"),
                          QStringLiteral("打不开这个文件：%1").arg(file.errorString()));
            return result;
        }
        const QByteArray bytes = file.read(kMaxImportFileBytes + 1);
        file.close();
        if (bytes.size() > kMaxImportFileBytes) {
            result.insert(QStringLiteral("error"),
                          QStringLiteral("文件太大（最多 2 MB），请精简到 20000 字以内再导入。"));
            return result;
        }
        if (!decodeTextBytes(bytes, &text, &error)) {
            result.insert(QStringLiteral("error"), error);
            return result;
        }
    }

    if (!error.isEmpty()) {
        result.insert(QStringLiteral("error"), error);
        return result;
    }
    text = text.trimmed();
    if (text.isEmpty()) {
        result.insert(QStringLiteral("error"), QStringLiteral("这个文件里没有可用的文字。"));
        return result;
    }
    if (text.size() > kMaxContentChars) {
        result.insert(QStringLiteral("error"),
                      QStringLiteral("文档正文太长（%1 字，最多 %2 字），请精简后再导入。")
                          .arg(text.size())
                          .arg(kMaxContentChars));
        return result;
    }

    QString title = info.completeBaseName().trimmed();
    if (title.isEmpty())
        title = QStringLiteral("未命名目标");
    if (title.size() > kMaxTitleChars)
        title = title.left(kMaxTitleChars);

    result.insert(QStringLiteral("ok"), true);
    result.insert(QStringLiteral("title"), title);
    result.insert(QStringLiteral("content"), text);
    result.insert(QStringLiteral("fileName"), info.fileName());
    result.insert(QStringLiteral("charCount"), text.size());
    return result;
}

bool GoalViewModel::saveDocument(int id, const QString &title, int kind,
                                 const QString &content, const QString &sourceName)
{
    if (m_reviewing) {
        setError(QStringLiteral("AI 正在过目文档，请稍候再保存。"));
        return false;
    }
    if (kind != StageGoal && kind != OutlookGoal) {
        setError(QStringLiteral("目标类型无效：只能是阶段目标或展望目标。"));
        return false;
    }
    const QString cleanContent = content.trimmed();
    if (cleanContent.isEmpty()) {
        setError(QStringLiteral("先写下目标的内容。"));
        return false;
    }
    if (cleanContent.size() > kMaxContentChars) {
        setError(QStringLiteral("内容有点长，最多 %1 个字。").arg(kMaxContentChars));
        return false;
    }
    QString cleanTitle = title.simplified().trimmed();
    const bool titleWasBlank = cleanTitle.isEmpty();
    if (cleanTitle.isEmpty())
        cleanTitle = deriveTitle(cleanContent);
    if (cleanTitle.size() > kMaxTitleChars) {
        setError(QStringLiteral("标题有点长，最多 %1 个字。").arg(kMaxTitleChars));
        return false;
    }
    const QString cleanSource = normalizedSourceName(sourceName);
    m_keptManualTimeDoc = 0;

    QString error;
    if (id == 0) {
        GoalDocument doc;
        doc.title = cleanTitle;
        doc.kind = kind;
        doc.content = cleanContent;
        doc.sourceName = cleanSource;
        doc.titleGenerated = titleWasBlank; // 标题留空 → 占位标题，等 AI 读完生成（用户改标题后清掉）
        const qint64 newId = m_store.create(doc, &error);
        if (newId < 0) {
            setError(error);
            return false;
        }
        m_selectedId = newId;
        clearDiffState();
        ++m_diffSerial;
        refresh();
        m_notice = QStringLiteral("已保存，新目标文档已建立。");
        emit changed();
        return true;
    }

    const GoalDocument *beforeRow = findRow(id);
    if (beforeRow == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    const GoalDocument before = *beforeRow;
    const bool contentChanged = before.kind != kind || before.title != cleanTitle
            || before.content != cleanContent;
    const bool hadReview = !before.aiReview.isEmpty();
    const bool hadOldTasks = !before.lastTasksJson.isEmpty(); // v0.21（B2）：有上次 AI 任务集 → 可做差分
    const bool hadFlow = !before.flowJson.isEmpty()
            || (m_stageQuestionsDocId == id && m_stageFlowState == QStringLiteral("questions"));
    const bool hadCompletion = !before.completionJson.isEmpty() || hadFlow;
    // 编辑时用户把标题留空（titleWasBlank）→ 与新建一致：占位标题、title_generated=1（等 AI 读完生成并显示提示）。
    if (!m_store.update(id, cleanTitle, kind, cleanContent, cleanSource, &error, titleWasBlank)) {
        setError(error);
        return false;
    }
    if (!contentChanged) {
        m_selectedId = id;
        refresh();
        m_notice = QStringLiteral("已保存修改。");
        emit changed();
        return true;
    }
    // v0.20（用户口径：不要“过时”概念，改了目标就更新）：
    // 旧反馈 / 旧完成标准与问答 / 进行中的判定草稿 / 待决定的任务建议全部作废（清库），不展示旧内容。
    // v0.27（口径 A）：用户在「时间节点」卡手填的节点在阶段目标上保留；AI 反馈/标准/问答仍照常清。
    const bool manualTimeKept = (kind == StageGoal && before.timeManual);
    m_store.clearDerived(id);
    clearSuggestionMemory();
    clearDiffState();
    ++m_diffSerial;
    m_stageFlowState = QStringLiteral("idle");
    m_stageQuestions.clear();
    m_stageQuestionsDocId = 0;
    m_completionDraft.clear();
    m_stageAnswers.clear();
    if (!manualTimeKept)
        m_calendarDismissed.remove(id);
    m_clearedCompletionDoc = hadCompletion ? id : 0;
    m_keptManualTimeDoc = manualTimeKept ? id : 0;
    m_selectedId = id;
    refresh();
    if (m_memory) {
        if (const GoalDocument *d = findRow(id))
            syncGoalMemories(*d);
    }
    // v0.21（B2）：之前让 AI 看过（有反馈 / 有上次 AI 任务集）→ 自动走差分探针：
    //   变化大 → 全量重问（反馈+建议，走同意门）；变化小 → 差分卡待确认。
    // 只做过「完成判定」提问（尚无反馈）→ 自动重新起草问题；从没让 AI 看过 → 不自动调用 AI。
    bool autoStarted = false;
    if (hadReview || hadOldTasks)
        autoStarted = startDiffFlow(id);
    else if (hadFlow && kind == StageGoal)
        autoStarted = requestStageCompletion(id);
    if (autoStarted)
        return true; // requestReview 已清掉提示并发出 changed（界面显示“AI 正在过目…”）
    if (m_error.isEmpty()) {
        QString n = QStringLiteral("已保存修改。");
        if (hadCompletion)
            n += QStringLiteral("内容变了，旧的完成标准与问答已清空；需要时请重新点「判定完成标准（AI 提问）」。");
        else if (hadReview)
            n += QStringLiteral("旧反馈已清空，可以重新让 AI 过目。");
        if (manualTimeKept)
            n += QStringLiteral("你手动设的时间节点已保留。");
        m_notice = n;
    }
    m_clearedCompletionDoc = 0;
    m_keptManualTimeDoc = 0;
    emit changed();
    return true;
}

bool GoalViewModel::removeDocument(int id)
{
    if (m_reviewing) {
        setError(QStringLiteral("AI 正在过目文档，请稍候再删除。"));
        return false;
    }
    if (findRow(id) == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    QString error;
    if (!m_store.remove(id, &error)) {
        setError(error);
        return false;
    }
    // 删掉的是有建议的文档 → 建议作废（避免内存里的建议与已删文档错位）。
    if (m_suggestionDocId == id) {
        m_suggestedTasks.clear();
    ++m_suggestionSerial;
        m_suggestionDocId = 0;
        m_suggestionModelLabel.clear();
        m_suggestionAt.clear();
        m_suggestionSignature.clear();
    }
    if (m_diffDocId == id) {
        clearDiffState();
        ++m_diffSerial;
    }
    if (m_quickGoalId == id) {
        clearQuickSuggestions();
        m_quickError.clear();
        m_quickNotice.clear();
    }
    // v0.20：删掉目标时，由它自动派生的长期记忆也一并清掉（用户手写的记忆不动）。
    if (m_memory) {
        const QString keyBase = QStringLiteral("goal:%1:").arg(id);
        m_memory->removeAuto(keyBase + QStringLiteral("answers"));
        m_memory->removeAuto(keyBase + QStringLiteral("completed"));
        m_memory->removeAuto(keyBase + QStringLiteral("archived"));
    }
    if (m_selectedId == id)
        m_selectedId = 0;
    refresh();
    m_notice = QStringLiteral("已删除。");
    emit changed();
    return true;
}

QString GoalViewModel::buildReviewPrompt(const GoalDocument &doc) const
{
    const QString kindText = doc.kind == OutlookGoal
            ? QStringLiteral("展望目标（未来几年的长期方向与展望）")
            : QStringLiteral("阶段目标（一段时间内要达成的具体结果）");
    const QString titleText = doc.title.trimmed().isEmpty()
            ? QStringLiteral("（还没有标题）")
            : doc.title;
    QString prompt = QStringLiteral("目标类型：%1\n标题：%2\n\n目标正文：\n%3")
            .arg(kindText, titleText, doc.content);
    // v0.25：「增强」经用户确认并入的参考文本（旧目标正文/标准/问答），只作背景参考，不改当前目标正文。
    if (!doc.referenceText.trimmed().isEmpty()) {
        prompt += QStringLiteral("\n\n【增强参考：用户确认并入的旧目标正文、标准与问答，只作背景参考，当前目标以本文档正文为准】\n")
                + doc.referenceText;
    }
    // v0.20：长期记忆库 + 日历里的重要日期，一并给 AI 参考（只含用户自己给过的信息；没有就不加这段）。
    const QString memory = buildMemoryDigest();
    if (!memory.isEmpty()) {
        prompt += QStringLiteral("\n\n【长期记忆：用户过去自己写下的目标、决定、偏好、日期与已完成的记录。"
                                 "只作参考，不要编造更多，不要在回复里逐条复述】\n")
                + memory;
    }
    prompt += QStringLiteral("\n\n请只输出一个 JSON 对象。");
    return prompt;
}

bool GoalViewModel::requestReview(int id)
{
    if (m_reviewing) {
        setError(QStringLiteral("上一份文档还在让 AI 过目，请稍候。"));
        return false;
    }
    const GoalDocument *found = findRow(id);
    if (found == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    const GoalDocument doc = *found; // 之后会重建 documents，先拷贝所需字段
    // v0.21（复核 P1-3）：重新让 AI 过目 → 旧的待确认差分卡作废（与待决定建议互斥）。
    if (m_hasPendingDiff || m_diffDocId == id || !doc.pendingDiffJson.isEmpty()) {
        clearDiffState();
        ++m_diffSerial;
    }
    if (!doc.pendingDiffJson.isEmpty())
        m_store.savePendingDiff(id, QString());
    QJsonObject systemMessage;
    systemMessage.insert(QStringLiteral("role"), QStringLiteral("system"));
    systemMessage.insert(
        QStringLiteral("content"),
        QStringLiteral("你是一个克制、如实的个人目标阅读助手。用户会给你一份「阶段目标」或「展望目标」文档（类型、标题、正文）。"
                       "你是指导者（coach）不是教课老师：不提问、不考查用户的知识点/学科内容；只就目标本身给判断与建议。"
                       "不生成自测题、不做任何知识点测试；本软件是指导工具，不是学习/授课工具。"
                       "只依据文档与（若有）用户自己给过的「长期记忆」，不编造用户没写的信息；长期记忆只作参考，不要在回复里逐条复述。"
                       "不奉承、不用口号、不称呼用户；不要用 Markdown 语法。\n"
                       "只输出一个 JSON 对象（不要任何解释、不要代码围栏），格式：\n"
                       "{\"title\":\"...\",\"review\":\"...\",\"tasks\":[\"...\",\"...\"]}\n"
                       "字段要求：\n"
                       "- title：一份中文目标标题，不超过 20 字，准确概括目标核心（例如「每天 60 个雅思单词 · 30 天」这类清楚、可认得出的短标题）；不要口号、不要引号。\n"
                       "- review：用中文写成 3 个短段，约 200–400 字，段与段之间用空行分隔（不要用 Markdown 标题/加粗/列表）：\n"
                       "  1. 用一两句话复述你理解到的目标核心；\n"
                       "  2. 指出含糊、缺少可检验标准、时间范围不清或前后不一致的地方（没有就直说）；\n"
                       "  3. 提出 1–3 个最值得补充的问题或修改建议。\n"
                       "  阶段目标重点看范围、期限和完成标准；展望目标重点看方向、长期含义和边界，不要求它现在就可执行。\n"
                       "- tasks：3–6 条、只面向当前这个三日周期（接下来三天）的具体任务，短小、可当天完成、动词开头，每条不超过 40 字。"
                       "只看当前周期的最重要的一小步，不要写整个长期计划的阶段清单；例如目标「考雅思」→「背单词 60 个」「背模板 9 个」这类。"
                       "不要加编号、不要称呼、不要重复任务。"));
    // v0.25：新目标撞已归档检查——本地粗筛最像的 ≤2 篇已归档阶段目标（排除已处理过的 id 与当前待答提问），
    // 搭这一次本来就有的过目请求让 AI 顺手判 similarArchived，不额外多发一次 API 请求。
    // 无候选时提示词与旧版逐字节一致；AI 返回的相似候选 id 只接受本轮真正发给它的候选，防幻觉 id。
    m_reviewingSimilarIds.clear();
    QString sysText = systemMessage.value(QStringLiteral("content")).toString();
    QString userText = buildReviewPrompt(doc);
    if (doc.kind == StageGoal && doc.similarPendingId == 0) {
        const SimilarHandledIds handled = parseSimilarHandledIds(doc.similarHandledIds);
        const QSet<QString> targetTokens = similarityTokens(doc.title + QLatin1Char(' ') + doc.title
                                                             + QLatin1Char(' ') + doc.content);
        struct Cand { double score; qint64 id; };
        QVector<Cand> ranked;
        for (const GoalDocument &c : m_rows) {
            if (c.archivedAt.isEmpty() || c.kind != StageGoal || c.id == doc.id
                || handled.user.contains(static_cast<int>(c.id))
                || handled.autoIds.contains(static_cast<int>(c.id)))
                continue;
            const QSet<QString> ct = similarityTokens(c.title + QLatin1Char(' ') + c.title
                                                     + QLatin1Char(' ') + c.content);
            int shared = 0;
            const double score = similarityOverlapScore(targetTokens, ct, shared);
            if (shared >= 4 && score >= 0.15)
                ranked.append({score, c.id});
        }
        std::sort(ranked.begin(), ranked.end(), [](const Cand &a, const Cand &b) {
            if (qAbs(a.score - b.score) > 1e-9)
                return a.score > b.score;
            return a.id > b.id;
        });
        QStringList candBlocks;
        for (int i = 0; i < ranked.size() && m_reviewingSimilarIds.size() < 2; ++i) {
            const GoalDocument *c = findRow(ranked.at(i).id);
            if (!c || c->archivedAt.isEmpty())
                continue;
            m_reviewingSimilarIds.append(static_cast<int>(c->id));
            QString snippet = c->content.simplified();
            if (snippet.size() > 400)
                snippet = snippet.left(400) + QStringLiteral("…");
            candBlocks << QStringLiteral("- id=%1 标题：《%2》 正文摘要：%3")
                                  .arg(c->id).arg(c->title, snippet);
        }
        if (!candBlocks.isEmpty()) {
            sysText += QStringLiteral(
                "\n补充任务（相似旧目标核对）：下方用户消息末尾列出最多 2 份「已归档旧目标」。只有当当前目标与其中某一份明显是同一件事"
                "/同一场考试同一科（例如上次没考好准备再来一轮、同一科目备考）时，才在 JSON 顶层额外带字段 "
                "\"similarArchived\":{\"id\":<旧目标id>,\"reason\":\"一句话说明哪里像\"}；否则 \"similarArchived\":null。"
                "不确定或只是泛泛同类（如不同考试、不同语言考试）→ null。不要编造候选之外的 id。原有 title/review/tasks 字段照常输出。");
            userText += QStringLiteral("\n\n【已归档旧目标候选（仅用于相似核对，不要复述进 review 正文）】\n")
                    + candBlocks.join(QLatin1Char('\n'))
                    + QStringLiteral("\n请只输出一个包含 title、review、tasks 以及 similarArchived 字段的 JSON 对象。");
        }
    }
    return postAi(doc, QStringLiteral("review"), sysText, userText);
}

bool GoalViewModel::postAi(const GoalDocument &doc, const QString &mode,
                           const QString &systemPrompt, const QString &userPrompt)
{
    const ProviderConfig provider = m_settings->activeProviderConfig();
    if (provider.id.isEmpty() || provider.apiKey.isEmpty()) {
        setError(QStringLiteral("还没有可用的模型：请先到「设置 → 模型」添加并启用一个提供商（含 API Key），再让 AI 过目。"));
        return false;
    }
    QString baseUrl = provider.baseUrl.trimmed();
    while (baseUrl.endsWith(QLatin1Char('/')))
        baseUrl.chop(1);
    if (baseUrl.endsWith(QStringLiteral("/chat/completions")))
        baseUrl.chop(QStringLiteral("/chat/completions").size());
    const QUrl url(baseUrl + QStringLiteral("/chat/completions"));
    if (!url.isValid() || url.host().isEmpty()) {
        setError(QStringLiteral("模型地址无效：请到「设置 → 模型」检查 API 地址（应以 http:// 或 https:// 开头）。"));
        return false;
    }
    m_reviewing = true;
    m_reviewMode = mode;
    if (mode != QStringLiteral("finalize")) {
        m_reviewingCompletionQuestions.clear();
        m_reviewingCompletionAnswers.clear();
    }
    m_reviewingId = doc.id;
    m_reviewingRevision = doc.revision;
    // 只有“标题由 AI 生成 / 标题真的空 / 留空保存的占位（titleGenerated）”才允许 AI 替换标题。
    m_reviewingTitleWasEmpty = doc.titleGenerated || doc.title.trimmed().isEmpty();
    m_reviewingSignature = goalReviewSignature(doc.kind, doc.title, doc.content);
    m_reviewingModelLabel = provider.name + QStringLiteral(" · ") + provider.model;
    m_error.clear();
    m_notice.clear();
    rebuildDocuments();
    emit changed();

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
    // deepseek-flash 这类带推理的模型会把 reasoning_tokens 计入 max_tokens；给足余量防 JSON 被截断。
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
    m_reply = m_net->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(m_reply, &QNetworkReply::finished, this, &GoalViewModel::onReplyFinished);
    return true;
}

bool GoalViewModel::dispatchStoppedFor(const GoalDocument &doc) const
{
    if (doc.timeKind != QStringLiteral("exam"))
        return false;
    const QDate d = QDate::fromString(doc.timeDate, Qt::ISODate);
    return d.isValid() && todayDate() > d;
}

QVariantMap GoalViewModel::parseCompletion(const QJsonObject &obj)
{
    QVariantMap out;
    const QJsonObject c = obj.value(QStringLiteral("completion")).toObject();
    QVariantList criteria;
    for (const QJsonValue &v : c.value(QStringLiteral("criteria")).toArray()) {
        if (!v.isString())
            continue;
        const QString t = v.toString().simplified();
        if (t.isEmpty() || t.size() > 60 || criteria.contains(t))
            continue;
        criteria.append(t);
        if (criteria.size() >= 8)
            break;
    }
    QString kind = c.value(QStringLiteral("timeKind")).toString().trimmed();
    if (kind != QStringLiteral("exam") && kind != QStringLiteral("checkpoint"))
        kind = QStringLiteral("none");
    QString date = c.value(QStringLiteral("timeDate")).toString().trimmed();
    if (!QDate::fromString(date, Qt::ISODate).isValid())
        date = QStringLiteral("");   // 不要用 clear()：会把 QString 变成 null → 绑进 NOT NULL 列失败（真机 20:40 踩到）
    out.insert(QStringLiteral("criteria"), criteria);
    out.insert(QStringLiteral("timeKind"), kind);
    out.insert(QStringLiteral("timeDate"), date);
    // v0.16：AI 给的日历标记短名（如「考研」「四级」），仅用于征求用户同意后标记；AI 不自行标记。
    QString calTitle = c.value(QStringLiteral("calendarTitle")).toString().simplified();
    if (calTitle.size() > 60)
        calTitle = calTitle.left(60);
    if (calTitle.isNull())
        calTitle = QStringLiteral("");
    out.insert(QStringLiteral("calendarTitle"), calTitle);
    return out;
}

QVariantList GoalViewModel::parseQuestions(const QJsonObject &obj)
{
    // v0.16：仿 DSH ask_user_question 结构：{id, header, question, options:[{label, description}], multi_select}
    // 推荐选项按 DSH 约定：label 末尾带「（推荐）/(Recommended)」→ 去掉后缀并标记 recommended=true。
    QVariantList out;
    QSet<QString> seenIds;
    static const QRegularExpression recSuffix(
        QStringLiteral("\\s*(?:\\(推荐\\)|（推荐）|\\([Rr]ecommended\\)|（[Rr]ecommended）)\\s*$"));
    for (const QJsonValue &v : obj.value(QStringLiteral("questions")).toArray()) {
        if (!v.isObject())
            continue;
        const QJsonObject q = v.toObject();
        // 兼容旧 {text, options:[string]} 与新 {question, options:[{label,description}]}。
        QString question = q.value(QStringLiteral("question")).toString().simplified();
        if (question.isEmpty())
            question = q.value(QStringLiteral("text")).toString().simplified();
        if (question.isEmpty())
            continue;
        QString header = q.value(QStringLiteral("header")).toString().simplified();
        if (header.size() > 20)
            header = header.left(20);
        QString id = q.value(QStringLiteral("id")).toString().trimmed();
        if (id.isEmpty())
            id = QStringLiteral("q%1").arg(out.size() + 1);
        while (seenIds.contains(id))
            id += QStringLiteral("_");
        const bool multi = q.value(QStringLiteral("multi_select")).toBool(false)
                || q.value(QStringLiteral("multiSelect")).toBool(false);
        QVariantList options;
        QStringList labels;
        for (const QJsonValue &o : q.value(QStringLiteral("options")).toArray()) {
            QString label;
            QString desc;
            if (o.isString()) {
                label = o.toString().simplified();
            } else if (o.isObject()) {
                const QJsonObject oo = o.toObject();
                label = oo.value(QStringLiteral("label")).toString().simplified();
                desc = oo.value(QStringLiteral("description")).toString().simplified();
            } else {
                continue;
            }
            bool recommended = false;
            if (recSuffix.match(label).hasMatch()) {
                recommended = true;
                label = label.remove(recSuffix).trimmed();
            }
            if (label.isEmpty() || label.size() > 30 || labels.contains(label))
                continue;
            if (desc.size() > 90)
                desc = desc.left(90);
            QVariantMap om;
            om.insert(QStringLiteral("label"), label);
            om.insert(QStringLiteral("description"), desc);
            om.insert(QStringLiteral("recommended"), recommended);
            options.append(om);
            labels.append(label);
            if (options.size() >= 6)
                break;
        }
        if (options.size() < 2)
            continue;
        QVariantMap m;
        m.insert(QStringLiteral("id"), id);
        m.insert(QStringLiteral("header"), header);
        m.insert(QStringLiteral("question"), question);
        m.insert(QStringLiteral("text"), question); // 兼容旧字段名
        m.insert(QStringLiteral("options"), options);
        m.insert(QStringLiteral("multiSelect"), multi);
        out.append(m);
        seenIds.insert(id);
        if (out.size() >= 4)
            break;
    }
    return out;
}

bool GoalViewModel::requestStageCompletion(int id)
{
    if (m_reviewing) {
        setError(QStringLiteral("上一份文档还在让 AI 读取，请稍候。"));
        return false;
    }
    const GoalDocument *found = findRow(id);
    if (found == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    const GoalDocument doc = *found;
    if (doc.kind != StageGoal) {
        setError(QStringLiteral("完成判定只针对阶段目标；展望目标请用「让 AI 过目」。"));
        return false;
    }
    // v0.21（复核 P1-3）：重新发起完成判定 → 待确认的差分卡作废（互斥）。
    if (m_hasPendingDiff || m_diffDocId == id || !doc.pendingDiffJson.isEmpty()) {
        clearDiffState();
        ++m_diffSerial;
    }
    if (!doc.pendingDiffJson.isEmpty())
        m_store.savePendingDiff(id, QString());
    m_stageFlowState = QStringLiteral("idle");
    m_stageQuestions.clear();
    m_stageQuestionsDocId = 0;
    m_completionDraft.clear();
    m_stageAnswers.clear();
    m_calendarDismissed.remove(id);
    m_store.setCalendarDismissed(id, false); // v0.25：重走判定 → 清掉落库的「暂不标记」，允许新考试日重新提议
    m_store.saveFlow(id, QString()); // v0.19：重新发起一次 → 丢弃旧问答草稿
    const QString sys = QStringLiteral(
        "你是一个克制的个人目标**指导者（coach）**，不是教课老师：绝不提问、考查或测试用户的知识点/学科内容；你只引导用户把自己的想法说清楚。"
        "用户给你一份「阶段目标」文档。这一步不给任务，而是先设计『怎样才算这个阶段目标完成』的判定标准，并向用户提出最多 4 个有界确认问题。"
        "提问只问**用户自己的想法、偏好、边界与决定**（例如「你更看重速度还是正确率？」「这个阶段对你而言怎样才算够？」「你能接受的最晚日期？」），"
        "选项代表用户的不同选择/立场，不是知识答案；不要问正文已写明的。"
        "只依据文档与（若有）用户自己给过的「长期记忆」，不编造用户没写的信息；长期记忆只作参考，不要逐条复述。"
        "不奉承、不用口号、不用 Markdown。只输出一个 JSON 对象（不要解释、不要代码围栏）：\n"
        "{\"completion\":{\"criteria\":[\"...\"],\"timeKind\":\"exam|checkpoint|none\",\"timeDate\":\"YYYY-MM-DD 或空\",\"calendarTitle\":\"短名或空\"},"
        "\"questions\":[{\"id\":\"q1\",\"header\":\"完成标准\",\"question\":\"...\",\"options\":[{\"label\":\"...（推荐）\",\"description\":\"一句话说明取舍\"},{\"label\":\"...\",\"description\":\"...\"}],\"multi_select\":false}]}\n"
        "若 timeKind=exam 且日期明确，给 calendarTitle（≤20 字短名，如「考研」「四级」「雅思」），供征求用户同意后标记到日历；你不要自行标记、绝不删除任何已有日历标记。\n"
        "criteria：3–6 条结果/证据式完成标准（如「官方考试达到 X 分」「项目通过验收清单并演示」「产出 Y 文档/作品」「连续 N 天完成 Z 动作」），每条≤60 字。"
        "不生成自测题、不考查/测试任何知识点；完成标准只描述用户可自证或外部可验的结果与证据，由用户自行举证/确认，软件不出题、不判知识掌握。"
        "考试相关（考研/四六级/雅思等）timeKind=exam，并尽量从正文推断考试日期填 timeDate（推断不出留空，并在 questions 里问）；非考试用 checkpoint 或 none。"
        "questions：0–4 个（形式像向用户发起一组有界提问）：每个问题有 id、header（≤12 字短标签，如「完成标准」「期限」）、question（一句话）、options（2–6 个选项，每个含 label≤20 字 + description 一句话说明取舍/影响）；"
        "若有一项你推荐，把它放第一个并在 label 末尾加「（推荐）」；需要多选时 multi_select=true（默认 false）。"
        "问题只问用户的想法/偏好/边界/决定（不考知识点）；不要输出 tasks/review/title。");
    const QString user = buildReviewPrompt(doc)
            + QStringLiteral("\n\n请先只输出 completion 与 questions，不要输出 tasks/review/title。");
    return postAi(doc, QStringLiteral("completion"), sys, user);
}

bool GoalViewModel::submitStageAnswers(const QVariantMap &answers)
{
    if (m_reviewing) {
        setError(QStringLiteral("上一份文档还在让 AI 读取，请稍候。"));
        return false;
    }
    // v0.15 审查 P1：AI 可能返回 0 个问题（正文已写明）；只要 flow 处于 questions 且属于当前文档就允许提交（空答案集）。
    if (m_stageFlowState != QStringLiteral("questions") || m_stageQuestionsDocId <= 0
            || m_stageQuestionsDocId != m_selectedId) {
        setError(QStringLiteral("当前没有待提交的完成判定流程。"));
        return false;
    }
    const GoalDocument *found = findRow(m_stageQuestionsDocId);
    if (found == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    const GoalDocument doc = *found;
    m_stageAnswers = answers;
    QString qa;
    for (int i = 0; i < m_stageQuestions.size(); ++i) {
        const QVariantMap q = m_stageQuestions.at(i).toMap();
        const QString qid = q.value(QStringLiteral("id")).toString();
        // 新结构：answers[qid] = {selected:[labels], custom:"..."}；兼容旧结构 answers[i] = "文本"。
        QVariant v = answers.value(qid);
        if (!v.isValid())
            v = answers.value(QString::number(i));
        QStringList selected;
        QString custom;
        if (v.typeId() == QMetaType::QVariantMap) {
            const QVariantMap am = v.toMap();
            for (const QVariant &s : am.value(QStringLiteral("selected")).toList())
                selected << s.toString();
            custom = am.value(QStringLiteral("custom")).toString().trimmed();
        } else if (v.typeId() == QMetaType::QStringList) {
            selected = v.toStringList();
        } else {
            custom = v.toString().trimmed();
        }
        QString a = selected.join(QStringLiteral("、"));
        if (!custom.isEmpty())
            a += (a.isEmpty() ? QString() : QStringLiteral("；")) + QStringLiteral("补充：") + custom;
        qa += QStringLiteral("Q%1%2：%3\nA%1：%4\n")
                  .arg(i + 1)
                  .arg(q.value(QStringLiteral("header")).toString().isEmpty()
                               ? QString()
                               : QStringLiteral("（") + q.value(QStringLiteral("header")).toString() + QStringLiteral("）"),
                       q.value(QStringLiteral("question")).toString(),
                       a.isEmpty() ? QStringLiteral("（跳过）") : a);
    }
    const QString draftJson = QString::fromUtf8(
        QJsonDocument::fromVariant(m_completionDraft).toJson(QJsonDocument::Compact));
    const QString sys = QStringLiteral(
        "你是一个克制的个人目标**指导者（coach）**，不是教课老师：不提问/考查用户的知识点；只就目标本身给判断与建议。"
        "用户已回答你上一轮的确认问题（那些问题问的是用户的想法/偏好/决定）。现在输出最终 JSON（不要解释、不要代码围栏、不用 Markdown）：\n"
        "{\"title\":\"...\",\"review\":\"...\",\"completion\":{\"criteria\":[\"...\"],\"timeKind\":\"exam|checkpoint|none\",\"timeDate\":\"YYYY-MM-DD 或空\",\"calendarTitle\":\"短名或空\"},\"tasks\":[\"...\"]}\n"
        "若 exam 且日期明确给 calendarTitle（≤20 字短名），供征求用户同意后标记日历；不自行标记、不删除已有标记。\n"
        "completion 结合用户回答定稿（criteria 3–6 条可检验、每条≤60 字；考试类 timeKind=exam 并填考试日期）。"
        "criteria 只写结果/证据（官方成绩、项目验收、产出物、连续行为记录），不生成自测题、不考查知识点。"
        "title ≤20 字概括核心；review 中文 3 短段约 200–400 字（复述核心／含糊与缺标准处／1–3 个补充建议），段间空行。"
        "tasks 3–6 条、只面向当前三日周期、短小可当天完成、动词开头、每条≤40 字、不编号不重复。");
    const QString user = buildReviewPrompt(doc)
            + QStringLiteral("\n\ncompletion 草案：\n") + draftJson
            + QStringLiteral("\n\n用户对确认问题的回答：\n") + qa
            + QStringLiteral("\n请输出最终 JSON（title/review/completion/tasks）。");
    m_reviewingCompletionQuestions = m_stageQuestions;
    m_reviewingCompletionAnswers = answers;
    return postAi(doc, QStringLiteral("finalize"), sys, user);
}

bool GoalViewModel::confirmStageCompletion()
{
    if (m_reviewing) {
        setError(QStringLiteral("AI 正在过目文档，请稍候再操作。"));
        return false;
    }
    const GoalDocument *doc = findRow(m_selectedId);
    if (doc == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    if (doc->completionJson.isEmpty()) {
        setError(QStringLiteral("还没有完成标准可确认。"));
        return false;
    }
    QString err;
    if (!m_store.saveCompletion(doc->id, doc->revision, doc->completionJson, true,
                                doc->timeKind, doc->timeDate, &err)) {
        setError(err);
        return false;
    }
    const qint64 docId = doc->id;
    refresh();
    if (m_memory) {
        if (const GoalDocument *d = findRow(docId))
            syncGoalMemories(*d);
    }
    setNotice(QStringLiteral("完成标准已确认。"));
    emit changed();
    return true;
}

bool GoalViewModel::selectedCompleted() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc && !doc->completedAt.isEmpty();
}

QString GoalViewModel::selectedCompletedLabel() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc ? formatLocalTime(doc->completedAt) : QString();
}

bool GoalViewModel::stageHasCompletion() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc && !doc->completionJson.isEmpty();
}

bool GoalViewModel::stageCompletionSkipped() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    if (doc == nullptr || !doc->completionConfirmed || doc->completionJson.isEmpty())
        return false;
    const QJsonObject obj = QJsonDocument::fromJson(doc->completionJson.toUtf8()).object();
    return obj.value(QStringLiteral("criteria")).toArray().isEmpty();
}

bool GoalViewModel::completeStage()
{
    if (m_reviewing) {
        setError(QStringLiteral("AI 正在过目文档，请稍候再操作。"));
        return false;
    }
    const GoalDocument *doc = findRow(m_selectedId);
    if (doc == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    if (doc->kind != StageGoal) {
        setError(QStringLiteral("只有阶段目标可以标记完成；展望目标要拆成阶段后再逐阶段完成。"));
        return false;
    }
    if (!doc->completedAt.isEmpty()) {
        setNotice(QStringLiteral("本阶段已标记为完成。"));
        emit changed();
        return true;
    }
    // v0.18（用户口径）：是否完成由用户直接点击确认——不强制标准、不要证据、不考知识点；
    // 若没有标准或跳过了标准（空标准），由用户自己对完成/未完成负责。
    QString err;
    if (!m_store.markCompleted(doc->id, utcNowIso(), &err)) {
        setError(err);
        return false;
    }
    const qint64 docId = doc->id;
    refresh();
    if (m_memory) {
        if (const GoalDocument *d = findRow(docId))
            syncGoalMemories(*d);
    }
    m_error.clear();
    setNotice(QStringLiteral("已把本阶段标记为完成。"));
    emit changed();
    return true;
}

bool GoalViewModel::saveCustomCompletion(const QString &text)
{
    if (m_reviewing) {
        setError(QStringLiteral("AI 正在过目文档，请稍候再操作。"));
        return false;
    }
    const GoalDocument *doc = findRow(m_selectedId);
    if (doc == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    if (doc->kind != StageGoal) {
        setError(QStringLiteral("完成标准只属于阶段目标。"));
        return false;
    }
    // 自定义标准：每行一条。边界：最多 8 条、每条最多 80 字；去掉行首项目符号；重复/空行丢弃。
    QStringList lines;
    for (const QString &raw : text.split(QLatin1Char('\n'))) {
        QString line = raw.trimmed();
        while (line.startsWith(QStringLiteral("·")) || line.startsWith(QStringLiteral("-"))
               || line.startsWith(QStringLiteral("•")) || line.startsWith(QStringLiteral("*")))
            line = line.mid(1).trimmed();
        if (line.isEmpty())
            continue;
        if (line.size() > 80) {
            setError(QStringLiteral("每条完成标准最多 80 字，请精简后再保存。"));
            return false;
        }
        if (!lines.contains(line))
            lines << line;
    }
    if (lines.isEmpty()) {
        setError(QStringLiteral("还没有写标准。如果想不设标准，请点「跳过」（空标准）。"));
        return false;
    }
    if (lines.size() > 8) {
        setError(QStringLiteral("完成标准最多 8 条，请删减到 8 条以内再保存。"));
        return false;
    }
    QJsonObject obj = QJsonDocument::fromJson(doc->completionJson.toUtf8()).object();
    obj.insert(QStringLiteral("criteria"), QJsonArray::fromStringList(lines));
    const QString cj = QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    const QString tk = doc->timeKind.isEmpty() ? QStringLiteral("none") : doc->timeKind;
    QString err;
    if (!m_store.saveCompletion(doc->id, doc->revision, cj, true, tk, doc->timeDate, &err)) {
        setError(err);
        return false;
    }
    const qint64 docId = doc->id;
    refresh();
    if (m_memory) {
        if (const GoalDocument *d = findRow(docId))
            syncGoalMemories(*d);
    }
    m_error.clear();
    setNotice(QStringLiteral("已保存自定义完成标准。"));
    emit changed();
    return true;
}

bool GoalViewModel::skipStageCompletion()
{
    if (m_reviewing) {
        setError(QStringLiteral("AI 正在过目文档，请稍候再操作。"));
        return false;
    }
    const GoalDocument *doc = findRow(m_selectedId);
    if (doc == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    if (doc->kind != StageGoal) {
        setError(QStringLiteral("完成标准只属于阶段目标。"));
        return false;
    }
    QJsonObject obj = QJsonDocument::fromJson(doc->completionJson.toUtf8()).object();
    obj.insert(QStringLiteral("criteria"), QJsonArray());
    const QString cj = QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    const QString tk = doc->timeKind.isEmpty() ? QStringLiteral("none") : doc->timeKind;
    QString err;
    if (!m_store.saveCompletion(doc->id, doc->revision, cj, true, tk, doc->timeDate, &err)) {
        setError(err);
        return false;
    }
    const qint64 docId = doc->id;
    refresh();
    if (m_memory) {
        if (const GoalDocument *d = findRow(docId))
            syncGoalMemories(*d);
    }
    m_error.clear();
    setNotice(QStringLiteral("已跳过标准（空标准）：本阶段是否完成由你自己判断。"));
    emit changed();
    return true;
}

QVariantList GoalViewModel::stageQuestions() const
{
    if (m_stageQuestionsDocId != m_selectedId)
        return QVariantList();
    return m_stageQuestions;
}

bool GoalViewModel::stageHasQuestions() const
{
    return m_stageQuestionsDocId > 0 && m_stageQuestionsDocId == m_selectedId && !m_stageQuestions.isEmpty();
}

QVariantMap GoalViewModel::stageCompletion() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    if (doc == nullptr)
        return QVariantMap();
    QVariantMap m = QJsonDocument::fromJson(doc->completionJson.toUtf8()).object().toVariantMap();
    m.insert(QStringLiteral("timeKind"), doc->timeKind);
    m.insert(QStringLiteral("timeDate"), doc->timeDate);
    m.insert(QStringLiteral("confirmed"), doc->completionConfirmed);
    return m;
}

bool GoalViewModel::stageCompletionConfirmed() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc && doc->completionConfirmed;
}

bool GoalViewModel::stageDispatchStopped() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    return doc && dispatchStoppedFor(*doc);
}

QVariantMap GoalViewModel::stageCalendarProposal() const
{
    const GoalDocument *doc = findRow(m_selectedId);
    if (doc == nullptr || doc->kind != StageGoal || m_calendar == nullptr)
        return QVariantMap();
    if (doc->timeKind != QStringLiteral("exam"))
        return QVariantMap();
    const QDate d = QDate::fromString(doc->timeDate, Qt::ISODate);
    if (!d.isValid() || d < todayDate())
        return QVariantMap(); // 只提议今天或未来的考试日；已过去的考试日加了也只会报错
    if (m_calendarDismissed.contains(doc->id) || doc->calendarDismissed != 0)
        return QVariantMap();
    const QVariantMap comp =
        QJsonDocument::fromJson(doc->completionJson.toUtf8()).object().toVariantMap();
    QString title = comp.value(QStringLiteral("calendarTitle")).toString().trimmed();
    if (title.isEmpty())
        title = QStringLiteral("考试");
    // 已存在同日期同名节点 → 标记为 alreadyMarked，不再重复加。
    bool already = false;
    const QVariantList on = m_calendar->eventsOn(d.year(), d.month(), d.day());
    for (const QVariant &v : on) {
        if (v.toMap().value(QStringLiteral("title")).toString() == title) {
            already = true;
            break;
        }
    }
    QVariantMap m;
    m.insert(QStringLiteral("title"), title);
    m.insert(QStringLiteral("date"), doc->timeDate);
    m.insert(QStringLiteral("alreadyMarked"), already);
    return m;
}

bool GoalViewModel::markStageCalendar()
{
    const QVariantMap p = stageCalendarProposal();
    if (p.isEmpty()) {
        setError(QStringLiteral("当前没有可标记的考试日提议。"));
        return false;
    }
    if (p.value(QStringLiteral("alreadyMarked")).toBool()) {
        setNotice(QStringLiteral("日历上已有这个标记，未重复添加。"));
        emit changed();
        return true;
    }
    if (m_calendar == nullptr) {
        setError(QStringLiteral("日历模块不可用。"));
        return false;
    }
    // 只增不删：AI/本流程绝不删除任何已有日历标记。
    if (!m_calendar->addEvent(p.value(QStringLiteral("title")).toString(),
                              p.value(QStringLiteral("date")).toString(), 0)) {
        setError(QStringLiteral("标记日历失败：") + m_calendar->error());
        return false;
    }
    m_calendar->refresh();
    refresh();
    setNotice(QStringLiteral("已把「%1 · %2」标记到日历。").arg(p.value(QStringLiteral("title")).toString(), p.value(QStringLiteral("date")).toString()));
    emit changed();
    return true;
}

void GoalViewModel::dismissStageCalendar()
{
    if (m_selectedId > 0) {
        m_calendarDismissed.insert(m_selectedId);
        m_store.setCalendarDismissed(m_selectedId, true); // v0.25：落库，重启后不再反复问
    }
    emit changed();
}

QString GoalViewModel::truncate(const QString &text, int maxLen)
{
    const QString clean = text.simplified();
    if (clean.size() <= maxLen)
        return clean;
    return clean.left(maxLen) + QStringLiteral("…");
}

QString GoalViewModel::friendlyHttpError(int status, const QByteArray &body)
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

void GoalViewModel::onReplyFinished()
{
    QNetworkReply *reply = m_reply;
    m_reply = nullptr;
    if (!reply)
        return;

    const qint64 docId = m_reviewingId;
    const int expectedRevision = m_reviewingRevision;
    const bool titleWasEmpty = m_reviewingTitleWasEmpty;
    const QString signature = m_reviewingSignature;
    const QString modelLabel = m_reviewingModelLabel;
    const QString mode = m_reviewMode;
    m_reviewMode = QStringLiteral("review");
    const QVector<int> similarCandidateIds = m_reviewingSimilarIds;
    m_reviewingSimilarIds.clear();
    const QVariantList reviewCompletionQuestions = m_reviewingCompletionQuestions;
    const QVariantMap reviewCompletionAnswers = m_reviewingCompletionAnswers;
    m_reviewingCompletionQuestions.clear();
    m_reviewingCompletionAnswers.clear();

    const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray body = reply->readAll();
    const QString netError = reply->errorString();
    const bool netFailed = reply->error() != QNetworkReply::NoError;
    reply->deleteLater();

    // 诊断用（仅当设置环境变量时）：把原始响应落盘，便于排查真实模型返回的 JSON 格式问题。
    if (const QByteArray dbgPath = qgetenv("POSE_AI_DEBUG_FILE"); !dbgPath.isEmpty()) {
        QFile f(QString::fromLocal8Bit(dbgPath));
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            f.write(body);
    }

    QString failure;
    QString content;
    QString finishReason;
    if (status >= 200 && status < 300) {
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        if (!doc.isObject()) {
            failure = QStringLiteral("模型返回格式异常");
        } else {
            const QJsonArray choices = doc.object().value(QStringLiteral("choices")).toArray();
            if (!choices.isEmpty()) {
                const QJsonObject choice = choices.at(0).toObject();
                const QJsonObject message = choice.value(QStringLiteral("message")).toObject();
                content = message.value(QStringLiteral("content")).toString().trimmed();
                finishReason = choice.value(QStringLiteral("finish_reason")).toString();
            }
            if (content.isEmpty()) {
                failure = finishReason == QStringLiteral("length")
                        ? QStringLiteral("模型没有返回内容（推理用完了 max_tokens，回复被截断），请重试")
                        : QStringLiteral("模型没有返回内容");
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

    m_reviewing = false;
    m_reviewingId = 0;
    m_reviewingTitleWasEmpty = false;
    m_reviewingSignature.clear();

    auto clearSuggestionsIfOwned = [this, docId]() {
        // 一次新的过目失败时，旧的建议不再可信（它对应的是上一次读的内容/模型），清掉，避免被误采用。
        if (m_suggestionDocId == docId) {
            m_suggestedTasks.clear();
    ++m_suggestionSerial;
            m_suggestionDocId = 0;
            m_suggestionModelLabel.clear();
            m_suggestionAt.clear();
            m_suggestionSignature.clear();
        }
        const GoalDocument *ownerRow = findRow(docId);
        if (ownerRow && ownerRow->archivedAt.isEmpty())
            m_store.savePendingSuggestions(docId, QString());
    };
    if (!failure.isEmpty()) {
        const bool viewingOwner = (m_selectedId == docId); // refresh 自动归档后可能清掉选中，先记住用户刚才在看谁
        clearSuggestionsIfOwned();
        refresh(); // m_reviewing 已复位，补做在途期间跳过的到期自动归档
        m_notice.clear();
        m_error = viewingOwner
                ? QStringLiteral("AI 过目失败：") + failure
                : QString();
        emit changed();
        return;
    }

    // v0.15：completion 模式只产「完成标准草案 + 有界确认问题」，不写 review/标题/任务。
    if (mode == QStringLiteral("completion")) {
        const QJsonDocument pd = QJsonDocument::fromJson(content.toUtf8());
        if (!pd.isObject()) {
            const bool viewingOwner = (m_selectedId == docId);
            clearSuggestionsIfOwned();
            refresh(); // 同上：失败后补做到期自动归档
            m_notice.clear();
            m_error = viewingOwner
                    ? QStringLiteral("AI 过目失败：模型返回格式异常（不是完整的 JSON），请重试")
                    : QString();
            emit changed();
            return;
        }
        const QVariantMap draft = parseCompletion(pd.object());
        const QVariantList questions = parseQuestions(pd.object());
        const GoalDocument *curFlowDoc = findRow(docId);
        if (!curFlowDoc || !curFlowDoc->archivedAt.isEmpty()) {
            refresh();
            m_notice.clear();
            m_error = m_selectedId == docId
                    ? QStringLiteral("这份目标已归档或不存在，AI 提问草稿没有写入。") : QString();
            emit changed();
            return;
        }
        QJsonObject flowObj;
        flowObj.insert(QStringLiteral("draft"), QJsonObject::fromVariantMap(draft));
        flowObj.insert(QStringLiteral("questions"), QJsonArray::fromVariantList(questions));
        flowObj.insert(QStringLiteral("answers"), QJsonObject());
        flowObj.insert(QStringLiteral("sig"),
                       goalReviewSignature(curFlowDoc->kind, curFlowDoc->title, curFlowDoc->content));
        m_store.saveFlow(docId, QString::fromUtf8(QJsonDocument(flowObj).toJson(QJsonDocument::Compact)));
        if (m_selectedId == docId) {
            m_completionDraft = draft;
            m_stageQuestions = questions;
            m_stageQuestionsDocId = docId;
            m_stageAnswers.clear();
            m_stageFlowState = QStringLiteral("questions");
            m_error.clear();
            m_notice = questions.isEmpty()
                    ? QStringLiteral("AI 已给出完成标准草案（无需补充提问）；可直接提交回答生成任务。")
                    : QStringLiteral("AI 已给出完成标准草案与 %1 个确认问题；回答后才会生成任务。").arg(questions.size());
        }
        m_clearedCompletionDoc = 0;
        m_keptManualTimeDoc = 0;
        refresh(); // m_reviewing 已复位，在途期间跳过的到期归档在这里补做
        emit changed();
        return;
    }

    // v0.14：模型答应输出 JSON {title, review, tasks}；解析失败时：
    //  - 若整段是旧式的纯文本反馈（不是 JSON 结构），把整段当 review 保存（兼容），title/tasks 留空；
    //  - JSON 但缺少 review 字段 → 报错，不写半成品。
    // 注意：必须在截断前解析 JSON——如果先截 review 再解析，长反馈会把 JSON 截断，title/tasks 全丢。
    QJsonParseError parseError;
    QString reviewText;
    QString generatedTitle;
    QStringList tasks;
    QJsonObject resultObj;
    const QJsonDocument parsed = QJsonDocument::fromJson(content.toUtf8(), &parseError);
    if (parsed.isObject()) {
        const QJsonObject obj = parsed.object();
        resultObj = obj;
        reviewText = obj.value(QStringLiteral("review")).toString().trimmed();
        generatedTitle = cleanAiTitle(obj.value(QStringLiteral("title")).toString());
        const QJsonArray arr = obj.value(QStringLiteral("tasks")).toArray();
        for (const QJsonValue &v : arr) {
            if (!v.isString())
                continue;
            const QString t = v.toString().simplified();
            if (t.isEmpty() || t.size() > 120 || tasks.contains(t))
                continue;
            tasks << t;
            if (tasks.size() >= kMaxSuggestedTasks)
                break;
        }
        if (reviewText.isEmpty())
            failure = QStringLiteral("模型返回的 JSON 里没有 review 字段");
    } else if (content.contains(QLatin1Char('{')) ||
               content.contains(QStringLiteral("```"))) {
        // 看起来想输出 JSON 但解析失败（残缺/带代码围栏/夹解释）→ 不能把 JSON 碎片当“反馈”存下去。
        const int firstBrace = content.indexOf(QLatin1Char('{'));
        const int lastBrace = content.lastIndexOf(QLatin1Char('}'));
        QJsonParseError innerError;
        const QJsonDocument inner = (firstBrace >= 0 && lastBrace > firstBrace)
                ? QJsonDocument::fromJson(content.mid(firstBrace, lastBrace - firstBrace + 1).toUtf8(), &innerError)
                : QJsonDocument();
        if (inner.isObject()) {
            const QJsonObject obj = inner.object();
            resultObj = obj;
            reviewText = obj.value(QStringLiteral("review")).toString().trimmed();
            generatedTitle = cleanAiTitle(obj.value(QStringLiteral("title")).toString());
            const QJsonArray arr = obj.value(QStringLiteral("tasks")).toArray();
            for (const QJsonValue &v : arr) {
                if (!v.isString())
                    continue;
                const QString t = v.toString().simplified();
                if (t.isEmpty() || t.size() > 120 || tasks.contains(t))
                    continue;
                tasks << t;
                if (tasks.size() >= kMaxSuggestedTasks)
                    break;
            }
            if (reviewText.isEmpty())
                failure = QStringLiteral("模型返回的 JSON 里没有 review 字段");
        } else {
            // 真实模型（deepseek-flash）带推理：finish_reason=length 时 JSON 会在半截被截断。
            failure = finishReason == QStringLiteral("length")
                    ? QStringLiteral("模型返回格式异常（不是完整的 JSON，回复被 max_tokens 截断），请重试")
                    : QStringLiteral("模型返回格式异常（不是完整的 JSON），请重试");
        }
    } else {
        reviewText = content;
    }
    // v0.15：finalize 模式——考试日已过的阶段不再分派新任务（用户口径：系统不再主动分派）。
    // 注意：用「本次返回的最终 completion」判断过期，而不是库里旧值（旧值此时还没写回）。
    QVariantMap finalCompletion;
    bool stopped = false;
    if (mode == QStringLiteral("finalize")) {
        finalCompletion = parseCompletion(resultObj);
        const QDate d = QDate::fromString(finalCompletion.value(QStringLiteral("timeDate")).toString(), Qt::ISODate);
        stopped = finalCompletion.value(QStringLiteral("timeKind")).toString() == QStringLiteral("exam")
                && d.isValid() && todayDate() > d;
        if (stopped)
            tasks.clear();
    }
    // v0.25：口径统一——exam 已过不仅 finalize 停派，普通过目（review）同样不再给新任务建议。
    if (mode == QStringLiteral("review")) {
        const GoalDocument *d = findRow(docId);
        if (d && dispatchStoppedFor(*d)) {
            tasks.clear();
            stopped = true;
        }
    }
    if (!failure.isEmpty()) {
        const bool viewingOwner = (m_selectedId == docId); // refresh 自动归档后可能清掉选中，先记住用户刚才在看谁
        clearSuggestionsIfOwned();
        refresh(); // m_reviewing 已复位，补做在途期间跳过的到期自动归档
        m_notice.clear();
        m_error = viewingOwner
                ? QStringLiteral("AI 过目失败：") + failure
                : QString();
        emit changed();
        return;
    }
    if (reviewText.size() > kMaxReviewChars)
        reviewText = reviewText.left(kMaxReviewChars).trimmed();

    // v0.21（B2）：差分探针（mode=diff）——不直接写建议/标题；由 finishDiffReply 判定「全量重问」或「差分卡」。
    if (mode == QStringLiteral("diff")) {
        finishDiffReply(docId, expectedRevision, signature, modelLabel, reviewText, tasks, resultObj);
        return;
    }

    QString error;
    // 标题与反馈写入同一个事务（GoalStore::saveReviewWithGeneratedTitle）：
    //  - 标题要替换时：签名必须按「新标题 + 当前内容」算，否则刚生成完的反馈就被标成「可能过时」；
    //    过目期间 rev 没变（变了整个事务会被乐观锁拒绝并回滚）。
    //  - 不需要替换标题：签名沿用请求时算的（旧标题）签名。
    const GoalDocument *currentDoc = findRow(docId);
    const bool titleWillBeReplaced = titleWasEmpty && !generatedTitle.isEmpty() && currentDoc;
    const QString savedSignature = titleWillBeReplaced
            ? goalReviewSignature(currentDoc->kind, generatedTitle, currentDoc->content)
            : signature;
    const bool saved = m_store.saveReviewWithGeneratedTitle(
            docId, expectedRevision, titleWillBeReplaced ? generatedTitle : QString(),
            reviewText, modelLabel, utcNowIso(), savedSignature, &error);
    if (!saved) {
        clearSuggestionsIfOwned();
        refresh();
        m_notice.clear();
        m_error = m_selectedId == docId
                ? QStringLiteral("AI 已返回，但反馈没有写入：")
                      + (error.isEmpty() ? QStringLiteral("保存失败") : error)
                : QString();
        emit changed();
        return;
    }

    // 建议任务只进内存（不写库），等用户采用/忽略；归属到这份文档。
    m_suggestionDocId = docId;
    m_suggestedTasks = tasks;
    ++m_suggestionSerial;
    m_suggestionModelLabel = modelLabel;
    m_suggestionAt = utcNowIso();
    m_suggestionSignature = savedSignature;

    // v0.19：待决定的任务建议存成草稿（重开还呈现、重新征求同意；采用/忽略/失效时清掉）。
    {
        QJsonObject so;
        so.insert(QStringLiteral("tasks"), QJsonArray::fromStringList(tasks));
        so.insert(QStringLiteral("sig"), savedSignature);
        so.insert(QStringLiteral("model"), modelLabel);
        so.insert(QStringLiteral("at"), m_suggestionAt);
        m_store.savePendingSuggestions(docId, tasks.isEmpty()
                ? QString()
                : QString::fromUtf8(QJsonDocument(so).toJson(QJsonDocument::Compact)));
    }
    // v0.21（B2）：记住这次 AI 生成的任务集（下次改目标时差分对比的 N）；没给任务就不覆盖旧的。
    if (!tasks.isEmpty())
        rememberLastTasks(docId, tasks, savedSignature, modelLabel);

    // v0.15：finalize 模式把最终完成标准写库（未确认），并结束提问 flow。
    if (mode == QStringLiteral("finalize")) {
        const bool ownsCurrentFlow = (m_selectedId == docId && m_stageQuestionsDocId == docId);
        const bool hasCompletion = !finalCompletion.value(QStringLiteral("criteria")).toList().isEmpty();
        if (hasCompletion) {
            // v0.28：写库只用发起 finalize 时快照的问答，不受过目中切换选中目标影响。
            QJsonObject compObj = QJsonObject::fromVariantMap(finalCompletion);
            compObj.insert(QStringLiteral("questions"), QJsonArray::fromVariantList(reviewCompletionQuestions));
            compObj.insert(QStringLiteral("answers"), QJsonObject::fromVariantMap(reviewCompletionAnswers));
            const QString cj = QString::fromUtf8(QJsonDocument(compObj).toJson(QJsonDocument::Compact));
            QString cerr;
            if (!m_store.saveCompletion(docId, expectedRevision, cj, false,
                                        finalCompletion.value(QStringLiteral("timeKind")).toString(),
                                        finalCompletion.value(QStringLiteral("timeDate")).toString(), &cerr)) {
                m_error = m_selectedId == docId ? QStringLiteral("完成标准没有写入：") + cerr : QString();
                if (ownsCurrentFlow)
                    m_stageFlowState = QStringLiteral("questions");
                refresh();
                emit changed();
                return;
            }
        }
        m_store.saveFlow(docId, QString()); // 清 A 自己的进行中草稿（按 docId，不动别的目标）
        if (ownsCurrentFlow) {
            m_stageFlowState = QStringLiteral("done");
            m_stageQuestions.clear();
            m_stageQuestionsDocId = 0;
            m_stageAnswers.clear();
            m_completionDraft.clear();
        }
    }

    // v0.28：未弹卡的自动核对候选进 auto 缓存；触发提问卡的 id 等用户点三选一再进 user。
    if (mode == QStringLiteral("review")) {
        const GoalDocument *curState = findRow(docId);
        if (curState) {
            SimilarHandledIds handled = parseSimilarHandledIds(curState->similarHandledIds);
            int pendingId = 0;
            QString pendingReason;
            if (curState->similarPendingId > 0) {
                pendingId = curState->similarPendingId;
                pendingReason = curState->similarPendingReason;
            } else if (!similarCandidateIds.isEmpty()) {
                const QJsonObject sim = resultObj.value(QStringLiteral("similarArchived")).toObject();
                const int simId = sim.value(QStringLiteral("id")).toInt(0);
                if (similarCandidateIds.contains(simId)) {
                    const GoalDocument *arch = findRow(simId);
                    if (arch && !arch->archivedAt.isEmpty()) {
                        pendingId = simId;
                        pendingReason = sim.value(QStringLiteral("reason")).toString().simplified().left(200);
                    }
                }
            }
            for (int cid : similarCandidateIds) {
                if (cid > 0 && cid != pendingId)
                    handled.autoIds.insert(cid);
            }
            if (pendingId > 0)
                handled.autoIds.remove(pendingId);
            const QString handledJson = serializeSimilarHandledIds(handled.user, handled.autoIds);
            m_store.saveGoalContextState(docId, curState->referenceText, pendingId, pendingReason, handledJson);
        }
    }

    m_error.clear();
    refresh();
    if (mode == QStringLiteral("finalize") && m_memory) {
        if (const GoalDocument *d = findRow(docId))
            syncGoalMemories(*d); // 问答定稿 / 重答 → 长期记忆里的「决定」跟着更新
    }
    const bool clearedCompletionHint = (m_clearedCompletionDoc == docId);
    const bool keptManualTimeHint = (m_keptManualTimeDoc == docId);
    m_clearedCompletionDoc = 0;
    m_keptManualTimeDoc = 0;
    if (m_selectedId == docId) {
        QString n;
        if (titleWillBeReplaced)
            n += QStringLiteral("AI 已为这份目标生成标题「%1」，可以修改。").arg(generatedTitle);
        n += QStringLiteral("AI 已过目，反馈已保存。");
        if (!tasks.isEmpty())
            n += QStringLiteral("还生成了 %1 条当前周期的任务建议，等你决定是否采用。").arg(tasks.size());
        if (stopped)
            n += QStringLiteral("考试日已过，系统不再为该阶段分派新任务。");
        if (clearedCompletionHint)
            n += QStringLiteral("目标内容改过，旧的完成标准与问答已清空；需要时请重新点「判定完成标准（AI 提问）」。");
        if (keptManualTimeHint)
            n += QStringLiteral("你手动设的时间节点已保留。");
        m_notice = n;
        emit changed();
    }
}

int GoalViewModel::adoptSuggestedTasks()
{
    QVariantList all;
    for (int i = 0; i < m_suggestedTasks.size(); ++i)
        all.append(i);
    return adoptSuggestedTasks(all);
}

int GoalViewModel::adoptSuggestedTasks(const QVariantList &indices)
{
    if (!m_today) {
        setError(QStringLiteral("任务模块暂时不可用，无法加入任务。"));
        return 0;
    }
    if (m_suggestedTasks.isEmpty() || m_suggestionDocId <= 0) {
        setError(QStringLiteral("当前没有可以采用的建议任务。"));
        return 0;
    }
    if (m_today->settling()) {
        setError(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候再加入任务。"));
        return 0;
    }
    // 只在处于选中这份文档时允许采用（建议归属 m_suggestionDocId）。
    if (m_selectedId != m_suggestionDocId) {
        setError(QStringLiteral("这份建议属于另一份目标文档，请先打开对应文档再采用。"));
        return 0;
    }
    // 建议必须是对“当前版本的文档”生成的：读完后又改过正文/类型/标题（签名变化）→ 拒绝，要求重新让 AI 读。
    const GoalDocument *doc = findRow(m_suggestionDocId);
    if (!doc || goalReviewSignature(doc->kind, doc->title, doc->content) != m_suggestionSignature) {
        const qint64 staleId = m_suggestionDocId;
        m_suggestedTasks.clear();
    ++m_suggestionSerial;
        m_suggestionDocId = 0;
        m_suggestionModelLabel.clear();
        m_suggestionAt.clear();
        m_suggestionSignature.clear();
        m_store.savePendingSuggestions(staleId, QString()); // v0.19：草稿也一并清掉
        setError(QStringLiteral("这份任务建议是针对旧内容的，文档已经改过；已作废，请重新让 AI 阅读。"));
        rebuildDocuments(); // 列表上的待决定数也要随之消失
        return 0;
    }
    // 只取用户选中的若干条（去重、保序）；空选择或越界 → 拒绝。
    QStringList chosen;
    if (indices.isEmpty()) {
        setError(QStringLiteral("还没有选中任何建议任务。"));
        return 0;
    }
    for (const QVariant &v : indices) {
        bool ok = false;
        const int idx = v.toInt(&ok);
        if (!ok || idx < 0 || idx >= m_suggestedTasks.size()) {
            setError(QStringLiteral("选中的建议任务无效，请重新选择。"));
            return 0;
        }
        const QString &t = m_suggestedTasks.at(idx);
        if (!chosen.contains(t))
            chosen << t;
    }
    const int added = m_today->addAssistantTasks(chosen);
    if (added <= 0) {
        setError(m_today->error().isEmpty() ? QStringLiteral("没有加入任何任务。") : m_today->error());
        return 0;
    }
    const qint64 adoptedDoc = m_suggestionDocId;
    m_suggestedTasks.clear();
    ++m_suggestionSerial;
    m_suggestionDocId = 0;
    m_suggestionModelLabel.clear();
    m_suggestionAt.clear();
    m_suggestionSignature.clear();
    m_store.savePendingSuggestions(adoptedDoc, QString()); // v0.19：采用后清掉草稿
    m_notice = QStringLiteral("已把 %1 条任务加入当前周期，标为「助手生成」。去「任务」里完成它们。").arg(added);
    m_error.clear();
    rebuildDocuments(); // 列表卡片上的「N 条任务建议待决定」要清掉
    emit changed();
    return added;
}

void GoalViewModel::discardSuggestedTasks()
{
    if (m_suggestedTasks.isEmpty())
        return;
    const qint64 discDoc = m_suggestionDocId;
    m_suggestedTasks.clear();
    ++m_suggestionSerial;
    m_suggestionDocId = 0;
    m_suggestionModelLabel.clear();
    m_suggestionAt.clear();
    m_suggestionSignature.clear();
    m_store.savePendingSuggestions(discDoc, QString()); // v0.19：忽略后清掉草稿
    m_notice = QStringLiteral("已忽略这次的任务建议。");
    m_error.clear();
    rebuildDocuments();
    emit changed();
}


void GoalViewModel::clearSuggestionMemory()
{
    m_suggestedTasks.clear();
    ++m_suggestionSerial;
    m_suggestionDocId = 0;
    m_suggestionModelLabel.clear();
    m_suggestionAt.clear();
    m_suggestionSignature.clear();
}

// ───────────────────────── v0.21（B2）：改目标差分流程 ─────────────────────────

void GoalViewModel::rememberLastTasks(qint64 id, const QStringList &tasks, const QString &signature,
                                      const QString &modelLabel)
{
    if (id <= 0)
        return;
    QJsonObject o;
    o.insert(QStringLiteral("tasks"), QJsonArray::fromStringList(tasks));
    o.insert(QStringLiteral("sig"), signature);
    o.insert(QStringLiteral("model"), modelLabel);
    o.insert(QStringLiteral("at"), utcNowIso());
    const QString json = QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
    m_store.saveLastTasks(id, json);
    for (GoalDocument &d : m_rows) {
        if (d.id == id) {
            d.lastTasksJson = json;
            break;
        }
    }
}

void GoalViewModel::clearDiffState()
{
    m_hasPendingDiff = false;
    m_diffItems.clear();
    m_diffSummary.clear();
    m_diffJson = QJsonObject();
    m_diffDocId = 0;
}

QString GoalViewModel::buildDiffPrompt(const GoalDocument &doc, const QStringList &oldTasks) const
{
    QStringList olds;
    for (int i = 0; i < oldTasks.size(); ++i)
        olds << QStringLiteral("%1. %2").arg(i + 1).arg(oldTasks.at(i));
    QString prompt = buildReviewPrompt(doc);
    prompt += QStringLiteral("\n\n【上一次 AI 为这份目标生成的任务（共 %1 条，旧任务）】\n%2")
            .arg(oldTasks.size()).arg(olds.join(QLatin1Char('\n')));
    prompt += QStringLiteral(
        "\n\n【这一次是「改目标后的差分」】用户改了目标内容。请你按新内容重新写一段反馈，并给出这一轮的任务；同时逐条判断每个新任务与哪条旧任务相似。\n"
        "任务要求（必须遵守）：\n"
        "- 任务只写「目的 + 对象」，不写做法：不要写「手抄 / 背 / 敲 / 看几遍 / 刷几遍」这类手段词。\n"
        "- 只面向当前三日周期，短小、可当天完成，每条 ≤40 字，不编号、不重复；按新目标实际需要给 1–12 条（不要为凑数硬加）。\n"
        "- 相似判定：做的东西（目的 + 对象）一样、只是量不同也算相似（如「记住 50 个单词」≈「记住 70 个单词」；「记住这份模板」不分手抄还是背诵）。目的 + 对象都变了才算不相似。\n"
        "- matches 与 tasks 等长、逐条对应：{\"old\": 旧任务下标（从 0 起；找不到对应的旧任务写 -1）, \"similar\": true 或 false}。\n"
        "只输出一个 JSON 对象（不要解释、不要代码围栏）：\n"
        "{\"review\":\"…（按新的目标内容重写 3 段反馈，约 200–400 字，段间空行）\",\"tasks\":[\"…\"],\"matches\":[{\"old\":0,\"similar\":true}]}");
    return prompt;
}

bool GoalViewModel::startDiffFlow(qint64 id)
{
    if (m_reviewing) {
        setError(QStringLiteral("上一份文档还在让 AI 过目，请稍候。"));
        return false;
    }
    const GoalDocument *found = findRow(id);
    if (found == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    const GoalDocument doc = *found;
    QStringList oldTasks;
    if (!doc.lastTasksJson.isEmpty()) {
        const QJsonObject lo = QJsonDocument::fromJson(doc.lastTasksJson.toUtf8()).object();
        for (const QJsonValue &v : lo.value(QStringLiteral("tasks")).toArray()) {
            const QString t = v.toString().simplified();
            if (t.isEmpty() || t.size() > 120 || oldTasks.contains(t))
                continue;
            oldTasks << t;
            if (oldTasks.size() >= kMaxSuggestedTasks)
                break;
        }
    }
    if (oldTasks.isEmpty())
        return requestReview(id); // 没有旧任务基线 → 按第一次那样全量过问
    m_reviewingOldTasks = oldTasks;
    const QString sys = QStringLiteral(
        "你是一个克制、如实的个人目标阅读助手，现在在做「改目标后的差分」。用户会给你新版本的目标文档 + 上一次 AI 为它生成的任务（旧任务）。\n"
        "你是指导者（coach）不是教课老师：不提问、不考查用户的知识点；只依据文档与（若有）长期记忆，不编造。不奉承、不用 Markdown、不称呼用户。\n"
        "只输出一个 JSON 对象（不要解释、不要代码围栏），格式：\n"
        "{\"review\":\"…\",\"tasks\":[\"…\"],\"matches\":[{\"old\":0,\"similar\":true}]}\n"
        "字段要求：\n"
        "- review：中文 3 个短段（约 200–400 字，段间空行）：复述新的目标核心／含糊与缺标准处／1–3 个补充建议。\n"
        "- tasks：1–12 条、只面向当前三日周期、短小可当天完成、每条 ≤40 字、不编号不重复。**只写「目的 + 对象」，不写做法**（不写手抄/背/敲/看几遍）。\n"
        "- matches：与 tasks 等长；每项 {\"old\": 旧任务下标 0 起 或 -1, \"similar\": true|false}。相似 = 目的 + 对象一样、量不同也算；目的 + 对象都变了才 false。");
    const QString user = buildDiffPrompt(doc, oldTasks);
    return postAi(doc, QStringLiteral("diff"), sys, user);
}

void GoalViewModel::setDiffFromJson(const QJsonObject &diff)
{
    const QJsonArray oldA = diff.value(QStringLiteral("oldTasks")).toArray();
    const QJsonArray newA = diff.value(QStringLiteral("newTasks")).toArray();
    const QJsonArray ma = diff.value(QStringLiteral("matches")).toArray();
    const int N = oldA.size();
    int simCount = 0;
    m_diffItems.clear();
    for (int i = 0; i < newA.size(); ++i) {
        const QString nt = newA.at(i).toString();
        int old = -1;
        bool sim = false;
        if (i < ma.size()) {
            const QJsonObject mo = ma.at(i).toObject();
            old = mo.value(QStringLiteral("old")).toInt(-1);
            sim = mo.value(QStringLiteral("similar")).toBool(false);
        }
        if (old < 0 || old >= N) {
            old = -1;
            sim = false;
        }
        if (sim)
            ++simCount;
        QString kind, label, oldTitle;
        if (old < 0) {
            kind = QStringLiteral("add"); label = QStringLiteral("新增");
        } else {
            oldTitle = oldA.at(old).toString();
            if (!sim) { kind = QStringLiteral("replace"); label = QStringLiteral("替换"); }
            else if (nt == oldTitle) { kind = QStringLiteral("keep"); label = QStringLiteral("保留"); }
            else { kind = QStringLiteral("change"); label = QStringLiteral("改量"); }
        }
        QVariantMap item;
        item.insert(QStringLiteral("idx"), i);
        item.insert(QStringLiteral("kind"), kind);
        item.insert(QStringLiteral("kindLabel"), label);
        item.insert(QStringLiteral("oldTitle"), oldTitle);
        item.insert(QStringLiteral("newTitle"), nt);
        item.insert(QStringLiteral("selectable"), kind != QStringLiteral("keep"));
        m_diffItems.append(item);
    }
    m_diffJson = diff;
    m_hasPendingDiff = !m_diffItems.isEmpty();
    m_diffSummary = QStringLiteral("原来 %1 条 AI 任务 → 现在 %2 条；相似 %3 条。").arg(N).arg(newA.size()).arg(simCount);
}

void GoalViewModel::loadDiffFromDoc(const GoalDocument &doc, const QString &signature)
{
    Q_UNUSED(signature);
    const QJsonObject o = QJsonDocument::fromJson(doc.pendingDiffJson.toUtf8()).object();
    setDiffFromJson(o);
}

void GoalViewModel::finishDiffReply(qint64 docId, int expectedRevision, const QString &signature,
                                    const QString &modelLabel, const QString &reviewText,
                                    const QStringList &newTasksInput, const QJsonObject &resultObj)
{
    const GoalDocument *cur = findRow(docId);
    if (cur == nullptr) {
        refresh();
        m_notice.clear();
        m_error = QStringLiteral("这份目标文档已经不存在了。");
        emit changed();
        return;
    }
    // v0.25：exam 已过 → 差分同样不派新任务（反馈仍照常写回）。
    const bool examStopped = dispatchStoppedFor(*cur);
    const QStringList newTasks = examStopped ? QStringList() : newTasksInput;
    // 1) 反馈写入（不改标题；签名沿用请求时「旧标题 + 新内容」的签名）。
    QString error;
    if (!m_store.saveReviewWithGeneratedTitle(docId, expectedRevision, QString(), reviewText,
                                               modelLabel, utcNowIso(), signature, &error)) {
        refresh();
        m_notice.clear();
        m_error = m_selectedId == docId
                ? QStringLiteral("AI 已返回，但反馈没有写入：") + (error.isEmpty() ? QStringLiteral("保存失败") : error)
                : QString();
        emit changed();
        return;
    }
    const QStringList oldTasks = m_reviewingOldTasks;
    m_reviewingOldTasks.clear();
    const int N = oldTasks.size();
    const int M = newTasks.size();
    // 2) matches 合法性
    bool matchesValid = false;
    QVector<QPair<int, bool>> matches; // 旧任务下标（-1=新增）, 是否相似
    if (N > 0) {
        const QJsonArray ma = resultObj.value(QStringLiteral("matches")).toArray();
        if (ma.size() == M) {
            matchesValid = true;
            QSet<int> usedOld; // 复核 P2-6：同一旧任务不能被多条新任务重复匹配（否则相似率虚高）
            for (const QJsonValue &v : ma) {
                if (!v.isObject()) { matchesValid = false; break; }
                const QJsonObject o = v.toObject();
                const int old = o.value(QStringLiteral("old")).toInt(-99);
                bool sim = o.value(QStringLiteral("similar")).toBool(false);
                if (old < -1 || old >= N) { matchesValid = false; break; }
                if (old == -1)
                    sim = false;
                if (old >= 0) {
                    if (usedOld.contains(old)) { matchesValid = false; break; }
                    usedOld.insert(old);
                }
                matches.append(qMakePair(old, sim));
            }
        }
    }
    int simCount = 0;
    for (const auto &p : matches) if (p.second) ++simCount;
    const bool countOut = (N > 0) && ((qint64)M * 2 > (qint64)N * 3 || (qint64)M * 10 < (qint64)N * 8);
    const bool similarityLow = !matchesValid || (simCount * 2 < N);
    const bool fullReask = N == 0 || countOut || similarityLow;
    const bool clearedHint = (m_clearedCompletionDoc == docId);
    const bool keptManualTimeHint = (m_keptManualTimeDoc == docId);
    m_clearedCompletionDoc = 0;
    m_keptManualTimeDoc = 0;
    clearSuggestionMemory();

    if (fullReask) {
        // 全量重问：本次 tasks 作为新一批建议 → 同意门 → 建议卡（复用第一次的过问路径）。
        clearDiffState();
        ++m_diffSerial;
        m_store.savePendingDiff(docId, QString());
        m_suggestionDocId = docId;
        m_suggestedTasks = newTasks;
        ++m_suggestionSerial;
        m_suggestionModelLabel = modelLabel;
        m_suggestionAt = utcNowIso();
        m_suggestionSignature = signature;
        {
            QJsonObject so;
            so.insert(QStringLiteral("tasks"), QJsonArray::fromStringList(newTasks));
            so.insert(QStringLiteral("sig"), signature);
            so.insert(QStringLiteral("model"), modelLabel);
            so.insert(QStringLiteral("at"), m_suggestionAt);
            m_store.savePendingSuggestions(docId, newTasks.isEmpty()
                    ? QString()
                    : QString::fromUtf8(QJsonDocument(so).toJson(QJsonDocument::Compact)));
        }
        if (!newTasks.isEmpty())
            rememberLastTasks(docId, newTasks, signature, modelLabel);
        refresh();
        if (m_selectedId == docId) {
            QString n = QStringLiteral("目标改过了：AI 重新过目，反馈已更新。");
            if (!newTasks.isEmpty())
                n += QStringLiteral("这次给了 %1 条任务建议，等你决定是否采用。").arg(newTasks.size());
            else
                n += QStringLiteral("这次没有给出任务建议。");
            if (examStopped)
                n += QStringLiteral("考试日已过，系统不再为该阶段分派新任务。");
            if (clearedHint)
                n += QStringLiteral("旧的完成标准与问答已清空；需要时请重新点「判定完成标准（AI 提问）」。");
            if (keptManualTimeHint)
                n += QStringLiteral("你手动设的时间节点已保留。");
            m_notice = n;
        }
        m_error.clear();
        emit changed();
        return;
    }

    // 3) 小改：逐条分类，看有没有实际变化
    int changeCount = 0;
    for (int i = 0; i < M; ++i) {
        const int old = matches.at(i).first;
        const bool sim = matches.at(i).second;
        if (old < 0)
            ++changeCount;
        else if (!sim || newTasks.at(i) != oldTasks.at(old))
            ++changeCount;
    }
    if (changeCount == 0) {
        clearDiffState();
        ++m_diffSerial;
        m_store.savePendingDiff(docId, QString());
        m_store.savePendingSuggestions(docId, QString());
        refresh();
        if (m_selectedId == docId) {
            QString n = QStringLiteral("目标改过了：反馈已更新；任务没有变化。");
            if (clearedHint)
                n += QStringLiteral("旧的完成标准与问答已清空；需要时请重新点「判定完成标准（AI 提问）」。");
            if (keptManualTimeHint)
                n += QStringLiteral("你手动设的时间节点已保留。");
            m_notice = n;
        }
        m_error.clear();
        emit changed();
        return;
    }

    // 4) 写差分草稿
    QJsonObject diff;
    diff.insert(QStringLiteral("oldTasks"), QJsonArray::fromStringList(oldTasks));
    diff.insert(QStringLiteral("newTasks"), QJsonArray::fromStringList(newTasks));
    QJsonArray ma;
    for (const auto &p : matches) {
        QJsonObject mo;
        mo.insert(QStringLiteral("old"), p.first);
        mo.insert(QStringLiteral("similar"), p.second);
        ma.append(mo);
    }
    diff.insert(QStringLiteral("matches"), ma);
    diff.insert(QStringLiteral("review"), reviewText);
    diff.insert(QStringLiteral("sig"), signature);
    diff.insert(QStringLiteral("model"), modelLabel);
    diff.insert(QStringLiteral("at"), utcNowIso());
    m_store.savePendingSuggestions(docId, QString());
    m_store.savePendingDiff(docId, QString::fromUtf8(QJsonDocument(diff).toJson(QJsonDocument::Compact)));
    // 复核 P2-7：只有这个文档正被选中时才更新内存态；否则等下次 selectDocument → loadPendingFor 再载入。
    if (m_selectedId == docId) {
        setDiffFromJson(diff);
        m_diffDocId = docId;
        ++m_diffSerial;
    }
    refresh();
    if (m_selectedId == docId) {
        QString n = QStringLiteral("目标改过了：AI 对比了上次的任务，建议调整 %1 条任务，等你过目确认。").arg(changeCount);
        if (clearedHint)
            n += QStringLiteral("旧的完成标准与问答已清空；需要时请重新点「判定完成标准（AI 提问）」。");
        if (keptManualTimeHint)
            n += QStringLiteral("你手动设的时间节点已保留。");
        m_notice = n;
    }
    m_error.clear();
    emit changed();
}

bool GoalViewModel::applyDiffSelected(const QVariantList &indices)
{
    if (!hasPendingDiff()) {
        setError(QStringLiteral("当前没有待确认的任务调整。"));
        return false;
    }
    const GoalDocument *doc = findRow(m_selectedId);
    if (doc == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    const qint64 docId = doc->id;
    const QString sig = goalReviewSignature(doc->kind, doc->title, doc->content);
    if (m_diffJson.value(QStringLiteral("sig")).toString() != sig) {
        clearDiffState();
        ++m_diffSerial;
        m_store.savePendingDiff(docId, QString());
        setError(QStringLiteral("目标内容已经变了，这次任务调整作废，请重新让 AI 过目。"));
        return false;
    }
    if (!m_today) {
        setError(QStringLiteral("任务模块暂时不可用，无法改任务。"));
        return false;
    }
    if (m_today->settling()) {
        setError(QStringLiteral("正在生成 AI 日报并结束本周期，请稍候再改任务。"));
        return false;
    }
    const QJsonArray oldA = m_diffJson.value(QStringLiteral("oldTasks")).toArray();
    const QJsonArray newA = m_diffJson.value(QStringLiteral("newTasks")).toArray();
    const QJsonArray ma = m_diffJson.value(QStringLiteral("matches")).toArray();
    QSet<int> chosen;
    for (const QVariant &v : indices) {
        const int i = v.toInt();
        if (i >= 0 && i < newA.size())
            chosen.insert(i);
    }
    if (chosen.isEmpty()) {
        setError(QStringLiteral("没有勾选任何任务调整；要取消请点「取消」。"));
        return false;
    }
    QVector<DiffApplyOp> ops;
    QStringList finalTitles; // 应用后实际生效的 AI 任务集（未勾选的保持旧标题；下次差分按它做 N）
    for (int i = 0; i < newA.size(); ++i) {
        const QString nt = newA.at(i).toString();
        const QJsonObject mo = i < ma.size() ? ma.at(i).toObject() : QJsonObject();
        int old = mo.value(QStringLiteral("old")).toInt(-1);
        const bool sim = mo.value(QStringLiteral("similar")).toBool(false);
        if (old < 0 || old >= oldA.size())
            old = -1;
        if (!chosen.contains(i)) {
            if (old >= 0) {
                const QString keep = oldA.at(old).toString();
                if (!keep.isEmpty())
                    finalTitles << keep;
            }
            continue;
        }
        if (old < 0) {
            ops.append({QString(), nt});
            finalTitles << nt;
            continue;
        }
        const QString ot = oldA.at(old).toString();
        if (sim && nt == ot) {
            finalTitles << ot;
            continue; // 保留
        }
        ops.append({ot, nt});
        finalTitles << nt;
    }
    int changedCount = 0;
    if (!ops.isEmpty()) {
        // 改名 + 新增放在同一个数据库事务里：任一步失败整笔回滚，不留改了一半的任务。
        changedCount = m_today->applyDiffTasks(ops);
        if (changedCount < 0) {
            const QString why = m_today->error();
            setError(QStringLiteral("写入任务失败：") + (why.isEmpty() ? QStringLiteral("原因未知，请重试") : why));
            return false;
        }
    }
    // 应用后：上次 AI 任务集 = 实际生效的任务集（未勾选的保留旧标题）；清差分草稿。
    rememberLastTasks(docId, finalTitles, sig, m_diffJson.value(QStringLiteral("model")).toString());
    clearDiffState();
    ++m_diffSerial;
    m_store.savePendingDiff(docId, QString());
    refresh();
    m_error.clear();
    m_notice = changedCount > 0
            ? QStringLiteral("已按你的确认更新了 %1 条任务（当前周期，「助手生成」）。").arg(changedCount)
            : QStringLiteral("已确认：任务保持原样。");
    emit changed();
    return true;
}

void GoalViewModel::discardDiff()
{
    if (!hasPendingDiff())
        return;
    const qint64 docId = m_selectedId;
    clearDiffState();
    ++m_diffSerial;
    if (docId > 0)
        m_store.savePendingDiff(docId, QString());
    m_error.clear();
    m_notice = QStringLiteral("已取消这次任务调整。");
    emit changed();
}

// v0.19：把库里保存的「待决定建议」「未答完的提问+已答」带回来（用户下次打开时呈现）。
void GoalViewModel::loadPendingFor(qint64 id)
{
    const GoalDocument *doc = findRow(id);
    // ── 待决定的建议任务 ──
    clearSuggestionMemory();
    if (doc != nullptr && !doc->pendingSuggestionsJson.isEmpty()) {
        const QJsonObject o = QJsonDocument::fromJson(doc->pendingSuggestionsJson.toUtf8()).object();
        const QString sig = o.value(QStringLiteral("sig")).toString();
        if (!sig.isEmpty() && sig == goalReviewSignature(doc->kind, doc->title, doc->content)) {
            QStringList tasks;
            for (const QJsonValue &v : o.value(QStringLiteral("tasks")).toArray()) {
                const QString t = v.toString().simplified();
                if (t.isEmpty() || t.size() > 120 || tasks.contains(t))
                    continue;
                tasks << t;
                if (tasks.size() >= kMaxSuggestedTasks)
                    break;
            }
            if (!tasks.isEmpty()) {
                m_suggestionDocId = id;
                m_suggestedTasks = tasks;
                m_suggestionModelLabel = o.value(QStringLiteral("model")).toString();
                m_suggestionAt = o.value(QStringLiteral("at")).toString();
                m_suggestionSignature = sig;
            }
        }
    }
    // ── 未完成的完成判定问答（含已答）──
    m_stageFlowState = QStringLiteral("idle");
    m_stageQuestions.clear();
    m_stageQuestionsDocId = 0;
    m_completionDraft.clear();
    m_stageAnswers.clear();
    if (doc != nullptr && doc->kind == StageGoal && !doc->flowJson.isEmpty()) {
        const QJsonObject f = QJsonDocument::fromJson(doc->flowJson.toUtf8()).object();
        const QString fsig = f.value(QStringLiteral("sig")).toString();
        const bool flowValid = !fsig.isEmpty()
                && fsig == goalReviewSignature(doc->kind, doc->title, doc->content);
        const QVariantList qs = flowValid ? parseQuestions(f) : QVariantList();
        const QVariantMap draft = flowValid ? f.value(QStringLiteral("draft")).toObject().toVariantMap() : QVariantMap();
        if (flowValid && (!qs.isEmpty() || !draft.isEmpty())) {
            m_stageQuestions = qs;
            m_completionDraft = draft;
            m_stageAnswers = f.value(QStringLiteral("answers")).toObject().toVariantMap();
            m_stageQuestionsDocId = id;
            m_stageFlowState = QStringLiteral("questions");
        }
    }
    // ── v0.21（B2）：待用户确认的差分卡（签名对不上 → 作废）──
    clearDiffState();
    ++m_diffSerial;
    if (doc != nullptr && !doc->pendingDiffJson.isEmpty()) {
        if (m_suggestionDocId == id && !m_suggestedTasks.isEmpty()) {
            // 复核 P1-3：有待决定的建议时差分让位（互斥；旧版/异常残留的差分草稿清掉，避免两批任务都能应用）。
            m_store.savePendingDiff(id, QString());
        } else {
            const QJsonObject o = QJsonDocument::fromJson(doc->pendingDiffJson.toUtf8()).object();
            const QString dsig = o.value(QStringLiteral("sig")).toString();
            if (!dsig.isEmpty() && dsig == goalReviewSignature(doc->kind, doc->title, doc->content)) {
                setDiffFromJson(o);
                m_diffDocId = id;
            } else {
                m_store.savePendingDiff(id, QString());
            }
        }
    }
}

QJsonObject GoalViewModel::buildFlowJson(qint64 docId) const
{
    QJsonObject o;
    o.insert(QStringLiteral("draft"), QJsonObject::fromVariantMap(m_completionDraft));
    o.insert(QStringLiteral("questions"), QJsonArray::fromVariantList(m_stageQuestions));
    o.insert(QStringLiteral("answers"), QJsonObject::fromVariantMap(m_stageAnswers));
    // 绑定到当前文档签名：文档内容改过 → 旧草稿不再载入（避免拿旧问题问新内容）。
    if (const GoalDocument *d = findRow(docId))
        o.insert(QStringLiteral("sig"), goalReviewSignature(d->kind, d->title, d->content));
    return o;
}

QVariantMap GoalViewModel::stageSavedAnswers() const
{
    if (m_stageFlowState != QStringLiteral("questions") || m_stageQuestionsDocId <= 0
            || m_stageQuestionsDocId != m_selectedId)
        return QVariantMap();
    return m_stageAnswers;
}

bool GoalViewModel::saveStageAnswer(const QString &qid, const QVariantList &selected, const QString &custom)
{
    if (m_stageFlowState != QStringLiteral("questions") || m_stageQuestionsDocId <= 0
            || m_stageQuestionsDocId != m_selectedId)
        return false;
    bool known = false;
    for (const QVariant &qv : m_stageQuestions) {
        if (qv.toMap().value(QStringLiteral("id")).toString() == qid) {
            known = true;
            break;
        }
    }
    if (!known || qid.isEmpty())
        return false;
    QVariantMap a;
    a.insert(QStringLiteral("selected"), selected);
    a.insert(QStringLiteral("custom"), custom);
    m_stageAnswers.insert(qid, a); // 每答一题存一题
    if (const GoalDocument *doc = findRow(m_stageQuestionsDocId)) {
        const QString flow = QString::fromUtf8(QJsonDocument(buildFlowJson(doc->id)).toJson(QJsonDocument::Compact));
        m_store.saveFlow(doc->id, flow);
    }
    return true;
}

QVariantList GoalViewModel::stageAnsweredQA() const
{
    QVariantList out;
    const GoalDocument *doc = findRow(m_selectedId);
    if (doc == nullptr || doc->completionJson.isEmpty())
        return out;
    const QJsonObject obj = QJsonDocument::fromJson(doc->completionJson.toUtf8()).object();
    const QJsonArray qs = obj.value(QStringLiteral("questions")).toArray();
    const QJsonObject as = obj.value(QStringLiteral("answers")).toObject();
    for (const QJsonValue &v : qs) {
        const QJsonObject q = v.toObject();
        const QString qid = q.value(QStringLiteral("id")).toString();
        const QJsonObject a = as.value(qid).toObject();
        QStringList sel;
        for (const QJsonValue &sv : a.value(QStringLiteral("selected")).toArray())
            sel << sv.toString();
        QString txt = sel.join(QStringLiteral("、"));
        const QString custom = a.value(QStringLiteral("custom")).toString().trimmed();
        if (!custom.isEmpty())
            txt += (txt.isEmpty() ? QString() : QStringLiteral("；")) + QStringLiteral("补充：") + custom;
        QVariantMap m;
        m.insert(QStringLiteral("id"), qid);
        m.insert(QStringLiteral("header"), q.value(QStringLiteral("header")).toString());
        m.insert(QStringLiteral("question"), q.value(QStringLiteral("question")).toString());
        m.insert(QStringLiteral("answer"), txt.isEmpty() ? QStringLiteral("（跳过）") : txt);
        out.append(m);
    }
    return out;
}

bool GoalViewModel::reopenStageAnswers()
{
    if (m_reviewing) {
        setError(QStringLiteral("AI 正在读取，请稍候再试。"));
        return false;
    }
    const GoalDocument *doc = findRow(m_selectedId);
    if (doc == nullptr) {
        setError(QStringLiteral("这份目标文档已经不存在了。"));
        return false;
    }
    if (doc->kind != StageGoal) {
        setError(QStringLiteral("只有阶段目标有完成标准问答。"));
        return false;
    }
    const QJsonObject obj = QJsonDocument::fromJson(doc->completionJson.toUtf8()).object();
    const QVariantList qs = parseQuestions(obj);
    if (qs.isEmpty()) {
        setError(QStringLiteral("这份标准没有可重新回答的提问。"));
        return false;
    }
    m_stageQuestions = qs;
    m_stageQuestionsDocId = doc->id;
    m_stageAnswers = obj.value(QStringLiteral("answers")).toObject().toVariantMap();
    QVariantMap draft;
    draft.insert(QStringLiteral("criteria"), obj.value(QStringLiteral("criteria")).toVariant());
    draft.insert(QStringLiteral("timeKind"), obj.value(QStringLiteral("timeKind")).toString());
    draft.insert(QStringLiteral("timeDate"), obj.value(QStringLiteral("timeDate")).toString());
    draft.insert(QStringLiteral("calendarTitle"), obj.value(QStringLiteral("calendarTitle")).toString());
    m_completionDraft = draft;
    m_stageFlowState = QStringLiteral("questions");
    m_store.saveFlow(doc->id, QString::fromUtf8(QJsonDocument(buildFlowJson(doc->id)).toJson(QJsonDocument::Compact)));
    m_error.clear();
    setNotice(QStringLiteral("已载入上次的问题与你的回答；改完要改的那题，再提交重新生成。"));
    emit changed();
    return true;
}
