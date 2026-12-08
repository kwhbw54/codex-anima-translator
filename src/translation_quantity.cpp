#include "translation_quantity.h"

#include <QList>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <optional>

namespace cact {
namespace {

constexpr qsizetype MaxTextUnits = 16 * 1024;

enum class Unit { Items, Types, People, Animals, Boxes, Times };

struct Quantity {
    int value;
    Unit unit;
    bool operator==(const Quantity &) const = default;
};

const auto arabicNumerals = QStringLiteral("[\\p{Nd}]");
const auto koreanNumerals = QStringLiteral("[\\p{Nd}영공일이삼사오육륙칠팔구십백천만억조경]");
const auto japaneseNumerals = QStringLiteral("[\\p{Nd}〇零一二三四五六七八九十百千万億兆京壱弐参肆伍陸漆柒捌玖拾佰仟萬廿卅卌]");

QString numberToken(const QString &numerals)
{
    // Capture the whole candidate, including unsupported ranges, signed numbers, and fractions.
    return QStringLiteral(R"([-+−]?%1+(?:\h*[.,/~〜～–−-]\h*%1+)*)").arg(numerals);
}

const QRegularExpression &englishQuantities()
{
    static const auto words = QStringLiteral(
        R"((?:(?:twenty|thirty|forty|fifty|sixty|seventy|eighty|ninety)(?:[-\h]+(?:one|two|three|four|five|six|seven|eight|nine))?|zero|one|two|three|four|five|six|seven|eight|nine|ten|eleven|twelve|thirteen|fourteen|fifteen|sixteen|seventeen|eighteen|nineteen|half|dozen))");
    static const QRegularExpression expression(QStringLiteral(
        R"rx((?<![\p{L}\p{M}\p{N}_])(?<amount>%1|%2)(?![\p{L}\p{M}\p{N}_]))rx"
        R"rx((?<unsupported>\h+(?:hundred|thousand|million|billion|dozen|and\h+a\h+half|(?:to|or)\h+(?:%1|%2))\b)?)rx"
        R"rx((?:\h+(?<unit>(?:different\h+)?(?:types?|kinds?|sorts?|people|persons?|players?|members?|healers?|animals?|boxes|box|times?))\b)?)rx")
        .arg(numberToken(arabicNumerals), words));
    return expression;
}

const QRegularExpression &koreanQuantities()
{
    static const auto native = QStringLiteral(
        R"((?:(?:열|스물|서른|마흔|쉰|예순|일흔|여든|아흔)(?:\h*(?:한|두|세|네|다섯|여섯|일곱|여덟|아홉))?|스무|한\h*두|두\h*세|서\h*너|너\h*댓|두어|하나|한|둘|두|셋|세|넷|네|다섯|여섯|일곱|여덟|아홉|몇|여러|반))");
    static const QRegularExpression expression(QStringLiteral(
        R"rx((?<amount>(?<![\p{N}])(?=[-+−]?\p{Nd})%1|(?<![\p{sc=Hangul}\p{sc=Latin}\p{M}\p{N}_])(?:%1|%2(?:\h*[-~〜～–−]\h*(?:%1|%2))?))\h*)rx"
        R"rx((?<unit>종류|가지|상자|개|병|종|명|마리|번)(?<unsupported>\h*반|째)?)rx"
        R"rx((?=$|[^\p{sc=Hangul}\p{sc=Latin}\p{M}\p{N}_]|(?:에서|으로|부터|까지|에게|보다|만큼|밖에|입니다|이에요|예요|이라도|이나|[은는이가을를도만와과에씩로의랑면])(?![\p{sc=Hangul}\p{sc=Latin}\p{M}\p{N}_])))rx")
        .arg(numberToken(koreanNumerals), native));
    return expression;
}

const QRegularExpression &japaneseQuantities()
{
    static const QRegularExpression expression(QStringLiteral(
        R"rx((?:(?<amount>(?<!%2)%1)\h*(?<unit>種類|個|本|つ|瓶|種|人|匹|箱|回)|)rx"
        R"rx((?<native>ひとつ|ふたつ|みっつ|よっつ|いつつ|むっつ|ななつ|やっつ|ここのつ|ひとり|ふたり)))rx"
        R"rx((?<unsupported>\h*[半目])?)rx").arg(numberToken(japaneseNumerals), japaneseNumerals));
    return expression;
}

Unit quantityUnit(QStringView text)
{
    if (text == u"種" || text == u"種類" || text == u"종" || text == u"종류" || text == u"가지" ||
        text.endsWith(u"type") || text.endsWith(u"types") || text.endsWith(u"kind") || text.endsWith(u"kinds") ||
        text.endsWith(u"sort") || text.endsWith(u"sorts")) {
        return Unit::Types;
    }
    if (text == u"人" || text == u"명" || text == u"ひとり" || text == u"ふたり" || text == u"people" ||
        text == u"person" || text == u"persons" || text == u"player" || text == u"players" ||
        text == u"member" || text == u"members" || text == u"healer" || text == u"healers") {
        return Unit::People;
    }
    if (text == u"匹" || text == u"마리" || text == u"animal" || text == u"animals") {
        return Unit::Animals;
    }
    if (text == u"箱" || text == u"상자" || text == u"box" || text == u"boxes") {
        return Unit::Boxes;
    }
    if (text == u"回" || text == u"번" || text == u"time" || text == u"times") {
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

std::optional<QList<Quantity>> collectQuantities(const QString &text, const QRegularExpression &pattern,
                                               std::optional<int> (*wordValue)(QStringView))
{
    if (!pattern.isValid()) {
        return std::nullopt;
    }
    QList<Quantity> amounts;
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
        amounts.append({*value, quantityUnit(unit)});
    }
    if (!matches.isValid()) {
        return std::nullopt;
    }
    return amounts;
}

} // namespace

QuantityCheck checkTranslationQuantities(QStringView original, TranslationLanguage source, QStringView translated)
{
    if (source == TranslationLanguage::Japanese) {
        return QuantityCheck::Preserved;
    }
    if (original.size() > MaxTextUnits || translated.size() > MaxTextUnits) {
        return QuantityCheck::Unverifiable;
    }
    const auto input = original.toString().normalized(QString::NormalizationForm_KC).toCaseFolded();
    const auto output = translated.toString().normalized(QString::NormalizationForm_KC);
    if (input.size() > MaxTextUnits || output.size() > MaxTextUnits) {
        return QuantityCheck::Unverifiable;
    }
    const auto expected = source == TranslationLanguage::Korean
        ? collectQuantities(input, koreanQuantities(), koreanValue)
        : collectQuantities(input, englishQuantities(), englishValue);
    const auto actual = collectQuantities(output, japaneseQuantities(), japaneseValue);
    if (!expected || !actual || (!expected->isEmpty() && actual->isEmpty())) {
        return QuantityCheck::Unverifiable;
    }
    // A Korean counter remaining in the Japanese text is unverified even if another quantity matches.
    const auto untranslated = koreanQuantities().match(output);
    if (!untranslated.isValid() || untranslated.hasMatch()) {
        return QuantityCheck::Unverifiable;
    }
    return *expected == *actual ? QuantityCheck::Preserved : QuantityCheck::Mismatch;
}

} // namespace cact
