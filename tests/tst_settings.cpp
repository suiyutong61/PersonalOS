#include <QtTest>
#include <QTemporaryDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QFileInfo>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QHostAddress>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>

#include "SettingsStore.h"
#include "AppVersion.h"
#include "SettingsViewModel.h"
#include "TodayViewModel.h"
#include "CalendarViewModel.h"
#include "MemoryViewModel.h"
#include "GoalViewModel.h"
#include "GoalStore.h"
#include "MemoryStore.h"
#include "TodayStore.h"

// 极简本地 HTTP 服务：收到请求后回一条固定响应，专门用于验证 /models 连接测试。
class MockHttpServer : public QObject
{
    Q_OBJECT

public:
    MockHttpServer(int status, const QByteArray &body)
        : m_status(status)
        , m_body(body)
    {
    }

    quint16 start()
    {
        if (!m_server.listen(QHostAddress::LocalHost, 0))
            return 0;
        connect(&m_server, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket *socket = m_server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
                    m_buffer.append(socket->readAll());
                    if (!m_responded && m_buffer.contains("\r\n\r\n")) {
                        m_responded = true;
                        m_lastRequest = m_buffer;
                        const QByteArray body = m_body;
                        QByteArray response;
                        response += "HTTP/1.1 " + QByteArray::number(m_status) + " Status\r\n";
                        response += "Content-Type: application/json\r\n";
                        response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
                        response += "Connection: close\r\n\r\n";
                        response += body;
                        socket->write(response);
                        socket->flush();
                        socket->disconnectFromHost();
                    }
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        return m_server.serverPort();
    }

    QByteArray lastRequest() const { return m_lastRequest; }

private:
    QTcpServer m_server;
    int m_status = 200;
    QByteArray m_body;
    QByteArray m_buffer;
    QByteArray m_lastRequest;
    bool m_responded = false;
};

class SettingsTest : public QObject
{
    Q_OBJECT

private slots:
    void defaultsSeeded();
    void keyEncryptedAtRestAndPersisted();
    void keyKeptWhenBlank();
    void viewModelCrudAndValidation();
    void activeProviderSelection();
    void connectionTestSuccessAndStoredKey();
    void connectionTestFailures();
    void dataBackupAndExport();
    void backupExportCoverNewTablesAndColumns();
};

void SettingsTest::defaultsSeeded()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.json"));
    SettingsStore store(path);
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));
    QCOMPARE(store.providers().size(), 4);
    QVERIFY(QFile::exists(path));
    const QVector<ProviderConfig> &providers = store.providers();
    QCOMPARE(providers.at(0).id, QStringLiteral("deepseek"));
    QCOMPARE(providers.at(0).name, QStringLiteral("DeepSeek API"));
    QVERIFY(!providers.at(0).builtin);
    for (const ProviderConfig &p : providers) {
        QVERIFY(!p.baseUrl.isEmpty());
        QVERIFY(!p.model.isEmpty());
        QVERIFY(!store.hasKey(p.id));
        QVERIFY(p.apiKey.isEmpty());
    }
    // 写入的文件里不应出现任何明文 key 字段
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray raw = file.readAll();
    QVERIFY(!raw.contains("apiKey\""));
    QVERIFY(raw.contains("providers"));
}

void SettingsTest::keyEncryptedAtRestAndPersisted()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.json"));
    const QString secret = QStringLiteral("sk-test-secret-1234567890-abcdef");
    {
        SettingsStore store(path);
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        ProviderConfig p = store.providers().at(0);
        p.apiKey = secret;
        QVERIFY2(store.upsert(p, &error), qPrintable(error));
        QVERIFY(store.hasKey(QStringLiteral("deepseek")));
        QCOMPARE(store.apiKeyFor(QStringLiteral("deepseek")), secret);
    }
    // 落盘文件里绝不能有明文 Key
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray raw = file.readAll();
    QVERIFY(!raw.contains(secret.toUtf8()));
    QVERIFY(raw.contains("apiKeyEnc"));
    const QJsonDocument doc = QJsonDocument::fromJson(raw);
    QVERIFY(doc.isObject());
    const QJsonArray array = doc.object().value(QStringLiteral("providers")).toArray();
    QCOMPARE(array.size(), 4);
    QVERIFY(!array.at(0).toObject().value(QStringLiteral("apiKeyEnc")).toString().isEmpty());

    // 重新打开：DPAPI 解密还原，仍然算已配置
    {
        SettingsStore store(path);
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        QVERIFY(store.hasKey(QStringLiteral("deepseek")));
        QCOMPARE(store.apiKeyFor(QStringLiteral("deepseek")), secret);
        QVERIFY(!store.hasKey(QStringLiteral("moonshot")));
    }
}

