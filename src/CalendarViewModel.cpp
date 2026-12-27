#include "CalendarViewModel.h"

#include <QStringList>

#include <algorithm>

#include "ChineseCalendar.h"

namespace {

struct Computed
{
    ImportantDate item;
    QDate occurrence;
    bool upcoming = false;
};

// 某个节点是否落在公历 date 这一天（按重复方式展开）：
//  - 不重复：date == 录入日期；
//  - 每年：同月同日，且不早于录入年份（2/29 只在闰年出现）；
//  - 每月：同一天，且不早于录入日期（31 号自动跳过没有 31 号的月份）；
//  - 每周：不早于录入日期，且相差天数是 7 的倍数。
bool occursOn(const ImportantDate &item, const QDate &date)
{
    if (!date.isValid() || !item.date.isValid())
        return false;
    switch (item.repeatKind) {
    case CalendarViewModel::Yearly:
        return date.year() >= item.date.year()
               && date.month() == item.date.month()
               && date.day() == item.date.day();
    case CalendarViewModel::Monthly:
        return date >= item.date && date.day() == item.date.day();
    case CalendarViewModel::Weekly:
        if (date < item.date)
            return false;
        return item.date.daysTo(date) % 7 == 0;
    default:
        return date == item.date;
    }
}

} // namespace

CalendarViewModel::CalendarViewModel(const QString &dbPath, QObject *parent)
    : QObject(parent)
    , m_store(dbPath)
{
    QString error;
    if (!m_store.open(&error))
        m_storageError = error;
    refresh();
}

QDate CalendarViewModel::today() const
{
    return m_todayOverride.isValid() ? m_todayOverride : QDate::currentDate();
}

void CalendarViewModel::setTodayForTests(const QDate &date)
{
    if (!date.isValid())
        return;
    m_todayOverride = date;
    refresh();
}

QDate CalendarViewModel::parseInputDate(const QString &text)
{
    QString s = text.trimmed();
    s.replace(QLatin1Char('/'), QLatin1Char('-'));
    s.replace(QLatin1Char('.'), QLatin1Char('-'));
    // 只接受 2026-12-22 这一种长度/写法，避免 “2026-1-2” 之类歧义。
    if (s.size() != 10)
        return QDate();
    return QDate::fromString(s, Qt::ISODate);
}

QString CalendarViewModel::weekdayLabel(const QDate &date)
{
    static const QStringList names = {
        QStringLiteral("周一"), QStringLiteral("周二"), QStringLiteral("周三"),
        QStringLiteral("周四"), QStringLiteral("周五"), QStringLiteral("周六"),
        QStringLiteral("周日")};
    if (!date.isValid())
        return QString();
    return names.at(qBound(0, date.dayOfWeek() - 1, 6));
}

QString CalendarViewModel::dateLabel(const QDate &date, const QDate &today)
{
    if (!date.isValid())
        return QString();
    if (date.year() == today.year())
        return QStringLiteral("%1月%2日").arg(date.month()).arg(date.day());
    return QStringLiteral("%1年%2月%3日").arg(date.year()).arg(date.month()).arg(date.day());
}

QString CalendarViewModel::countdownLabel(const QDate &date, const QDate &today)
{
    const qint64 days = today.daysTo(date);
    if (days == 0)
        return QStringLiteral("今天");
    if (days == 1)
        return QStringLiteral("明天");
    return QStringLiteral("还有 %1 天").arg(days);
}

QString CalendarViewModel::repeatText(int repeatKind)
{
    switch (repeatKind) {
    case Yearly:
        return QStringLiteral("每年");
    case Monthly:
        return QStringLiteral("每月");
    case Weekly:
        return QStringLiteral("每周");
    default:
        return QString();
    }
}

QDate CalendarViewModel::nextOccurrence(const ImportantDate &item, const QDate &todayDate)
{
    if (!item.date.isValid())
        return {};
    switch (item.repeatKind) {
    case Yearly: {
        // 从 max(今年, 起始年份) 起找第一个 >= 今天的同月同日；2/29 会跳到下一个闰年。
        const int startYear = qMax(todayDate.year(), item.date.year());
        for (int year = startYear; year <= startYear + 8; ++year) {
            const QDate candidate(year, item.date.month(), item.date.day());
            if (candidate.isValid() && candidate >= todayDate)
                return candidate;
        }
        return {};
    }
    case Monthly: {
        // 从 max(今年/本月, 起始年/月) 开始逐月找同一天；没有这一天的月份跳过。
        int year = qMax(todayDate.year(), item.date.year());
        int month = 1;
        if (year == todayDate.year())
            month = todayDate.month();
        if (year == item.date.year())
            month = qMax(month, item.date.month());
        for (int i = 0; i < 48; ++i) {
            const QDate candidate(year, month, item.date.day());
            if (candidate.isValid() && candidate >= todayDate && candidate >= item.date)
                return candidate;
            if (++month > 12) {
                month = 1;
                ++year;
            }
        }
        return {};
    }
    case Weekly: {
        // 从起始日期起每 7 天；起始日期在今天就取今天，在以后就取起始日期。
        if (item.date >= todayDate)
            return item.date;
        const qint64 diff = item.date.daysTo(todayDate);
        const qint64 steps = (diff + 6) / 7; // ceil(diff / 7)：>= today 的第一个同星期几
        return item.date.addDays(steps * 7);
    }
    default:
        return item.date;
    }
}

