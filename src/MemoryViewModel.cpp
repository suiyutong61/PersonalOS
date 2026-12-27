#include "MemoryViewModel.h"

#include <QDate>
#include <QDateTime>
#include <QStringList>

namespace {

constexpr int kMaxTitleChars = 60;
constexpr int kMaxContentChars = 2000;
constexpr int kMaxAutoTitleChars = 120;

QString sourceLabel(const QString &source)
{
    if (source == QStringLiteral("goal_archive"))
        return QStringLiteral("目标到期归档");
    if (source == QStringLiteral("goal_complete"))
        return QStringLiteral("标记完成时自动记录");
    if (source == QStringLiteral("goal_answers"))
        return QStringLiteral("来自完成判定问答");
    // v0.22（复核 P1-3）：日历自动同步的日期记忆，来源不能显示成「你写的」。
    if (source == QStringLiteral("important_date"))
        return QStringLiteral("来自日历标记");
    return QStringLiteral("你写的");
}

} // namespace

MemoryViewModel::MemoryViewModel(const QString &dbPath, QObject *parent)
    : QObject(parent)
    , m_store(dbPath)
{
    QString error;
    if (!m_store.open(&error))
        m_storageError = error;
    refresh();
}

QString MemoryViewModel::formatLocalTime(const QString &utcIso)
{
    if (utcIso.isEmpty())
        return QString();
    const QDateTime dt = QDateTime::fromString(utcIso, Qt::ISODate);
    if (!dt.isValid())
        return utcIso;
    return dt.toLocalTime().toString(QStringLiteral("M月d日 HH:mm"));
}

QString MemoryViewModel::formatDayLabel(const QString &isoOrUtc)
{
    if (isoOrUtc.isEmpty())
        return QString();
    // happened_at 存 YYYY-MM-DD；created_at 存 UTC ISO 时间。
    QDate d = QDate::fromString(isoOrUtc.left(10), Qt::ISODate);
    if (!d.isValid())
        return isoOrUtc;
    const QDate today = QDate::currentDate();
    if (d.year() == today.year())
        return QStringLiteral("%1月%2日").arg(d.month()).arg(d.day());
    return QStringLiteral("%1年%2月%3日").arg(d.year()).arg(d.month()).arg(d.day());
}

QString MemoryViewModel::truncate(const QString &text, int maxLen)
{
    if (text.size() <= maxLen)
        return text;
    int cut = maxLen;
    if (cut > 0 && text.at(cut - 1).isHighSurrogate())
        --cut;
    return text.left(cut) + QStringLiteral("…");
}

QVariantMap MemoryViewModel::rowMap(const MemoryEntry &e)
{
    QVariantMap m;
    m.insert(QStringLiteral("id"), static_cast<int>(e.id));
    m.insert(QStringLiteral("kind"), e.kind);
    m.insert(QStringLiteral("kindLabel"), memoryKindLabel(e.kind));
    m.insert(QStringLiteral("title"), e.title);
    m.insert(QStringLiteral("content"), e.content);
    m.insert(QStringLiteral("source"), e.source);
    m.insert(QStringLiteral("sourceLabel"), sourceLabel(e.source));
    m.insert(QStringLiteral("sourceGoalId"), static_cast<int>(e.sourceGoalId));
    m.insert(QStringLiteral("isAuto"), e.source != QStringLiteral("user"));
    m.insert(QStringLiteral("canEdit"), e.source == QStringLiteral("user"));
    m.insert(QStringLiteral("happenedAt"), e.happenedAt);
    m.insert(QStringLiteral("dateLabel"), formatDayLabel(e.happenedAt.isEmpty() ? e.createdAt : e.happenedAt));
    m.insert(QStringLiteral("createdLabel"), formatLocalTime(e.createdAt));
    m.insert(QStringLiteral("updatedLabel"), formatLocalTime(e.updatedAt));
    return m;
}