void SettingsTest::keyKeptWhenBlank()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.json"));
    SettingsStore store(path);
    QString error;
    QVERIFY2(store.open(&error), qPrintable(error));

    const QString secret = QStringLiteral("sk-keep-me");
    ProviderConfig p = store.providers().at(1); // moonshot
    p.apiKey = secret;
    QVERIFY2(store.upsert(p, &error), qPrintable(error));

    // 更新名称/模型但 apiKey 留空 → 保留旧 Key
    ProviderConfig edit = p;
    edit.name = QStringLiteral("Kimi API");
    edit.model = QStringLiteral("kimi-k2");
    edit.apiKey.clear();
    QVERIFY2(store.upsert(edit, &error), qPrintable(error));
    {
        SettingsStore reloaded(path);
        QVERIFY2(reloaded.open(&error), qPrintable(error));
        QCOMPARE(reloaded.apiKeyFor(QStringLiteral("moonshot")), secret);
        const int idx = reloaded.indexOf(QStringLiteral("moonshot"));
        QCOMPARE(reloaded.providers().at(idx).name, QStringLiteral("Kimi API"));
        QCOMPARE(reloaded.providers().at(idx).model, QStringLiteral("kimi-k2"));
    }

    // 填新 Key → 覆盖
    ProviderConfig again = edit;
    again.apiKey = QStringLiteral("sk-new-key");
    QVERIFY2(store.upsert(again, &error), qPrintable(error));
    QCOMPARE(store.apiKeyFor(QStringLiteral("moonshot")), QStringLiteral("sk-new-key"));

    // 所有提供商（含预置的 DeepSeek API）都可删除，删除后不再回来
    QVERIFY2(store.remove(QStringLiteral("deepseek"), &error), qPrintable(error));
    QCOMPARE(store.providers().size(), 3);
    QVERIFY2(store.remove(QStringLiteral("moonshot"), &error), qPrintable(error));
    QCOMPARE(store.providers().size(), 2);
    {
        SettingsStore reloaded(path);
        QVERIFY2(reloaded.open(&error), qPrintable(error));
        QCOMPARE(reloaded.providers().size(), 2);
        QCOMPARE(reloaded.indexOf(QStringLiteral("moonshot")), -1);
        QCOMPARE(reloaded.indexOf(QStringLiteral("deepseek")), -1);
        // 删光最后两项 → 文件仍在、列表为空；重新打开不应重新预置默认项
        QVERIFY2(reloaded.remove(QStringLiteral("dashscope"), &error), qPrintable(error));
        QVERIFY2(reloaded.remove(QStringLiteral("zhipu"), &error), qPrintable(error));
        QCOMPARE(reloaded.providers().size(), 0);
        QVERIFY(reloaded.activeId().isEmpty());
        QVERIFY(reloaded.activeProvider().id.isEmpty());
    }
    {
        SettingsStore emptyStore(path);
        QVERIFY2(emptyStore.open(&error), qPrintable(error));
        QCOMPARE(emptyStore.providers().size(), 0);
        QVERIFY(QFile::exists(path));
    }
}