void CalendarViewModel::refresh()
{
    ++m_revision;
    m_events.clear();
    m_rows.clear();
    m_hasNext = false;
    m_nextTitle.clear();
    m_nextDateText.clear();
    m_nextCountdownText.clear();
    if (!m_store.isOpen()) {
        emit changed();
        return;
    }
    QString error;
    const QVector<ImportantDate> rows = m_store.all(&error);
    if (!error.isEmpty()) {
        m_error = error;
        emit changed();
        return;
    }
    m_rows = rows;

    const QDate todayDate = today();
    QVector<Computed> list;
    list.reserve(rows.size());
    for (const ImportantDate &item : rows) {
        Computed c;
        c.item = item;
        if (item.repeatKind == NoRepeat) {
            c.occurrence = item.date;
            c.upcoming = item.date >= todayDate;
        } else {
            c.occurrence = nextOccurrence(item, todayDate);
            if (!c.occurrence.isValid())
                continue; // 理论到不了这里（每月/每年/每周都能算出下一次）
            c.upcoming = true;
        }
        list.push_back(c);
    }

    std::sort(list.begin(), list.end(), [](const Computed &a, const Computed &b) {
        if (a.upcoming != b.upcoming)
            return a.upcoming; // 未到的在前
        if (a.occurrence != b.occurrence) {
            return a.upcoming ? (a.occurrence < b.occurrence) : (a.occurrence > b.occurrence);
        }
        return a.item.id < b.item.id;
    });

    bool nextSet = false;
    for (const Computed &c : list) {
        const QString dateText = dateLabel(c.occurrence, todayDate);
        QVariantMap row;
        row.insert(QStringLiteral("id"), static_cast<int>(c.item.id));
        row.insert(QStringLiteral("title"), c.item.title);
        row.insert(QStringLiteral("startDate"), c.item.date.toString(Qt::ISODate));
        row.insert(QStringLiteral("date"), c.occurrence.toString(Qt::ISODate));
        row.insert(QStringLiteral("dateText"), dateText);
        row.insert(QStringLiteral("weekdayText"), weekdayLabel(c.occurrence));
        // yearly 仅作旧字段兼容（true 表示“每年”）；新代码看 repeatKind / repeatText。
        row.insert(QStringLiteral("yearly"), c.item.repeatKind == Yearly);
        row.insert(QStringLiteral("repeatKind"), c.item.repeatKind);
        row.insert(QStringLiteral("repeatText"), repeatText(c.item.repeatKind));
        row.insert(QStringLiteral("upcoming"), c.upcoming);
        row.insert(QStringLiteral("daysUntil"), static_cast<int>(todayDate.daysTo(c.occurrence)));
        row.insert(QStringLiteral("countdownText"),
                   c.upcoming ? countdownLabel(c.occurrence, todayDate) : QStringLiteral("已过"));
        const bool isNext = c.upcoming && !nextSet;
        if (isNext) {
            nextSet = true;
            m_hasNext = true;
            m_nextTitle = c.item.title;
            m_nextDateText = dateText;
            m_nextCountdownText = countdownLabel(c.occurrence, todayDate);
        }
        row.insert(QStringLiteral("isNext"), isNext);
        m_events.append(row);
    }
    emit changed();
}