void MemoryViewModel::rebuild()
{
    m_rowsVariant.clear();
    for (const MemoryEntry &e : m_rows)
        m_rowsVariant.append(rowMap(e));
}

void MemoryViewModel::refresh()
{
    QString error;
    const QVector<MemoryEntry> rows = m_store.all(&error);
    if (!error.isEmpty()) {
        m_storageError = error;
    } else {
        m_storageError.clear();
        m_rows = rows;
    }
    rebuild();
    emit changed();
}

void MemoryViewModel::clearMessages()
{
    if (m_error.isEmpty() && m_notice.isEmpty())
        return;
    m_error.clear();
    m_notice.clear();
    emit changed();
}

bool MemoryViewModel::addMemory(const QString &kind, const QString &title, const QString &content)
{
    m_error.clear();
    m_notice.clear();
    if (!memoryKindIsManual(kind)) {
        m_error = QStringLiteral("这条记忆的类型不对：只能记 决定 / 偏好 / 日期 / 记录 / 其他。");
        emit changed();
        return false;
    }
    const QString cleanTitle = title.simplified().trimmed();
    if (cleanTitle.isEmpty()) {
        m_error = QStringLiteral("先写一下要记住什么。");
        emit changed();
        return false;
    }
    if (cleanTitle.size() > kMaxTitleChars) {
        m_error = QStringLiteral("标题有点长，最多 %1 个字。").arg(kMaxTitleChars);
        emit changed();
        return false;
    }
    const QString cleanContent = content.trimmed();
    if (cleanContent.size() > kMaxContentChars) {
        m_error = QStringLiteral("内容有点长，最多 %1 个字。").arg(kMaxContentChars);
        emit changed();
        return false;
    }
    if (!m_store.isOpen()) {
        m_error = m_storageError.isEmpty() ? QStringLiteral("数据暂时不可用，没能保存。") : m_storageError;
        emit changed();
        return false;
    }
    MemoryEntry e;
    e.kind = kind;
    e.title = cleanTitle;
    e.content = cleanContent;
    e.source = QStringLiteral("user");
    e.happenedAt = QDate::currentDate().toString(Qt::ISODate);
    QString error;
    if (m_store.create(e, &error) <= 0) {
        m_error = error.isEmpty() ? QStringLiteral("保存失败，请再试一次。") : error;
        emit changed();
        return false;
    }
    m_notice = QStringLiteral("已记下。");
    refresh();
    return true;
}

bool MemoryViewModel::updateMemory(int id, const QString &kind, const QString &title, const QString &content)
{
    m_error.clear();
    m_notice.clear();
    if (!memoryKindIsManual(kind)) {
        m_error = QStringLiteral("这条记忆的类型不对：只能记 决定 / 偏好 / 日期 / 记录 / 其他。");
        emit changed();
        return false;
    }
    const QString cleanTitle = title.simplified().trimmed();
    if (cleanTitle.isEmpty()) {
        m_error = QStringLiteral("先写一下要记住什么。");
        emit changed();
        return false;
    }
    if (cleanTitle.size() > kMaxTitleChars) {
        m_error = QStringLiteral("标题有点长，最多 %1 个字。").arg(kMaxTitleChars);
        emit changed();
        return false;
    }
    const QString cleanContent = content.trimmed();
    if (cleanContent.size() > kMaxContentChars) {
        m_error = QStringLiteral("内容有点长，最多 %1 个字。").arg(kMaxContentChars);
        emit changed();
        return false;
    }
    MemoryEntry existing;
    QString error;
    if (!m_store.get(id, &existing, &error)) {
        m_error = error.isEmpty() ? QStringLiteral("这条记忆已经不存在了。") : error;
        emit changed();
        return false;
    }
    if (existing.source != QStringLiteral("user")) {
        m_error = QStringLiteral("自动保存的记忆不能改内容；可以删除，或到「目标」里改原目标。");
        emit changed();
        return false;
    }
    if (!m_store.update(id, kind, cleanTitle, cleanContent, &error)) {
        m_error = error.isEmpty() ? QStringLiteral("保存失败，请再试一次。") : error;
        emit changed();
        return false;
    }
    m_notice = QStringLiteral("已保存修改。");
    refresh();
    return true;
}