void SettingsTest::viewModelCrudAndValidation()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    SettingsViewModel vm(settingsPath, dbPath);
    QVERIFY(vm.storageError().isEmpty());
    QCOMPARE(vm.providers().size(), 4);
    QVERIFY(vm.editingId().isEmpty());
    QCOMPARE(vm.configPath(), settingsPath);
    QCOMPARE(vm.dataDir(), QDir(dir.path()).absolutePath());

    // 编辑内置项：字段预填、Key 不回显
    vm.beginEdit(QStringLiteral("deepseek"));
    QCOMPARE(vm.editingId(), QStringLiteral("deepseek"));
    QCOMPARE(vm.editingName(), QStringLiteral("DeepSeek API"));
    QCOMPARE(vm.editingBaseUrl(), QStringLiteral("https://api.deepseek.com/v1"));
    QCOMPARE(vm.editingModel(), QStringLiteral("deepseek-flash"));
    QVERIFY(vm.editingKey().isEmpty());
    QVERIFY(!vm.editingHasKey());

    // 校验：名称空、URL 非法、模型空
    vm.setEditingName(QStringLiteral("   "));
    QVERIFY(!vm.saveEdit());
    QVERIFY(!vm.error().isEmpty());
    vm.setEditingName(QStringLiteral("DeepSeek API"));
    vm.setEditingBaseUrl(QStringLiteral("ftp://example.com"));
    QVERIFY(!vm.saveEdit());
    QVERIFY(vm.error().contains(QStringLiteral("http")));
    vm.setEditingBaseUrl(QStringLiteral("https://api.deepseek.com/v1/"));
    vm.setEditingModel(QStringLiteral(""));
    QVERIFY(!vm.saveEdit());
    QVERIFY(vm.error().contains(QStringLiteral("模型")));

    // 合法保存：Key 写入，列表变已配置
    vm.setEditingModel(QStringLiteral("deepseek-chat"));
    vm.setEditingKey(QStringLiteral("sk-vm-test"));
    QVERIFY(vm.saveEdit());
    QVERIFY(vm.editingId().isEmpty());
    QVERIFY(vm.notice().contains(QStringLiteral("已保存")));
    {
        const QVariantMap p = vm.providers().at(0).toMap();
        QVERIFY(p.value(QStringLiteral("configured")).toBool());
        QCOMPARE(p.value(QStringLiteral("baseUrl")).toString(),
                 QStringLiteral("https://api.deepseek.com/v1"));
    }
    // 再编辑：hasKey=true、Key 仍不回显
    vm.beginEdit(QStringLiteral("deepseek"));
    QVERIFY(vm.editingHasKey());
    QVERIFY(vm.editingKey().isEmpty());
    vm.cancelEdit();
    QVERIFY(vm.editingId().isEmpty());

    // 新增：空名称/非法 URL 拒绝；合法保存 → 列表 5 项、已配置
    vm.beginAdd();
    QCOMPARE(vm.editingId(), QStringLiteral("__new__"));
    QVERIFY(!vm.editingHasKey());
    vm.setEditingName(QStringLiteral("本地网关"));
    vm.setEditingBaseUrl(QStringLiteral("not a url"));
    vm.setEditingModel(QStringLiteral("demo-model"));
    vm.setEditingKey(QStringLiteral("sk-local"));
    QVERIFY(!vm.saveEdit());
    QVERIFY(!vm.error().isEmpty());
    vm.setEditingBaseUrl(QStringLiteral("http://127.0.0.1:9999/v1/"));
    QVERIFY(vm.saveEdit());
    QCOMPARE(vm.providers().size(), 5);
    const QVariantMap added = vm.providers().at(4).toMap();
    QVERIFY(!added.value(QStringLiteral("builtin")).toBool());
    QVERIFY(added.value(QStringLiteral("configured")).toBool());
    QCOMPARE(added.value(QStringLiteral("name")).toString(), QStringLiteral("本地网关"));
    QCOMPARE(added.value(QStringLiteral("baseUrl")).toString(), QStringLiteral("http://127.0.0.1:9999/v1"));
    const QString addedId = added.value(QStringLiteral("id")).toString();
    QVERIFY(addedId.startsWith(QStringLiteral("custom-")));

    // 删除：不存在的 id 报错；自定义可删
    QVERIFY(!vm.removeProvider(QStringLiteral("does-not-exist")));
    QVERIFY(!vm.error().isEmpty());
    QVERIFY(vm.removeProvider(addedId));
    QCOMPARE(vm.providers().size(), 4);
    QVERIFY(vm.notice().contains(QStringLiteral("已删除")));

    // 新建一个 VM 重新读取：已配置的 deepseek 仍在
    SettingsViewModel vm2(settingsPath, dbPath);
    QCOMPARE(vm2.providers().size(), 4);
    QVERIFY(vm2.providers().at(0).toMap().value(QStringLiteral("configured")).toBool());
    QCOMPARE(vm2.activeProviderId(), QStringLiteral("deepseek"));
}

void SettingsTest::activeProviderSelection()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("settings.json"));
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    {
        SettingsStore store(path);
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        QVERIFY(store.activeId().isEmpty());
        QVERIFY(store.activeProvider().id.isEmpty());

        // 先配置 moonshot → 自动成为当前
        ProviderConfig m = store.providers().at(1);
        m.apiKey = QStringLiteral("sk-moonshot");
        QVERIFY2(store.upsert(m, &error), qPrintable(error));
        QCOMPARE(store.activeId(), QStringLiteral("moonshot"));

        // 后来配置 deepseek → 已有当前项，不打扰
        ProviderConfig d = store.providers().at(0);
        d.apiKey = QStringLiteral("sk-deepseek");
        QVERIFY2(store.upsert(d, &error), qPrintable(error));
        QCOMPARE(store.activeId(), QStringLiteral("moonshot"));

        // 手动切换；未配置的 zhipu 不允许设为当前
        QVERIFY(!store.setActive(QStringLiteral("zhipu"), &error));
        QVERIFY(!error.isEmpty());
        QVERIFY2(store.setActive(QStringLiteral("deepseek"), &error), qPrintable(error));
        QCOMPARE(store.activeId(), QStringLiteral("deepseek"));
        QCOMPARE(store.activeProvider().model, QStringLiteral("deepseek-flash"));
        QCOMPARE(store.activeProvider().apiKey, QStringLiteral("sk-deepseek"));

        // 删除当前使用的 moonshot/inactive 不影响 deepseek；持久化 activeProvider
        QVERIFY2(store.remove(QStringLiteral("moonshot"), &error), qPrintable(error));
        QCOMPARE(store.activeId(), QStringLiteral("deepseek"));
    }
    {
        SettingsStore store(path);
        QString error;
        QVERIFY2(store.open(&error), qPrintable(error));
        QCOMPARE(store.activeId(), QStringLiteral("deepseek"));
    }
    // 视图模型：providers 带 active 标记；setActiveProvider 切换并给提示
    {
        SettingsViewModel vm(path, dbPath);
        QCOMPARE(vm.activeProviderId(), QStringLiteral("deepseek"));
        QCOMPARE(vm.activeProviderName(), QStringLiteral("DeepSeek API"));
        QVERIFY(vm.providers().at(0).toMap().value(QStringLiteral("active")).toBool());
        // 给 dashscope 配 Key 后切换
        vm.beginEdit(QStringLiteral("dashscope"));
        vm.setEditingKey(QStringLiteral("sk-dashscope-2"));
        QVERIFY(vm.saveEdit());
        QCOMPARE(vm.activeProviderId(), QStringLiteral("deepseek")); // 已有当前项，不自动切换
        QVERIFY(vm.setActiveProvider(QStringLiteral("dashscope")));
        QCOMPARE(vm.activeProviderId(), QStringLiteral("dashscope"));
        QVERIFY(vm.notice().contains(QStringLiteral("通义千问")));
        QVERIFY(!vm.providers().at(0).toMap().value(QStringLiteral("active")).toBool());
        QCOMPARE(vm.providers().at(1).toMap().value(QStringLiteral("id")).toString(),
                 QStringLiteral("dashscope"));
        QVERIFY(vm.providers().at(1).toMap().value(QStringLiteral("active")).toBool());
        // 删除当前项 → 回退到其它已配置项（deepseek）
        QVERIFY(vm.removeProvider(QStringLiteral("dashscope")));
        QCOMPARE(vm.activeProviderId(), QStringLiteral("deepseek"));
        // 预置的 DeepSeek API 同样可以删除；删掉最后一个已配置项后没有当前模型
        QVERIFY(vm.removeProvider(QStringLiteral("deepseek")));
        QCOMPARE(vm.providers().size(), 1);
        QVERIFY(vm.activeProviderId().isEmpty());
        QVERIFY(vm.activeProviderName().isEmpty());
    }
}