QVariantList CalendarViewModel::monthCells(int year, int month) const
{
    QVariantList cells;
    if (year < 1 || month < 1 || month > 12)
        return cells;
    const QDate todayDate = today();
    const QDate first(year, month, 1);
    // 周一开头：周一是 1；第一行第一格 = 本月 1 日所在周的周一（可能落在上月）。
    const QDate gridStart = first.addDays(-(first.dayOfWeek() - 1));
    cells.reserve(42);
    for (int i = 0; i < 42; ++i) {
        const QDate date = gridStart.addDays(i);
        QVariantMap cell;
        cell.insert(QStringLiteral("iso"), date.toString(Qt::ISODate));
        cell.insert(QStringLiteral("year"), date.year());
        cell.insert(QStringLiteral("month"), date.month());
        cell.insert(QStringLiteral("day"), date.day());
        cell.insert(QStringLiteral("inMonth"), date.year() == year && date.month() == month);
        cell.insert(QStringLiteral("isToday"), date == todayDate);
        cell.insert(QStringLiteral("isWeekend"), date.dayOfWeek() >= 6);
        const auto label = ChineseCalendar::secondaryLabel(date);
        cell.insert(QStringLiteral("label"), label.text);
        cell.insert(QStringLiteral("labelKind"), label.kind);
        int count = 0;
        for (const ImportantDate &item : m_rows) {
            if (occursOn(item, date))
                ++count;
        }
        cell.insert(QStringLiteral("eventCount"), count);
        cells.append(cell);
    }
    return cells;
}

QVariantList CalendarViewModel::eventsOn(int year, int month, int day) const
{
    QVariantList out;
    if (year < 1 || month < 1 || month > 12 || day < 1 || day > 31)
        return out;
    const QDate date(year, month, day);
    if (!date.isValid())
        return out;
    const QDate todayDate = today();
    for (const ImportantDate &item : m_rows) {
        if (!occursOn(item, date))
            continue;
        const bool upcoming = date >= todayDate;
        QVariantMap row;
        row.insert(QStringLiteral("id"), static_cast<int>(item.id));
        row.insert(QStringLiteral("title"), item.title);
        // v0.20：用户录入的起始日期（重复节点展开到某一天时，date 是当天 occurrence，startDate 才是原始日期）。
        row.insert(QStringLiteral("startDate"), item.date.toString(Qt::ISODate));
        row.insert(QStringLiteral("date"), date.toString(Qt::ISODate));
        row.insert(QStringLiteral("dateText"), dateLabel(date, todayDate));
        row.insert(QStringLiteral("weekdayText"), weekdayLabel(date));
        row.insert(QStringLiteral("yearly"), item.repeatKind == Yearly);
        row.insert(QStringLiteral("repeatKind"), item.repeatKind);
        row.insert(QStringLiteral("repeatText"), repeatText(item.repeatKind));
        row.insert(QStringLiteral("upcoming"), upcoming);
        row.insert(QStringLiteral("daysUntil"), static_cast<int>(todayDate.daysTo(date)));
        row.insert(QStringLiteral("countdownText"),
                   upcoming ? countdownLabel(date, todayDate) : QStringLiteral("已过"));
        row.insert(QStringLiteral("isNext"), false);
        out.append(row);
    }
    return out;
}

QVariantMap CalendarViewModel::dayInfo(int year, int month, int day) const
{
    QVariantMap info;
    const QDate date(year, month, day);
    if (!date.isValid())
        return info;
    const QDate todayDate = today();
    const LunarDate lunar = ChineseCalendar::lunarDate(date);
    const QString festival = ChineseCalendar::festival(date);
    const QString term = ChineseCalendar::solarTerm(date);
    const auto label = ChineseCalendar::secondaryLabel(date);

    info.insert(QStringLiteral("iso"), date.toString(Qt::ISODate));
    info.insert(QStringLiteral("year"), date.year());
    info.insert(QStringLiteral("month"), date.month());
    info.insert(QStringLiteral("day"), date.day());
    info.insert(QStringLiteral("dateText"), dateLabel(date, todayDate));
    info.insert(QStringLiteral("weekdayText"), weekdayLabel(date));
    info.insert(QStringLiteral("festival"), festival);
    info.insert(QStringLiteral("solarTerm"), term);
    info.insert(QStringLiteral("lunarText"), ChineseCalendar::lunarText(lunar));
    info.insert(QStringLiteral("label"), label.text);
    info.insert(QStringLiteral("labelKind"), label.kind);
    info.insert(QStringLiteral("isToday"), date == todayDate);
    info.insert(QStringLiteral("isPast"), date < todayDate);

    QStringList parts;
    if (!festival.isEmpty())
        parts << festival;
    if (!term.isEmpty() && term != festival)
        parts << term;
    const QString lunarText = ChineseCalendar::lunarText(lunar);
    if (!lunarText.isEmpty())
        parts << lunarText;
    info.insert(QStringLiteral("detail"), parts.join(QStringLiteral(" · ")));
    return info;
}

