#include "term_dictionary.h"

#include <QFileInfo>
#include <QScopeGuard>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>
#include <QUrl>
#include <QUuid>
#include <QVariant>

#include <algorithm>

namespace cact {
namespace {

constexpr qint64 MaxDictionaryBytes = 16 * 1024 * 1024;
constexpr qsizetype MaxMessageUnits = 2048;
constexpr qsizetype MaxTermBytes = 4 * TermDictionary::MaxTermUnits;
constexpr int DictionaryVersion = 1;

QString folded(QStringView text)
{
    return text.toString().normalized(QString::NormalizationForm_KC).toCaseFolded();
}

QString usableTerm(const QVariant &value)
{
    auto text = value.toString().trimmed();
    if (text.size() > TermDictionary::MaxTermUnits || folded(text).size() > TermDictionary::MaxTermUnits ||
        std::any_of(text.cbegin(), text.cend(), [](QChar character) {
            switch (character.category()) {
            case QChar::Other_Control:
            case QChar::Other_Format:
            case QChar::Separator_Line:
            case QChar::Separator_Paragraph:
                return true;
            default:
                return character == QChar::ReplacementCharacter;
            }
        })) {
        return {};
    }
    return text;
}

bool wordCharacter(QChar character)
{
    return character.isLetterOrNumber() || character.isMark() || character == u'_';
}

bool endsTerm(QStringView remaining, TranslationLanguage language)
{
    if (remaining.isEmpty() || !wordCharacter(remaining.front())) {
        return true;
    }
    if (language != TranslationLanguage::Korean) {
        return false;
    }
    constexpr QStringView particles[]{u"은", u"는", u"이", u"가", u"을", u"를", u"에", u"에서", u"으로", u"로",
                                     u"와", u"과", u"도", u"만", u"에게", u"한테", u"부터", u"까지"};
    return std::any_of(std::begin(particles), std::end(particles), [remaining](QStringView particle) {
        return remaining.startsWith(particle) &&
               (remaining.size() == particle.size() || !wordCharacter(remaining.at(particle.size())));
    });
}

} // namespace

std::optional<TermDictionary> TermDictionary::load(const QString &path)
{
    const QFileInfo file(path);
    if (!file.isFile() || file.size() < 1 || file.size() > MaxDictionaryBytes) {
        return std::nullopt;
    }
    const auto canonicalPath = file.canonicalFilePath();
    if (canonicalPath.isEmpty() || QFileInfo::exists(canonicalPath + QStringLiteral("-wal")) ||
        QFileInfo::exists(canonicalPath + QStringLiteral("-journal"))) {
        return std::nullopt;
    }

    auto uri = QUrl::fromLocalFile(canonicalPath);
    uri.setQuery(QStringLiteral("mode=ro&immutable=1"));
    const auto name = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto cleanup = qScopeGuard([&name] { QSqlDatabase::removeDatabase(name); });
    auto database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), name);
    database.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY;QSQLITE_OPEN_URI;QSQLITE_BUSY_TIMEOUT=0"));
    database.setDatabaseName(uri.toString(QUrl::FullyEncoded));
    if (!database.open()) {
        return std::nullopt;
    }

    QSqlQuery query(database);
    query.setForwardOnly(true);
    if (!query.exec(QStringLiteral("PRAGMA trusted_schema=OFF")) ||
        !query.exec(QStringLiteral("PRAGMA user_version")) || !query.next() ||
        query.value(0).toInt() != DictionaryVersion ||
        !query.exec(QStringLiteral("SELECT sql FROM main.sqlite_master WHERE type='table' AND name='cact_terms'")) ||
        !query.next() || !query.value(0).toString().startsWith(QStringLiteral("CREATE TABLE "), Qt::CaseInsensitive)) {
        return std::nullopt;
    }
    if (!query.prepare(QStringLiteral(
            "SELECT CASE WHEN typeof(en)='text' AND length(CAST(en AS BLOB))<=:bytes THEN en END,"
            " CASE WHEN typeof(ko)='text' AND length(CAST(ko AS BLOB))<=:bytes THEN ko END,"
            " CASE WHEN typeof(ja)='text' AND length(CAST(ja AS BLOB))<=:bytes THEN ja END"
            " FROM main.cact_terms ORDER BY _rowid_ LIMIT :rows"))) {
        return std::nullopt;
    }
    query.bindValue(QStringLiteral(":bytes"), MaxTermBytes);
    query.bindValue(QStringLiteral(":rows"), MaxRows + 1);
    if (!query.exec()) {
        return std::nullopt;
    }

    TermDictionary dictionary;
    int rows = 0;
    while (query.next()) {
        if (++rows > MaxRows) {
            return std::nullopt;
        }
        dictionary.add({usableTerm(query.value(0)), usableTerm(query.value(1)), usableTerm(query.value(2))});
    }
    if (query.lastError().isValid()) {
        return std::nullopt;
    }
    return dictionary;
}

