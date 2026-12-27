#include "GoalStore.h"

#include <algorithm>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlError>
#include <QSqlQuery>
#include <QSet>
#include <QVariant>

namespace {

QString nowUtcIso()
{
    return QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
}

const QString kSelectColumns = QStringLiteral(
    "SELECT id, title, kind, content, source_name, created_at, updated_at,"
    " ai_review, ai_model_label, ai_reviewed_at, ai_review_sig, revision, title_generated"
    ", completion_json, completion_confirmed, time_kind, time_date, completed_at, pending_suggestions, flow_json"
    ", archived_at, last_tasks_json, pending_diff_json, auto_archive_hold, archive_mode"
    ", calendar_dismissed, reference_text, similar_pending_id, similar_pending_reason, similar_handled_ids, time_manual"
    " FROM goal_documents");

GoalDocument readRow(const QSqlQuery &query)
{
    GoalDocument doc;
    doc.id = query.value(0).toLongLong();
    doc.title = query.value(1).toString();
    doc.kind = query.value(2).toInt();
    doc.content = query.value(3).toString();
    doc.sourceName = query.value(4).toString();
    doc.createdAt = query.value(5).toString();
    doc.updatedAt = query.value(6).toString();
    doc.aiReview = query.value(7).toString();
    doc.aiModelLabel = query.value(8).toString();
    doc.aiReviewedAt = query.value(9).toString();
    doc.aiReviewSig = query.value(10).toString();
    doc.revision = query.value(11).toInt();
    if (doc.revision < 1)
        doc.revision = 1;
    doc.titleGenerated = query.value(12).toInt() != 0;
    doc.completionJson = query.value(13).toString();
    doc.completionConfirmed = query.value(14).toInt() != 0;
    doc.timeKind = query.value(15).toString();
    doc.timeDate = query.value(16).toString();
    doc.completedAt = query.value(17).toString();
    doc.pendingSuggestionsJson = query.value(18).toString();
    doc.flowJson = query.value(19).toString();
    doc.archivedAt = query.value(20).toString();
    doc.lastTasksJson = query.value(21).toString();
    doc.pendingDiffJson = query.value(22).toString();
    doc.autoArchiveHold = query.value(23).toInt();
    doc.archiveMode = query.value(24).toString();
    doc.calendarDismissed = query.value(25).toInt();
    doc.referenceText = query.value(26).toString();
    doc.similarPendingId = query.value(27).toInt();
    doc.similarPendingReason = query.value(28).toString();
    doc.similarHandledIds = query.value(29).toString();
    doc.timeManual = query.value(30).toInt() != 0;
    return doc;
}

} // namespace

QString goalKindLabel(int kind)
{
    if (kind == 0)
        return QStringLiteral("阶段目标");
    if (kind == 1)
        return QStringLiteral("展望目标");
    return QStringLiteral("目标文档");
}

SimilarHandledIds parseSimilarHandledIds(const QString &json)
{
    SimilarHandledIds out;
    const QJsonDocument doc = QJsonDocument::fromJson(json.trimmed().toUtf8());
    if (doc.isArray()) {
        for (const QJsonValue &v : doc.array()) {
            const int id = v.toInt(0);
            if (id > 0)
                out.user.insert(id);
        }
        return out;
    }
    if (doc.isObject()) {
        const QJsonObject obj = doc.object();
        for (const QJsonValue &v : obj.value(QStringLiteral("user")).toArray()) {
            const int id = v.toInt(0);
            if (id > 0)
                out.user.insert(id);
        }
        for (const QJsonValue &v : obj.value(QStringLiteral("auto")).toArray()) {
            const int id = v.toInt(0);
            if (id > 0)
                out.autoIds.insert(id);
        }
        out.autoIds.subtract(out.user);
    }
    return out;
}

