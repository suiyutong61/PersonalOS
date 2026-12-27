#include "SettingsViewModel.h"
#include "AppVersion.h"

#include <QDesktopServices>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QSqlRecord>
#include <QUrl>
#include <QUuid>
#include <QVariantMap>

namespace {

const QString kNewProviderId = QStringLiteral("__new__");

QString strippedUrl(QString url)
{
    url = url.trimmed();
    while (url.endsWith(QLatin1Char('/')))
        url.chop(1);
    return url;
}

} // namespace

SettingsViewModel::SettingsViewModel(const QString &settingsPath, const QString &dbPath,
                                     QObject *parent)
    : QObject(parent)
    , m_store(settingsPath)
    , m_dbPath(dbPath)
    , m_net(new QNetworkAccessManager(this))
{
    QString error;
    if (!m_store.open(&error)) {
        m_storageError = error;
    } else if (!error.isEmpty()) {
        m_storageError = error;
    }
    rebuildProviders();
}

SettingsViewModel::~SettingsViewModel()
{
    if (m_pendingReply) {
        m_pendingReply->disconnect(this);
        m_pendingReply->abort();
        m_pendingReply->deleteLater();
        m_pendingReply = nullptr;
    }
}

QString SettingsViewModel::dataDir() const
{
    return QFileInfo(m_dbPath).absolutePath();
}

void SettingsViewModel::setError(const QString &message)
{
    const QString safe = redactApiKeysForUi(message, QStringList() << m_editingKey);
    if (m_error == safe)
        return;
    m_error = safe;
    emit messageChanged();
}

void SettingsViewModel::rebuildProviders()
{
    QVariantList list;
    const QString activeId = m_store.activeId();
    for (const ProviderConfig &p : m_store.providers()) {
        QVariantMap item;
        item.insert(QStringLiteral("id"), p.id);
        item.insert(QStringLiteral("name"), p.name);
        item.insert(QStringLiteral("baseUrl"), p.baseUrl);
        item.insert(QStringLiteral("model"), p.model);
        item.insert(QStringLiteral("configured"), !p.apiKey.isEmpty());
        item.insert(QStringLiteral("builtin"), p.builtin);
        item.insert(QStringLiteral("active"), p.id == activeId);
        list.append(item);
    }
    m_providers = list;
    emit providersChanged();
}

QString SettingsViewModel::activeProviderName() const
{
    const ProviderConfig p = m_store.activeProvider();
    return p.id.isEmpty() ? QString() : p.name;
}

void SettingsViewModel::refresh()
{
    rebuildProviders();
}

void SettingsViewModel::setEditingName(const QString &value)
{
    if (m_editingName == value)
        return;
    m_editingName = value;
    emit editingChanged();
}

void SettingsViewModel::setEditingBaseUrl(const QString &value)
{
    if (m_editingBaseUrl == value)
        return;
    m_editingBaseUrl = value;
    emit editingChanged();
}

void SettingsViewModel::setEditingModel(const QString &value)
{
    if (m_editingModel == value)
        return;
    m_editingModel = value;
    emit editingChanged();
}

void SettingsViewModel::setEditingKey(const QString &value)
{
    if (m_editingKey == value)
        return;
    m_editingKey = value;
    emit editingChanged();
}

QString SettingsViewModel::appVersion() const
{
    return PoseVersion::display();
}

void SettingsViewModel::resetTest()
{
    if (m_testState == QStringLiteral("idle") && m_testMessage.isEmpty() && m_testedModels.isEmpty())
        return;
    m_testState = QStringLiteral("idle");
    m_testMessage.clear();
    m_testedModels.clear();
    emit testChanged();
}

void SettingsViewModel::beginEdit(const QString &id)
{
    const int index = m_store.indexOf(id);
    if (index < 0)
        return;
    const ProviderConfig &p = m_store.providers().at(index);
    m_editingId = p.id;
    m_editingName = p.name;
    m_editingBaseUrl = p.baseUrl;
    m_editingModel = p.model;
    m_editingKey.clear();
    m_editingHasKey = !p.apiKey.isEmpty();
    m_error.clear();
    m_notice.clear();
    m_testState = QStringLiteral("idle");
    m_testMessage.clear();
    m_testedModels.clear();
    emit editingChanged();
    emit testChanged();
    emit messageChanged();
}