void SettingsTest::connectionTestSuccessAndStoredKey()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MockHttpServer ok(200,
                      QByteArrayLiteral("{\"data\":[{\"id\":\"demo-a\"},{\"id\":\"demo-b\"},{\"id\":\"demo-c\"}]}"));
    const quint16 port = ok.start();
    QVERIFY(port != 0);

    SettingsViewModel vm(dir.filePath(QStringLiteral("settings.json")),
                         dir.filePath(QStringLiteral("pose.db")));
    vm.beginAdd();
    vm.setEditingName(QStringLiteral("本地测试"));
    vm.setEditingBaseUrl(QStringLiteral("http://127.0.0.1:%1/v1/").arg(port));
    vm.setEditingModel(QStringLiteral("demo-model"));
    vm.setEditingKey(QStringLiteral("sk-local-test"));

    vm.testConnection();
    QTRY_COMPARE_WITH_TIMEOUT(vm.testState(), QStringLiteral("ok"), 8000);
    QVERIFY(vm.testMessage().contains(QStringLiteral("3")));
    QCOMPARE(vm.testedModels(),
             (QStringList{QStringLiteral("demo-a"), QStringLiteral("demo-b"), QStringLiteral("demo-c")}));
    QCOMPARE(vm.appVersion(), PoseVersion::display());
    // 修改模型名触发 resetTest → 下拉候选立即清空，避免把 A 地址测出的模型套到 B 地址。
    vm.setEditingModel(QStringLiteral("demo-a"));
    vm.resetTest();
    QVERIFY(vm.testedModels().isEmpty());
    QVERIFY(ok.lastRequest().contains("Authorization: Bearer sk-local-test"));

    // 保存后：清空编辑 Key，再测试时用已保存的 Key（模拟重新点「编辑」后不重填 Key）
    QVERIFY(vm.saveEdit());
    const QString id = vm.providers().at(4).toMap().value(QStringLiteral("id")).toString();
    vm.beginEdit(id);
    QVERIFY(vm.editingHasKey());
    QVERIFY(vm.editingKey().isEmpty());
    QCOMPARE(vm.testState(), QStringLiteral("idle"));
    // 用一台新的 mock 服务（同一个实例只应答首个请求），确认走的是已保存的 Key。
    MockHttpServer ok2(200, QByteArrayLiteral("{\"data\":[{\"id\":\"demo-a\"}]}"));
    const quint16 port2 = ok2.start();
    QVERIFY(port2 != 0);
    vm.setEditingBaseUrl(QStringLiteral("http://127.0.0.1:%1/v1").arg(port2));
    vm.testConnection();
    QTRY_COMPARE_WITH_TIMEOUT(vm.testState(), QStringLiteral("ok"), 8000);
    QVERIFY(ok2.lastRequest().contains("Authorization: Bearer sk-local-test"));
}

