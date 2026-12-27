#include "SettingsStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSaveFile>

#ifdef Q_OS_WIN
#include <windows.h>
#include <wincrypt.h>
#endif

namespace {

QString normalizedUrl(QString url)
{
    url = url.trimmed();
    while (url.endsWith(QLatin1Char('/')))
        url.chop(1);
    return url;
}

} // namespace

SettingsStore::SettingsStore(const QString &filePath)
    : m_filePath(filePath)
{
}

QString SettingsStore::encryptKey(const QString &plain) const
{
    if (plain.isEmpty())
        return QString();
#ifdef Q_OS_WIN
    const QByteArray bytes = plain.toUtf8();
    DATA_BLOB in{};
    in.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(bytes.constData()));
    in.cbData = static_cast<DWORD>(bytes.size());
    DATA_BLOB out{};
    // 只允许当前 Windows 用户解密；不弹任何系统 UI。
    if (!CryptProtectData(&in, L"POSE API Key", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        return QString();
    }
    const QByteArray encoded(reinterpret_cast<const char *>(out.pbData),
                             static_cast<int>(out.cbData));
    LocalFree(out.pbData);
    return QString::fromLatin1(encoded.toBase64());
#else
    Q_UNUSED(plain)
    return QString();
#endif
}

QString SettingsStore::decryptKey(const QString &encoded) const
{
    if (encoded.isEmpty())
        return QString();
#ifdef Q_OS_WIN
    const QByteArray bytes = QByteArray::fromBase64(encoded.toLatin1());
    if (bytes.isEmpty())
        return QString();
    DATA_BLOB in{};
    in.pbData = reinterpret_cast<BYTE *>(const_cast<char *>(bytes.constData()));
    in.cbData = static_cast<DWORD>(bytes.size());
    DATA_BLOB out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &out)) {
        return QString();
    }
    const QByteArray plain(reinterpret_cast<const char *>(out.pbData),
                           static_cast<int>(out.cbData));
    LocalFree(out.pbData);
    return QString::fromUtf8(plain);
#else
    Q_UNUSED(encoded)
    return QString();
#endif
}

void SettingsStore::seedDefaults()
{
    m_providers.clear();
    // 默认只预置常用的 OpenAI 兼容 API 提供商；都需要用户自己填 Key 才算“已配置”。
    m_providers.append({QStringLiteral("deepseek"), QStringLiteral("DeepSeek API"),
                        QStringLiteral("https://api.deepseek.com/v1"),
                        QStringLiteral("deepseek-flash"), QString(), false});
    m_providers.append({QStringLiteral("moonshot"), QStringLiteral("Kimi（Moonshot）"),
                        QStringLiteral("https://api.moonshot.cn/v1"),
                        QStringLiteral("moonshot-v1-8k"), QString(), false});
    m_providers.append({QStringLiteral("dashscope"), QStringLiteral("通义千问（百炼）"),
                        QStringLiteral("https://dashscope.aliyuncs.com/compatible-mode/v1"),
                        QStringLiteral("qwen-plus"), QString(), false});
    m_providers.append({QStringLiteral("zhipu"), QStringLiteral("智谱 GLM"),
                        QStringLiteral("https://open.bigmodel.cn/api/paas/v4"),
                        QStringLiteral("glm-4-flash"), QString(), false});
}

bool SettingsStore::open(QString *error)
{
    m_lastError.clear();
    const QFileInfo info(m_filePath);
    if (!QDir().mkpath(info.absolutePath())) {
        m_lastError = QStringLiteral("无法创建设置目录：%1").arg(info.absolutePath());
        if (error)
            *error = m_lastError;
        return false;
    }

    if (!info.exists() || info.size() == 0) {
        seedDefaults();
        if (!save(error))
            return false;
        return true;
    }

    QFile file(m_filePath);
    if (!file.open(QIODevice::ReadOnly)) {
        m_lastError = QStringLiteral("读取设置失败：%1").arg(file.errorString());
        if (error)
            *error = m_lastError;
        return false;
    }
    const QByteArray raw = file.readAll();
    file.close();

    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        // 文件损坏：不覆盖原文件，也不让应用启动失败；先按默认列表显示，下次保存时才重写。
        seedDefaults();
        m_lastError = QStringLiteral("设置文件格式异常，已按默认列表显示。");
        if (error)
            *error = m_lastError;
        return true;
    }

    const QJsonArray array = doc.object().value(QStringLiteral("providers")).toArray();
    m_activeId = doc.object().value(QStringLiteral("activeProvider")).toString();
    m_providers.clear();
    for (const QJsonValue &value : array) {
        const QJsonObject item = value.toObject();
        ProviderConfig p;
        p.id = item.value(QStringLiteral("id")).toString();
        p.name = item.value(QStringLiteral("name")).toString();
        p.baseUrl = normalizedUrl(item.value(QStringLiteral("baseUrl")).toString());
        p.model = item.value(QStringLiteral("model")).toString();
        p.builtin = item.value(QStringLiteral("builtin")).toBool(false);
        p.apiKey = decryptKey(item.value(QStringLiteral("apiKeyEnc")).toString());
        if (!p.id.isEmpty() && !p.name.isEmpty())
            m_providers.append(p);
    }
    // 注意：文件存在但列表为空是“用户删光了”，不要重新预置默认项；
    // 只有配置文件不存在/为空时才 seedDefaults()。
    return true;
}

