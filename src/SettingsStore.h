#pragma once

#include <QString>
#include <QVector>

// 一个大模型服务商（OpenAI 兼容接口）的本地配置。
// apiKey 只在内存中以明文存在；落盘时用 Windows DPAPI 加密成 apiKeyEnc。
struct ProviderConfig
{
    QString id;       // 稳定标识：deepseek / moonshot / ... 或 custom-xxxxxxxx
    QString name;     // 显示名，如 "DeepSeek API"
    QString baseUrl;  // 不含末尾斜杠，如 "https://api.deepseek.com/v1"
    QString model;    // 默认模型，如 "deepseek-chat"
    QString apiKey;   // 明文（仅内存）；落盘走 DPAPI
    bool builtin = false; // 仅保留字段兼容旧文件；所有提供商都可删除
};

// 设置的文件存储：settings.json（与 pose.db 同目录，可用 POSE_SETTINGS_PATH 覆盖）。
// API Key 用 Windows DPAPI（当前用户）加密后保存在 apiKeyEnc，文件里不出现明文。
class SettingsStore
{
public:
    explicit SettingsStore(const QString &filePath);

    bool open(QString *error = nullptr);
    QString filePath() const { return m_filePath; }
    QString lastError() const { return m_lastError; }

    const QVector<ProviderConfig> &providers() const { return m_providers; }
    int indexOf(const QString &id) const;
    QString apiKeyFor(const QString &id) const;
    bool hasKey(const QString &id) const;
    // 当前用于 AI 生成的提供商：优先用户选定的；否则第一个已配置 Key 的。
    QString activeId() const;
    ProviderConfig activeProvider() const;
    // 把某个已配置 Key 的提供商设为当前使用。
    bool setActive(const QString &id, QString *error = nullptr);

    // 新增或更新。更新时 apiKey 为空表示保留已存的密钥；builtin 不可通过 upsert 修改。
    bool upsert(const ProviderConfig &provider, QString *error = nullptr);
    // 删除任意提供商；删除最后一项后会保留空列表（只有文件不存在时才重新预置默认项）。
    bool remove(const QString &id, QString *error = nullptr);
    bool save(QString *error = nullptr);

private:
    void seedDefaults();
    QString encryptKey(const QString &plain) const;
    QString decryptKey(const QString &encoded) const;

    QString m_filePath;
    QVector<ProviderConfig> m_providers;
    QString m_activeId;
    mutable QString m_lastError;
};
