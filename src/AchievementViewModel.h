#pragma once

#include <QObject>
#include <QVariantList>
#include <QString>

// v0.21（B1）：成就模块（只读）。
// 三块：完成的任务（按三天周期标签 → 展开日志：归档任务清单 + 日报原文）、达成的目标（阶段目标完成记录 → 展开原文）、我成为了（占位）。
// 只统计已结算周期（上一个及更早的周期）；当前正在进行的周期不读取、不统计。
// 数据全部来自现有表：cycle_archive + unit_logs + goal_documents；不写任何表、不调 AI。
class AchievementViewModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int completedTaskCount READ completedTaskCount NOTIFY changed)
    Q_PROPERTY(int achievedGoalCount READ achievedGoalCount NOTIFY changed)
    Q_PROPERTY(int longTermCount READ longTermCount NOTIFY changed)
    Q_PROPERTY(QVariantList cycles READ cycles NOTIFY changed)
    Q_PROPERTY(QVariantList completedGoals READ completedGoals NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)

public:
    explicit AchievementViewModel(const QString &dbPath, QObject *parent = nullptr);
    ~AchievementViewModel() override;

    int completedTaskCount() const { return m_completedTaskCount; }
    int achievedGoalCount() const { return m_achievedGoalCount; }
    int longTermCount() const { return 0; } // 长远目标 / 我成为了：本轮占位（待定）
    QVariantList cycles() const { return m_cycles; }
    QVariantList completedGoals() const { return m_completedGoals; }
    QString error() const { return m_error; }

    Q_INVOKABLE void refresh();

signals:
    void changed();

private:
    QString m_dbPath;
    QString m_connName;
    bool m_ready = false;
    QString m_error;
    int m_completedTaskCount = 0;
    int m_achievedGoalCount = 0;
    QVariantList m_cycles;
    QVariantList m_completedGoals;
};
