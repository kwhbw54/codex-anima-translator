#include "translation_quantity.h"

#include "dungeon_terms.h"

#include <QList>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace cact {
namespace {

constexpr qsizetype MaxTextUnits = 16 * 1024;

enum class Unit { Items, Types, People, Slots, Animals, Boxes, Times };

struct Quantity {
    int value;
    Unit unit;
    bool operator==(const Quantity &) const = default;
};

struct LocatedQuantity {
    qsizetype position;
    Quantity quantity;
};

const auto arabicNumerals = QStringLiteral("[\\p{Nd}]");
const auto koreanNumerals = QStringLiteral("[\\p{Nd}영공일이삼사오육륙칠팔구십백천만억조경]");
const auto chineseNumerals = QStringLiteral("[\\p{Nd}〇零一二兩两三四五六七八九十百千萬万億亿兆]");
const auto japaneseNumerals = QStringLiteral("[\\p{Nd}〇零一二三四五六七八九十百千万億兆京壱弐参肆伍陸漆柒捌玖拾佰仟萬廿卅卌]");
const auto localizedPeople = QStringLiteral(
    R"((?:jugador(?:a|es|as)?|personas?|sanador(?:a|es|as)?|tanques?|joueur(?:s|se|ses)?|personnes?|soigneu(?:r|rs|se|ses)|)"
    R"(игрок(?:а|ов|и)?|человек(?:а)?|лекар(?:ь|я|ей)|хил(?:а|ов)?|танк(?:а|ов)?|spieler(?:in|innen)?|heiler(?:in|innen)?))");
const auto localizedItems = QStringLiteral(R"((?:poci[oó]n(?:es)?|potions?|зель(?:е|я|ий)|trank|tränke))");
constexpr auto localizedNumberWords = std::to_array<QStringView>({
    u"cero|zéro|ноль|null", u"uno|una|un|une|один|одна|ein|eine", u"dos|deux|два|две|zwei",
    u"tres|trois|три|drei", u"cuatro|quatre|четыре|vier", u"cinco|cinq|пять|fünf",
    u"seis|six|шесть|sechs", u"siete|sept|семь|sieben", u"ocho|huit|восемь|acht",
    u"nueve|neuf|девять|neun", u"diez|dix|десять|zehn",
});

QString numberToken(const QString &numerals)
{
    // Capture the whole candidate, including unsupported ranges, signed numbers, and fractions.
    return QStringLiteral(R"([-+−]?%1+(?:\h*[.,/~〜～–−-]\h*%1+)*)").arg(numerals);
}

const QRegularExpression &englishQuantities(bool withKorean)
{
    static const auto digits = numberToken(arabicNumerals);
    static const auto words = QStringLiteral(
        R"((?:(?:twenty|thirty|forty|fifty|sixty|seventy|eighty|ninety)(?:[-\h]+(?:one|two|three|four|five|six|seven|eight|nine))?|zero|one|two|three|four|five|six|seven|eight|nine|ten|eleven|twelve|thirteen|fourteen|fifteen|sixteen|seventeen|eighteen|nineteen|half|dozen))");
    static const auto units = QStringLiteral(
        R"rx((?:(?:different\h+)?(?:types?|kinds?|sorts?|people|persons?|players?))rx"
        R"rx(|members?|healers?|tanks?|dps|slots?|spots?(?=\h+(?:(?:is|are)\h+)?reserved\b)|animals?|boxes|box|times?|runs?|%1|%2))rx")
        .arg(localizedPeople, localizedItems);
    static const auto localizedWords = [] {
        QStringList alternatives;
        for (const auto words : localizedNumberWords) {
            alternatives.append(words.toString());
        }
        return QStringLiteral("(?:(?:%1)(?=\\h+(?:%2|%3)\\b))")
            .arg(alternatives.join(u'|'), localizedPeople, localizedItems);
    }();
    // A known dungeon and run type may separate the number from "runs".
    // Keep the actual unit in the capture, and never skip a modifier before other counters.
    static const auto runModifier = QStringLiteral(R"((?:(?i:%1)(?:\h+(?:boss|full))?|boss|full)\h+(?=runs?\b))")
        .arg(englishDungeonPattern());
    // A numeral can adjoin a known counter without making digits inside a name into a quantity.
    static const auto pattern = QStringLiteral(
        R"rx((?<![\p{L}\p{M}\p{N}_])(?<amount>%1(?:(?=%4\b)|%3(?![\p{L}\p{M}\p{N}_]))|%2(?![\p{L}\p{M}\p{N}_])|%5))rx"
        R"rx((?<unsupported>\h+(?:hundred|thousand|million|billion|dozen|and\h+a\h+half|(?:to|or)\h+(?:%1|%2))\b)?)rx"
        R"rx((?:\h*(?:of\h+(?:the\h+)?)?(?:%6)?(?<unit>%4)\b)?)rx");
    static const QRegularExpression expression(pattern.arg(digits, words, QString{}, units, localizedWords, runModifier),
                                                QRegularExpression::UseUnicodePropertiesOption);
    // A digit token without an English word after it may belong to a Korean counter or party status.
    static const QRegularExpression mixedExpression(
        pattern.arg(digits, words, QStringLiteral(R"((?=\h+\p{sc=Latin}))"), units, localizedWords, runModifier),
        QRegularExpression::UseUnicodePropertiesOption);
    return withKorean ? mixedExpression : expression;
}

const QRegularExpression &koreanQuantities()
{
    static const auto native = QStringLiteral(
        R"((?:(?:열|스물|서른|마흔|쉰|예순|일흔|여든|아흔)(?:\h*(?:한|두|세|네|다섯|여섯|일곱|여덟|아홉))?|스무|한\h*두|두\h*세|서\h*너|너\h*댓|두어|하나|한|둘|두|셋|세|넷|네|다섯|여섯|일곱|여덟|아홉|몇|여러|반))");
    static const QRegularExpression expression(QStringLiteral(
        R"rx((?<amount>(?<![\p{N}])(?=[-+−]?\p{Nd})%1|(?<![\p{sc=Hangul}\p{sc=Latin}\p{M}\p{N}_])(?:%1|%2(?:\h*[-~〜～–−]\h*(?:%1|%2))?))\h*)rx"
        R"rx((?<unit>종류|가지|상자|자리|개|병|종|명|마리|번|칸|판|바퀴|클리어|클)(?<unsupported>\h*반|째)?)rx"
        // The distributive suffix can touch the next count, as in 12개당1개.
        R"rx((?=$|[^\p{sc=Hangul}\p{sc=Latin}\p{M}\p{N}_]|당(?=\p{Nd})|(?:에서|으로|부터|까지|에게|보다|만큼|밖에|입니다|이에요|예요|이라도|이나|더(?:요)?|[은는이가을를도만와과에씩로의랑면당])(?![\p{sc=Hangul}\p{sc=Latin}\p{M}\p{N}_])))rx")
        .arg(numberToken(koreanNumerals), native));
    return expression;
}

const QRegularExpression &koreanRecruitmentQuantities()
{
    // A native numeral such as 한 in 마지막 한 분 still counts people when more text follows.
    // Digits in 1분 can mean minutes, so require both recruitment context and a compatible ending.
    static const auto ending = QStringLiteral(
        R"rx((?:\h*(?:%1|%2\h+%3(?:\h+님)?)(?![\p{sc=Hangul}\p{sc=Latin}\p{N}_])|[\h.!?~〜()\[\]]*%4\z))rx")
        .arg(KoreanRecruitmentInvitation, KoreanRecruitmentAlternative, koreanRecruitmentRolePattern(), PartySizeDecoration);
    static const QRegularExpression expression(QStringLiteral(
        R"rx((?:(?:가실|갈)\h*(?:분)?|(?<![\p{sc=Hangul}\p{sc=Latin}\p{N}_])(?:%1|마지막(?=\h*[가-힣])|%2\h*(?:포함\h*(?:외\h*)?)?)))rx"
        R"rx(\h*(?<amount>%3)(?:(?<=[가-힣])(?=\h*분(?![\p{L}\p{M}\p{N}_]))|(?=\h*분%4))\h*(?<unit>분))rx")
        .arg(koreanOpenRecruitmentPattern(), koreanRecruitmentRolePattern(), KoreanRecruitmentHeadcount, ending));
    return expression;
}

const QRegularExpression &koreanGroupedPeople()
{
    // A standalone numeral with 이 or 이서 can count people, as in 둘이 기다려요 or 셋이서 가요.
    static const QRegularExpression expression(QStringLiteral(
        R"((?<![\p{sc=Hangul}\p{sc=Latin}\p{M}\p{N}_])(?<amount>둘|셋|넷|다섯|여섯|일곱|여덟|아홉))"
        R"((?<unit>이)(?:서)?(?:라도|도|만|는)?(?![\p{sc=Hangul}\p{sc=Latin}\p{M}\p{N}_]))"));
    return expression;
}

const QRegularExpression &chineseQuantities()
{
    static const QRegularExpression expression(QStringLiteral(
        R"((?<amount>(?<!%2)%1)\h*(?<unit>種類|种类|個|个|瓶|罐|張|张|件|杯|種|种|人|名|位|格|隻|只|箱|盒|次))")
        .arg(numberToken(chineseNumerals), chineseNumerals));
    return expression;
}

const QRegularExpression &japaneseQuantities(TranslationLanguage source)
{
    static const auto digits = numberToken(japaneseNumerals);
    static const auto pattern = QStringLiteral(
        R"rx((?:(?<amount>(?<!%2)%1)\h*(?<unit>種類|個|本|つ|瓶|枚|件|杯|種|人|名|枠|席|匹|箱|回%3)|)rx"
        R"rx((?<native>ひとつ|ふたつ|みっつ|よっつ|いつつ|むっつ|ななつ|やっつ|ここのつ|ひとり|ふたり)))rx"
        R"rx((?<unsupported>\h*[半目])?)rx");
    static const QRegularExpression expression(pattern.arg(digits, japaneseNumerals, QString{}));
    static const QRegularExpression gameCounters(
        pattern.arg(digits, japaneseNumerals, QStringLiteral("|周|戦|試合|クリア")));
    return source == TranslationLanguage::Korean || source == TranslationLanguage::English ? gameCounters : expression;
}

Unit quantityUnit(QStringView text)
{
    static const QRegularExpression multilingualPeople(QRegularExpression::anchoredPattern(localizedPeople));
    if (text == u"種" || text == u"種類" || text == u"种" || text == u"种类" ||
        text == u"종" || text == u"종류" || text == u"가지" ||
        text.endsWith(u"type") || text.endsWith(u"types") || text.endsWith(u"kind") || text.endsWith(u"kinds") ||
        text.endsWith(u"sort") || text.endsWith(u"sorts")) {
        return Unit::Types;
    }
    if (text == u"人" || text == u"名" || text == u"位" || text == u"명" || text == u"분" || text == u"이" ||
        text == u"ひとり" || text == u"ふたり" || text == u"people" ||
        text == u"person" || text == u"persons" || text == u"player" || text == u"players" ||
        text == u"member" || text == u"members" || text == u"healer" || text == u"healers" ||
        text == u"tank" || text == u"tanks" || text == u"dps" || multilingualPeople.match(text.toString()).hasMatch()) {
        return Unit::People;
    }
    if (text == u"枠" || text == u"席" || text == u"格" ||
        text == u"자리" || text == u"칸" || text == u"slot" || text == u"slots" || text == u"spot" || text == u"spots") {
        return Unit::Slots;
    }
    if (text == u"匹" || text == u"隻" || text == u"只" || text == u"마리" || text == u"animal" || text == u"animals") {
        return Unit::Animals;
    }
    if (text == u"箱" || text == u"盒" || text == u"상자" || text == u"box" || text == u"boxes") {
        return Unit::Boxes;
    }
    if (text == u"回" || text == u"次" || text == u"周" || text == u"戦" || text == u"試合" || text == u"クリア" ||
        text == u"번" || text == u"판" || text == u"바퀴" || text == u"클리어" || text == u"클" ||
        text == u"time" || text == u"times" || text == u"run" || text == u"runs") {
        return Unit::Times;
    }
    return Unit::Items;
}

std::optional<int> decimalValue(QStringView text)
{
    if (text.isEmpty() || !std::ranges::all_of(text, [](QChar c) { return c >= u'0' && c <= u'9'; })) {
        return std::nullopt;
    }
    bool valid = false;
    const auto value = text.toInt(&valid);
    return valid ? std::optional{value} : std::nullopt;
}

std::optional<int> eastAsianValue(QStringView text, QStringView digits, QStringView places)
{
    if (text.isEmpty()) {
        return std::nullopt;
    }
    constexpr std::array magnitudes{10, 100, 1000};
    int value = 0;
    int pendingDigit = -1;
    int previousMagnitude = 10000;
    for (const auto c : text) {
        const auto digit = digits.indexOf(c);
        if (digit >= 0) {
            if (pendingDigit >= 0 || (digit == 0 && text.size() > 1)) {
                return std::nullopt;
            }
            pendingDigit = static_cast<int>(digit);
            continue;
        }
        const auto place = places.indexOf(c);
        if (place < 0 || magnitudes[place] >= previousMagnitude) {
            return std::nullopt;
        }
        previousMagnitude = magnitudes[place];
        value += (pendingDigit < 0 ? 1 : pendingDigit) * previousMagnitude;
        pendingDigit = -1;
    }
    return value + std::max(0, pendingDigit);
}

std::optional<int> englishValue(QStringView text)
{
    constexpr std::array<QStringView, 20> ones{u"zero", u"one", u"two", u"three", u"four", u"five", u"six",
                                               u"seven", u"eight", u"nine", u"ten", u"eleven", u"twelve",
                                               u"thirteen", u"fourteen", u"fifteen", u"sixteen", u"seventeen",
                                               u"eighteen", u"nineteen"};
    constexpr std::array<QStringView, 8> tens{u"twenty", u"thirty", u"forty", u"fifty", u"sixty", u"seventy",
                                              u"eighty", u"ninety"};
    const auto single = std::ranges::find(ones, text);
    if (single != ones.end()) {
        return static_cast<int>(single - ones.begin());
    }
    for (std::size_t i = 0; i < tens.size(); ++i) {
        if (text.startsWith(tens[i])) {
            const auto tail = text.sliced(tens[i].size()).trimmed();
            const auto base = static_cast<int>(i + 2) * 10;
            if (tail.isEmpty()) {
                return base;
            }
            const auto unit = std::ranges::find(ones, tail.startsWith(u'-') ? tail.sliced(1).trimmed() : tail);
            if (unit != ones.end()) {
                return base + static_cast<int>(unit - ones.begin());
            }
        }
    }
    static const auto localizedNumbers = [] {
        QHash<QString, int> values;
        for (std::size_t number = 0; number < localizedNumberWords.size(); ++number) {
            for (const auto spelling : localizedNumberWords[number].split(u'|')) {
                values.insert(spelling.toString(), static_cast<int>(number));
            }
        }
        return values;
    }();
    if (const auto value = localizedNumbers.constFind(text.toString()); value != localizedNumbers.cend()) {
        return value.value();
    }
    return std::nullopt;
}

std::optional<int> koreanValue(QStringView text)
{
    constexpr std::array<QStringView, 10> ones{u"영", u"한", u"두", u"세", u"네", u"다섯", u"여섯", u"일곱",
                                               u"여덟", u"아홉"};
    constexpr std::array<QStringView, 9> tens{u"열", u"스물", u"서른", u"마흔", u"쉰", u"예순", u"일흔",
                                              u"여든", u"아흔"};
    constexpr std::array<QStringView, 4> standalone{u"하나", u"둘", u"셋", u"넷"};
    const auto standaloneMatch = std::ranges::find(standalone, text);
    if (standaloneMatch != standalone.end()) {
        return static_cast<int>(standaloneMatch - standalone.begin()) + 1;
    }
    if (text == u"스무") {
        return 20;
    }
    if (text == u"공") {
        return 0;
    }

    const auto single = std::ranges::find(ones, text);
    if (single != ones.end()) {
        return static_cast<int>(single - ones.begin());
    }
    for (std::size_t i = 0; i < tens.size(); ++i) {
        if (text.startsWith(tens[i])) {
            const auto tail = text.sliced(tens[i].size()).trimmed();
            const auto base = static_cast<int>(i + 1) * 10;
            if (tail.isEmpty()) {
                return base;
            }
            const auto unit = std::ranges::find(ones, tail);
            if (unit != ones.end() && unit != ones.begin()) {
                return base + static_cast<int>(unit - ones.begin());
            }
        }
    }
    return eastAsianValue(text, u"영일이삼사오육칠팔구", u"십백천");
}

std::optional<int> japaneseValue(QStringView text)
{
    constexpr std::array<QStringView, 9> native{u"ひとつ", u"ふたつ", u"みっつ", u"よっつ", u"いつつ", u"むっつ",
                                                u"ななつ", u"やっつ", u"ここのつ"};
    const auto single = std::ranges::find(native, text);
    if (single != native.end()) {
        return static_cast<int>(single - native.begin()) + 1;
    }
    if (text == u"ひとり") {
        return 1;
    }
    if (text == u"ふたり") {
        return 2;
    }
    if (text == u"零") {
        return 0;
    }
    return eastAsianValue(text, u"〇一二三四五六七八九", u"十百千");
}

std::optional<int> chineseValue(QStringView text)
{
    auto digits = text.toString();
    digits.replace(u'兩', u'二').replace(u'两', u'二');
    return japaneseValue(digits);
}

QList<std::pair<int, int>> takePartyOccupancies(QString &text)
{
    static const QRegularExpression roster(QStringLiteral(
        R"rx((?:(?<partyLabel>(?:팟|파티|パーティー)\h*|(?<![\p{L}\p{M}])(?<invitation>%4)[\h.!?~〜]*\h+))?)rx"
        R"rx((?<![\p{N}/])(?<present>0|[1-9][0-9]?)\h*/\h*(?<capacity>[1-9][0-9]?)(?![\p{N}/]))rx"
        R"rx((?(partyLabel)(?:\h*[人名명])?(?(invitation)(?![\p{L}\p{M}_%]))|(?:\h*[人名명]|(?=\h*(?:[)\]]|%1\z|[,;(]\h*(?:)rx"
        R"rx((?:[0-9]{1,2}|one|two|three|four|five|six)\h+%2|予約\h*[0-9]{1,2}\h*(?:枠|席))rx"
        R"rx(|[0-9]{1,2}\h*(?:枠|席)\h*(?:[はをが]\h*)?予約)|[,;]?\h*(?:%3|%5%6|%7\h+(?:[1-9][0-9]?\h+)?%6|%6|%8)(?![\p{L}\p{M}\p{N}_]))))))rx")
        .arg(PartySizeDecoration, EnglishSlotReservation, RecruitmentContact, KoreanRecruitmentInvitation,
             EnglishOwnRole, englishRecruitmentRolePattern(), EnglishRecruitmentRequest, koreanRecruitmentRolePattern()));
    QList<std::pair<int, int>> occupancies;
    auto matches = roster.globalMatch(text);
    while (matches.hasNext()) {
        const auto match = matches.next();
        const int present = match.capturedView(u"present").toInt();
        const int capacity = match.capturedView(u"capacity").toInt();
        if (present <= capacity) {
            occupancies.append({present, capacity});
            // Keep the surrounding offsets stable and avoid treating 3/6人 as a fractional item count.
            const auto start = match.capturedStart(u"present");
            const auto length = match.capturedEnd() - start;
            text.replace(start, length, QString(length, u' '));
        }
    }
    return occupancies;
}

QStringList takeTimestamps(QString &text)
{
    static const QRegularExpression pattern(QStringLiteral(
        R"((?<![\p{Nd}:])(?:(?:[0-9]{4}[-/])?[0-9]{1,2}[-/][0-9]{1,2}\h+)?)"
        R"((?:[01]?[0-9]|2[0-3]):[0-5][0-9](?::[0-5][0-9])?(?![\p{Nd}:]))"));
    QStringList timestamps;
    auto matches = pattern.globalMatch(text);
    while (matches.hasNext()) {
        const auto match = matches.next();
        timestamps.append(match.captured().simplified());
        text.replace(match.capturedStart(), match.capturedLength(), QString(match.capturedLength(), u' '));
    }
    return timestamps;
}

enum class DungeonLevelKind { Listed, Minimum };

QList<int> takeDungeonLevels(QString &text, TranslationLanguage source, DungeonLevelKind kind, bool translated)
{
    static const QRegularExpression sourceList(QStringLiteral(
        R"((?<![\p{sc=Latin}\p{N}_.,/+\-])[1-9][0-9]{1,2})"
        R"((?:(?:\h*,\h*[1-9][0-9]{1,2})+\h*dun(?:geon)?s?|\h*dun)(?![\p{sc=Latin}\p{N}_]))"));
    static const QRegularExpression sourceBracketedList(BracketedDungeonLevels.toString());
    static const QRegularExpression targetLevel(QStringLiteral(
        R"((?<![\p{sc=Latin}\p{N}_])(?:lv\.?|レベル)\h*[0-9]+(?![\p{sc=Latin}\p{N}_]|[.,][0-9]))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression sourceMinimum(QStringLiteral(
        R"rx((?:(?<open>\[\h*)(?:(?:lv\.?|level)\h*)?|(?<![\p{L}\p{N}_])(?:lv\.?|level)\h*))rx"
        R"rx([1-9][0-9]{0,2}\h*\+(?(open)\h*\]|(?![\p{N}+])))rx"
        R"rx(|(?<![\p{L}\p{N}_./+\-])%2(?=\h+%1(?![\p{L}\p{N}_])))rx"
        R"rx(|(?<![\p{L}\p{N}_])%1(?<afterDungeon>\h*%2))rx"
        R"rx((?![\p{L}\p{N}_+]|[.,][0-9]))rx")
        .arg(englishDungeonPattern(), dungeonMinimumLevelPattern()), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression targetMinimum(QStringLiteral(
        R"rx((?:(?<open>\[\h*)|(?<![\p{sc=Latin}\p{N}_])(?:lv\.?|レベル)\h*))rx"
        "[1-9][0-9]{0,2}\\h*(?:\\+|以上)(?(open)\\h*\\]|(?![\\p{N}+]))"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression digits(QStringLiteral("[0-9]+"));
    const auto &sourceLevels = source == TranslationLanguage::Korean ? sourceList : sourceBracketedList;
    const auto &pattern = kind == DungeonLevelKind::Minimum ? (translated ? targetMinimum : sourceMinimum)
                                                            : (translated ? targetLevel : sourceLevels);
    QList<int> levels;
    for (const auto &match : pattern.globalMatch(text)) {
        const auto numericText = match.capturedStart(u"afterDungeon") >= 0 ? match.captured(u"afterDungeon") : match.captured();
        for (const auto &number : digits.globalMatch(numericText)) {
            levels.append(number.capturedView().toInt());
        }
        text.replace(match.capturedStart(), match.capturedLength(), QString(match.capturedLength(), u' '));
    }
    return levels;
}

std::optional<QList<LocatedQuantity>> collectQuantities(const QString &text, const QRegularExpression &pattern,
                                                       std::optional<int> (*wordValue)(QStringView))
{
    if (!pattern.isValid()) {
        return std::nullopt;
    }
    QList<LocatedQuantity> amounts;
    auto matches = pattern.globalMatch(text);
    while (matches.hasNext()) {
        const auto match = matches.next();
        const auto start = match.capturedStart();
        if (match.capturedStart(QStringLiteral("unsupported")) >= 0 || (start > 0 && text.at(start - 1) == u'第')) {
            return std::nullopt;
        }
        const auto native = match.capturedView(QStringLiteral("native"));
        const auto token = native.isEmpty() ? match.capturedView(QStringLiteral("amount")) : native;
        auto value = decimalValue(token);
        if (!value) {
            value = wordValue(token);
        }
        if (!value) {
            return std::nullopt;
        }
        const auto unit = native.isEmpty() ? match.capturedView(QStringLiteral("unit")) : native;
        amounts.append({start, {*value, quantityUnit(unit)}});
    }
    if (!matches.isValid()) {
        return std::nullopt;
    }
    return amounts;
}

} // namespace

std::optional<int> koreanCount(QStringView text)
{
    if (const auto digits = decimalValue(text)) {
        return digits;
    }
    return koreanValue(text);
}

QuantityCheck checkTranslationQuantities(QStringView original, TranslationLanguage source, QStringView translated)
{
    if (source == TranslationLanguage::Japanese) {
        return QuantityCheck::Preserved;
    }
    if (original.size() > MaxTextUnits || translated.size() > MaxTextUnits) {
        return QuantityCheck::Unverifiable;
    }
    auto input = original.toString().normalized(QString::NormalizationForm_KC).toCaseFolded();
    auto output = translated.toString().normalized(QString::NormalizationForm_KC);
    if (input.size() > MaxTextUnits || output.size() > MaxTextUnits) {
        return QuantityCheck::Unverifiable;
    }
    // "The one who ..." identifies a person, not an item count. Mask only
    // that pronoun in the comparison copy, keeping offsets and real counts.
    static const QRegularExpression relativeOne(
        QStringLiteral(R"(\bthe\h+(one)(?=\h+(?:who|whom|whose|that|which)\b))"),
        QRegularExpression::UseUnicodePropertiesOption);
    for (const auto &match : relativeOne.globalMatch(input)) {
        input.replace(match.capturedStart(1), 3, QStringLiteral("   "));
    }
    const auto originalTimestamps = takeTimestamps(input);
    const auto translatedTimestamps = takeTimestamps(output);
    if (originalTimestamps != translatedTimestamps) {
        return QuantityCheck::Mismatch;
    }
    const auto originalOccupancy = takePartyOccupancies(input);
    const auto translatedOccupancy = takePartyOccupancies(output);
    if (originalOccupancy != translatedOccupancy) {
        return QuantityCheck::Mismatch;
    }
    if (source == TranslationLanguage::English) {
        const auto minimums = takeDungeonLevels(input, source, DungeonLevelKind::Minimum, false);
        if (!minimums.isEmpty() && minimums != takeDungeonLevels(output, source, DungeonLevelKind::Minimum, true)) {
            return QuantityCheck::Mismatch;
        }
    }
    if (source == TranslationLanguage::Korean || source == TranslationLanguage::English) {
        const auto levels = takeDungeonLevels(input, source, DungeonLevelKind::Listed, false);
        if (!levels.isEmpty() && levels != takeDungeonLevels(output, source, DungeonLevelKind::Listed, true)) {
            return QuantityCheck::Mismatch;
        }
    }
    const bool hasEastAsianCounters = source == TranslationLanguage::Korean || source == TranslationLanguage::Chinese ||
        source == TranslationLanguage::TraditionalChinese;
    auto expected = collectQuantities(input, englishQuantities(hasEastAsianCounters), englishValue);
    if (hasEastAsianCounters && expected) {
        const auto counters = source == TranslationLanguage::Korean
            ? collectQuantities(input, koreanQuantities(), koreanValue)
            : collectQuantities(input, chineseQuantities(), chineseValue);
        if (!counters) {
            return QuantityCheck::Unverifiable;
        }
        expected->append(*counters);
        if (source == TranslationLanguage::Korean) {
            const auto headcounts = collectQuantities(input, koreanRecruitmentQuantities(), koreanValue);
            const auto groupedPeople = collectQuantities(input, koreanGroupedPeople(), koreanValue);
            if (!headcounts || !groupedPeople) {
                return QuantityCheck::Unverifiable;
            }
            expected->append(*headcounts);
            expected->append(*groupedPeople);
        }
        std::ranges::sort(*expected, {}, &LocatedQuantity::position);
    }
    auto actual = collectQuantities(output, japaneseQuantities(source), japaneseValue);
    if (!expected || !actual || (!expected->isEmpty() && actual->isEmpty())) {
        return QuantityCheck::Unverifiable;
    }
    // A Korean counter remaining in the Japanese text is unverified even if another quantity matches.
    const auto untranslated = koreanQuantities().match(output);
    if (!untranslated.isValid() || untranslated.hasMatch() || koreanRecruitmentQuantities().match(output).hasMatch() ||
        koreanGroupedPeople().match(output).hasMatch()) {
        return QuantityCheck::Unverifiable;
    }
    const auto quantitiesMatch = [&] {
        return std::ranges::equal(*expected, *actual, {}, &LocatedQuantity::quantity, &LocatedQuantity::quantity);
    };
    if (quantitiesMatch()) {
        return QuantityCheck::Preserved;
    }
    if (source != TranslationLanguage::Korean || actual->size() <= expected->size()) {
        return QuantityCheck::Mismatch;
    }

    // 혼자 can become 一人で without adding a headcount to the message.
    static const QRegularExpression koreanAlone(QStringLiteral(
        R"((?<![\p{L}\p{M}\p{N}_])혼자(?:서)?(?:라도|도|만|는)?(?![\p{L}\p{M}\p{N}_]))"));
    auto soloExpressions = koreanAlone.globalMatch(input);
    qsizetype soloCount = 0;
    while (soloExpressions.hasNext()) {
        soloExpressions.next();
        ++soloCount;
    }
    if (soloCount == 0) {
        return QuantityCheck::Mismatch;
    }
    static const QRegularExpression japaneseAlone(QStringLiteral(
        R"((?:[1一]\h*人|ひとり)(?=(?:きり|だけ)?で(?!す|し[たょ]|あ[るり])|きり))"));
    const auto ignored = actual->removeIf([&output](const LocatedQuantity &entry) {
        return entry.quantity == Quantity{1, Unit::People} &&
            japaneseAlone.match(output, entry.position, QRegularExpression::NormalMatch,
                                QRegularExpression::AnchorAtOffsetMatchOption).hasMatch();
    });
    return ignored <= soloCount && quantitiesMatch() ? QuantityCheck::Preserved : QuantityCheck::Mismatch;
}

} // namespace cact