QString serializeSimilarHandledIds(const QSet<int> &user, const QSet<int> &autoIds)
{
    QSet<int> cleanAuto = autoIds;
    cleanAuto.subtract(user);
    auto sortedArray = [](const QSet<int> &set) {
        QList<int> values = set.values();
        std::sort(values.begin(), values.end());
        QJsonArray arr;
        for (int v : values)
            arr.append(v);
        return arr;
    };
    QJsonObject obj;
    obj.insert(QStringLiteral("user"), sortedArray(user));
    obj.insert(QStringLiteral("auto"), sortedArray(cleanAuto));
    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

QString goalReviewSignature(int kind, const QString &title, const QString &content)
{
    // 只用于判断“这份反馈还是不是对着同一份文档写的”，不用于安全用途。
    QByteArray payload = QByteArray::number(kind);
    payload.append('\x1f');
    payload.append(title.toUtf8());
    payload.append('\x1f');
    payload.append(content.toUtf8());
    return QString::fromLatin1(QCryptographicHash::hash(payload, QCryptographicHash::Sha1).toHex());
}

GoalStore::GoalStore(const QString &dbPath)
    : m_dbPath(dbPath)
    , m_connectionName(QStringLiteral("pose_goals_%1")
                           .arg(reinterpret_cast<quintptr>(this), 0, 16))
{
}

GoalStore::~GoalStore()
{
    close();
    if (QSqlDatabase::contains(m_connectionName))
        QSqlDatabase::removeDatabase(m_connectionName);
}

bool GoalStore::fail(const QString &message, QString *error)
{
    m_lastError = message;
    if (error)
        *error = message;
    return false;
}

bool GoalStore::ensureSchema(QString *error)
{
    QSqlQuery query(m_db);
    if (!query.exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS goal_documents ("
            " id INTEGER PRIMARY KEY AUTOINCREMENT,"
            " title TEXT NOT NULL,"
            " kind INTEGER NOT NULL DEFAULT 0,"
            " content TEXT NOT NULL,"
            " source_name TEXT NOT NULL DEFAULT '',"
            " created_at TEXT NOT NULL,"
            " updated_at TEXT NOT NULL,"
            " ai_review TEXT NOT NULL DEFAULT '',"
            " ai_model_label TEXT NOT NULL DEFAULT '',"
            " ai_reviewed_at TEXT NOT NULL DEFAULT '',"
            " ai_review_sig TEXT NOT NULL DEFAULT '',"
            " title_generated INTEGER NOT NULL DEFAULT 0,"
            " completion_json TEXT NOT NULL DEFAULT '',"
            " completion_confirmed INTEGER NOT NULL DEFAULT 0,"
            " time_kind TEXT NOT NULL DEFAULT '',"
            " time_date TEXT NOT NULL DEFAULT '',"
            " completed_at TEXT NOT NULL DEFAULT '',"
            " pending_suggestions TEXT NOT NULL DEFAULT '',"
            " flow_json TEXT NOT NULL DEFAULT '',"
            " archived_at TEXT NOT NULL DEFAULT '',"
            " last_tasks_json TEXT NOT NULL DEFAULT '',"
            " pending_diff_json TEXT NOT NULL DEFAULT '',"
            " auto_archive_hold INTEGER NOT NULL DEFAULT 0,"
            " archive_mode TEXT NOT NULL DEFAULT '',"
            " time_manual INTEGER NOT NULL DEFAULT 0,"
            " revision INTEGER NOT NULL DEFAULT 1)"))) {
        return fail(QStringLiteral("初始化目标文档数据表失败：%1").arg(query.lastError().text()),
                    error);
    }
    // v0.14：旧库没有 title_generated 列（当前标题是否由 AI 生成、等用户确认）；原地加列，默认 0。
    // v0.15：同理补 completion_json / completion_confirmed / time_kind / time_date 四列。
    // v0.27：补 time_manual（1=用户在「时间节点」卡手填；0=AI 或旧行来源未知）。
    QSet<QString> present;
    QSqlQuery info(m_db);
    if (!info.exec(QStringLiteral("PRAGMA table_info(goal_documents)"))) {
        // PRAGMA 失败不能当作“列不存在”去 ALTER（表已有该列时会报 duplicate column，令整个模块打不开）。
        return fail(QStringLiteral("读取目标文档表结构失败：%1").arg(info.lastError().text()), error);
    }
    while (info.next()) {
        present.insert(info.value(1).toString());
    }
    info.finish();
    const QVector<QPair<QString, QString>> migrations = {
        {QStringLiteral("title_generated"), QStringLiteral("INTEGER NOT NULL DEFAULT 0")},
        {QStringLiteral("completion_json"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("completion_confirmed"), QStringLiteral("INTEGER NOT NULL DEFAULT 0")},
        {QStringLiteral("time_kind"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("time_date"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("completed_at"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("pending_suggestions"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("flow_json"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("archived_at"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("last_tasks_json"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("pending_diff_json"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("auto_archive_hold"), QStringLiteral("INTEGER NOT NULL DEFAULT 0")},
        {QStringLiteral("archive_mode"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("calendar_dismissed"), QStringLiteral("INTEGER NOT NULL DEFAULT 0")},
        {QStringLiteral("reference_text"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("similar_pending_id"), QStringLiteral("INTEGER NOT NULL DEFAULT 0")},
        {QStringLiteral("similar_pending_reason"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("similar_handled_ids"), QStringLiteral("TEXT NOT NULL DEFAULT ''")},
        {QStringLiteral("time_manual"), QStringLiteral("INTEGER NOT NULL DEFAULT 0")},
    };
    for (const auto &m : migrations) {
        if (present.contains(m.first))
            continue;
        QSqlQuery alter(m_db);
        if (!alter.exec(QStringLiteral(
                "ALTER TABLE goal_documents ADD COLUMN %1 %2").arg(m.first, m.second))) {
            return fail(QStringLiteral("升级目标文档数据表失败：%1").arg(alter.lastError().text()), error);
        }
    }
    QSqlQuery index(m_db);
    if (!index.exec(QStringLiteral(
            "CREATE INDEX IF NOT EXISTS idx_goal_documents_updated"
            " ON goal_documents(updated_at DESC, id DESC)"))) {
        // 索引不是功能必需；创建失败不影响文档读写，不把它当致命错误。
        m_lastError.clear();
    }
    return true;
}

bool GoalStore::open(QString *error)
{
    if (m_open)
        return true;
    if (m_dbPath != QStringLiteral(":memory:")) {
        const QFileInfo info(m_dbPath);
        if (!QDir().mkpath(info.absolutePath()))
            return fail(QStringLiteral("无法创建数据目录：%1").arg(info.absolutePath()), error);
    }
    if (!QSqlDatabase::contains(m_connectionName))
        m_db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    m_db.setDatabaseName(m_dbPath);
    if (!m_db.open())
        return fail(QStringLiteral("数据库打开失败：%1").arg(m_db.lastError().text()), error);
    QSqlQuery pragma(m_db);
    pragma.exec(QStringLiteral("PRAGMA busy_timeout = 3000"));
    if (!ensureSchema(error)) {
        m_db.close();
        return false;
    }
    m_open = true;
    m_lastError.clear();
    return true;
}

void GoalStore::close()
{
    if (m_db.isValid()) {
        if (m_db.isOpen())
            m_db.close();
        m_db = QSqlDatabase();
    }
    m_open = false;
}

QVector<GoalDocument> GoalStore::all(QString *error) const
{
    QVector<GoalDocument> result;
    if (!m_open) {
        const_cast<GoalStore *>(this)->fail(QStringLiteral("数据库还没有打开。"), error);
        return result;
    }
    QSqlQuery query(m_db);
    if (!query.exec(kSelectColumns + QStringLiteral(" ORDER BY updated_at DESC, id DESC"))) {
        const_cast<GoalStore *>(this)->fail(
            QStringLiteral("读取目标文档失败：%1").arg(query.lastError().text()), error);
        return result;
    }
    while (query.next()) {
        GoalDocument doc = readRow(query);
        if (!doc.title.trimmed().isEmpty() && !doc.content.trimmed().isEmpty())
            result.push_back(doc);
    }
    return result;
}

bool GoalStore::get(qint64 id, GoalDocument *out, QString *error) const
{
    if (!m_open) {
        const_cast<GoalStore *>(this)->fail(QStringLiteral("数据库还没有打开。"), error);
        return false;
    }
    QSqlQuery query(m_db);
    query.prepare(kSelectColumns + QStringLiteral(" WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec()) {
        const_cast<GoalStore *>(this)->fail(
            QStringLiteral("读取目标文档失败：%1").arg(query.lastError().text()), error);
        return false;
    }
    if (!query.next()) {
        const_cast<GoalStore *>(this)->fail(QStringLiteral("这份目标文档已经不存在了。"), error);
        return false;
    }
    if (out)
        *out = readRow(query);
    return true;
}

qint64 GoalStore::create(const GoalDocument &doc, QString *error)
{
    if (!m_open) {
        fail(QStringLiteral("数据库还没有打开。"), error);
        return -1;
    }
    const QString now = nowUtcIso();
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "INSERT INTO goal_documents(title, kind, content, source_name, created_at, updated_at, revision, title_generated)"
        " VALUES(?, ?, ?, ?, ?, ?, 1, ?)"));
    query.addBindValue(doc.title);
    query.addBindValue(doc.kind);
    query.addBindValue(doc.content);
    query.addBindValue(doc.sourceName);
    query.addBindValue(now);
    query.addBindValue(now);
    query.addBindValue(doc.titleGenerated ? 1 : 0);
    if (!query.exec()) {
        fail(QStringLiteral("保存目标文档失败：%1").arg(query.lastError().text()), error);
        return -1;
    }
    m_lastError.clear();
    return query.lastInsertId().toLongLong();
}

bool GoalStore::update(qint64 id, const QString &title, int kind, const QString &content,
                       const QString &sourceName, QString *error, bool titleGenerated)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "UPDATE goal_documents SET title = ?, kind = ?, content = ?, source_name = ?,"
        " title_generated = ?, updated_at = ?, revision = revision + 1 WHERE id = ?"));
    query.addBindValue(title);
    query.addBindValue(kind);
    query.addBindValue(content);
    query.addBindValue(sourceName);
    query.addBindValue(titleGenerated ? 1 : 0);
    query.addBindValue(nowUtcIso());
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("保存目标文档失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0)
        return fail(QStringLiteral("这份目标文档已经不存在了。"), error);
    m_lastError.clear();
    return true;
}

bool GoalStore::remove(qint64 id, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("DELETE FROM goal_documents WHERE id = ?"));
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("删除目标文档失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0)
        return fail(QStringLiteral("这份目标文档已经不存在了。"), error);
    m_lastError.clear();
    return true;
}

bool GoalStore::saveGeneratedTitle(qint64 id, int expectedRevision, const QString &title,
                                   QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "UPDATE goal_documents SET title = ?, title_generated = 1 WHERE id = ? AND revision = ?"));
    query.addBindValue(title);
    query.addBindValue(id);
    query.addBindValue(expectedRevision);
    if (!query.exec())
        return fail(QStringLiteral("保存 AI 标题失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0) {
        QSqlQuery check(m_db);
        check.prepare(QStringLiteral("SELECT revision FROM goal_documents WHERE id = ?"));
        check.addBindValue(id);
        if (!check.exec())
            return fail(QStringLiteral("保存 AI 标题失败：%1").arg(check.lastError().text()), error);
        if (!check.next())
            return fail(QStringLiteral("这份目标文档已经不存在了，AI 标题没有保存。"), error);
        return fail(QStringLiteral("这份目标文档在 AI 过目期间被修改了，AI 标题没有写入。"), error);
    }
    m_lastError.clear();
    return true;
}

bool GoalStore::saveReview(qint64 id, int expectedRevision, const QString &review,
                           const QString &modelLabel, const QString &reviewedAt,
                           const QString &signature, QString *error, bool titleGenerated)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "UPDATE goal_documents SET ai_review = ?, ai_model_label = ?, ai_reviewed_at = ?,"
        " ai_review_sig = ?, title_generated = CASE WHEN ? = 1 THEN 1 ELSE title_generated END"
        " WHERE id = ? AND revision = ? AND archived_at = ''"));
    query.addBindValue(review);
    query.addBindValue(modelLabel);
    query.addBindValue(reviewedAt);
    query.addBindValue(signature);
    query.addBindValue(titleGenerated ? 1 : 0);
    query.addBindValue(id);
    query.addBindValue(expectedRevision);
    if (!query.exec())
        return fail(QStringLiteral("保存 AI 反馈失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0) {
        QSqlQuery check(m_db);
        check.prepare(QStringLiteral("SELECT revision, archived_at FROM goal_documents WHERE id = ?"));
        check.addBindValue(id);
        if (!check.exec())
            return fail(QStringLiteral("保存 AI 反馈失败：%1").arg(check.lastError().text()), error);
        if (!check.next())
            return fail(QStringLiteral("这份目标文档已经不存在了，AI 反馈没有保存。"), error);
        if (!check.value(1).toString().isEmpty())
            return fail(QStringLiteral("这份目标文档已经归档，AI 反馈没有写入。"), error);
        return fail(QStringLiteral("这份目标文档在 AI 过目期间被修改了，旧反馈没有写入。"), error);
    }
    m_lastError.clear();
    return true;
}

bool GoalStore::saveReviewWithGeneratedTitle(qint64 id, int expectedRevision,
                                            const QString &newTitle, const QString &review,
                                            const QString &modelLabel, const QString &reviewedAt,
                                            const QString &reviewSignature, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    const bool replaceTitle = !newTitle.isEmpty();
    if (replaceTitle && (newTitle.size() > 80 || newTitle.trimmed().isEmpty()))
        return fail(QStringLiteral("AI 标题无效，未写入。"), error);
    if (!m_db.transaction())
        return fail(QStringLiteral("开始保存事务失败：%1").arg(m_db.lastError().text()), error);
    if (replaceTitle) {
        QSqlQuery title(m_db);
        title.prepare(QStringLiteral(
            "UPDATE goal_documents SET title = ?, title_generated = 1"
            " WHERE id = ? AND revision = ? AND archived_at = ''"));
        title.addBindValue(newTitle);
        title.addBindValue(id);
        title.addBindValue(expectedRevision);
        if (!title.exec()) {
            const QString msg = title.lastError().text();
            m_db.rollback();
            return fail(QStringLiteral("保存 AI 标题失败：%1").arg(msg), error);
        }
        if (title.numRowsAffected() <= 0) {
            m_db.rollback();
            QSqlQuery check(m_db);
            check.prepare(QStringLiteral("SELECT revision, archived_at FROM goal_documents WHERE id = ?"));
            check.addBindValue(id);
            if (check.exec() && check.next()) {
                if (!check.value(1).toString().isEmpty())
                    return fail(QStringLiteral("这份目标文档已经归档，AI 标题与反馈都没有写入。"), error);
                return fail(QStringLiteral("这份目标文档在 AI 过目期间被修改了，AI 标题与反馈都没有写入。"), error);
            }
            return fail(QStringLiteral("这份目标文档已经不存在了，AI 标题与反馈都没有保存。"), error);
        }
    }
    QSqlQuery reviewQuery(m_db);
    reviewQuery.prepare(QStringLiteral(
        "UPDATE goal_documents SET ai_review = ?, ai_model_label = ?, ai_reviewed_at = ?,"
        " ai_review_sig = ?, title_generated = CASE WHEN ? = 1 THEN 1 ELSE title_generated END"
        " WHERE id = ? AND revision = ? AND archived_at = ''"));
    reviewQuery.addBindValue(review);
    reviewQuery.addBindValue(modelLabel);
    reviewQuery.addBindValue(reviewedAt);
    reviewQuery.addBindValue(reviewSignature);
    reviewQuery.addBindValue(replaceTitle ? 1 : 0);
    reviewQuery.addBindValue(id);
    reviewQuery.addBindValue(expectedRevision);
    if (!reviewQuery.exec()) {
        const QString msg = reviewQuery.lastError().text();
        m_db.rollback();
        return fail(QStringLiteral("保存 AI 反馈失败：%1").arg(msg), error);
    }
    if (reviewQuery.numRowsAffected() <= 0) {
        m_db.rollback();
        QSqlQuery check(m_db);
        check.prepare(QStringLiteral("SELECT revision, archived_at FROM goal_documents WHERE id = ?"));
        check.addBindValue(id);
        if (check.exec() && check.next()) {
            if (!check.value(1).toString().isEmpty())
                return fail(QStringLiteral("这份目标文档已经归档，AI 反馈没有写入。"), error);
            return fail(QStringLiteral("这份目标文档在 AI 过目期间被修改了，旧反馈没有写入。"), error);
        }
        return fail(QStringLiteral("这份目标文档已经不存在了，AI 反馈没有保存。"), error);
    }
    if (!m_db.commit()) {
        const QString msg = m_db.lastError().text();
        m_db.rollback();
        return fail(QStringLiteral("保存 AI 结果失败：%1").arg(msg), error);
    }
    m_lastError.clear();
    return true;
}

bool GoalStore::saveCompletion(qint64 id, int expectedRevision, const QString &completionJson,
                               bool confirmed, const QString &timeKind, const QString &timeDate,
                               QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    // 用户/AI 没给时间节点时 Qt 可能传 null QString → 绑成 SQL NULL，撞 NOT NULL 约束。统一成空串。
    const auto nonNull = [](const QString &s) { return s.isNull() ? QStringLiteral("") : s; };
    const QString rawKind = nonNull(timeKind).trimmed();
    const QString cleanKind = rawKind.isEmpty() ? QStringLiteral("none") : rawKind;
    const QString cleanDate = nonNull(timeDate);
    QSqlQuery query(m_db);
    // v0.22：只有时间节点真变才清 auto_archive_hold；v0.27：time_manual 同理（同值确认/自定义/跳过保留手填标记）。
    // v0.28：旧 time_kind 的 '' 与规范化 'none' 视为同类型；calendar_dismissed 也只在类型或日期真变时清。
    query.prepare(QStringLiteral(
        "UPDATE goal_documents SET completion_json = ?, completion_confirmed = ?,"
        " time_kind = ?, time_date = ?,"
        " auto_archive_hold = CASE WHEN ((CASE WHEN time_kind IS NULL OR time_kind = '' THEN 'none' ELSE time_kind END) <> ? OR time_date <> ?) THEN 0 ELSE auto_archive_hold END,"
        " calendar_dismissed = CASE WHEN ((CASE WHEN time_kind IS NULL OR time_kind = '' THEN 'none' ELSE time_kind END) <> ? OR time_date <> ?) THEN 0 ELSE calendar_dismissed END,"
        " time_manual = CASE WHEN ((CASE WHEN time_kind IS NULL OR time_kind = '' THEN 'none' ELSE time_kind END) <> ? OR time_date <> ?) THEN 0 ELSE time_manual END"
        " WHERE id = ? AND revision = ? AND archived_at = ''"));
    query.addBindValue(nonNull(completionJson));
    query.addBindValue(confirmed ? 1 : 0);
    query.addBindValue(cleanKind);
    query.addBindValue(cleanDate);
    query.addBindValue(cleanKind);
    query.addBindValue(cleanDate);
    query.addBindValue(cleanKind);
    query.addBindValue(cleanDate);
    query.addBindValue(cleanKind);
    query.addBindValue(cleanDate);
    query.addBindValue(id);
    query.addBindValue(expectedRevision);
    if (!query.exec())
        return fail(QStringLiteral("保存完成判定失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0) {
        QSqlQuery check(m_db);
        check.prepare(QStringLiteral("SELECT revision, archived_at FROM goal_documents WHERE id = ?"));
        check.addBindValue(id);
        if (check.exec() && check.next()) {
            if (!check.value(1).toString().isEmpty())
                return fail(QStringLiteral("这份目标文档已经归档，完成判定没有写入。"), error);
            return fail(QStringLiteral("这份目标文档已被修改，完成判定没有写入。"), error);
        }
        return fail(QStringLiteral("这份目标文档已经不存在了，完成判定没有保存。"), error);
    }
    m_lastError.clear();
    return true;
}

bool GoalStore::saveTimeNode(qint64 id, int expectedRevision, const QString &completionJson,
                             const QString &timeKind, const QString &timeDate, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    const auto nonNull = [](const QString &s) { return s.isNull() ? QStringLiteral("") : s; };
    const QString rawKind = nonNull(timeKind).trimmed();
    const QString cleanKind = rawKind.isEmpty() ? QStringLiteral("none") : rawKind;
    const QString cleanDate = nonNull(timeDate);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "UPDATE goal_documents SET completion_json = ?, time_kind = ?, time_date = ?, time_manual = 1,"
        " auto_archive_hold = CASE WHEN ((CASE WHEN time_kind IS NULL OR time_kind = '' THEN 'none' ELSE time_kind END) <> ? OR time_date <> ?) THEN 0 ELSE auto_archive_hold END,"
        " calendar_dismissed = CASE WHEN ((CASE WHEN time_kind IS NULL OR time_kind = '' THEN 'none' ELSE time_kind END) <> ? OR time_date <> ?) THEN 0 ELSE calendar_dismissed END"
        " WHERE id = ? AND revision = ?"));
    query.addBindValue(nonNull(completionJson));
    query.addBindValue(cleanKind);
    query.addBindValue(cleanDate);
    query.addBindValue(cleanKind);
    query.addBindValue(cleanDate);
    query.addBindValue(cleanKind);
    query.addBindValue(cleanDate);
    query.addBindValue(id);
    query.addBindValue(expectedRevision);
    if (!query.exec())
        return fail(QStringLiteral("保存时间节点失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0) {
        QSqlQuery check(m_db);
        check.prepare(QStringLiteral("SELECT revision FROM goal_documents WHERE id = ?"));
        check.addBindValue(id);
        if (check.exec() && check.next())
            return fail(QStringLiteral("这份目标文档刚被修改过，时间节点没有写入；请重试。"), error);
        return fail(QStringLiteral("这份目标文档已经不存在了，时间节点没有保存。"), error);
    }
    m_lastError.clear();
    return true;
}

bool GoalStore::setCalendarDismissed(qint64 id, bool dismissed, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("UPDATE goal_documents SET calendar_dismissed = ? WHERE id = ?"));
    query.addBindValue(dismissed ? 1 : 0);
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("保存日历提议状态失败：%1").arg(query.lastError().text()), error);
    m_lastError.clear();
    return true;
}

bool GoalStore::saveGoalContextState(qint64 id, const QString &referenceText, int pendingArchiveId,
                                     const QString &pendingReason, const QString &handledIdsJson,
                                     QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    const auto nonNull = [](const QString &s) { return s.isNull() ? QStringLiteral("") : s; };
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "UPDATE goal_documents SET reference_text = ?, similar_pending_id = ?,"
        " similar_pending_reason = ?, similar_handled_ids = ? WHERE id = ?"));
    query.addBindValue(nonNull(referenceText));
    query.addBindValue(qMax(0, pendingArchiveId));
    query.addBindValue(pendingArchiveId > 0 ? nonNull(pendingReason) : QStringLiteral(""));
    query.addBindValue(nonNull(handledIdsJson));
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("保存参考/相似状态失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0)
        return fail(QStringLiteral("这份目标文档已经不存在了。"), error);
    m_lastError.clear();
    return true;
}

bool GoalStore::savePendingSuggestions(qint64 id, const QString &json, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("UPDATE goal_documents SET pending_suggestions = ? WHERE id = ? AND archived_at = ''"));
    query.addBindValue(json.isNull() ? QStringLiteral("") : json);
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("保存任务建议草稿失败：%1").arg(query.lastError().text()), error);
    m_lastError.clear();
    return true;
}

bool GoalStore::saveFlow(qint64 id, const QString &flowJson, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("UPDATE goal_documents SET flow_json = ? WHERE id = ?"));
    query.addBindValue(flowJson.isNull() ? QStringLiteral("") : flowJson);
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("保存未完成的问答草稿失败：%1").arg(query.lastError().text()), error);
    m_lastError.clear();
    return true;
}