bool MemoryViewModel::removeMemory(int id)
{
    m_error.clear();
    m_notice.clear();
    if (!m_store.isOpen()) {
        m_error = m_storageError.isEmpty() ? QStringLiteral("数据暂时不可用，没能删除。") : m_storageError;
        emit changed();
        return false;
    }
    QString error;
    // v0.22（M1）：先取原条目——自动条目删除后要记「已删除指纹」（同内容不再被同步补回）。
    MemoryEntry before;
    if (!m_store.get(id, &before, &error)) {
        m_error = error.isEmpty() ? QStringLiteral("这条记忆已经不存在了。") : error;
        refresh();
        return false;
    }
    // 复核 P2-2：自动条目「删行 + 写指纹」同一事务；失败时行不会被删，UI 保持与库一致。
    const bool ok = before.sourceKey.isEmpty()
            ? m_store.remove(id, &error)
            : m_store.removeWithTombstone(id, before.sourceKey,
                                           memoryContentHash(before.title, before.content, before.happenedAt), &error);
    if (!ok) {
        m_error = error.isEmpty() ? QStringLiteral("删除失败，请再试一次。") : error;
        refresh();
        return false;
    }
    m_notice = QStringLiteral("已删除「%1」。").arg(before.title);
    refresh();
    return true;
}

int MemoryViewModel::upsertAuto(const QString &kind, const QString &title, const QString &content,
                                const QString &source, qint64 sourceGoalId,
                                const QString &sourceKey, const QString &happenedAt)
{
    if (!m_store.isOpen())
        return 0;
    MemoryEntry e;
    e.kind = kind;
    e.title = truncate(title.simplified(), kMaxAutoTitleChars);
    e.content = content;
    e.source = source;
    e.sourceGoalId = sourceGoalId;
    e.sourceKey = sourceKey;
    e.happenedAt = happenedAt;
    QString error;
    const qint64 id = m_store.upsertAuto(e, &error);
    if (id < 0) {
        m_error = error;
        return 0;
    }
    if (id == 0) {
        // 复核 P2-3：被「已删除指纹」抑制（同内容不补回）——不是错误：不动 m_error / notice，也不需要刷新。
        return 0;
    }
    m_error.clear();
    refresh();
    return static_cast<int>(id);
}

bool MemoryViewModel::removeAuto(const QString &sourceKey)
{
    if (!m_store.isOpen())
        return false;
    QString error;
    if (!m_store.removeBySourceKey(sourceKey, &error))
        return false;
    refresh();
    return true;
}

bool MemoryViewModel::hasAuto(const QString &sourceKey) const
{
    for (const MemoryEntry &e : m_rows) {
        if (e.sourceKey == sourceKey)
            return true;
    }
    return false;
}

QString MemoryViewModel::buildAiDigest(int maxEntries, int maxChars, bool excludeDates,
                                       QList<qint64> *includedIds) const
{
    if (includedIds)
        includedIds->clear();
    QStringList lines;
    int used = 0;
    for (const MemoryEntry &e : m_rows) {
        if (lines.size() >= maxEntries)
            break;
        // v0.21（复核 P1-4）：只排除日历自动派生的「日期」；手写 kind=date 仍作为普通记忆给 AI 参考。
        if (excludeDates && e.kind == QStringLiteral("date") && e.source == QStringLiteral("important_date"))
            continue;
        const QString body = truncate(e.content.simplified(), 100);
        QString line = QStringLiteral("- [%1] %2").arg(memoryKindLabel(e.kind), e.title);
        if (!body.isEmpty())
            line += QStringLiteral("：") + body;
        if (used + line.size() > maxChars)
            break;
        lines << line;
        used += line.size();
        if (includedIds)
            includedIds->append(e.id);
    }
    return lines.join(QLatin1Char('\n'));
}