void SettingsViewModel::beginAdd()
{
    m_editingId = kNewProviderId;
    m_editingName.clear();
    m_editingBaseUrl.clear();
    m_editingModel.clear();
    m_editingKey.clear();
    m_editingHasKey = false;
    m_error.clear();
    m_notice.clear();
    m_testState = QStringLiteral("idle");
    m_testMessage.clear();
    m_testedModels.clear();
    emit editingChanged();
    emit testChanged();
    emit messageChanged();
}

void SettingsViewModel::cancelEdit()
{
    m_editingId.clear();
    m_editingName.clear();
    m_editingBaseUrl.clear();
    m_editingModel.clear();
    m_editingKey.clear();
    m_editingHasKey = false;
    m_error.clear();
    m_testState = QStringLiteral("idle");
    m_testMessage.clear();
    m_testedModels.clear();
    emit editingChanged();
    emit testChanged();
    emit messageChanged();
}

bool SettingsViewModel::saveEdit()
{
    if (m_editingId.isEmpty())
        return false;

    const QString name = m_editingName.trimmed();
    QString baseUrl = strippedUrl(m_editingBaseUrl);
    if (baseUrl.endsWith(QStringLiteral("/chat/completions")))
        baseUrl.chop(QStringLiteral("/chat/completions").size());
    if (baseUrl.endsWith(QStringLiteral("/models")))
        baseUrl.chop(QStringLiteral("/models").size());
    const QString model = m_editingModel.trimmed();
    if (name.isEmpty()) {
        setError(QStringLiteral("填写提供商的名称。"));
        return false;
    }
    if (baseUrl.isEmpty()) {
        setError(QStringLiteral("填写 API 地址。"));
        return false;
    }
    const QUrl parsed(baseUrl);
    if (!parsed.isValid() || (parsed.scheme() != QStringLiteral("http")
                              && parsed.scheme() != QStringLiteral("https"))
        || parsed.host().isEmpty()) {
        setError(QStringLiteral("API 地址要以 http:// 或 https:// 开头。"));
        return false;
    }
    if (model.isEmpty()) {
        setError(QStringLiteral("填写模型名，例如 deepseek-flash。"));
        return false;
    }

    const bool isNew = m_editingId == kNewProviderId;
    const int existing = isNew ? -1 : m_store.indexOf(m_editingId);
    ProviderConfig p;
    if (isNew) {
        p.id = QStringLiteral("custom-")
             + QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
    } else {
        p.id = m_editingId;
    }
    p.name = name;
    p.baseUrl = baseUrl;
    p.model = model;
    p.apiKey = m_editingKey.trimmed();
    if (!isNew && existing >= 0 && p.apiKey.isEmpty())
        p.apiKey = m_store.providers().at(existing).apiKey; // 留空 = 保留原密钥

    QString error;
    if (!m_store.upsert(p, &error)) {
        setError(error.isEmpty() ? QStringLiteral("保存失败，请再试一次。") : error);
        return false;
    }

    m_editingId.clear();
    m_editingName.clear();
    m_editingBaseUrl.clear();
    m_editingModel.clear();
    m_editingKey.clear();
    m_editingHasKey = false;
    m_error.clear();
    m_notice = QStringLiteral("已保存「%1」。").arg(name);
    m_testState = QStringLiteral("idle");
    m_testMessage.clear();
    rebuildProviders();
    emit editingChanged();
    emit testChanged();
    emit messageChanged();
    return true;
}

