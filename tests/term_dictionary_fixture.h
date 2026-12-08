#pragma once

#include <QList>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>

#include <array>

namespace cact::test {

using TermRow = std::array<QString, 3>;

inline bool writeTermDictionary(const QString &path, const QList<TermRow> &rows, int version = 1)
{
    const auto name = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto cleanup = qScopeGuard([&name] { QSqlDatabase::removeDatabase(name); });
    auto database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
    database.setDatabaseName(path);
    if (!database.open() || !database.transaction()) {
        return false;
    }
    QSqlQuery query(database);
    if (!query.exec(QStringLiteral("PRAGMA user_version=%1").arg(version)) ||
        !query.exec(QStringLiteral("CREATE TABLE cact_terms(id INTEGER PRIMARY KEY, en TEXT, ko TEXT, ja TEXT)")) ||
        !query.prepare(QStringLiteral("INSERT INTO cact_terms(en,ko,ja) VALUES(?,?,?)"))) {
        return false;
    }
    for (const auto &row : rows) {
        for (int i = 0; i < static_cast<int>(row.size()); ++i) {
            query.bindValue(i, row[i]);
        }
        if (!query.exec()) {
            return false;
        }
    }
    return database.commit();
}

} // namespace cact::test