void SettingsTest::connectionTestFailures()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    SettingsViewModel vm(dir.filePath(QStringLiteral("settings.json")),
                         dir.filePath(QStringLiteral("pose.db")));

    // 没填 Key：不发请求，直接提示
    vm.beginAdd();
    vm.setEditingName(QStringLiteral("本地测试"));
    vm.setEditingBaseUrl(QStringLiteral("http://127.0.0.1:1/v1"));
    vm.setEditingModel(QStringLiteral("demo"));
    vm.testConnection();
    QCOMPARE(vm.testState(), QStringLiteral("fail"));
    QVERIFY(vm.testMessage().contains(QStringLiteral("API Key")));

    // 401：Key 无效
    MockHttpServer unauthorized(401, QByteArrayLiteral("{\"error\":{\"message\":\"invalid api key\"}}"));
    const quint16 port401 = unauthorized.start();
    QVERIFY(port401 != 0);
    vm.setEditingBaseUrl(QStringLiteral("http://127.0.0.1:%1/v1").arg(port401));
    vm.setEditingKey(QStringLiteral("sk-bad"));
    vm.testConnection();
    QTRY_COMPARE_WITH_TIMEOUT(vm.testState(), QStringLiteral("fail"), 8000);
    QVERIFY(vm.testMessage().contains(QStringLiteral("401")));

    // 404：地址不对
    MockHttpServer notFound(404, QByteArrayLiteral("{}"));
    const quint16 port404 = notFound.start();
    QVERIFY(port404 != 0);
    vm.setEditingBaseUrl(QStringLiteral("http://127.0.0.1:%1/wrong").arg(port404));
    vm.resetTest();
    QCOMPARE(vm.testState(), QStringLiteral("idle"));
    vm.testConnection();
    QTRY_COMPARE_WITH_TIMEOUT(vm.testState(), QStringLiteral("fail"), 8000);
    QVERIFY(vm.testMessage().contains(QStringLiteral("404")));

    // 连接失败（端口不可达）
    vm.setEditingBaseUrl(QStringLiteral("http://127.0.0.1:1/v1"));
    vm.resetTest();
    vm.testConnection();
    QTRY_COMPARE_WITH_TIMEOUT(vm.testState(), QStringLiteral("fail"), 15000);
    QVERIFY(vm.testMessage().contains(QStringLiteral("连接失败")));
}

