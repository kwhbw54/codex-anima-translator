#include "settings_migration.h"

#include "diagnostic_log.h"
#include "overlay_preferences.h"

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QSaveFile>
#include <QSettings>
#include <QVersionNumber>
#include <QWindow>

namespace cact {
namespace {
const QString VersionKey = QStringLiteral("settingsVersion");
const QString Pending = QStringLiteral("migration-0.2.0.pending");

bool legacy(const QString &version)
{
    qsizetype end = 0;
    const auto number = QVersionNumber::fromString(version, &end);
    return end == version.size() && number.majorVersion() == 0 && number.minorVersion() == 1;
}

bool removed(const QString &name, const QString &key)
{
    if (name == u"local-model.ini")
        return key == u"local/translateParty";
    return name == u"openai.ini" && (key == u"openai/translatePrivateChat" ||
        (key.startsWith(u"accounts/") && key.endsWith(u"/translatePrivateChat") && key.count(u'/') == 2));
}

bool saveBytes(const QString &path, const QByteArray &bytes)
{
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}
} // namespace

void saveSettings(QSettings &settings)
{
    settings.setValue(VersionKey, SettingsVersion);
    settings.sync();
}

MigrationResult migrateSettings(const QString &profile)
{
    if (profile.isEmpty())
        return {};
    const QDir dir(profile);
    const QString overlay = QStringLiteral("overlays.json");
    QStringList files;
    QList<OverlaySettings> windows;
    QMap<QString, QStringList> permissions;
    bool font = false, move = false;
    // Validate every source before changing any file. Never downgrade a newer profile.
    for (const QString &name : QStringList{overlay, "openai.ini", "local-model.ini", "chat-history.ini"}) {
        QFile file(dir.filePath(name));
        const QFileInfo info(file);
        const MigrationResult invalid{QStringLiteral("%1 を読み込めません。ファイルの形式・バージョン・アクセス権を確認してください。").arg(name), {}};
        if (info.isSymLink())
            return invalid;
        if (!info.exists())
            continue;
        if (!info.isFile() || !file.open(QIODevice::ReadOnly))
            return invalid;
        QString version;
        if (name == overlay) {
            windows = readOverlaySettings(file.fileName());
            if (windows.isEmpty())
                return invalid;
            const auto root = QJsonDocument::fromJson(file.readAll()).object();
            version = root.value(VersionKey).toString("0.1.0");
            if (root.contains(VersionKey) && !root.value(VersionKey).isString())
                return invalid;
            const auto rows = root.value("windows").toArray();
            if (rows.size() != windows.size())
                return invalid;
            for (const auto &row : rows) {
                const auto obj = row.toObject();
                font |= obj.contains("fontSize");
                move |= obj.contains("clickThrough") || obj.contains("positionLocked");
                if (obj.contains("channels") && !obj.value("channels").isObject())
                    return invalid;
                const auto channels = obj.value("channels").toObject();
                for (const auto &channel : channels) {
                    const auto data = channel.toObject();
                    if (!channel.isObject() || (data.contains("visible") && !data.value("visible").isBool()))
                        return invalid;
                }
            }
        } else {
            QSettings ini(file.fileName(), QSettings::IniFormat);
            version = ini.value(VersionKey, "0.1.0").toString();
            for (const auto &key : ini.allKeys()) {
                if (legacy(version) && removed(name, key)) {
                    const QString provider = name == u"local-model.ini" ? QStringLiteral("ローカル")
                        : key.startsWith(u"accounts/gemini") ? QStringLiteral("Gemini") : QStringLiteral("ChatGPT");
                    permissions[provider] << (ini.value(key).toBool() ? "ON" : "OFF");
                }
            }
            if (ini.status() != QSettings::NoError)
                return invalid;
        }
        if (version == SettingsVersion)
            continue;
        if (!legacy(version))
            return invalid;
        files << name;
    }

    QFile pending(dir.filePath(Pending));
    if (QFileInfo(pending).isSymLink())
        return {QStringLiteral("移行記録を確認できません。"), {}};
    QString notice;
    if (pending.exists()) {
        if (!pending.open(QIODevice::ReadOnly))
            return {QStringLiteral("移行記録を読み込めません。"), {}};
        notice = QString::fromUtf8(pending.read(16384));
        pending.close();
    }
    if (files.isEmpty())
        return {{}, notice};

    for (const auto &name : files) {
        const auto path = dir.filePath(name);
        auto backup = path + ".v0.1.bak";
        for (int i = 1; QFileInfo::exists(backup); ++i)
            backup = path + QStringLiteral(".v0.1.bak.%1").arg(i);
        if (!QFile::copy(path, backup))
            return {QStringLiteral("%1 のバックアップを作成できません。").arg(name), {}};
    }
    if (notice.isEmpty()) {
        quint32 mask = windows.isEmpty() ? AllOverlayChannels : 0;
        for (const auto &window : windows)
            mask |= window.visibleChannels;
        const auto state = [mask](ChatChannel channel) {
            return (mask & (1u << static_cast<int>(channel))) ? "ON" : "OFF";
        };
        notice = QStringLiteral("翻訳対象をオーバーレイのフィルタに統合しました。サービス別・キー別の送信許可とローカルのPT専用設定は廃止しました。");
        for (auto it = permissions.cbegin(); it != permissions.cend(); ++it)
            notice += QStringLiteral("\n旧設定  %1　ON %2件 / OFF %3件").arg(it.key()).arg(it->count("ON")).arg(it->count("OFF"));
        notice += QStringLiteral("\n\n移行後　PT %1　ギルド %2　ささやき %3　個別チャット %4\n"
            "旧設定がOFFでも、どれかの画面でONなら翻訳対象です。クラウド利用時は本文が外部に送信されます。"
            "除外するには全画面の「設定」で該当チャンネルをオフにしてください。").arg(
                state(ChatChannel::Party), state(ChatChannel::Guild), state(ChatChannel::Whisper), state(ChatChannel::Private));
        if (font)
            notice += QStringLiteral("\n\n共通の文字サイズは原文と訳文の個別設定に引き継ぎました。");
        if (move)
            notice += QStringLiteral("\nクリック透過・位置固定の設定は廃止し、位置調整は「移動」にまとめました。");
        notice += QStringLiteral("\n\n引き継いだ設定　%1\n変換前のファイルは同じフォルダに .v0.1.bak 付きで保存しました。").arg(files.join("、"));
        if (!saveBytes(pending.fileName(), notice.toUtf8()))
            return {QStringLiteral("移行記録を保存できません。"), {}};
    }
    for (const auto &name : files) {
        const auto path = dir.filePath(name);
        bool ok;
        if (name == overlay) {
            ok = writeOverlaySettings(path, windows);
        } else {
            QSettings ini(path, QSettings::IniFormat);
            for (const auto &key : ini.allKeys())
                if (removed(name, key))
                    ini.remove(key);
            saveSettings(ini);
            ok = ini.status() == QSettings::NoError;
        }
        if (!ok)
            return {QStringLiteral("%1 を変換できません。書き込み権限と空き容量を確認してください。").arg(name), {}};
        qCInfo(activityLog, "Settings migrated: %s v0.1 -> %s", qPrintable(name), qPrintable(SettingsVersion));
    }
    return {{}, notice};
}

bool prepareSettings(QQmlEngine &engine, const QString &profile)
{
    const auto result = migrateSettings(profile);
    const bool failed = !result.error.isEmpty();
    if (!failed && result.notice.isEmpty())
        return true;
    if (failed)
        qCWarning(activityLog, "Settings migration failed: %s", qPrintable(result.error));
    QQmlComponent component(&engine, QUrl(QStringLiteral("qrc:/cact/SettingsMigration.qml")));
    auto *window = qobject_cast<QWindow *>(component.createWithInitialProperties({
        {"failed", failed}, {"message", failed ? result.error : result.notice}}));
    if (!window) {
        qCWarning(activityLog, "Cannot display settings migration notice");
        return false;
    }
    window->QObject::setParent(&engine);
    window->show();
    if (failed) {
        QEventLoop loop;
        QObject::connect(window, &QWindow::visibleChanged, &loop, &QEventLoop::quit);
        loop.exec();
        return false;
    }
    if (!QFile::remove(QDir(profile).filePath(Pending)))
        qCWarning(activityLog, "Could not clear settings migration notice");
    return true;
}
} // namespace cact