bool CalendarViewModel::addEvent(const QString &title, const QString &dateText, int repeatKind)
{
    m_error.clear();
    m_notice.clear();
    const QString cleanTitle = title.trimmed();
    if (cleanTitle.isEmpty()) {
        m_error = QStringLiteral("先写一下这是什么日子。");
        emit changed();
        return false;
    }
    if (cleanTitle.size() > 60) {
        m_error = QStringLiteral("名称有点长，最多 60 个字。");
        emit changed();
        return false;
    }
    const QDate date = parseInputDate(dateText);
    if (!date.isValid()) {
        m_error = QStringLiteral("日期格式不对，请写成 2026-12-22 这样。");
        emit changed();
        return false;
    }
    if (repeatKind < NoRepeat || repeatKind > Weekly) {
        m_error = QStringLiteral("重复方式无效。");
        emit changed();
        return false;
    }
    if (!m_store.isOpen()) {
        m_error = m_storageError.isEmpty() ? QStringLiteral("数据暂时不可用，没能保存。")
                                           : m_storageError;
        emit changed();
        return false;
    }
    const QDate todayDate = today();
    if (repeatKind == NoRepeat && date < todayDate) {
        // 不重复的标记只加在今天或之后；重复节点允许从过去的起始日期开始（下一次自动算到今天之后）。
        m_error = QStringLiteral("这个日期已经过去了，不能标记。");
        emit changed();
        return false;
    }
    QString error;
    const qint64 id = m_store.add(cleanTitle, date, repeatKind, &error);
    if (id <= 0) {
        m_error = error.isEmpty() ? QStringLiteral("保存失败，请再试一次。") : error;
        emit changed();
        return false;
    }
    m_notice = QStringLiteral("已标记「%1」。").arg(cleanTitle);
    refresh();
    return true;
}

bool CalendarViewModel::updateEvent(int id, const QString &title, const QString &dateText,
                                    int repeatKind)
{
    m_error.clear();
    m_notice.clear();
    const QString cleanTitle = title.trimmed();
    if (cleanTitle.isEmpty()) {
        m_error = QStringLiteral("先写一下这是什么日子。");
        emit changed();
        return false;
    }
    if (cleanTitle.size() > 60) {
        m_error = QStringLiteral("名称有点长，最多 60 个字。");
        emit changed();
        return false;
    }
    const QDate date = parseInputDate(dateText);
    if (!date.isValid()) {
        m_error = QStringLiteral("日期格式不对，请写成 2026-12-22 这样。");
        emit changed();
        return false;
    }
    if (repeatKind < NoRepeat || repeatKind > Weekly) {
        m_error = QStringLiteral("重复方式无效。");
        emit changed();
        return false;
    }
    bool exists = false;
    for (const ImportantDate &item : m_rows) {
        if (item.id == id) {
            exists = true;
            break;
        }
    }
    if (!exists) {
        m_error = QStringLiteral("这条时间节点已经不存在了。");
        emit changed();
        return false;
    }
    if (!m_store.isOpen()) {
        m_error = m_storageError.isEmpty() ? QStringLiteral("数据暂时不可用，没能保存。")
                                           : m_storageError;
        emit changed();
        return false;
    }
    // 修改已有标记不再限制“日期必须 >= 今天”：已有的事实可以改标题/改日期（包括把它改到过去）。
    QString error;
    if (!m_store.update(id, cleanTitle, date, repeatKind, &error)) {
        m_error = error.isEmpty() ? QStringLiteral("保存失败，请再试一次。") : error;
        emit changed();
        return false;
    }
    m_notice = QStringLiteral("已修改「%1」。").arg(cleanTitle);
    refresh();
    return true;
}

bool CalendarViewModel::removeEvent(int id)
{
    m_error.clear();
    m_notice.clear();
    if (!m_store.isOpen()) {
        m_error = m_storageError.isEmpty() ? QStringLiteral("数据暂时不可用，没能删除。")
                                           : m_storageError;
        emit changed();
        return false;
    }
    QString removedTitle;
    for (const ImportantDate &item : m_rows) {
        if (item.id == id) {
            removedTitle = item.title;
            break;
        }
    }
    QString error;
    if (!m_store.remove(id, &error)) {
        m_error = error.isEmpty() ? QStringLiteral("删除失败，请再试一次。") : error;
        emit changed();
        return false;
    }
    m_notice = removedTitle.isEmpty() ? QStringLiteral("已删除。")
                                      : QStringLiteral("已删除「%1」。").arg(removedTitle);
    refresh();
    return true;
}

void CalendarViewModel::clearMessages()
{
    if (m_error.isEmpty() && m_notice.isEmpty())
        return;
    m_error.clear();
    m_notice.clear();
    emit changed();
}