// v0.20（五.4）：数据备份（.db 干净副本，可被新实例直接打开）+ 导出全部数据为 JSON（不含 API Key）。
void SettingsTest::dataBackupAndExport()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    const QString settingsPath = dir.filePath(QStringLiteral("settings.json"));
    SettingsViewModel settings(settingsPath, dbPath);
    // 造一些真实数据（任务 / 日历 / 记忆 / 目标），确认备份与导出带上它们。
    TodayViewModel today(dbPath);
    QVERIFY(today.setTodayForTests(QDate::currentDate()));
    QVERIFY(today.addTask(QStringLiteral("备份任务：背单词")));
    CalendarViewModel dates(dbPath);
    dates.setTodayForTests(QDate::currentDate());
    QVERIFY(dates.addEvent(QStringLiteral("考研初试"),
                           QDate::currentDate().addDays(10).toString(Qt::ISODate), 0));
    MemoryViewModel memories(dbPath);
    QVERIFY(memories.addMemory(QStringLiteral("preference"), QStringLiteral("喜欢晚上学习"),
                               QStringLiteral("晚上效率更高")));
    GoalViewModel goals(&settings, &today, dbPath);
    QVERIFY(goals.saveDocument(0, QStringLiteral("阶段目标A"), 0,
                               QStringLiteral("把高数第一章过完。"), QString()));

    // ── 备份：VACUUM INTO 生成干净副本；目标已存在时覆盖 ──
    const QString backupPath = dir.filePath(QStringLiteral("backup/pose-backup.db"));
    QVERIFY2(settings.backupDatabase(backupPath), qPrintable(settings.error()));
    QVERIFY(settings.error().isEmpty());
    QVERIFY(settings.notice().contains(QStringLiteral("已备份")));
    QVERIFY(settings.notice().contains(QStringLiteral("pose-backup.db")));
    QVERIFY(QFileInfo::exists(backupPath));
    QVERIFY(QFileInfo(backupPath).size() > 4096);
    QVERIFY(settings.backupDatabase(backupPath)); // 覆盖已有文件也可以

    // 备份是可用的 SQLite 库：直接查表 + 用一个新实例打开它（模拟恢复后使用）
    {
        const QString conn = QStringLiteral("pose_settings_backup_check");
        {
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
            db.setDatabaseName(backupPath);
            QVERIFY(db.open());
            QSqlQuery q(db);
            QVERIFY(q.exec(QStringLiteral("PRAGMA integrity_check")));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toString(), QStringLiteral("ok"));
            QVERIFY(q.exec(QStringLiteral("SELECT COUNT(*) FROM tasks")));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), 1);
            QVERIFY(q.exec(QStringLiteral("SELECT title FROM tasks")));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toString(), QStringLiteral("备份任务：背单词"));
            QVERIFY(q.exec(QStringLiteral("SELECT COUNT(*) FROM memories")));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), 1);
            QVERIFY(q.exec(QStringLiteral("SELECT COUNT(*) FROM important_dates")));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), 1);
            QVERIFY(q.exec(QStringLiteral("SELECT COUNT(*) FROM goal_documents")));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), 1);
            QVERIFY(q.exec(QStringLiteral("SELECT COUNT(*) FROM pragma_table_info('goal_documents') WHERE name = 'archived_at'")));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toInt(), 1);
            db.close();
        }
        QSqlDatabase::removeDatabase(conn);
    }
    {
        // 恢复 = 把备份文件放回数据目录；这里复制一份当“恢复后的库”，新实例能读到原数据。
        const QString restoredDb = dir.filePath(QStringLiteral("restored.db"));
        QVERIFY(QFile::copy(backupPath, restoredDb));
        TodayViewModel restored(restoredDb);
        QCOMPARE(restored.total(), 1);
        QCOMPARE(restored.tasks().at(0).toMap().value(QStringLiteral("title")).toString(),
                 QStringLiteral("备份任务：背单词"));
        MemoryViewModel restoredMem(restoredDb);
        QCOMPARE(restoredMem.memoryCount(), 1);
    }

    // file:// URL 也接受（FileDialog 给的是 URL）
    const QString urlBackup = dir.filePath(QStringLiteral("backup/url-backup.db"));
    QVERIFY2(settings.backupDatabase(QUrl::fromLocalFile(urlBackup).toString()), qPrintable(settings.error()));
    QVERIFY(QFileInfo::exists(urlBackup));

    // ── 导出全部数据（JSON）──
    const QString jsonPath = dir.filePath(QStringLiteral("export/pose-export.json"));
    QVERIFY2(settings.exportDataJson(jsonPath), qPrintable(settings.error()));
    QVERIFY(settings.error().isEmpty());
    QVERIFY(settings.notice().contains(QStringLiteral("已导出")));
    QFile f(jsonPath);
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QByteArray bytes = f.readAll();
    f.close();
    // API Key / 设置文件内容绝不进导出
    QVERIFY(!bytes.contains("apiKeyEnc"));
    QVERIFY(!bytes.contains("sk-"));
    QVERIFY(!bytes.contains(settingsPath.toUtf8()));
    const QJsonDocument jd = QJsonDocument::fromJson(bytes);
    QVERIFY(jd.isObject());
    const QJsonObject root = jd.object();
    QCOMPARE(root.value(QStringLiteral("app")).toString(), QStringLiteral("POSE"));
    QCOMPARE(root.value(QStringLiteral("format")).toString(), QStringLiteral("pose-export-1"));
    QVERIFY(!root.value(QStringLiteral("exportedAt")).toString().isEmpty());
    QVERIFY(root.value(QStringLiteral("note")).toString().contains(QStringLiteral("API Key")));
    QCOMPARE(root.value(QStringLiteral("tasks")).toArray().size(), 1);
    QCOMPARE(root.value(QStringLiteral("tasks")).toArray().at(0).toObject()
                     .value(QStringLiteral("title")).toString(), QStringLiteral("备份任务：背单词"));
    QCOMPARE(root.value(QStringLiteral("tasks")).toArray().at(0).toObject()
                     .value(QStringLiteral("source")).toString(), QStringLiteral("manual"));
    QCOMPARE(root.value(QStringLiteral("memories")).toArray().size(), 1);
    QCOMPARE(root.value(QStringLiteral("memories")).toArray().at(0).toObject()
                     .value(QStringLiteral("title")).toString(), QStringLiteral("喜欢晚上学习"));
    QCOMPARE(root.value(QStringLiteral("important_dates")).toArray().size(), 1);
    QCOMPARE(root.value(QStringLiteral("important_dates")).toArray().at(0).toObject()
                     .value(QStringLiteral("title")).toString(), QStringLiteral("考研初试"));
    QCOMPARE(root.value(QStringLiteral("goal_documents")).toArray().size(), 1);
    QCOMPARE(root.value(QStringLiteral("goal_documents")).toArray().at(0).toObject()
                     .value(QStringLiteral("title")).toString(), QStringLiteral("阶段目标A"));
    QVERIFY(root.value(QStringLiteral("goal_documents")).toArray().at(0).toObject()
                    .contains(QStringLiteral("archived_at")));
    QVERIFY(root.contains(QStringLiteral("unit_logs")) && root.contains(QStringLiteral("cycle_archive")));
    QVERIFY(root.contains(QStringLiteral("memory_tombstones")));
    QVERIFY(root.value(QStringLiteral("meta")).toArray().size() >= 2);

    // 错误路径：空路径 / 无数据库
    QVERIFY(!settings.backupDatabase(QStringLiteral("")));
    QVERIFY(settings.error().contains(QStringLiteral("保存位置")));
    QVERIFY(!settings.exportDataJson(QStringLiteral("  ")));
    QVERIFY(settings.error().contains(QStringLiteral("保存位置")));
    SettingsViewModel noDb(settingsPath, dir.filePath(QStringLiteral("missing/pose.db")));
    QVERIFY(!noDb.backupDatabase(dir.filePath(QStringLiteral("x.db"))));
    QVERIFY(noDb.error().contains(QStringLiteral("不存在")));
    QVERIFY(!noDb.exportDataJson(dir.filePath(QStringLiteral("x.json"))));
    QVERIFY(noDb.error().contains(QStringLiteral("不存在")));
}