bool SettingsViewModel::removeProvider(const QString &id)
{
    const int index = m_store.indexOf(id);
    const QString name = index >= 0 ? m_store.providers().at(index).name : QString();
    QString error;
    if (!m_store.remove(id, &error)) {
        setError(error.isEmpty() ? QStringLiteral("删除失败。") : error);
        return false;
    }
    if (m_editingId == id) {
        m_editingId.clear();
        m_editingName.clear();
        m_editingBaseUrl.clear();
        m_editingModel.clear();
        m_editingKey.clear();
        m_editingHasKey = false;
        emit editingChanged();
    }
    m_error.clear();
    m_notice = QStringLiteral("已删除「%1」。").arg(name);
    m_testState = QStringLiteral("idle");
    m_testMessage.clear();
    m_testedModels.clear();
    rebuildProviders();
    emit testChanged();
    emit messageChanged();
    return true;
}

bool SettingsViewModel::setActiveProvider(const QString &id)
{
    const int index = m_store.indexOf(id);
    const QString name = index >= 0 ? m_store.providers().at(index).name : QString();
    QString error;
    if (!m_store.setActive(id, &error)) {
        setError(error.isEmpty() ? QStringLiteral("切换失败。") : error);
        return false;
    }
    m_error.clear();
    m_notice = QStringLiteral("当前使用「%1」。").arg(name);
    rebuildProviders();
    emit messageChanged();
    return true;
}

void SettingsViewModel::finishTest(const QString &state, const QString &message)
{
    m_testState = state;
    m_testMessage = redactApiKeysForUi(message, QStringList() << m_editingKey);
    emit testChanged();
}

void SettingsViewModel::testConnection()
{
    if (m_testState == QStringLiteral("testing"))
        return;
    m_error.clear();
    emit messageChanged();

    QString baseUrl = strippedUrl(m_editingBaseUrl);
    if (baseUrl.endsWith(QStringLiteral("/chat/completions")))
        baseUrl.chop(QStringLiteral("/chat/completions").size());
    if (baseUrl.endsWith(QStringLiteral("/models")))
        baseUrl.chop(QStringLiteral("/models").size());
    if (baseUrl.isEmpty()) {
        finishTest(QStringLiteral("fail"), QStringLiteral("先填 API 地址，再测试连接。"));
        return;
    }
    QString key = m_editingKey.trimmed();
    if (key.isEmpty() && !m_editingId.isEmpty() && m_editingId != kNewProviderId)
        key = m_store.apiKeyFor(m_editingId);
    if (key.isEmpty()) {
        finishTest(QStringLiteral("fail"), QStringLiteral("先填 API Key，再测试连接。"));
        return;
    }
    const QUrl url(baseUrl + QStringLiteral("/models"));
    if (!url.isValid() || url.host().isEmpty()) {
        finishTest(QStringLiteral("fail"), QStringLiteral("API 地址格式不对。"));
        return;
    }

    if (m_pendingReply) {
        m_pendingReply->disconnect(this);
        m_pendingReply->abort();
        m_pendingReply->deleteLater();
        m_pendingReply = nullptr;
    }

    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + key.toUtf8());
    request.setRawHeader("Accept", "application/json");
    request.setHeader(QNetworkRequest::UserAgentHeader, PoseVersion::userAgent());
    request.setTransferTimeout(10000);

    m_testedModels.clear();
    finishTest(QStringLiteral("testing"), QStringLiteral("正在测试连接…"));
    m_pendingReply = m_net->get(request);
    connect(m_pendingReply, &QNetworkReply::finished, this, [this]() {
        QNetworkReply *reply = m_pendingReply;
        m_pendingReply = nullptr;
        if (!reply)
            return;
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QByteArray body = reply->readAll();
        const QString netError = reply->errorString();
        const bool hasNetError = reply->error() != QNetworkReply::NoError;
        reply->deleteLater();

        m_testedModels.clear();
        if (status >= 200 && status < 300) {
            const QJsonDocument doc = QJsonDocument::fromJson(body);
            const QJsonArray data = doc.isObject()
                    ? doc.object().value(QStringLiteral("data")).toArray() : QJsonArray();
            QStringList models;
            for (const QJsonValue &v : data) {
                const QString id = v.toObject().value(QStringLiteral("id")).toString().trimmed();
                if (!id.isEmpty() && !models.contains(id))
                    models << id;
            }
            const int count = data.size();
            m_testedModels = models;
            if (count > 0)
                finishTest(QStringLiteral("ok"),
                           models.isEmpty()
                               ? QStringLiteral("连接成功：可用模型 %1 个。").arg(count)
                               : QStringLiteral("连接成功：可用模型 %1 个，可点模型栏下方列表选用。").arg(count));
            else
                finishTest(QStringLiteral("ok"), QStringLiteral("连接成功（HTTP 200）。"));
            return;
        }
        if (status == 401 || status == 403) {
            finishTest(QStringLiteral("fail"),
                       QStringLiteral("连接失败：API Key 无效或无权限（HTTP %1）。").arg(status));
        } else if (status == 404) {
            finishTest(QStringLiteral("fail"),
                       QStringLiteral("连接失败：这个地址没有 /models 接口（HTTP 404），请核对 API 地址。"));
        } else if (status > 0) {
            finishTest(QStringLiteral("fail"), QStringLiteral("连接失败：HTTP %1。").arg(status));
        } else {
            const QString detail = hasNetError || !netError.isEmpty()
                    ? netError : QStringLiteral("网络不可达");
            finishTest(QStringLiteral("fail"), QStringLiteral("连接失败：%1").arg(detail));
        }
    });
}