bool GoalStore::markCompleted(qint64 id, const QString &completedAt, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("UPDATE goal_documents SET completed_at = ? WHERE id = ?"));
    query.addBindValue(completedAt);
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("保存阶段完成状态失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0) {
        QSqlQuery check(m_db);
        check.prepare(QStringLiteral("SELECT id FROM goal_documents WHERE id = ?"));
        check.addBindValue(id);
        if (check.exec() && check.next())
            return fail(QStringLiteral("没有可更新的目标文档。"), error);
        return fail(QStringLiteral("这份目标文档已经不存在了，无法标记完成。"), error);
    }
    m_lastError.clear();
    return true;
}

bool GoalStore::clearDerived(qint64 id, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSet<int> keptUser;
    QSqlQuery sel(m_db);
    sel.prepare(QStringLiteral("SELECT similar_handled_ids FROM goal_documents WHERE id = ?"));
    sel.addBindValue(id);
    if (!sel.exec())
        return fail(QStringLiteral("读取相似目标处理记录失败：%1").arg(sel.lastError().text()), error);
    if (sel.next())
        keptUser = parseSimilarHandledIds(sel.value(0).toString()).user;
    const QString keptSimilarJson = serializeSimilarHandledIds(keptUser, QSet<int>());

    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "UPDATE goal_documents SET ai_review = '', ai_model_label = '', ai_reviewed_at = '',"
        " ai_review_sig = '', completion_json = '', completion_confirmed = 0,"
        " time_kind = CASE WHEN time_manual = 1 AND kind = 0 THEN time_kind ELSE '' END,"
        " time_date = CASE WHEN time_manual = 1 AND kind = 0 THEN time_date ELSE '' END,"
        " pending_suggestions = '', flow_json = '', pending_diff_json = '',"
        " calendar_dismissed = CASE WHEN time_manual = 1 AND kind = 0 THEN calendar_dismissed ELSE 0 END,"
        " similar_pending_id = 0, similar_pending_reason = '', similar_handled_ids = ? WHERE id = ?"));
    query.addBindValue(keptSimilarJson);
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("清理旧的 AI 内容失败：%1").arg(query.lastError().text()), error);
    m_lastError.clear();
    return true;
}

