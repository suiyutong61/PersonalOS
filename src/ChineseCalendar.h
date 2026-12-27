#pragma once

#include <QDate>
#include <QString>

// 农历 / 二十四节气 / 常见节日（只用于日历格子里的“小字”，不影响任何任务/结算逻辑）。
// 数据范围：2020-01-01 .. 2040-12-31；超出范围时农历小字为空、节气/节日仍按公历尽量显示。
struct LunarDate
{
    int year = 0;
    int month = 0; // 1..12
    int day = 0;   // 1..30
    bool leap = false;
    bool valid() const { return year > 0 && month >= 1 && day >= 1; }
};

namespace ChineseCalendar {

LunarDate lunarDate(const QDate &date);
QString lunarDayName(int day);
QString lunarMonthName(int month);
QString lunarText(const LunarDate &lunar); // 农历冬月十四 / 农历闰六月初一

QString solarTerm(const QDate &date); // 大雪 / 冬至 / 小寒…
QString festival(const QDate &date);  // 元旦 / 圣诞节 / 春节 / 除夕…

struct DayLabel
{
    QString text;
    QString kind; // festival | term | lunar | 空
};

// 日历格子里的小字：节日 > 节气 > 农历初一显示月名（冬月/腊月/闰六月）> 农历日（初二…三十）。
DayLabel secondaryLabel(const QDate &date);

} // namespace ChineseCalendar