void TermDictionary::add(const Row &row)
{
    for (std::size_t source = 0; source < row.size(); ++source) {
        if (row[source].isEmpty()) {
            continue;
        }
        auto &translations = terms_[source][folded(row[source])];
        for (std::size_t target = 0; target < row.size(); ++target) {
            if (source == target || row[target].isEmpty()) {
                continue;
            }
            auto &translation = translations[target];
            if (translation.text.isEmpty()) {
                translation.text = row[target];
            } else if (folded(translation.text) != folded(row[target])) {
                translation.ambiguous = true;
            }
        }
    }
}

QString TermDictionary::lookup(QStringView term, TranslationLanguage source, TranslationLanguage target) const
{
    const auto from = static_cast<std::size_t>(source);
    const auto to = static_cast<std::size_t>(target);
    if (from >= terms_.size() || to >= LanguageCount || term.size() > MaxTermUnits) {
        return {};
    }
    const auto &terms = terms_[from];
    const auto entry = terms.find(folded(term.trimmed()));
    return entry == terms.end() || entry->second[to].ambiguous ? QString{} : entry->second[to].text;
}

QList<TermDictionary::Hint> TermDictionary::hints(QStringView text, TranslationLanguage source,
                                                TranslationLanguage target) const
{
    const auto from = static_cast<std::size_t>(source);
    const auto to = static_cast<std::size_t>(target);
    if (from >= terms_.size() || to >= LanguageCount || terms_[from].empty() || text.size() > MaxMessageUnits) {
        return {};
    }
    const auto normalized = folded(text);
    if (normalized.size() > MaxMessageUnits) {
        return {};
    }

    const auto &terms = terms_[from];
    const QStringView message(normalized);
    QList<Hint> result;
    QSet<QString> seen;
    for (qsizetype start = 0; start < message.size() && result.size() < MaxHints; ++start) {
        if (start > 0 && wordCharacter(message.at(start - 1))) {
            continue;
        }
        const auto remaining = message.sliced(start);
        auto longest = terms.end();
        for (qsizetype length = 1; length <= std::min(remaining.size(), MaxTermUnits); ++length) {
            const auto prefix = remaining.first(length);
            const auto candidate = terms.lower_bound(prefix);
            if (candidate == terms.end() || !candidate->first.startsWith(prefix)) {
                break;
            }
            if (candidate->first == prefix && endsTerm(remaining.sliced(length), source)) {
                longest = candidate;
            }
        }
        if (longest == terms.end()) {
            continue;
        }
        const auto &term = longest->first;
        const auto &translation = longest->second[to];
        if (!translation.ambiguous && !translation.text.isEmpty() && !seen.contains(term)) {
            seen.insert(term);
            result.append({term, translation.text});
        }
        start += term.size() - 1;
    }
    return result;
}

} // namespace cact
