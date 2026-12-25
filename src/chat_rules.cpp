#include "chat_rules.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QSet>

#include <algorithm>
#include <functional>
#include <optional>
#include <utility>

static QByteArray bundledRules(const QString &name)
{
    Q_INIT_RESOURCE(cact_chat_rules);
    QFile file(QStringLiteral(":/cact/") + name);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

static QByteArray defaultChatRules()
{
    return bundledRules(QStringLiteral("chat-translation.json"));
}

namespace cact {
namespace {

constexpr qint64 MaxBytes = 512 * 1024;
constexpr qsizetype MaxTermLength = 96;
constexpr qsizetype MaxRuleLength = 1024;
constexpr qsizetype MaxRuleInput = 1024;
constexpr auto languages = std::to_array<QStringView>({u"en", u"ko", u"ja", u"zh", u"de", u"fr", u"ru", u"es", u"zh-TW"});
static_assert(languages.size() == TranslationLanguageCount);

QString key(QStringView text)
{
    return text.toString().normalized(QString::NormalizationForm_KC).simplified().toCaseFolded();
}

QString field(const QJsonValue &value, qsizetype maxLength = MaxTermLength)
{
    const auto text = value.toString().trimmed();
    return text.size() <= maxLength && std::ranges::none_of(text, [](QChar c) {
        return c.category() == QChar::Other_Control || c.category() == QChar::Other_Format;
    }) ? text : QString{};
}

bool readAliases(const QJsonValue &value, QStringList &aliases)
{
    if (value.isUndefined()) {
        return true;
    }
    const auto values = value.toArray();
    if (!value.isArray() || values.size() > 64) {
        return false;
    }
    for (const auto &element : values) {
        auto text = field(element).normalized(QString::NormalizationForm_KC).simplified();
        if (text.isEmpty()) {
            return false;
        }
        aliases.append(std::move(text));
    }
    return true;
}

QHash<QString, ChatRules::Slang> bundledSlang()
{
    QHash<QString, ChatRules::Slang> entries;
    const auto groups = QJsonDocument::fromJson(bundledRules(QStringLiteral("chat-slang.json"))).object();
    for (const auto &group : groups) {
        const auto terms = group.toObject();
        if (terms.isEmpty()) {
            return {};
        }
        for (auto term = terms.begin(); term != terms.end(); ++term) {
            const auto detail = term.value().toObject();
            const auto gloss = field(term.value().isString() ? term.value() : detail.value("ja"));
            ChatRules::Slang entry{key(term.key()), gloss, field(detail.value("warm")), {}};
            const auto replies = detail.value("after").toObject();
            for (auto reply = replies.begin(); reply != replies.end(); ++reply) {
                const auto phrase = field(reply.value());
                if (phrase.isEmpty()) {
                    return {};
                }
                entry.after.insert(key(reply.key()), phrase);
            }
            QStringList aliases{entry.id};
            if (gloss.isEmpty() || !readAliases(detail.value("aliases"), aliases)) {
                return {};
            }
            for (const auto &alias : aliases) {
                const auto name = key(alias);
                if (name.isEmpty() || name.size() > MaxTermLength || entries.contains(name)) {
                    return {};
                }
                entries.insert(name, entry);
            }
        }
    }
    return entries;
}

bool readSlang(const QJsonValue &overrides, ChatRules &rules)
{
    static const auto defaults = bundledSlang();
    const auto edits = overrides.toObject();
    if (defaults.isEmpty() || (!overrides.isUndefined() && !overrides.isObject()) || edits.size() > 2048) {
        return false;
    }
    rules.slang = defaults;
    // A dungeon code (e.g. IC) takes precedence over the bundled internet meaning.
    for (const auto &dungeon : std::as_const(rules.dungeons)) {
        auto names = dungeon.englishAliases + dungeon.englishHardAliases;
        names << dungeon.abbreviation << dungeon.english;
        for (const auto &name : std::as_const(names)) {
            const auto normalized = key(name);
            if (defaults.contains(normalized)) {
                rules.slang.remove(normalized);
            }
        }
    }
    QSet<QString> seen;
    for (auto it = edits.begin(); it != edits.end(); ++it) {
        const auto name = key(it.key());
        if (name.isEmpty() || name.size() > MaxTermLength || seen.contains(name)) {
            return false;
        }
        seen.insert(name);
        if (it.value().isBool() && !it.value().toBool()) {
            rules.slang.remove(name);
        } else if (const auto gloss = field(it.value()); !gloss.isEmpty()) {
            const auto id = rules.slang.contains(name) ? rules.slang.value(name).id : name;
            rules.slang.insert(name, {id, gloss, {}, {}});
        } else {
            return false;
        }
    }
    return true;
}

bool readDungeons(const QJsonArray &rows, QList<DungeonTerm> &dungeons)
{
    if (rows.isEmpty() || rows.size() > 64) {
        return false;
    }
    QSet<QString> englishKeys;
    QSet<QString> koreanKeys;
    const auto addKeys = [](const QStringList &names, QSet<QString> &keys) {
        for (const auto &name : names) {
            const auto canonical = key(name);
            if (keys.contains(canonical)) {
                return false;
            }
            keys.insert(canonical);
        }
        return true;
    };
    const auto appendDungeon = [&](const QJsonObject &row, bool fallback) {
        DungeonTerm term;
        term.english = field(row.value("en"));
        term.japaneseFallback = field(row.value("ja"));
        term.abbreviation = field(row.value("code"));
        term.shortName = field(row.value("short_ja"));
        term.level = row.value("level").toInt(row.contains("level") ? -1 : 0);
        if (term.english.isEmpty() || term.japaneseFallback.isEmpty() || term.level < 0 || term.level > 999 ||
            (row.contains("code") && term.abbreviation.isEmpty()) ||
            (row.contains("short_ja") && (term.shortName.isEmpty() || term.abbreviation.isEmpty())) ||
            !readAliases(row.value("ko_aliases"), term.koreanAliases) ||
            !readAliases(row.value("ko_hard_aliases"), term.koreanHardAliases) ||
            !readAliases(row.value("en_aliases"), term.englishAliases) ||
            !readAliases(row.value("en_hard_aliases"), term.englishHardAliases)) {
            return false;
        }
        if (fallback) {
            term.koreanAliases.removeIf([&](const QString &alias) { return koreanKeys.contains(key(alias)); });
        }
        QStringList english{term.english};
        if (!term.abbreviation.isEmpty()) {
            english.append(term.abbreviation);
        }
        english.append(term.englishAliases);
        english.append(term.englishHardAliases);
        auto korean = term.koreanAliases + term.koreanHardAliases;
        if (!addKeys(english, englishKeys) || !addKeys(korean, koreanKeys)) {
            return false;
        }
        dungeons.append(std::move(term));
        return true;
    };
    for (const auto &value : rows) {
        if (!appendDungeon(value.toObject(), false)) {
            return false;
        }
    }
    // Fill only old default alias lists in memory. A name reassigned to another dungeon wins.
    for (qsizetype i = 0; i < dungeons.size(); ++i) {
        auto &term = dungeons[i];
        if (term.english == u"Vicious Mansion" && !rows.at(i).toObject().contains("ko_aliases") &&
            !koreanKeys.contains(QStringLiteral("비셔스"))) {
            term.koreanAliases.append(QStringLiteral("비셔스"));
        } else if (term.english == u"Heroes Tomb" && term.koreanAliases == QStringList{QStringLiteral("영던")}) {
            for (const auto &alias : {QStringLiteral("영웅의무덤"), QStringLiteral("영웅의 무덤")}) {
                if (!koreanKeys.contains(alias)) {
                    term.koreanAliases.append(alias);
                }
            }
        }
    }
    // Supply Lake Garden to older profiles without overwriting custom aliases or settings.
    if (rows.size() < 64 && !englishKeys.contains(QStringLiteral("lg")) &&
        !englishKeys.contains(QStringLiteral("lake garden"))) {
        const auto defaults = QJsonDocument::fromJson(defaultChatRules()).object().value("dungeons").toArray();
        for (const auto &value : defaults) {
            if (value.toObject().value("code").toString() == u"LG") {
                return appendDungeon(value.toObject(), true);
            }
        }
    }
    return true;
}

QString aliasPattern(QStringList aliases)
{
    std::ranges::stable_sort(aliases, std::greater{}, &QString::size);
    for (auto &alias : aliases) {
        alias = QRegularExpression::escape(alias).replace(QStringLiteral(R"(\ )"), QStringLiteral(R"(\h+)"));
    }
    return QStringLiteral("(?:%1)").arg(aliases.join(u'|'));
}

bool readKoreanFieldAreas(QJsonValue value, ChatRules &rules)
{
    // Profiles created before field areas became editable still have their own terms.ko.
    // Use the bundled area list for those profiles without rewriting any user settings.
    if (value.isUndefined()) {
        value = QJsonDocument::fromJson(defaultChatRules()).object().value("ko_field_areas");
    }
    const auto areas = value.toObject();
    if (areas.isEmpty() || areas.size() > 64) {
        return false;
    }
    static const QRegularExpression areaName(QStringLiteral(R"(\A[가-힣]+(?: [가-힣]+)*\z)"));
    auto &terms = rules.terms[static_cast<std::size_t>(TranslationLanguage::Korean)];
    QStringList aliases;
    for (auto area = areas.begin(); area != areas.end(); ++area) {
        const auto name = key(area.key());
        const auto label = field(area.value());
        if (name.size() > 32 || !areaName.match(name).hasMatch() || aliases.contains(name) || label.isEmpty()) {
            return false;
        }
        aliases.append(name);
        if (!terms.contains(name)) {
            terms.insert(name, label);
        }
    }
    return true;
}

bool readRoles(const QJsonObject &object, ChatRules &rules)
{
    QStringList english;
    QStringList korean;
    for (const auto &name : {u"tank", u"healer", u"dps", u"hybrid"}) {
        const auto row = object.value(QString::fromUtf16(name)).toObject();
        const auto japanese = field(row.value("ja"));
        QStringList en;
        QStringList ko;
        if (japanese.isEmpty() || !readAliases(row.value("en"), en) || en.isEmpty() ||
            !readAliases(row.value("ko"), ko) || ko.isEmpty()) {
            return false;
        }
        for (const auto &spelling : en + ko) {
            const auto alias = key(spelling);
            if (rules.roleLabels.contains(alias)) {
                return false;
            }
            rules.roleLabels.insert(alias, japanese);
        }
        english.append(en);
        korean.append(ko);
    }
    rules.englishRoles = aliasPattern(english);
    rules.koreanRoles = aliasPattern(korean) + QStringLiteral(R"((?:님)?)");
    return true;
}

const QRegularExpression captureReference(QStringLiteral(R"(\$\{([1-9][0-9]?)\})"));

bool readPatterns(const QJsonArray &rows, QList<ChatRules::Pattern> &patterns)
{
    if (rows.size() > 64) {
        return false;
    }
    // Old profiles contain the former built-in sentences. Keep user additions and edits intact.
    static const auto legacy = QJsonDocument::fromJson(bundledRules(QStringLiteral("legacy-chat-patterns.json"))).array();
    for (const auto &value : rows) {
        if (legacy.contains(value)) {
            continue;
        }
        const auto row = value.toObject();
        const auto source = field(row.value("pattern"), MaxRuleLength);
        auto japanese = field(row.value("ja"), MaxRuleLength);
        const auto options = row.value("ignore_case").toBool() ? QRegularExpression::CaseInsensitiveOption
                                                               : QRegularExpression::NoPatternOption;
        QRegularExpression expression(QStringLiteral("(*LIMIT_MATCH=10000)(*LIMIT_DEPTH=256)") +
                                      QRegularExpression::anchoredPattern(source), options);
        if (source.isEmpty() || japanese.isEmpty() || !expression.isValid() || expression.match(QString{}).hasMatch()) {
            return false;
        }
        for (const auto &reference : captureReference.globalMatch(japanese)) {
            if (reference.capturedView(1).toInt() > expression.captureCount()) {
                return false;
            }
        }
        patterns.append({std::move(expression), std::move(japanese)});
    }
    return true;
}

std::optional<ChatRules> parseRules(const QByteArray &bytes, QString &error)
{
    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(bytes, &parseError);
    if (!document.isObject()) {
        error = QStringLiteral("Invalid JSON at byte %1 (%2)").arg(parseError.offset).arg(parseError.errorString());
        return std::nullopt;
    }
    const auto root = document.object();
    ChatRules rules;
    if (root.value("version").toInt() != 1) {
        error = QStringLiteral("Unsupported chat rules version");
        return std::nullopt;
    }
    if (!readDungeons(root.value("dungeons").toArray(), rules.dungeons) || !readRoles(root.value("roles").toObject(), rules)) {
        error = QStringLiteral("Invalid dungeons or roles");
        return std::nullopt;
    }
    const auto terms = root.value("terms").toObject();
    for (auto language = terms.begin(); language != terms.end(); ++language) {
        const auto index = std::ranges::find(languages, QStringView(language.key()));
        const auto entries = language.value().toObject();
        if (index == languages.end() || !language.value().isObject() || entries.size() > 1024) {
            error = QStringLiteral("Invalid terms language or size");
            return std::nullopt;
        }
        auto &destination = rules.terms[static_cast<std::size_t>(index - languages.begin())];
        for (auto entry = entries.begin(); entry != entries.end(); ++entry) {
            auto original = key(entry.key());
            auto japanese = field(entry.value());
            if (original.isEmpty() || original.size() > MaxTermLength || japanese.isEmpty() || destination.contains(original)) {
                error = QStringLiteral("Invalid or duplicate term");
                return std::nullopt;
            }
            destination.insert(std::move(original), std::move(japanese));
        }
    }
    auto &korean = rules.terms[static_cast<std::size_t>(TranslationLanguage::Korean)];
    for (const auto &name : {QStringLiteral("넷피"), QStringLiteral("비셔스")}) {
        if (!korean.contains(name)) {
            static const auto defaults = QJsonDocument::fromJson(defaultChatRules()).object()
                                             .value("terms").toObject().value("ko").toObject();
            korean.insert(name, defaults.value(name).toString());
        }
    }
    if (!readKoreanFieldAreas(root.value("ko_field_areas"), rules)) {
        error = QStringLiteral("Invalid or duplicate Korean field area");
        return std::nullopt;
    }
    const auto phrases = root.value("phrases").toObject();
    if (!readSlang(root.value("slang"), rules)) {
        error = QStringLiteral("Invalid slang dictionary or overrides");
        return std::nullopt;
    }
    for (auto entry = phrases.begin(); entry != phrases.end(); ++entry) {
        auto original = key(entry.key());
        const auto detail = entry.value().toObject();
        auto japanese = field(entry.value().isObject() ? detail.value("ja") : entry.value(), MaxRuleLength);
        auto exclamation = field(detail.value("exclamation"), MaxRuleLength);
        if (original.isEmpty() || original.size() > MaxRuleLength || japanese.isEmpty() || rules.phrases.contains(original) ||
            (detail.contains("exclamation") && exclamation.isEmpty())) {
            error = QStringLiteral("Invalid or duplicate phrase");
            return std::nullopt;
        }
        // Retire only the five unchanged defaults in pre-slang profiles. Keep user translations.
        if (!root.contains("slang") &&
            (((original == u"ty" || original == u"thx") && japanese == u"ありがとう" && exclamation.isEmpty()) ||
             (original == u"np" && japanese == u"大丈夫" && exclamation == u"大丈夫！") ||
             (original == u"brb" && japanese == u"すぐ戻ります" && exclamation.isEmpty()) ||
             (original == u"omw" && japanese == u"向かっています" && exclamation.isEmpty()))) {
            continue;
        }
        rules.phrases.insert(std::move(original), {std::move(japanese), std::move(exclamation)});
    }
    if ((!root.value("phrases").isUndefined() && !root.value("phrases").isObject()) ||
        (!root.value("terms").isUndefined() && !root.value("terms").isObject()) ||
        (!root.value("rules").isUndefined() && !root.value("rules").isArray()) ||
        !readPatterns(root.value("rules").toArray(), rules.patterns)) {
        error = QStringLiteral("Invalid phrases, terms or regular expression rule");
        return std::nullopt;
    }
    return rules;
}

ChatRules &activeRules()
{
    static auto rules = [] {
        QString error;
        auto result = parseRules(defaultChatRules(), error);
        if (!result) {
            qFatal("CACT bundled chat rules are invalid: %s", qPrintable(error));
        }
        return std::move(*result);
    }();
    return rules;
}

QStringList numbers(const QString &text)
{
    static const QRegularExpression numeric(QStringLiteral(R"(\p{Nd}+)"));
    QStringList values;
    for (const auto &match : numeric.globalMatch(text.normalized(QString::NormalizationForm_KC))) {
        values.append(match.captured());
    }
    return values;
}

} // namespace

const ChatRules &chatRules()
{
    return activeRules();
}

QString chatTranslationContext(TranslationRequest::Kind kind)
{
    if (kind == TranslationRequest::Kind::Region) {
        return {};
    }
    // Only the shipped translation instructions belong in model requests.
    static const auto context = QString::fromUtf8(bundledRules(QStringLiteral("translation/AGENTS.md"))).trimmed() + u'\n';
    if (kind == TranslationRequest::Kind::Outgoing) {
        return context;
    }
    static const auto incoming = context +
        QString::fromUtf8(bundledRules(QStringLiteral("translation/incoming.md"))).trimmed() + u'\n';
    return incoming;
}

QString initializeChatRules(const QString &path, bool createIfMissing)
{
    if (path.isEmpty()) {
        return {};
    }
    if (createIfMissing && !QFileInfo::exists(path)) {
        if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
            return QStringLiteral("Cannot create the chat rules directory");
        }
        QLockFile lock(path + QStringLiteral(".lock"));
        if (!lock.tryLock(0)) {
            return QStringLiteral("Cannot create chat rules while another process is writing them");
        }
        if (!QFileInfo::exists(path)) {
            const auto bytes = defaultChatRules();
            QSaveFile file(path);
            if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
                return QStringLiteral("Cannot write the starting chat rules file");
            }
        }
    }
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly) || file.size() > MaxBytes) {
        return QStringLiteral("Cannot read chat rules or the file is larger than 512 KiB");
    }
    QString error;
    auto result = parseRules(file.read(MaxBytes + 1), error);
    if (result) {
        activeRules() = std::move(*result);
    }
    return error;
}