void SettingsViewModel::openConfigFile()
{
    if (m_store.filePath().isEmpty())
        return;
    if (!QFileInfo::exists(m_store.filePath()))
        m_store.save();
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_store.filePath()));
}

void SettingsViewModel::openDataFolder()
{
    if (dataDir().isEmpty())
        return;
    QDesktopServices::openUrl(QUrl::fromLocalFile(dataDir()));
}

void SettingsViewModel::clearMessages()
{
    if (m_error.isEmpty() && m_notice.isEmpty())
        return;
    m_error.clear();
    m_notice.clear();
    emit messageChanged();
}

// v0.20（五.4）：把 pose.db 做成一份干净副本（VACUUM INTO：一致性快照 + 压缩空洞；不复制设置文件）。
bool SettingsViewModel::backupDatabase(const QString &path)
{
    QString raw = path.trimmed();
    if (raw.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive))
        raw = QUrl(raw).toLocalFile();
    const QString target = QDir::cleanPath(raw);
    if (target.isEmpty()) {
        m_notice.clear();
        setError(QStringLiteral("先选一个备份文件的保存位置。"));
        return false;
    }
    if (m_dbPath.isEmpty() || !QFileInfo::exists(m_dbPath)) {
        m_notice.clear();
        setError(QStringLiteral("还没有可备份的数据（数据库文件不存在）。"));
        return false;
    }
    const QFileInfo ti(target);
    if (!QDir().mkpath(ti.absolutePath())) {
        m_notice.clear();
        setError(QStringLiteral("无法创建备份目录：%1").arg(ti.absolutePath()));
        return false;
    }
    if (QFileInfo::exists(target) && !QFile::remove(target)) {
        m_notice.clear();
        setError(QStringLiteral("目标文件已存在且无法覆盖，请换一个文件名。"));
        return false;
    }
    const QString conn = QStringLiteral("pose_backup_%1")
                                 .arg(reinterpret_cast<quintptr>(this), 0, 16);
    bool ok = false;
    QString err;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(m_dbPath);
        if (!db.open()) {
            err = db.lastError().text();
        } else {
            QSqlQuery q(db);
            QString escaped = target;
            escaped.replace(QLatin1Char('\''), QStringLiteral("''"));
            ok = q.exec(QStringLiteral("VACUUM INTO '%1'").arg(escaped));
            if (!ok)
                err = q.lastError().text();
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    if (!ok) {
        m_notice.clear();
        setError(QStringLiteral("备份失败：") + (err.isEmpty() ? QStringLiteral("未知错误") : err));
        return false;
    }
    m_error.clear();
    m_notice = QStringLiteral("已备份数据库到：%1").arg(target);
    emit messageChanged();
    return true;
}

