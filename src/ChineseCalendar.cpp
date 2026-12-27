#include "ChineseCalendar.h"

#include <QHash>
#include <QStringList>

#include "ChineseCalendarData.h"

namespace ChineseCalendar {

LunarDate lunarDate(const QDate &date)
{
    if (!date.isValid())
        return {};
    int lunarYear = ChineseCalendarData::kLunarMonths[0].startYear;
    for (int i = 0; i < ChineseCalendarData::kLunarMonthCount; ++i) {
        const auto &row = ChineseCalendarData::kLunarMonths[i];
        if (row.lunarMonth == 1)
            lunarYear = row.startYear;
        const QDate start(row.startYear, row.startMonth, row.startDay);
        const qint64 delta = start.daysTo(date);
        if (delta >= 0 && delta < row.days) {
            LunarDate result;
            result.year = lunarYear;
            result.month = row.lunarMonth;
            result.day = static_cast<int>(delta) + 1;
            result.leap = row.leap;
            return result;
        }
    }
    return {};
}

QString lunarDayName(int day)
{
    static const QStringList names = {
        QString(),        QStringLiteral("初一"), QStringLiteral("初二"), QStringLiteral("初三"),
        QStringLiteral("初四"), QStringLiteral("初五"), QStringLiteral("初六"), QStringLiteral("初七"),
        QStringLiteral("初八"), QStringLiteral("初九"), QStringLiteral("初十"), QStringLiteral("十一"),
        QStringLiteral("十二"), QStringLiteral("十三"), QStringLiteral("十四"), QStringLiteral("十五"),
        QStringLiteral("十六"), QStringLiteral("十七"), QStringLiteral("十八"), QStringLiteral("十九"),
        QStringLiteral("二十"), QStringLiteral("廿一"), QStringLiteral("廿二"), QStringLiteral("廿三"),
        QStringLiteral("廿四"), QStringLiteral("廿五"), QStringLiteral("廿六"), QStringLiteral("廿七"),
        QStringLiteral("廿八"), QStringLiteral("廿九"), QStringLiteral("三十")};
    if (day < 1 || day >= names.size())
        return QString();
    return names.at(day);
}

QString lunarMonthName(int month)
{
    static const QStringList names = {
        QString(),       QStringLiteral("正月"), QStringLiteral("二月"), QStringLiteral("三月"),
        QStringLiteral("四月"), QStringLiteral("五月"), QStringLiteral("六月"), QStringLiteral("七月"),
        QStringLiteral("八月"), QStringLiteral("九月"), QStringLiteral("十月"), QStringLiteral("冬月"),
        QStringLiteral("腊月")};
    if (month < 1 || month >= names.size())
        return QString();
    return names.at(month);
}

QString lunarText(const LunarDate &lunar)
{
    if (!lunar.valid())
        return QString();
    return QStringLiteral("农历") + (lunar.leap ? QStringLiteral("闰") : QString())
           + lunarMonthName(lunar.month) + lunarDayName(lunar.day);
}

QString solarTerm(const QDate &date)
{
    if (!date.isValid())
        return QString();
    for (int i = 0; i < ChineseCalendarData::kSolarTermCount; ++i) {
        const auto &row = ChineseCalendarData::kSolarTerms[i];
        if (row.year == date.year() && row.month == date.month() && row.day == date.day())
            return QString::fromUtf8(row.name);
    }
    return QString();
}

QString festival(const QDate &date)
{
    if (!date.isValid())
        return QString();

    // 公历固定节日
    static const QHash<int, QString> fixed = {
        {101, QStringLiteral("元旦")},   {214, QStringLiteral("情人节")},
        {308, QStringLiteral("妇女节")}, {312, QStringLiteral("植树节")},
        {401, QStringLiteral("愚人节")}, {501, QStringLiteral("劳动节")},
        {504, QStringLiteral("青年节")}, {601, QStringLiteral("儿童节")},
        {701, QStringLiteral("建党节")}, {801, QStringLiteral("建军节")},
        {910, QStringLiteral("教师节")}, {1001, QStringLiteral("国庆节")},
        {1031, QStringLiteral("万圣夜")}, {1224, QStringLiteral("平安夜")},
        {1225, QStringLiteral("圣诞节")}};
    const int md = date.month() * 100 + date.day();
    if (fixed.contains(md))
        return fixed.value(md);

    // 5 月第二个周日 / 6 月第三个周日
    if (date.month() == 5 && date.dayOfWeek() == 7 && (date.day() + 6) / 7 == 2)
        return QStringLiteral("母亲节");
    if (date.month() == 6 && date.dayOfWeek() == 7 && (date.day() + 6) / 7 == 3)
        return QStringLiteral("父亲节");

    // 农历节日
    const LunarDate lunar = lunarDate(date);
    if (!lunar.valid())
        return QString();
    const LunarDate nextDay = lunarDate(date.addDays(1));
    if (lunar.month == 12 && nextDay.valid() && nextDay.month == 1 && nextDay.day == 1)
        return QStringLiteral("除夕");
    static const QHash<int, QString> lunarFixed = {
        {101, QStringLiteral("春节")},   {115, QStringLiteral("元宵节")},
        {202, QStringLiteral("龙抬头")}, {505, QStringLiteral("端午节")},
        {707, QStringLiteral("七夕")},   {715, QStringLiteral("中元节")},
        {815, QStringLiteral("中秋节")}, {909, QStringLiteral("重阳节")},
        {1208, QStringLiteral("腊八节")}};
    const int key = lunar.month * 100 + lunar.day;
    if (lunarFixed.contains(key))
        return lunarFixed.value(key);
    return QString();
}

DayLabel secondaryLabel(const QDate &date)
{
    const QString f = festival(date);
    if (!f.isEmpty())
        return {f, QStringLiteral("festival")};
    const QString term = solarTerm(date);
    if (!term.isEmpty())
        return {term, QStringLiteral("term")};
    const LunarDate lunar = lunarDate(date);
    if (!lunar.valid())
        return {};
    if (lunar.day == 1) {
        // 初一显示月名（冬月/腊月/正月；闰月显示「闰六月」），与系统日历一致。
        QString month = lunarMonthName(lunar.month);
        if (lunar.leap)
            month = QStringLiteral("闰") + month;
        return {month, QStringLiteral("lunar")};
    }
    return {lunarDayName(lunar.day), QStringLiteral("lunar")};
}

} // namespace ChineseCalendar
