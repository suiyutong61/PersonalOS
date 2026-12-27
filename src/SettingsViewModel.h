#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include "SettingsStore.h"

// 稳健性：服务端若在报错 message 里回显用户的 API Key（部分中转网关会这么干），拼进界面错误前必须把 Key 隐去。
inline QString redactApiKeysForUi(const QString &text, const QStringList &extraSecrets)
{
    QString out = text;
    for (const QString &raw : extraSecrets) {
        const QString key = raw.trimmed();
        if (key.size() < 4)
            continue;
        if (out.contains(key))
            out.replace(key, QStringLiteral("******"));
    }
    return out;
}

class QNetworkAccessManager;
class QNetworkReply;

// 「设置」模块的视图模型：
//  - providers：提供商列表（名称 / 地址 / 模型 / 是否已配置 Key / 是否内置）；
//  - 编辑态：beginEdit(id) / beginAdd() 进入，saveEdit() 保存，cancelEdit() 放弃；
//  - testConnection()：用 OpenAI 兼容的 GET {baseUrl}/models 实测地址与 Key，结果写 testState/testMessage；
//  - removeProvider(id) 删除；所有提供商（含预置项）都可删，删光后保留空列表。
class SettingsViewModel : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantList providers READ providers NOTIFY providersChanged)
    Q_PROPERTY(QString configPath READ configPath CONSTANT)
    Q_PROPERTY(QString dataDir READ dataDir CONSTANT)
    Q_PROPERTY(QString dbPath READ dbPath CONSTANT)
    Q_PROPERTY(QString editingId READ editingId NOTIFY editingChanged)
    Q_PROPERTY(QString editingName READ editingName WRITE setEditingName NOTIFY editingChanged)
    Q_PROPERTY(QString editingBaseUrl READ editingBaseUrl WRITE setEditingBaseUrl NOTIFY editingChanged)
    Q_PROPERTY(QString editingModel READ editingModel WRITE setEditingModel NOTIFY editingChanged)
    Q_PROPERTY(QString editingKey READ editingKey WRITE setEditingKey NOTIFY editingChanged)
    Q_PROPERTY(bool editingHasKey READ editingHasKey NOTIFY editingChanged)
    Q_PROPERTY(QString testState READ testState NOTIFY testChanged)
    Q_PROPERTY(QString testMessage READ testMessage NOTIFY testChanged)
    Q_PROPERTY(QString error READ error NOTIFY messageChanged)
    Q_PROPERTY(QString notice READ notice NOTIFY messageChanged)
    Q_PROPERTY(QString storageError READ storageError NOTIFY storageErrorChanged)
    Q_PROPERTY(QString activeProviderId READ activeProviderId NOTIFY providersChanged)
    Q_PROPERTY(QString activeProviderName READ activeProviderName NOTIFY providersChanged)
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(QStringList testedModels READ testedModels NOTIFY testChanged)

public:
    SettingsViewModel(const QString &settingsPath, const QString &dbPath, QObject *parent = nullptr);
    ~SettingsViewModel() override;

    QVariantList providers() const { return m_providers; }
    QString configPath() const { return m_store.filePath(); }
    QString dataDir() const;
    QString dbPath() const { return m_dbPath; }
    QString editingId() const { return m_editingId; }
    QString editingName() const { return m_editingName; }
    QString editingBaseUrl() const { return m_editingBaseUrl; }
    QString editingModel() const { return m_editingModel; }
    QString editingKey() const { return m_editingKey; }
    bool editingHasKey() const { return m_editingHasKey; }
    QString testState() const { return m_testState; }
    QString testMessage() const { return m_testMessage; }
    QString error() const { return m_error; }
    QString notice() const { return m_notice; }
    QString storageError() const { return m_storageError; }
    QString activeProviderId() const { return m_store.activeId(); }
    QString activeProviderName() const;
    QString appVersion() const;
    QStringList testedModels() const { return m_testedModels; }
    // 给「复盘」的日报生成用：包含明文 Key 的当前提供商配置（不暴露给 QML）。
    ProviderConfig activeProviderConfig() const { return m_store.activeProvider(); }

    void setEditingName(const QString &value);
    void setEditingBaseUrl(const QString &value);
    void setEditingModel(const QString &value);
    void setEditingKey(const QString &value);

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void beginEdit(const QString &id);
    Q_INVOKABLE void beginAdd();
    Q_INVOKABLE void cancelEdit();
    Q_INVOKABLE bool saveEdit();
    Q_INVOKABLE bool removeProvider(const QString &id);
    Q_INVOKABLE bool setActiveProvider(const QString &id);
    Q_INVOKABLE void testConnection();
    Q_INVOKABLE void resetTest();
    Q_INVOKABLE void openConfigFile();
    Q_INVOKABLE void openDataFolder();
    // v0.20（五.4）：数据备份 / 导出。
    //  - backupDatabase：把 pose.db 整份做成一份干净副本（VACUUM INTO，目标已存在则覆盖）；
    //  - exportDataJson：把全部数据表导出成一个可读 JSON（目标/记忆/任务/日报/归档/日历/周期状态）；
    //    API Key 在 settings.json（加密）里，不在数据库里，因此不会进备份/导出。
    Q_INVOKABLE bool backupDatabase(const QString &path);
    Q_INVOKABLE bool exportDataJson(const QString &path);
    Q_INVOKABLE void clearMessages();

signals:
    void providersChanged();
    void editingChanged();
    void testChanged();
    void messageChanged();
    void storageErrorChanged();

private:
    void rebuildProviders();
    void finishTest(const QString &state, const QString &message);
    void setError(const QString &message);

    SettingsStore m_store;
    QString m_dbPath;
    QNetworkAccessManager *m_net = nullptr;
    QNetworkReply *m_pendingReply = nullptr;
    QVariantList m_providers;
    QString m_editingId;
    QString m_editingName;
    QString m_editingBaseUrl;
    QString m_editingModel;
    QString m_editingKey;
    bool m_editingHasKey = false;
    QString m_testState = QStringLiteral("idle");
    QString m_testMessage;
    QStringList m_testedModels;
    QString m_error;
    QString m_notice;
    QString m_storageError;
};