QString ChatRules::translateSlang(QStringView message, const QString &previous, QString *matched) const
{
    const auto original = message.trimmed();
    if (original.isEmpty() || original.size() > MaxTermLength + 16 || original.contains(u'\n') || original.contains(u'\r')) {
        return {};
    }
    auto normalized = key(original);
    auto entry = slang.constFind(normalized);
    bool warm = false;
    if (entry == slang.cend()) {
        // Match the whole utterance. Keep punctuation and faces in the displayed original.
        static const QRegularExpression ending(QStringLiteral(
            R"rx([.!~…]*(?:\h*(?<face>[:;=]-?[)d]|<3|\^\^|😊|😄|❤\x{fe0f}?))?[.!~…]*\z)rx"));
        const auto suffix = ending.match(normalized);
        if (suffix.hasMatch() && suffix.capturedLength() > 0) {
            warm = suffix.capturedStart(u"face") >= 0;
            normalized = normalized.first(suffix.capturedStart()).trimmed();
            entry = slang.constFind(normalized);
        }
        // Repeated w is laughter only as a complete reaction. Keep the original spelling on screen.
        if (entry == slang.cend() && normalized.size() > 2 &&
            std::ranges::all_of(normalized, [](QChar c) { return c == u'w'; })) {
            entry = slang.constFind(QStringLiteral("ww"));
        }
    }
    if (entry == slang.cend() || phrases.contains(normalized)) {
        return {};
    }
    if (matched) {
        *matched = entry->id;
    }
    const auto prefix = original.toString() + u'（';
    const auto gloss = entry->after.value(previous, warm && !entry->warm.isEmpty() ? entry->warm : entry->japanese);
    return prefix + gloss + u'）';
}

QString ChatRules::translatePattern(const QString &text) const
{
    if (text.size() > MaxRuleInput) {
        return {};
    }
    for (const auto &rule : patterns) {
        const auto match = rule.expression.match(text);
        if (!match.hasMatch() || match.capturedLength() != text.size()) {
            continue;
        }
        QString result;
        qsizetype start = 0;
        for (const auto &reference : captureReference.globalMatch(rule.japanese)) {
            result += QStringView(rule.japanese).sliced(start, reference.capturedStart() - start);
            result += match.capturedView(reference.capturedView(1).toInt());
            start = reference.capturedEnd();
        }
        result += QStringView(rule.japanese).sliced(start);
        if (!result.trimmed().isEmpty() && numbers(text) == numbers(result)) {
            return result;
        }
    }
    return {};
}

} // namespace cact
