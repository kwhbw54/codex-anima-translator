#pragma once

#include <QString>

class QQmlEngine;
class QSettings;

namespace cact {

// Change only when the settings format changes, independently of patch builds.
inline const QString SettingsVersion = QStringLiteral("0.2.0");
void saveSettings(QSettings &settings);
struct MigrationResult {
    QString error;
    QString notice;
};
MigrationResult migrateSettings(const QString &profile);
bool prepareSettings(QQmlEngine &engine, const QString &profile);

} // namespace cact
