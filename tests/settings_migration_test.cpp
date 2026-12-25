#include "overlay_preferences.h"
#include "settings_migration.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlEngine>
#include <QSettings>
#include <QTemporaryDir>
#include <QWindow>
#include <QtTest>

class SettingsMigrationTest : public QObject {
    Q_OBJECT
private slots:
    void upgradesProfileOnce();
    void protectsUnsupportedProfile();
};

void SettingsMigrationTest::upgradesProfileOnce()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(cact::migrateSettings(dir.path()).notice.isEmpty());
    const auto path = dir.filePath("overlays.json");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray old = R"({"version":1,"windows":[
      {"fontSize":22,"channels":{"party":{"visible":false},"guild":{"visible":false}}},
      {"channels":{"party":{"visible":true},"guild":{"visible":false}}}]})";
    QCOMPARE(file.write(old), old.size());
    file.close();
    const auto cloud = dir.filePath("openai.ini");
    const auto local = dir.filePath("local-model.ini");
    const auto history = dir.filePath("chat-history.ini");
    {
        QSettings ini(cloud, QSettings::IniFormat);
        ini.setValue("openai/translatePrivateChat", true);
        ini.setValue("accounts/gemini-test/translatePrivateChat", false);
        ini.setValue("accounts/gemini-test/model", "test-model");
        QSettings model(local, QSettings::IniFormat);
        model.setValue("local/translateParty", false);
        model.setValue("local/port", 12345);
        QSettings log(history, QSettings::IniFormat);
        log.setValue("settingsVersion", "0.1.3");
        log.setValue("enabled", true);
    }
    const auto result = cact::migrateSettings(dir.path());
    QVERIFY2(result.error.isEmpty(), qPrintable(result.error));
    QVERIFY(result.notice.contains("PT ON"));
    QVERIFY(result.notice.contains("ギルド OFF"));
    QVERIFY(result.notice.contains("Gemini　ON 0件 / OFF 1件"));
    QVERIFY(result.notice.contains("文字サイズ"));
    QCOMPARE(cact::readOverlaySettings(path).size(), 2);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(QJsonDocument::fromJson(file.readAll()).object().value("settingsVersion").toString(), cact::SettingsVersion);
    QFile backup(path + ".v0.1.bak");
    QVERIFY(backup.open(QIODevice::ReadOnly));
    QCOMPARE(backup.readAll(), old);
    for (const auto &name : {cloud, local, history}) {
        QSettings ini(name, QSettings::IniFormat);
        QCOMPARE(ini.value("settingsVersion").toString(), cact::SettingsVersion);
        QVERIFY(!ini.contains("local/translateParty"));
        QVERIFY(!ini.contains("openai/translatePrivateChat"));
        QVERIFY(!ini.contains("accounts/gemini-test/translatePrivateChat"));
    }
    QCOMPARE(QSettings(cloud, QSettings::IniFormat).value("accounts/gemini-test/model").toString(), "test-model");
    QCOMPARE(QSettings(local, QSettings::IniFormat).value("local/port").toInt(), 12345);
    QVERIFY(QSettings(history, QSettings::IniFormat).value("enabled").toBool());
    // Restart between conversion and showing the notice.
    QQmlEngine engine;
    QVERIFY(cact::prepareSettings(engine, dir.path()));
    auto *window = engine.findChild<QWindow *>();
    QVERIFY(window && window->isVisible());
    QCOMPARE(window->property("message").toString(), result.notice);
    QVERIFY(window->close());
    const auto restart = cact::migrateSettings(dir.path());
    QVERIFY(restart.error.isEmpty() && restart.notice.isEmpty());
    QVERIFY(!QFileInfo::exists(path + ".v0.1.bak.1"));
}

void SettingsMigrationTest::protectsUnsupportedProfile()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath("openai.ini");
    {
        QSettings ini(path, QSettings::IniFormat);
        ini.setValue("openai/translatePrivateChat", true);
        QSettings newer(dir.filePath("chat-history.ini"), QSettings::IniFormat);
        newer.setValue("settingsVersion", "0.3.0");
    }
    QVERIFY(!cact::migrateSettings(dir.path()).error.isEmpty());
    QVERIFY(!QFileInfo::exists(path + ".v0.1.bak"));
    QVERIFY(QSettings(path, QSettings::IniFormat).contains("openai/translatePrivateChat"));
    QFile invalid(dir.filePath("overlays.json"));
    QVERIFY(invalid.open(QIODevice::WriteOnly));
    invalid.write("{");
    invalid.close();
    QVERIFY(cact::migrateSettings(dir.path()).error.contains("overlays.json"));
    QCOMPARE(invalid.size(), 1);
}

QTEST_MAIN(SettingsMigrationTest)
#include "settings_migration_test.moc"