QTEST_GUILESS_MAIN(SettingsTest)
// v0.28.1（R2-C）：WAL 下多连接开着也能备份；v0.22–v0.27 新表 memory_tombstones 与新列完整进备份和 JSON 导出，导出恰好 8 张表且不含 Key。
void SettingsTest::backupExportCoverNewTablesAndColumns()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("pose.db"));
    SettingsViewModel settings(dir.filePath(QStringLiteral("settings.json")), dbPath);
    TodayViewModel today(dbPath);
    today.setTodayForTests(QDate(2026, 12, 26));
    MemoryViewModel memories(dbPath);
    CalendarViewModel calendar(dbPath);
    calendar.setTodayForTests(QDate(2026, 12, 26));
    GoalViewModel goals(&settings, &today, dbPath, &calendar, &memories);

    settings.beginEdit(QStringLiteral("deepseek"));
    settings.setEditingKey(QStringLiteral("sk-secret-for-export-check"));
    QVERIFY(settings.saveEdit());

    QVERIFY(goals.saveDocument(0, QStringLiteral("手填时间目标"), 0, QStringLiteral("目标正文"), QString()));
    const int gid = goals.selectedId();
    QVERIFY(goals.selectDocument(gid));
    QVERIFY(goals.setTimeNode(QStringLiteral("exam"), QStringLiteral("2027-01-15")));

    // 造一条带 v0.24 新列非空值的 unit_logs 行，并切到 WAL。
    const QString logConn = QStringLiteral("pose_r2_unit_log_seed");
    {
        QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), logConn);
        db.setDatabaseName(dbPath);
        QVERIFY(db.open());
        QSqlQuery q(db);
        QVERIFY(q.exec(QStringLiteral("PRAGMA journal_mode=WAL")));
        q.finish();
        QVERIFY(q.exec(QStringLiteral(
            "INSERT INTO unit_logs(unit_key, content, model_label, generated_at, source_sig, start_date, end_date, reason) "
            "VALUES('2026-12-24', '覆盖新列的日报正文', 'm', '2026-12-26T08:00:00Z', '', '2026-12-24', '2026-12-25', 'manual')")));
        db.close();
    }
    QSqlDatabase::removeDatabase(logConn);

    QVERIFY(memories.addMemory(QStringLiteral("preference"), QStringLiteral("晚上学习"), QStringLiteral("晚上安静效率高")));
    // 造一条自动日期记忆再删除 → memory_tombstones 留下非空指纹行。
    QVERIFY(calendar.addEvent(QStringLiteral("会被删掉的日期标记"), QStringLiteral("2027-03-01"), 0));
    goals.refresh();
    memories.refresh();
    int autoMemId = -1;
    for (const MemoryEntry &e : memories.entries()) {
        if (e.title == QStringLiteral("会被删掉的日期标记") && e.sourceKey.startsWith(QStringLiteral("date:")))
            autoMemId = e.id;
    }
    QVERIFY(autoMemId > 0);
    QVERIFY(memories.removeMemory(autoMemId));

    const QString bakPath = dir.filePath(QStringLiteral("backup-r2.db"));
    const QString jsonPath = dir.filePath(QStringLiteral("export-r2.json"));

    // 再开一条写连接，在 WAL 模式下写入一条任务后不主动 checkpoint（保持连接开着）直接备份/导出。
    const QString walConn = QStringLiteral("pose_r2_wal_writer");
    {
        QSqlDatabase walDb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), walConn);
        walDb.setDatabaseName(dbPath);
        QVERIFY(walDb.open());
        QSqlQuery q(walDb);
        QVERIFY(q.exec(QStringLiteral("PRAGMA journal_mode=WAL")));
        q.finish();
        QVERIFY(q.exec(QStringLiteral(
            "INSERT INTO tasks(day, title, position, created_at, source) "
            "VALUES('2026-12-26', 'WAL未落盘检查任务', 99, '2026-12-26T09:00:00Z', 'manual')")));

        QVERIFY2(settings.backupDatabase(bakPath), qPrintable(settings.error()));
        QVERIFY2(settings.exportDataJson(jsonPath), qPrintable(settings.error()));

        // 全新只读连接核对备份文件可独立打开、完整性 ok、新表新列新行齐全。
        const QString readConn = QStringLiteral("pose_r2_backup_read");
        {
            QSqlDatabase rdb = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), readConn);
            rdb.setDatabaseName(bakPath);
            QVERIFY(rdb.open());
            QSqlQuery rq(rdb);
            QVERIFY(rq.exec(QStringLiteral("PRAGMA integrity_check")));
            QVERIFY(rq.next());
            QCOMPARE(rq.value(0).toString(), QStringLiteral("ok"));
            QVERIFY(rq.exec(QStringLiteral("SELECT start_date, end_date, reason FROM unit_logs WHERE unit_key='2026-12-24'")));
            QVERIFY(rq.next());
            QCOMPARE(rq.value(0).toString(), QStringLiteral("2026-12-24"));
            QCOMPARE(rq.value(1).toString(), QStringLiteral("2026-12-25"));
            QCOMPARE(rq.value(2).toString(), QStringLiteral("manual"));
            QVERIFY(rq.exec(QStringLiteral("SELECT time_manual FROM goal_documents WHERE id=%1").arg(gid)));
            QVERIFY(rq.next());
            QCOMPARE(rq.value(0).toInt(), 1);
            QVERIFY(rq.exec(QStringLiteral("SELECT COUNT(*) FROM memory_tombstones WHERE source_key <> '' AND content_hash <> ''")));
            QVERIFY(rq.next());
            QVERIFY(rq.value(0).toInt() >= 1);
            QVERIFY(rq.exec(QStringLiteral("SELECT COUNT(*) FROM tasks WHERE title='WAL未落盘检查任务'")));
            QVERIFY(rq.next());
            QCOMPARE(rq.value(0).toInt(), 1);
            rdb.close();
        }
        QSqlDatabase::removeDatabase(readConn);

        // 全新 TodayStore / GoalStore / MemoryStore 直接打开备份文件。
        QString openErr;
        {
            GoalStore gs(bakPath);
            QVERIFY2(gs.open(&openErr), qPrintable(openErr));
            GoalDocument gd;
            QVERIFY(gs.get(gid, &gd));
            QCOMPARE(gd.timeManual, 1);
            QCOMPARE(gd.timeKind, QStringLiteral("exam"));
            gs.close();
        }
        {
            MemoryStore ms(bakPath);
            QVERIFY2(ms.open(&openErr), qPrintable(openErr));
            QString listErr;
            const QVector<MemoryEntry> all = ms.all(&listErr);
            QVERIFY(listErr.isEmpty());
            QVERIFY(all.size() >= 1);
            ms.close();
        }
        {
            TodayStore ts(bakPath);
            QVERIFY2(ts.open(&openErr), qPrintable(openErr));
            ts.close();
        }

        // JSON 导出：恰好 8 张表（含 memory_tombstones 与 meta），含新列新行，不含 apiKeyEnc 或明文 Key。
        QFile f(jsonPath);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray raw = f.readAll();
        f.close();
        const QJsonObject obj = QJsonDocument::fromJson(raw).object();
        const QStringList expectedTables = {
            QStringLiteral("goal_documents"), QStringLiteral("memories"),
            QStringLiteral("memory_tombstones"), QStringLiteral("important_dates"),
            QStringLiteral("tasks"), QStringLiteral("unit_logs"),
            QStringLiteral("cycle_archive"), QStringLiteral("meta")
        };
        QCOMPARE(obj.keys().size(), expectedTables.size() + 4); // app/format/exportedAt/note 4 个说明字段 + 8 张表
        for (const QString &k : expectedTables) {
            QVERIFY2(obj.contains(k), qPrintable(k));
            QVERIFY(obj.value(k).isArray());
        }

        bool foundLog = false;
        for (const QJsonValue &v : obj.value(QStringLiteral("unit_logs")).toArray()) {
            const QJsonObject r = v.toObject();
            if (r.value(QStringLiteral("start_date")).toString() == QStringLiteral("2026-12-24")) {
                foundLog = true;
                QCOMPARE(r.value(QStringLiteral("end_date")).toString(), QStringLiteral("2026-12-25"));
                QCOMPARE(r.value(QStringLiteral("reason")).toString(), QStringLiteral("manual"));
            }
        }
        QVERIFY(foundLog);
        QVERIFY(obj.value(QStringLiteral("memory_tombstones")).toArray().size() >= 1);
        bool foundTimeManual = false;
        for (const QJsonValue &v : obj.value(QStringLiteral("goal_documents")).toArray()) {
            const QJsonObject r = v.toObject();
            if (r.value(QStringLiteral("id")).toInt() == gid) {
                foundTimeManual = true;
                QCOMPARE(r.value(QStringLiteral("time_manual")).toInt(), 1);
            }
        }
        QVERIFY(foundTimeManual);
        QVERIFY(!raw.contains("apiKeyEnc"));
        QVERIFY(!raw.contains("sk-secret-for-export-check"));

        walDb.close();
    }
    QSqlDatabase::removeDatabase(walConn);
}

#include "tst_settings.moc"
