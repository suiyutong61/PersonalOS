// B 段偏好接入：Q21 静默时段 → 提醒投递的静默判定。
#include <QtTest>

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlQuery>
#include <QTime>

#include "application/usecases/operations/OperationUseCases.h"
#include "database/DatabaseManager.h"
#include "database/Migrations.h"
#include "infrastructure/persistence/UserProfileBootstrap.h"
#include "domain/foundation/Uid.h"
#include "application/usecases/state/StateUseCases.h"
#include "infrastructure/foundation/QtSystemClock.h"
#include "infrastructure/foundation/QtUidGenerator.h"
#include "infrastructure/persistence/SqlStateRepository.h"
#include "presentation/viewmodels/VmSupport.h"

using namespace PersonOS;

class TstPreferences : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        m_path = QDir::temp().filePath(QStringLiteral("personos_preferences_test.db"));
        QFile::remove(m_path);
        QFile::remove(m_path + QStringLiteral("-wal"));
        QFile::remove(m_path + QStringLiteral("-shm"));
        qputenv("PERSONOS_DB_PATH", m_path.toUtf8());
        QVERIFY2(DatabaseManager::instance().open(),
                 qPrintable(DatabaseManager::instance().lastError()));
        QVERIFY(Infrastructure::ensureStartupSeeded(DatabaseManager::instance().database()));
        QCOMPARE(Migrations::kLatestVersion, 19);
    }

    void q21TextBecomesQuietWindow()
    {
        // 没有回答：空窗口，不静默。
        QCOMPARE(QString::fromStdString(Presentation::onboardingQuietHoursJson(
                     DatabaseManager::instance().database())),
                 QStringLiteral("{}"));

        QSqlQuery user(DatabaseManager::instance().database());
        QVERIFY(user.exec(QStringLiteral("SELECT id FROM user_profiles_v3 LIMIT 1")));
        QVERIFY(user.next());
        QSqlQuery insert(DatabaseManager::instance().database());
        insert.prepare(QStringLiteral(
            "INSERT INTO onboarding_answers_v13(uid,user_id,question_code,answer_state,"
            "answer_json,answered_at,updated_at,revision) VALUES(?,?,?,?,?,?,?,1)"));
        insert.addBindValue(QStringLiteral("q21-answer"));
        insert.addBindValue(user.value(0).toInt());
        insert.addBindValue(QStringLiteral("Q21"));
        insert.addBindValue(QStringLiteral("answered"));
        insert.addBindValue(QStringLiteral(
            "{\"text\":\"23:00–07:00 不要提醒；只提醒截止时间\",\"selected\":[],\"unknown\":false}"));
        insert.addBindValue(QStringLiteral("2026-12-14T10:00:00Z"));
        insert.addBindValue(QStringLiteral("2026-12-14T10:00:00Z"));
        QVERIFY(insert.exec());

        const QString json = QString::fromStdString(Presentation::onboardingQuietHoursJson(
            DatabaseManager::instance().database()));
        const QJsonObject object = QJsonDocument::fromJson(json.toUtf8()).object();
        QCOMPARE(object.value(QStringLiteral("start")).toString(), QStringLiteral("23:00"));
        QCOMPARE(object.value(QStringLiteral("end")).toString(), QStringLiteral("07:00"));

        const std::string global = json.toStdString();
        // 跨午夜窗口：23:30 与 06:59 静默，12:00 不静默。
        QVERIFY(Application::inReminderQuietHours("{}", global, QTime(23, 30)));
        QVERIFY(Application::inReminderQuietHours("{}", global, QTime(6, 59)));
        QVERIFY(!Application::inReminderQuietHours("{}", global, QTime(12, 0)));
        // 规则级窗口独立生效，与全局任一命中即静默。
        QVERIFY(Application::inReminderQuietHours(
            "{\"start\":\"12:00\",\"end\":\"13:00\"}", "{}", QTime(12, 30)));
        QVERIFY(!Application::inReminderQuietHours(
            "{\"start\":\"12:00\",\"end\":\"13:00\"}", global, QTime(14, 0)));
        QVERIFY(Application::inReminderQuietHours(
            "{\"start\":\"12:00\",\"end\":\"13:00\"}", global, QTime(23, 50)));
    }

    void q27GrantsChatExtraction()
    {
        QSqlQuery user(DatabaseManager::instance().database());
        QVERIFY(user.exec(QStringLiteral("SELECT id,uid FROM user_profiles_v3 LIMIT 1")));
        QVERIFY(user.next());
        const int userId = user.value(0).toInt();
        const auto userUid = Domain::Uid::parse(user.value(1).toString().toStdString());
        QVERIFY(userUid);
        Infrastructure::QtSystemClock clock;
        Infrastructure::QtUidGenerator uids;
        Infrastructure::SqlStateRepository stateRepo(DatabaseManager::instance().database(), clock);
        Application::StateUseCases states(stateRepo, uids, clock);
        QVERIFY(!states.chatExtractionEnabled(*userUid).value());   // 默认关闭

        QSqlQuery insert(DatabaseManager::instance().database());
        insert.prepare(QStringLiteral(
            "INSERT INTO onboarding_answers_v13(uid,user_id,question_code,answer_state,"
            "answer_json,answered_at,updated_at,revision) VALUES('q27-answer',?, 'Q27','answered',?,?,?,1)"));
        insert.addBindValue(userId);
        insert.addBindValue(QStringLiteral(
            "{\"text\":\"允许，但只作为待确认候选\",\"selected\":[],\"unknown\":false}"));
        insert.addBindValue(QStringLiteral("2026-12-14T10:00:00Z"));
        insert.addBindValue(QStringLiteral("2026-12-14T10:00:00Z"));
        QVERIFY(insert.exec());
        insert.finish();

        Presentation::applyBOnboardingPreferences(DatabaseManager::instance().database());
        QVERIFY(states.chatExtractionEnabled(*userUid).value());

        QSqlQuery update(DatabaseManager::instance().database());
        update.prepare(QStringLiteral(
            "UPDATE onboarding_answers_v13 SET answer_json=? WHERE uid='q27-answer'"));
        update.addBindValue(QStringLiteral(
            "{\"text\":\"不允许\",\"selected\":[],\"unknown\":false}"));
        QVERIFY(update.exec());
        update.finish();
        Presentation::applyBOnboardingPreferences(DatabaseManager::instance().database());
        QVERIFY(!states.chatExtractionEnabled(*userUid).value());
    }

    void q25NoAssessmentPreference()
    {
        QSqlQuery user(DatabaseManager::instance().database());
        QVERIFY(user.exec(QStringLiteral("SELECT id FROM user_profiles_v3 LIMIT 1")));
        QVERIFY(user.next());
        const int userId = user.value(0).toInt();
        user.finish();
        QVERIFY(!Presentation::onboardingPrefersNoAssessment(
            DatabaseManager::instance().database()));
        QSqlQuery insert(DatabaseManager::instance().database());
        insert.prepare(QStringLiteral(
            "INSERT INTO onboarding_answers_v13(uid,user_id,question_code,answer_state,"
            "answer_json,answered_at,updated_at,revision) VALUES('q25-answer',?,'Q25','answered',?,?,?,1)"));
        insert.addBindValue(userId);
        insert.addBindValue(QStringLiteral(
            "{\"text\":\"不需要\",\"selected\":[],\"unknown\":false}"));
        insert.addBindValue(QStringLiteral("2026-12-14T10:00:00Z"));
        insert.addBindValue(QStringLiteral("2026-12-14T10:00:00Z"));
        QVERIFY(insert.exec());
        insert.finish();
        QVERIFY(Presentation::onboardingPrefersNoAssessment(
            DatabaseManager::instance().database()));
        QSqlQuery update(DatabaseManager::instance().database());
        QVERIFY(update.exec(QStringLiteral(
            "UPDATE onboarding_answers_v13 SET answer_json="
            "'{\"text\":\"需要，阶段末验收\",\"selected\":[],\"unknown\":false}' "
            "WHERE uid='q25-answer'")));
        update.finish();
        QVERIFY(!Presentation::onboardingPrefersNoAssessment(
            DatabaseManager::instance().database()));
    }

private:
    QString m_path;
};

QTEST_GUILESS_MAIN(TstPreferences)
#include "tst_preferences.moc"