bool GoalStore::saveLastTasks(qint64 id, const QString &json, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("UPDATE goal_documents SET last_tasks_json = ? WHERE id = ?"));
    query.addBindValue(json.isNull() ? QStringLiteral("") : json); // null QString 会绑成 SQL NULL，撞 NOT NULL
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("保存上次 AI 任务集失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0)
        return fail(QStringLiteral("这份目标文档已经不存在了。"), error);
    m_lastError.clear();
    return true;
}

bool GoalStore::savePendingDiff(qint64 id, const QString &json, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral("UPDATE goal_documents SET pending_diff_json = ? WHERE id = ?"));
    query.addBindValue(json.isNull() ? QStringLiteral("") : json);
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("保存差分草稿失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0)
        return fail(QStringLiteral("这份目标文档已经不存在了。"), error);
    m_lastError.clear();
    return true;
}

bool GoalStore::setArchived(qint64 id, const QString &archivedAt, bool hold,
                            const QString &archiveMode, QString *error)
{
    if (!m_open)
        return fail(QStringLiteral("数据库还没有打开。"), error);
    QSqlQuery query(m_db);
    query.prepare(QStringLiteral(
        "UPDATE goal_documents SET archived_at = ?, auto_archive_hold = ?, archive_mode = ? WHERE id = ?"));
    query.addBindValue(archivedAt.isNull() ? QStringLiteral("") : archivedAt);
    query.addBindValue(hold ? 1 : 0);
    query.addBindValue(archiveMode.isNull() ? QStringLiteral("") : archiveMode);
    query.addBindValue(id);
    if (!query.exec())
        return fail(QStringLiteral("归档目标失败：%1").arg(query.lastError().text()), error);
    if (query.numRowsAffected() <= 0)
        return fail(QStringLiteral("这份目标文档已经不存在了。"), error);
    m_lastError.clear();
    return true;
}