int SettingsStore::indexOf(const QString &id) const
{
    for (int i = 0; i < m_providers.size(); ++i) {
        if (m_providers.at(i).id == id)
            return i;
    }
    return -1;
}

QString SettingsStore::apiKeyFor(const QString &id) const
{
    const int i = indexOf(id);
    return i >= 0 ? m_providers.at(i).apiKey : QString();
}

bool SettingsStore::hasKey(const QString &id) const
{
    return !apiKeyFor(id).isEmpty();
}

QString SettingsStore::activeId() const
{
    if (!m_activeId.isEmpty()) {
        const int i = indexOf(m_activeId);
        if (i >= 0 && !m_providers.at(i).apiKey.isEmpty())
            return m_activeId;
    }
    for (const ProviderConfig &p : m_providers) {
        if (!p.apiKey.isEmpty())
            return p.id;
    }
    return QString();
}

ProviderConfig SettingsStore::activeProvider() const
{
    const int i = indexOf(activeId());
    return i >= 0 ? m_providers.at(i) : ProviderConfig{};
}

bool SettingsStore::setActive(const QString &id, QString *error)
{
    const int i = indexOf(id);
    if (i < 0) {
        m_lastError = QStringLiteral("这条提供商已经不存在了。");
        if (error)
            *error = m_lastError;
        return false;
    }
    if (m_providers.at(i).apiKey.isEmpty()) {
        m_lastError = QStringLiteral("这个提供商还没有配置 API Key，先把 Key 填上再设为当前。");
        if (error)
            *error = m_lastError;
        return false;
    }
    m_activeId = id;
    return save(error);
}

bool SettingsStore::upsert(const ProviderConfig &provider, QString *error)
{
    if (provider.id.isEmpty() || provider.name.trimmed().isEmpty()) {
        m_lastError = QStringLiteral("提供商信息不完整。");
        if (error)
            *error = m_lastError;
        return false;
    }
    const bool hadConfigured = !activeId().isEmpty();
    const int i = indexOf(provider.id);
    if (i >= 0) {
        ProviderConfig merged = m_providers.at(i);
        merged.name = provider.name.trimmed();
        merged.baseUrl = normalizedUrl(provider.baseUrl);
        merged.model = provider.model.trimmed();
        if (!provider.apiKey.isEmpty())
            merged.apiKey = provider.apiKey;
        // builtin 只由初始配置决定，不允许外部改写。
        m_providers[i] = merged;
    } else {
        ProviderConfig fresh = provider;
        fresh.name = fresh.name.trimmed();
        fresh.baseUrl = normalizedUrl(fresh.baseUrl);
        fresh.model = fresh.model.trimmed();
        fresh.builtin = false;
        m_providers.append(fresh);
    }
    // 之前没有任何可用 Key 时，把第一个配置好的设为当前使用；已有当前项则不打扰。
    const int activeIdx = indexOf(provider.id);
    if (!hadConfigured && activeIdx >= 0 && !m_providers.at(activeIdx).apiKey.isEmpty())
        m_activeId = provider.id;
    return save(error);
}

bool SettingsStore::remove(const QString &id, QString *error)
{
    const int i = indexOf(id);
    if (i < 0) {
        m_lastError = QStringLiteral("这条提供商已经不存在了。");
        if (error)
            *error = m_lastError;
        return false;
    }
    m_providers.removeAt(i);
    if (m_activeId == id)
        m_activeId.clear();
    return save(error);
}

bool SettingsStore::save(QString *error)
{
    QJsonArray array;
    for (const ProviderConfig &p : m_providers) {
        QJsonObject item;
        item.insert(QStringLiteral("id"), p.id);
        item.insert(QStringLiteral("name"), p.name);
        item.insert(QStringLiteral("baseUrl"), p.baseUrl);
        item.insert(QStringLiteral("model"), p.model);
        item.insert(QStringLiteral("builtin"), p.builtin);
        if (!p.apiKey.isEmpty()) {
            const QString encrypted = encryptKey(p.apiKey);
            if (!encrypted.isEmpty())
                item.insert(QStringLiteral("apiKeyEnc"), encrypted);
        }
        array.append(item);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("activeProvider"), m_activeId);
    root.insert(QStringLiteral("providers"), array);
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);

    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly)) {
        m_lastError = QStringLiteral("保存设置失败：%1").arg(file.errorString());
        if (error)
            *error = m_lastError;
        return false;
    }
    if (file.write(bytes) != bytes.size() || !file.commit()) {
        m_lastError = QStringLiteral("保存设置失败：%1").arg(file.errorString());
        if (error)
            *error = m_lastError;
        return false;
    }
    m_lastError.clear();
    return true;
}