// v0.20（五.4）：导出全部数据表为可读 JSON（UTF-8、缩进）。API Key 在 settings.json 里，不在库里 → 不会导出。
bool SettingsViewModel::exportDataJson(const QString &path)
{
    QString raw = path.trimmed();
    if (raw.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive))
        raw = QUrl(raw).toLocalFile();
    const QString target = QDir::cleanPath(raw);
    if (target.isEmpty()) {
        m_notice.clear();
        setError(QStringLiteral("先选一个导出文件的保存位置。"));
        return false;
    }
    if (m_dbPath.isEmpty() || !QFileInfo::exists(m_dbPath)) {
        m_notice.clear();
        setError(QStringLiteral("还没有可导出的数据（数据库文件不存在）。"));
        return false;
    }
    const QFileInfo ti(target);
    if (!QDir().mkpath(ti.absolutePath())) {
        m_notice.clear();
        setError(QStringLiteral("无法创建导出目录：%1").arg(ti.absolutePath()));
        return false;
    }
    const QString conn = QStringLiteral("pose_export_%1")
                                 .arg(reinterpret_cast<quintptr>(this), 0, 16);
    QJsonObject root;
    QString err;
    bool ok = true;
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
        db.setDatabaseName(m_dbPath);
        if (!db.open()) {
            ok = false;
            err = db.lastError().text();
        } else {
            root.insert(QStringLiteral("app"), QStringLiteral("POSE"));
            root.insert(QStringLiteral("format"), QStringLiteral("pose-export-1"));
            root.insert(QStringLiteral("exportedAt"),
                        QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
            root.insert(QStringLiteral("note"),
                        QStringLiteral("API Key 与模型设置保存在 settings.json（加密），不在数据库里，不随本文件导出。"
                                       "恢复数据库请用「备份数据库」生成的 .db 文件。"));
            // 表名用数据库里的真实表名，字段名用列名——方便人看，也方便以后别的程序读。
            const QStringList tables = {
                QStringLiteral("goal_documents"), QStringLiteral("memories"),
                QStringLiteral("memory_tombstones"),
                QStringLiteral("important_dates"), QStringLiteral("tasks"),
                QStringLiteral("unit_logs"), QStringLiteral("cycle_archive"),
                QStringLiteral("meta")};
            for (const QString &table : tables) {
                QSqlQuery exists(db);
                exists.prepare(QStringLiteral(
                    "SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name = ?"));
                exists.addBindValue(table);
                if (!exists.exec() || !exists.next() || exists.value(0).toInt() == 0) {
                    root.insert(table, QJsonArray());
                    continue;
                }
                QSqlQuery q(db);
                if (!q.exec(QStringLiteral("SELECT * FROM %1").arg(table))) {
                    ok = false;
                    err = q.lastError().text();
                    break;
                }
                const QSqlRecord rec = q.record();
                QJsonArray rows;
                while (q.next()) {
                    QJsonObject row;
                    for (int i = 0; i < rec.count(); ++i) {
                        const QVariant v = q.value(i);
                        if (v.isNull()) {
                            row.insert(rec.fieldName(i), QJsonValue::Null);
                        } else if (v.typeId() == QMetaType::LongLong
                                   || v.typeId() == QMetaType::Int) {
                            row.insert(rec.fieldName(i), v.toLongLong());
                        } else if (v.typeId() == QMetaType::Double) {
                            row.insert(rec.fieldName(i), v.toDouble());
                        } else {
                            row.insert(rec.fieldName(i), v.toString());
                        }
                    }
                    rows.append(row);
                }
                root.insert(table, rows);
            }
            db.close();
        }
    }
    QSqlDatabase::removeDatabase(conn);
    if (!ok) {
        m_notice.clear();
        setError(QStringLiteral("导出失败：") + (err.isEmpty() ? QStringLiteral("未知错误") : err));
        return false;
    }
    QFile f(target);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        m_notice.clear();
        setError(QStringLiteral("无法写入导出文件：%1").arg(target));
        return false;
    }
    f.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    f.close();
    m_error.clear();
    m_notice = QStringLiteral("已导出全部数据（JSON）到：%1").arg(target);
    emit messageChanged();
    return true;
}
