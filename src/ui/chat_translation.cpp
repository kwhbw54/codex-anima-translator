#include "chat_translation.h"
#include "public_screen.h"

#include "chat_history.h"
#include "diagnostic_log.h"
#include "dungeon_terms.h"
#include "japanese_output.h"
#include "term_dictionary.h"
#include "translation_http.h"
#include "translation_quantity.h"

#include <QChar>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <optional>
#include <utility>

namespace cact {
namespace {

const QRegularExpression koreanReaction(QStringLiteral(
    R"((?:(?<laugh>[ㅋᄏᆿ]{2,}|[ㅎᄒᇂ]{2,})|[ㅠᅲ]{2,}|[ㅜᅮ]{2,})(?=[\h.!?~…]*\z))"));
const auto koreanSquareFacePattern = QStringLiteral(R"(\+[ㅁᄆᆷ]\+)");
const QRegularExpression koreanSquareFace(koreanSquareFacePattern);

bool isChatEmoticon(QStringView text)
{
    static const QRegularExpression face(QStringLiteral(
        R"(\A(?:[Oo0](?:[.,3]|_+)[Oo0][bB]?|[ㅇᄋᆼ](?:[.3ㅅᄉᆺㅁᄆᆷ]|_+)[ㅇᄋᆼ]|A_A|QAQ|=w=|凸+|%1|\([\h\p{S}\p{P}\p{M}]+\))\z)")
        .arg(koreanSquareFacePattern));
    return face.match(text.trimmed().toString()).hasMatch();
}

bool hasJapaneseWriting(const QString &text)
{
    bool hasJapanese = false;
    for (const auto codePoint : text.toUcs4()) {
        switch (QChar::script(codePoint)) {
        case QChar::Script_Han:
        case QChar::Script_Hiragana:
        case QChar::Script_Katakana:
            hasJapanese = true;
            break;
        case QChar::Script_Common:
        case QChar::Script_Inherited:
        case QChar::Script_Latin:
            break;
        default:
            return false;
        }
    }
    return hasJapanese;
}

bool hasUntranslatedPartySearch(const QString &original, const QString &translation)
{
    static const QRegularExpression search(QStringLiteral(
        R"(\b(?:lf\h+party\h+for|looking\h+for\h+(?:a\h+)?party\h+for)\b)"),
        QRegularExpression::CaseInsensitiveOption);
    return search.match(original).hasMatch() && search.match(translation).hasMatch();
}

bool hasUntranslatedEnglishClause(const QString &original, const QString &translation)
{
    // Names can stay in Latin script. Match copied phrases that start with a common English predicate.
    static const QRegularExpression clause(QStringLiteral(
        R"rx((?<![\p{sc=Latin}\p{N}_])(?:come join|join (?:the|us|me)|looking for|)rx"
        R"rx(please (?:come|join|wait|bring|send|meet)|(?:we|you|they) (?:are|can|need|will)|)rx"
        R"rx((?:need|bring) (?:a|an|the|some)|meet (?:at|us|me)|wait (?:for|at)))rx"
        R"rx((?: [a-z]+(?:['’][a-z]+)?){2}(?![\p{sc=Latin}\p{N}_'’]))rx"));
    const auto output = translation.normalized(QString::NormalizationForm_KC).toCaseFolded().simplified();
    auto matches = clause.globalMatch(output);
    if (!matches.hasNext()) {
        return false;
    }
    const auto input = original.normalized(QString::NormalizationForm_KC).toCaseFolded().simplified();
    while (matches.hasNext()) {
        const auto match = matches.next();
        if (input.contains(match.capturedView(0))) {
            return true;
        }
    }
    return false;
}

QString localizeKoreanReactions(const QString &original, const QString &translated)
{
    auto result = translated;
    if (koreanSquareFace.match(original).hasMatch()) {
        result.replace(koreanSquareFace, QStringLiteral("+□+"));
    }
    const auto returned = koreanReaction.match(result);
    if (!returned.hasMatch()) {
        return result;
    }
    const auto source = koreanReaction.match(original);
    const bool laugh = returned.capturedStart(u"laugh") >= 0;
    if (!source.hasMatch() || laugh != (source.capturedStart(u"laugh") >= 0)) {
        return result;
    }
    if (returned.capturedStart() == 0 && !original.left(source.capturedStart()).trimmed().isEmpty()) {
        return result;
    }
    result.replace(returned.capturedStart(), returned.capturedLength(),
                   laugh ? QStringLiteral("（笑）") : QStringLiteral("（泣）"));
    return result;
}

} // namespace

const char *translationVerificationFailure(const QString &original, TranslationLanguage source, const QString &text,
                                           bool succeeded)
{
    if (!succeeded || text.isEmpty() || text.size() > ChatHistory::MaxFieldUnits) {
        return "translation service failed";
    }
    if (source != TranslationLanguage::Japanese &&
        (!hasJapaneseWriting(text) || (source == TranslationLanguage::Chinese && text.trimmed() == original.trimmed()))) {
        return "unexpected writing system";
    }
    if (source != TranslationLanguage::Japanese && looksLikeChineseReply(text)) {
        return "Chinese instead of Japanese";
    }
    switch (checkTranslationQuantities(original, source, text)) {
    case QuantityCheck::Preserved:
        return nullptr;
    case QuantityCheck::Mismatch:
        return "quantity mismatch";
    case QuantityCheck::Unverifiable:
        return "quantity unverified";
    }
    return "quantity unverified";
}

std::optional<TranslationLanguage> inferSourceLanguage(const QString &text, TranslationRequest::Kind kind)
{
    if (kind != TranslationRequest::Kind::Region && isChatEmoticon(text)) {
        return std::nullopt;
    }
    bool hasHangul = false;
    bool hasLatin = false;
    bool hasCyrillic = false;
    bool hasHanOrBopomofo = false;
    bool hasKana = false;
    for (const auto codePoint : text.toUcs4()) {
        switch (QChar::script(codePoint)) {
        case QChar::Script_Hangul:
            hasHangul = true;
            break;
        case QChar::Script_Latin:
            hasLatin = true;
            break;
        case QChar::Script_Cyrillic:
            hasCyrillic = true;
            break;
        case QChar::Script_Han:
        case QChar::Script_Bopomofo:
            hasHanOrBopomofo = true;
            break;
        case QChar::Script_Hiragana:
        case QChar::Script_Katakana:
            hasKana = true;
            break;
        case QChar::Script_Common:
        case QChar::Script_Inherited:
            break;
        default:
            return std::nullopt;
        }
    }
    if (hasHangul) {
        return TranslationLanguage::Korean;
    }
    if (!hasKana && hasHanOrBopomofo) {
        // Han-only text may also be Japanese. The Chinese prompt preserves such Japanese text.
        return TranslationLanguage::Chinese;
    }
    if (hasCyrillic && (!hasKana || kind == TranslationRequest::Kind::Region)) {
        return TranslationLanguage::Russian;
    }
    if (hasLatin && (!hasKana || kind == TranslationRequest::Kind::Region)) {
        return TranslationLanguage::English;
    }
    if (kind == TranslationRequest::Kind::Region && hasHanOrBopomofo) {
        // The selected body may be Chinese even when its interface labels contain kana.
        return TranslationLanguage::Chinese;
    }
    return std::nullopt;
}

namespace {

using DungeonAliasObservation = TermDictionary::DungeonAliasObservation;

const QString &partySearchPattern()
{
    static const auto pattern = QStringLiteral(
        R"((?:lfp|(?:lf|looking\h+for)\h+(?:a\h+)?party\h+for)\h+(?<partyDungeon>%1)(?:\h+(?<partyMinimum>%2))?)")
        .arg(englishDungeonPattern(), dungeonMinimumLevelPattern());
    return pattern;
}

const QString &recruitmentRoleOrAnyPattern()
{
    static const auto pattern = QStringLiteral(R"((?:%1|any(?:one|\h+class)?))").arg(englishRecruitmentRolePattern());
    return pattern;
}

const QString &englishRecruitmentRoleListPattern()
{
    static const auto pattern = QStringLiteral(R"(%1(?:(?:\h*[,/]\h*|\h+)%1){0,3})").arg(recruitmentRoleOrAnyPattern());
    return pattern;
}

const auto optionalPartySizePattern = QStringLiteral(
    R"((?:\h*(?<%1open>\()?\h*(?<%1present>0|[1-9][0-9]?)\h*/\h*(?<%1capacity>[1-9][0-9]?)(?(%1open)\h*\)))?)");
const auto optionalPartySize = optionalPartySizePattern.arg(QString{});
const auto koreanRecruitmentClass =
    QStringLiteral(R"((?:검투|저격|무희|기도|추적|수호(?:병)?|학자|속사(?:수)?|주술(?:사)?|암흑\h*성기사|아인|전투술사|전술))");
const auto koreanRecruitmentClassList =
    QStringLiteral(R"(%1(?:(?:\h*[/,·]\h*|\h+)%1){0,5})").arg(koreanRecruitmentClass);

QStringView koreanChatLabel(QStringView korean)
{
    const auto &terms = chatRules().terms[static_cast<std::size_t>(TranslationLanguage::Korean)];
    const auto entry = terms.constFind(korean.toString());
    return entry == terms.cend() ? QStringView{} : QStringView(entry.value());
}

QStringView recruitmentClassLabel(QStringView name)
{
    if (name == u"속사") {
        name = u"속사수";
    } else if (name == u"주술") {
        name = u"주술사";
    } else if (name.startsWith(u"암흑")) {
        name = u"암흑성기사";
    } else if (name == u"전술") {
        name = u"전투술사";
    }
    if (const auto label = koreanChatLabel(name); !label.isEmpty()) {
        return label;
    }
    // Older editable profiles do not yet have these recruitment terms.
    if (name == u"아인") {
        return u"アイン";
    }
    return name == u"전투술사" ? u"戦闘術士" : QStringView{};
}

QStringList recruitmentClassLabels(const QString &classes)
{
    static const QRegularExpression classToken(koreanRecruitmentClass);
    QStringList labels;
    for (const auto &token : classToken.globalMatch(classes)) {
        labels.append(recruitmentClassLabel(token.capturedView()).toString());
    }
    return labels;
}

QString addRecruitmentPartySize(QString text, QStringView present, QStringView capacity, int needed = 1,
                                QStringView suffix = u"人")
{
    if (present.isEmpty()) {
        return text;
    }
    if (std::max(needed, 1) > capacity.toInt() - present.toInt()) {
        return {};
    }
    return text + QStringLiteral("（%1/%2%3）").arg(present, capacity, suffix);
}

QString firstNumber(const QString &text)
{
    static const QRegularExpression digits(QStringLiteral("[1-9][0-9]{0,2}"));
    return digits.match(text).captured();
}

QString addRecruitmentPartySize(QString text, const QRegularExpressionMatch &match)
{
    return addRecruitmentPartySize(std::move(text), match.capturedView(u"present"), match.capturedView(u"capacity"));
}

QString addChatDecoration(QString text, QStringView decoration)
{
    decoration = decoration.trimmed();
    if (std::ranges::any_of(decoration, [](QChar c) { return !c.isSpace() && !QStringView(u".!?~〜").contains(c); })) {
        text += u' ';
        text += decoration;
    }
    return text;
}

QStringView recruitmentContactLabel(QStringView contact)
{
    if (contact.startsWith(u"apply", Qt::CaseInsensitive) || contact.startsWith(u"send", Qt::CaseInsensitive) ||
        contact.startsWith(u"신청")) {
        return u"。参加希望なら申請して";
    }
    if (contact.startsWith(u"whisper", Qt::CaseInsensitive) || contact.startsWith(u"귓")) {
        return u"。参加希望ならささやきで連絡して";
    }
    if (contact.startsWith(u"dm", Qt::CaseInsensitive) || contact.startsWith(u"pm", Qt::CaseInsensitive)) {
        return u"。参加希望ならDMして";
    }
    return u"。参加希望なら連絡して";
}

QString publicChatBody(const QString &original)
{
    constexpr QStringView channel = u"/all";
    const auto text = QStringView(original).trimmed();
    if (text.startsWith(channel, Qt::CaseInsensitive) &&
        (text.size() == channel.size() || text.at(channel.size()).isSpace())) {
        return text.sliced(channel.size()).trimmed().toString();
    }
    return original;
}

std::optional<TranslationLanguage> sourceForArchivedChat(ChatChannel channel, MessageOrigin origin,
                                                        const QString &original)
{
    if (!isTranslatableChatChannel(channel, origin)) {
        return std::nullopt;
    }
    const auto source = inferSourceLanguage(publicChatBody(original));
    if ((channel == ChatChannel::Normal || channel == ChatChannel::Shout) && source != TranslationLanguage::Korean) {
        return std::nullopt;
    }
    return source;
}

QString translateKoreanAffection(const QString &message)
{
    static const QRegularExpression syntax(QStringLiteral(
        R"(\A(?<stutter>(?:사[\h,.…]*){1,8})?사랑(?<ending>합니다아*|해요오*|해애*)(?<marks>[.!~〜]{0,12})\z)"));
    const auto match = syntax.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    QString text;
    const auto stutter = match.capturedView(u"stutter");
    if (!stutter.isEmpty()) {
        text = QStringLiteral("あ、").repeated(stutter.count(u'사') - 1);
        text += stutter.contains(u'.') || stutter.contains(u'…') ? QStringLiteral("あ……") : QStringLiteral("あ、");
    }
    const auto ending = match.capturedView(u"ending");
    const bool casual = ending.startsWith(u'해') && !ending.startsWith(u"해요");
    text += casual ? QStringLiteral("愛してる") : QStringLiteral("愛してます");
    if (QStringView(u"아오애").contains(ending.back())) {
        text += u'ー';
    }
    auto marks = match.captured(u"marks");
    return text + marks.replace(QStringLiteral("..."), QStringLiteral("……"))
                       .replace(u'.', u'。').replace(u'!', u'！').replace(u'~', u'〜');
}

QString translateChatShorthand(QStringView message, const QString &previous = {}, QString *matched = nullptr,
                               QStringView saved = {})
{
    const auto normalized = message.trimmed().toString().normalized(QString::NormalizationForm_KC);
    auto phrase = normalized.simplified().toCaseFolded();
    const auto &rules = chatRules();
    auto configured = rules.phrases.constFind(phrase);
    while (!phrase.isEmpty() && QStringView(u".!-~").contains(phrase.back())) {
        phrase.chop(1);
    }
    phrase = phrase.trimmed();
    if (configured == rules.phrases.cend()) {
        configured = rules.phrases.constFind(phrase);
    }
    if (configured != rules.phrases.cend()) {
        return normalized.contains(u'!') && !configured->exclamation.isEmpty() ? configured->exclamation : configured->japanese;
    }
    if (auto configuredPattern = rules.translatePattern(normalized); !configuredPattern.isEmpty()) {
        return configuredPattern;
    }

    if (auto slang = rules.translateSlang(message, previous, matched, saved); !slang.isEmpty()) {
        return slang;
    }
    if (const auto reaction = koreanReaction.match(phrase); reaction.capturedStart() == 0) {
        return reaction.capturedStart(u"laugh") >= 0 ? QStringLiteral("（笑）") : QStringLiteral("（泣）");
    }
    static const QRegularExpression congratulations(QStringLiteral(R"(\A[ㅊᄎᆾ]{2,}\z)"));
    if (congratulations.match(phrase).hasMatch()) {
        return QStringLiteral("おめでとう！");
    }
    static const QRegularExpression fingerGesture(QStringLiteral(R"(\A[ㅗᅩ]+\z)"));
    if (fingerGesture.match(phrase).hasMatch()) {
        return QStringLiteral("（中指を立てるジェスチャー）");
    }
    if (auto affection = translateKoreanAffection(normalized); !affection.isEmpty()) {
        return affection;
    }
    static const QRegularExpression levelUp(QStringLiteral(
        R"rx(\A(?:(?<name>(?!레벨\h)[\p{L}\p{N}_]{1,32}?)(?:\h*님\h*[,，]?\h*|\h+(?=[1-9])))?)rx"
        R"rx((?:(?:레벨\h*)?(?<level>[1-9][0-9]{0,2})\h*(?:(?:렙|레벨)\h*)?|레벨\h*)?업\h*)rx"
        R"rx((?:[ㅊᄎᆾ]\h*){2,}(?<decoration>%1)\z)rx").arg(PartySizeDecoration));
    if (const auto match = levelUp.match(message.trimmed().toString()); match.hasMatch()) {
        QString text;
        if (const auto name = match.capturedView(u"name"); !name.isEmpty()) {
            text = name.toString() + QStringLiteral("さん、");
        }
        const auto level = match.capturedView(u"level");
        text += level.isEmpty() ? QStringLiteral("レベルアップおめでとうございます")
                                : QStringLiteral("Lv%1到達おめでとうございます").arg(level);
        return addChatDecoration(std::move(text), match.capturedView(u"decoration"));
    }
    return {};
}

QString dungeonLabel(const TermDictionary *dictionary, QStringView name, QStringView abbreviation,
                     QStringView fallback = {}, QStringView difficulty = {})
{
    const auto localized = dictionary ? dictionary->lookup(name, TranslationLanguage::English,
                                                           TranslationLanguage::Japanese) : QString{};
    const auto label = localized.isEmpty() ? fallback : QStringView(localized);
    if (label.isEmpty()) {
        return abbreviation.toString().append(difficulty);
    }
    return QStringLiteral("%1%2（%3）").arg(label.toString(), difficulty.toString(), abbreviation.toString());
}

QString recruitmentDungeonLabel(const TermDictionary *dictionary, DungeonName dungeon)
{
    if (!dungeon.term) {
        return {};
    }
    const auto difficulty = dungeon.hard ? QStringView(u"ハード") : QStringView{};
    const auto &term = *dungeon.term;
    if (!term.shortName.isEmpty()) {
        return term.shortName + difficulty;
    }
    if (term.abbreviation.isEmpty()) {
        return term.japaneseFallback + difficulty;
    }
    return dungeonLabel(dictionary, term.english, term.abbreviation, term.japaneseFallback, difficulty);
}

QString recruitmentDungeonLabel(const TermDictionary *dictionary, QStringView token)
{
    return recruitmentDungeonLabel(dictionary, englishDungeonName(token));
}

QString recruitmentDungeonList(const TermDictionary *dictionary, const QString &levels)
{
    static const QRegularExpression digits(QStringLiteral("[0-9]+"));
    const auto &dungeons = chatRules().dungeons;
    QStringList names;
    for (const auto &match : digits.globalMatch(levels)) {
        const auto level = match.capturedView();
        const auto dungeon = std::ranges::find(dungeons, level.toInt(), &DungeonTerm::level);
        if (dungeon == dungeons.cend()) {
            names.append(QStringLiteral("Lv%1のダンジョン").arg(level));
            continue;
        }
        names.append(recruitmentDungeonLabel(dictionary, DungeonName{&*dungeon}) +
                     QStringLiteral("（Lv%1）").arg(level));
    }
    return names.join(u'・');
}

QStringView recruitmentRoleLabel(QStringView role)
{
    if (role.startsWith(u"any", Qt::CaseInsensitive)) {
        return u"職不問";
    }
    const auto &roles = chatRules().roleLabels;
    const auto alias = role.endsWith(u"님") ? role.chopped(1) : role;
    if (const auto entry = roles.constFind(alias.toString().simplified().toCaseFolded()); entry != roles.cend()) {
        return entry.value();
    }
    return role.isEmpty() ? QStringView(u"参加者") : QStringView(u"火力役");
}

QStringList recruitmentRoles(const QString &roles, const QRegularExpression &roleToken)
{
    QStringList labels;
    for (const auto &token : roleToken.globalMatch(roles)) {
        labels.append(recruitmentRoleLabel(token.capturedView()).toString());
    }
    return labels;
}

QStringView recruitmentRunLabel(QStringView run)
{
    if (run.startsWith(u"boss", Qt::CaseInsensitive)) {
        return u"のボス攻略";
    }
    return run.isEmpty() ? QStringView{} : QStringView(u"の通し攻略");
}

QString translateLevelPrefixedRecruitment(const QString &message, const TermDictionary *dictionary)
{
    static const QRegularExpression syntax(QStringLiteral(
        R"rx(\A\+\h*(?<level>[1-9][0-9]{0,2})\h+(?<dungeon>%1))rx"
        R"rx((?:\h+\+\h*(?<nextLevel>[1-9][0-9]{0,2})\h+(?<nextDungeon>%1))?)rx"
        R"rx(\h+(?<run>boss|full)\h+run\h+(?<role>%2)(?:\h+(?<arrival>come(?:\h+on)?))?)rx"
        R"rx((?:(?:(?<parenthesized>\h*\()|\h+|(?<=on))\h*(?<present>0|[1-9][0-9]?)\h*/\h*)rx"
        R"rx((?<capacity>[1-9][0-9]?)(?(parenthesized)\h*\)))?[.!]?\z)rx")
        .arg(englishDungeonPattern(), englishRecruitmentRolePattern()), QRegularExpression::CaseInsensitiveOption);
    const auto match = syntax.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    const auto present = match.capturedView(u"present");
    const auto capacity = match.capturedView(u"capacity");
    if ((present.isEmpty() && match.capturedStart(u"arrival") < 0) ||
        (!present.isEmpty() && present.toInt() >= capacity.toInt())) {
        return {};
    }

    auto text = recruitmentDungeonLabel(dictionary, match.capturedView(u"dungeon"));
    text += QStringLiteral(" Lv%1以上").arg(match.capturedView(u"level"));
    const auto next = match.capturedView(u"nextDungeon");
    if (!next.isEmpty()) {
        text += u'・';
        text += recruitmentDungeonLabel(dictionary, next);
        text += QStringLiteral(" Lv%1以上").arg(match.capturedView(u"nextLevel"));
    }
    text += recruitmentRunLabel(match.capturedView(u"run"));
    text += QStringLiteral("、%1募集").arg(recruitmentRoleLabel(match.capturedView(u"role")));
    if (!present.isEmpty()) {
        text += QStringLiteral("（%1/%2人）").arg(present, capacity);
    }
    return text;
}

QString translateShortKoreanRecruitment(const QString &message, const TermDictionary *dictionary)
{
    // Only interpret bare numbers or 분 as headcounts in a complete recruitment notice.
    static const QRegularExpression syntax(QStringLiteral(
        R"(\A(?<dungeon>[가-힣]{2,6}(?:\h+[가-힣]{1,5})??)\h+(?:)"
        R"((?:(?<easy>%6)\h*)?(?:(?:가실|갈)\h*(?:분\h*)?)?(?<openToAll>%7)\h*)"
        R"(|(?:(?<coin>동전\h*퀘(?:스트)?)\h+)?(?:(?:가실|갈)\h*)?)"
        R"((?:(?<classes>%1)|(?<role>%2))\h*제외\h*(?:아무나\h*)?))"
        R"((?<needed>%3)(?:\h*(?<counter>[분명]))?(?:\h*(?:이[요여]|%4))?)"
        R"((?:\h+(?<gathering>(?<mission>미션(?:을)?\h*받고\h*)?모이는\h*중))?%5[\h.!?~〜]*\z)")
        .arg(koreanRecruitmentClassList, koreanRecruitmentRolePattern(), KoreanRecruitmentHeadcount,
             KoreanRecruitmentInvitation, optionalPartySize, KoreanEasyDifficulty, koreanOpenRecruitmentPattern()));
    const auto match = syntax.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    const auto name = match.captured(u"dungeon").simplified();
    const bool coin = match.capturedStart(u"coin") >= 0;
    const auto openToAll = match.capturedView(u"openToAll");
    const bool trailingEasy = openToAll.contains(u"쉬움");
    const bool easy = match.hasCaptured(u"easy") || trailingEasy;
    if ((!easy && !match.hasCaptured(u"counter")) || (match.hasCaptured(u"easy") && trailingEasy)) {
        return {};
    }
    auto dungeon = koreanDungeonName(name);
    if (!dungeon.term && coin && name == u"미로") {
        dungeon = koreanDungeonName(u"덩굴미로");
    }
    const auto needed = koreanCount(match.capturedView(u"needed"));
    if (!dungeon.term || (easy && dungeon.hard) || !needed || *needed <= 0) {
        return {};
    }
    auto text = recruitmentDungeonLabel(dictionary, dungeon);
    if (!openToAll.isEmpty()) {
        text += easy ? QStringLiteral("（イージー）、誰でも参加可、") : QStringLiteral("、誰でも参加可、");
    } else {
        const auto role = match.capturedView(u"role");
        const auto excluded = role.isEmpty() ? recruitmentClassLabels(match.captured(u"classes"))
                                             : QStringList{recruitmentRoleLabel(role).toString()};
        if (excluded.isEmpty() || excluded.contains(QString{})) {
            return {};
        }
        text += coin ? QStringLiteral("のコインクエスト、") : QStringLiteral("、");
        text += excluded.join(u'・') + QStringLiteral("以外で");
    }
    text += QStringLiteral("あと%1人募集").arg(*needed);
    text = addRecruitmentPartySize(std::move(text), match.capturedView(u"present"), match.capturedView(u"capacity"), *needed);
    if (!text.isEmpty() && match.hasCaptured(u"gathering")) {
        text += match.hasCaptured(u"mission") ? QStringLiteral("。ミッションを受けて集合中") : QStringLiteral("。集合中");
    }
    return text;
}

QString translateOpenRecruitment(const QString &message, const TermDictionary *dictionary,
                                 DungeonAliasObservation *observation)
{
    static const QRegularExpression syntax(QStringLiteral(
        R"(\A(?:(?<activity>[\p{L}\p{N}]+)(?:\h+-\h+(?<variant>[\p{L}\p{N}]+))?\h+)?)"
        R"((?:가실\h*(?:분)?\h+)?(?:(?<excluded>%3)\h*제외\h+)?)"
        R"(아무나\h*(?<needed>[1-9][0-9]?|[가-힣]{1,6}?)\h*분)"
        R"((?:\h*(?://\h*)?(?:(?<englishDungeon>%1|Vile\h+Champion['’]s\h+Tomb)|)"
        R"((?<level>[1-9][0-9]{0,2})\h*dun(?:geon)?)\h+any(?:one)?\h*(?<englishNeeded>[1-9][0-9]?))?)"
        R"((?:\h+(?:(?<noTank>탱(?:커)?[은는]\h+없어[요여])|(?<firstCome>선착(?:순)?\h*마감)))?%2[.!]?\z)")
        .arg(englishDungeonPattern(), optionalPartySize, koreanRecruitmentClassList),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = syntax.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    const int needed = koreanCount(match.capturedView(u"needed")).value_or(0);
    const auto present = match.capturedView(u"present");
    const auto capacity = match.capturedView(u"capacity");
    const int englishNeeded = match.capturedView(u"englishNeeded").toInt();
    const auto alias = match.capturedView(u"activity");
    const auto variant = match.capturedView(u"variant");
    const auto excluded = match.captured(u"excluded");
    const bool noTank = match.capturedStart(u"noTank") >= 0;
    const bool firstCome = match.capturedStart(u"firstCome") >= 0;
    const bool exceedsOpenings = !present.isEmpty() &&
        std::max(needed, englishNeeded) > capacity.toInt() - present.toInt();
    if (needed <= 0 || needed > 99 || (!present.isEmpty() && present.toInt() >= capacity.toInt())) {
        return {};
    }

    if (englishNeeded > 0) {
        if (alias.isEmpty() || !variant.isEmpty() || !excluded.isEmpty() || noTank || firstCome) {
            return {};
        }
        const auto korean = koreanDungeonName(alias);
        const auto learned = dictionary ? englishDungeonName(dictionary->learnedDungeon(alias)) : DungeonName{};
        const auto known = korean.term ? korean : learned;
        const auto level = match.capturedView(u"level");
        const auto english = match.captured(u"englishDungeon").simplified().replace(u'’', u'\'');
        const auto namedDungeon = englishDungeonName(english);
        const auto registeredName = dictionary
            ? dictionary->lookup(alias, TranslationLanguage::Korean, TranslationLanguage::Japanese) : QString{};
        if ((!level.isEmpty() && (!known.term || known.hard || known.term->level != level.toInt())) ||
            (level.isEmpty() && (!namedDungeon.term || (korean.term && korean != namedDungeon))) ||
            (!known.term && (!registeredName.isEmpty() || !koreanChatLabel(alias).isEmpty()))) {
            return {};
        }
        // A bilingual notice can disagree with its own roster. Keep both counts when both dungeon names are known.
        if (exceedsOpenings) {
            if (!korean.term || korean != namedDungeon) {
                return {};
            }
            auto text = recruitmentDungeonLabel(dictionary, korean) + QStringLiteral("、職不問であと%1人募集").arg(needed);
            if (needed != englishNeeded) {
                text += QStringLiteral("／英語欄はあと%1人募集").arg(englishNeeded);
            }
            return text + QStringLiteral("（原文のPT表記は%1/%2人）").arg(present, capacity);
        }
        if (namedDungeon.term && observation && !korean.term && needed == englishNeeded && !present.isEmpty()) {
            *observation = {alias.toString(), english, needed, present.toInt(), capacity.toInt()};
        }
        if (namedDungeon.term && ((learned.term && learned != namedDungeon) || (!known.term && needed != englishNeeded))) {
            return {};
        }
        auto text = level.isEmpty() ? recruitmentDungeonLabel(dictionary, english)
                                    : recruitmentDungeonLabel(dictionary, known.term->english) +
                                        QStringLiteral("（Lv%1）").arg(level);
        text += QStringLiteral("、職不問であと%1人募集").arg(needed);
        text = addRecruitmentPartySize(std::move(text), match);
        if (needed != englishNeeded) {
            text += QStringLiteral("／英語欄はあと%1人募集").arg(englishNeeded);
        }
        return text;
    }

    if (exceedsOpenings || (present.isEmpty() && excluded.isEmpty() && !koreanDungeonName(alias).term &&
        (!dictionary || dictionary->learnedDungeon(alias).isEmpty()))) {
        return {};
    }
    QString label;
    for (const auto name : {alias, variant}) {
        if (name.isEmpty()) {
            continue;
        }
        if (!label.isEmpty()) {
            label += QStringLiteral(" - ");
        }
        if (const auto known = koreanChatLabel(name); !known.isEmpty()) {
            label += known;
            continue;
        }
        const auto translated = dictionary ? dictionary->lookup(name, TranslationLanguage::Korean,
                                                               TranslationLanguage::Japanese) : QString{};
        if (!translated.isEmpty()) {
            label += translated;
        } else if (const auto dungeon = koreanDungeonName(name); dungeon.term) {
            label += recruitmentDungeonLabel(dictionary, dungeon);
        } else {
            label += excluded.isEmpty() ? name.toString() : QStringLiteral("「%1」").arg(name);
        }
    }
    if (!label.isEmpty()) {
        label += u'、';
    }
    if (excluded.isEmpty()) {
        label += QStringLiteral("誰でも参加可、");
    } else {
        label += recruitmentClassLabels(excluded).join(u'・') + QStringLiteral("以外で");
    }
    label = addRecruitmentPartySize(label + QStringLiteral("あと%1人募集").arg(needed), present, capacity, needed);
    if (noTank) {
        label += QStringLiteral("。タンク役はいません");
    }
    if (firstCome) {
        label += QStringLiteral("。先着順で締め切ります");
    }
    return label;
}

QString translateKoreanFieldRecruitment(const QString &message)
{
    // 온전 is only a likely spelling of 온천 on the ice mine / moonrise route.
    static const auto area = QStringLiteral("(?:%1|온전)").arg(chatRules().koreanFieldAreas);
    static const QRegularExpression seeking(QStringLiteral(
        R"(\A(?<area>%1)만\h*하는\h*(?:필미|필드\h*미션)\h*(?:있|잇)나요[.!?~〜]*\z)")
        .arg(chatRules().koreanFieldAreas));
    if (const auto question = seeking.match(message); question.hasMatch()) {
        const auto name = koreanChatLabel(question.captured(u"area").simplified());
        return QStringLiteral("%1だけ回るフィールドミッションのPTはありますか？").arg(name);
    }
    static const QRegularExpression syntax(QStringLiteral(
        R"(\A(?<areas>%1(?:(?:\h*[-~〜・·/,]+\h*|\h+)%1){0,3})(?<only>만)?\h*)"
        R"((?<activity>숙제|필미|필드\h*미션|미션)?\h*(?:가실|갈|(?<do>하[실싧]))\h*분)"
        R"((?:\h*%3)?\h*[~〜]?%2[.!?~〜]*\z)")
        .arg(area, optionalPartySize, KoreanRecruitmentInvitation));
    const auto match = syntax.match(message);
    if (!match.hasMatch() || (match.capturedStart(u"do") >= 0 && match.capturedStart(u"activity") < 0)) {
        return {};
    }
    static const QRegularExpression areaToken(area);
    const auto route = match.captured(u"areas");
    const bool springsRoute = route.contains(u"얼광") && route.contains(u"달오름");
    QStringList areas;
    for (const auto &token : areaToken.globalMatch(route)) {
        const auto name = token.captured().simplified();
        if (name == u"온전" && springsRoute) {
            areas.append(QStringLiteral("温泉宿周辺"));
            continue;
        }
        const auto localized = koreanChatLabel(name);
        if (localized.isEmpty()) {
            return {};
        }
        areas.append(localized.toString());
    }
    const auto task = match.capturedView(u"activity");
    auto activity = match.capturedStart(u"only") >= 0 ? QStringLiteral("だけ行く方募集") : QStringLiteral("に行く方募集");
    if (task == u"숙제") {
        activity.prepend(QStringLiteral("の日課"));
    } else if (task == u"미션") {
        activity.prepend(QStringLiteral("のミッション"));
    } else if (!task.isEmpty()) {
        activity.prepend(QStringLiteral("のフィールドミッション"));
    }
    return addRecruitmentPartySize(areas.join(u'・') + activity, match);
}

QString translateKoreanDungeonTour(const QString &message, const TermDictionary *dictionary,
                                   DungeonName headingDungeon = {}, QStringView headingLevel = {})
{
    static const QRegularExpression syntax(QStringLiteral(
        R"(\A(?:(?<pairedHeroes>영\h*사(?:\h*던)?)|(?<first>[가-힣]{2,6})(?:\h+(?<second>[가-힣]{2,6}))?)\h*)"
        R"((?(pairedHeroes)(?:가실|갈)?|(?:가실|갈))\h*)"
        R"((?:(?<koreanRoles>%2(?:\h*[/,·]?\h*%2){0,3})\h*)?)"
        R"((?:(?:(?<include>포함)\h*(?:(?<others>외)\h*)?)?(?:(?:분\h*)?(?<koreanAny>아무나)\h*)?)"
        R"((?<needed>%6)\h*(?(koreanAny)[분명]?|[분명])\h*|(?(koreanRoles)(?:분\h*)?|분\h*)))"
        R"((?:%7|(?<question>있나요|있으신가요|있습니까|계세요|계신가요)[.!?~〜]*)?)"
        R"((?:\h+(?://\h*)?(?<dunBracket>\[)?\h*(?<firstLevel>[1-9][0-9]{0,2})(?:\h*[,/]\h*(?<secondLevel>[1-9][0-9]{0,2}))?)"
        R"(\h*dun(?:geon)?s?(?(dunBracket)\h*\])(?:\h+(?<contact>%5))?)"
        R"((?:\h+(?:(?<only>only)\h+)?(?<englishRoles>%3(?:(?:\h*[/,+]\h*|\h+)%3){0,3}))?)?)"
        R"([\h.!?~〜]*%1(?(present)(?(open)|\h*\)?))(?:(?:\h*/{1,2}\h*|\h+)(?:(?<repeatDungeon>%8)\h+)?)"
        R"((?:(?<plus>\+)\h*)?(?<minimum>[1-9][0-9]{0,2})(?(plus)|\h*\+)(?:\h+(?<trailingDungeon>%8|vine))?)"
        R"((?:\h+(?<repeatRoles>%3(?:(?:\h*[/,]\h*|\h+)%3){0,3}))?%9)?)"
        R"((?(contact)|(?:(?:\h*[,;.!]\h*|\h+)(?<lateContact>%5))?))"
        R"((?:\h+클래스\h*(?:(?<classCheck>검열\h*(?:이\h*)?있습니다)|)"
        R"((?<distinctClasses>안\h*겹치게(?:\h*(?:갈게요|갑니다|가요|요|해요|해주세요|할게요|부탁드려요|부탁드립니다))?)))?)"
        R"((?:[.!?~〜]*\h+(?<onlyYou>온리\h*유|only\h+you))?(?<decoration>%4)\z)")
        .arg(optionalPartySize, koreanRecruitmentRolePattern(), recruitmentRoleOrAnyPattern(), PartySizeDecoration,
             RecruitmentContact, KoreanRecruitmentHeadcount, KoreanRecruitmentInvitation, englishDungeonPattern(),
             optionalPartySizePattern.arg(QStringLiteral("repeat"))),
        QRegularExpression::CaseInsensitiveOption);
    auto match = syntax.match(message);
    if (!match.hasMatch()) {
        // An open invitation can put the headcount after the roster and reservation note.
        static const QRegularExpression openTour(QStringLiteral(
            R"(\A(?<pairedHeroes>영\h*사(?:\h*던)?)\h*)"
            R"((?:(?:(?:가실|갈)\h*)?(?<koreanAny>아무나)\h*%1\h+)"
            R"((?<firstLevel>[1-9][0-9]{0,2})\h*[,/]\h*(?<secondLevel>[1-9][0-9]{0,2})\h*dun(?:geon)?s?\h+any)"
            R"(|(?:가실|갈)\h+(?<lastOne>last\h+one))%2)"
            R"((?(koreanAny)(?:\h+(?<reservation>예약(?:도)?\h*받습니다)[\h.…!~]+아무나\h*(?<needed>%3)\h*[분명])?))"
            R"((?<decoration>%4)\z)")
            .arg(KoreanRecruitmentInvitation, optionalPartySize, KoreanRecruitmentHeadcount, PartySizeDecoration),
            QRegularExpression::CaseInsensitiveOption);
        match = openTour.match(message);
        if (!match.hasMatch() || match.capturedStart(u"present") < 0) {
            return {};
        }
    }
    const auto firstLevel = match.capturedView(u"firstLevel");
    const auto secondLevel = match.capturedView(u"secondLevel");
    auto first = match.capturedView(u"first");
    auto second = match.capturedView(u"second");
    if (match.capturedStart(u"pairedHeroes") >= 0) {
        first = u"영던";
        second = u"사던";
    }
    if (!firstLevel.isEmpty() && second.isEmpty() != secondLevel.isEmpty()) {
        return {};
    }
    const auto trailingLevel = match.capturedView(u"minimum");
    const auto minimum = headingLevel.isEmpty() ? trailingLevel : headingLevel;
    const auto firstDungeon = koreanDungeonName(first);
    if ((!minimum.isEmpty() && (!second.isEmpty() || !firstLevel.isEmpty())) ||
        (headingDungeon.term && headingDungeon != firstDungeon) ||
        (!headingLevel.isEmpty() && !trailingLevel.isEmpty() && headingLevel != trailingLevel)) {
        return {};
    }
    for (const auto alias : {match.capturedView(u"repeatDungeon"), match.capturedView(u"trailingDungeon")}) {
        if (alias.isEmpty()) {
            continue;
        }
        // "Vine" is only a shorthand when it confirms the Korean dungeon in the same notice.
        auto repeated = englishDungeonName(alias);
        if (!repeated.term && alias.compare(u"vine", Qt::CaseInsensitive) == 0) {
            repeated = englishDungeonName(u"Vinemaze");
        }
        if (repeated != firstDungeon) {
            return {};
        }
    }

    QStringList names;
    for (const auto &[alias, level] : {
             std::pair{first, firstLevel}, std::pair{second, secondLevel}}) {
        if (alias.isEmpty()) {
            continue;
        }
        const auto dungeon = koreanDungeonName(alias);
        if (!dungeon.term || (!level.isEmpty() && (dungeon.hard || level.toInt() != dungeon.term->level))) {
            return {};
        }
        auto name = recruitmentDungeonLabel(dictionary, dungeon);
        if (!level.isEmpty()) {
            name += QStringLiteral("（Lv%1）").arg(level);
        }
        names.append(std::move(name));
    }
    static const QRegularExpression koreanRoleToken(koreanRecruitmentRolePattern());
    static const QRegularExpression englishRoleToken(recruitmentRoleOrAnyPattern(), QRegularExpression::CaseInsensitiveOption);
    const auto koreanRoles = recruitmentRoles(match.captured(u"koreanRoles"), koreanRoleToken);
    auto englishRoles = recruitmentRoles(
        match.captured(trailingLevel.isEmpty() ? u"englishRoles" : u"repeatRoles"), englishRoleToken);
    const bool englishAny = englishRoles.removeAll(QStringLiteral("職不問")) > 0;
    const auto &roles = koreanRoles.isEmpty() ? englishRoles : koreanRoles;
    const bool koreanAny = match.capturedStart(u"koreanAny") >= 0;
    const bool any = englishAny || koreanAny;
    const bool only = match.capturedStart(u"only") >= 0;
    const bool rolesDiffer = !koreanRoles.isEmpty() && !englishRoles.isEmpty() &&
        !std::ranges::is_permutation(koreanRoles, englishRoles);
    const bool separateEnglishRoles = rolesDiffer || (only && koreanAny);
    const bool includesRole = match.capturedStart(u"include") >= 0;
    const bool countsOthers = match.capturedStart(u"others") >= 0;
    const bool question = match.capturedStart(u"question") >= 0;
    const bool lastOne = match.capturedStart(u"lastOne") >= 0;
    const int needed = lastOne ? 1 : koreanCount(match.capturedView(u"needed")).value_or(0);
    if ((includesRole && koreanRoles.size() != 1) || (only && englishAny)) {
        return {};
    }
    auto text = names.join(u'・');
    if (!roles.isEmpty() || any || !minimum.isEmpty()) {
        text += u'、';
        if (!minimum.isEmpty()) {
            text += QStringLiteral("Lv%1以上の").arg(minimum);
        }
        text += roles.isEmpty() ? (any ? QStringLiteral("職不問で参加者") : QStringLiteral("参加者")) : roles.join(u'／');
    } else {
        text += QStringLiteral("に行く方");
    }
    if (countsOthers) {
        text += QStringLiteral("とほか%1人").arg(needed);
    } else if (includesRole) {
        text += QStringLiteral("を含めてあと%1人").arg(needed);
    } else if (needed > 0) {
        text += (question ? QStringLiteral("あと%1人") : QStringLiteral("をあと%1人")).arg(needed);
    }
    if (question) {
        text += needed > 0 ? QStringLiteral("いませんか？") : QStringLiteral("いますか？");
    } else {
        text += only && !separateEnglishRoles ? QStringLiteral("のみ募集") : QStringLiteral("募集");
        if (koreanAny && !roles.isEmpty()) {
            text += QStringLiteral("、ほかは職不問");
        }
    }
    const auto present = match.capturedView(u"present");
    const auto capacity = match.capturedView(u"capacity");
    const auto repeatPresent = match.capturedView(u"repeatpresent");
    const auto repeatCapacity = match.capturedView(u"repeatcapacity");
    if (lastOne && capacity.toInt() - present.toInt() != 1) {
        return {};
    }
    text = addRecruitmentPartySize(std::move(text), present.isEmpty() ? repeatPresent : present,
                                  present.isEmpty() ? repeatCapacity : capacity, needed + (countsOthers ? 1 : 0));
    if (text.isEmpty()) {
        return {};
    }
    if (separateEnglishRoles) {
        text += QStringLiteral("／英語欄は%1%2").arg(
            englishRoles.join(u'／'), only ? QStringLiteral("のみ募集") : QStringLiteral("募集"));
    } else if (englishAny && !koreanAny && !koreanRoles.isEmpty()) {
        text += QStringLiteral("／英語欄は職不問");
    }
    if (!present.isEmpty() && !repeatPresent.isEmpty() && (present != repeatPresent || capacity != repeatCapacity)) {
        text = addRecruitmentPartySize(text + QStringLiteral("／追記"), repeatPresent, repeatCapacity);
        if (text.isEmpty()) {
            return {};
        }
    }
    const auto contact = match.capturedView(match.capturedStart(u"contact") >= 0 ? u"contact" : u"lateContact");
    if (!contact.isEmpty()) {
        text += recruitmentContactLabel(contact);
    }
    if (match.capturedStart(u"onlyYou") >= 0) {
        text += QStringLiteral("。あなたが頼りです！");
    }
    if (match.capturedStart(u"classCheck") >= 0) {
        text += QStringLiteral("。職の選考あり");
    } else if (match.capturedStart(u"distinctClasses") >= 0) {
        text += QStringLiteral("。職が重ならないように組みます");
    }
    if (match.capturedStart(u"reservation") >= 0) {
        text += QStringLiteral("。予約も受付中");
    }
    return addChatDecoration(std::move(text), match.capturedView(u"decoration"));
}

QString translateKoreanDungeonParty(const QString &message)
{
    static const auto invitation = QStringLiteral(
        R"((?:오세[요여]|오시면\h*좋겠어[요여]|모십니다|구합니다|구해요|모집(?:합니다|해요)?))");
    static const QRegularExpression syntax(QStringLiteral(
        R"(\A(?:\[\h*\+\h*(?<level>[1-9][0-9]{0,2})\h*\]\h*)?(?<dungeon>영던|사던)\h+)"
        R"((?:(?<any>아무나)(?:\h*(?<depart>출발\h*직전(?:입니다|이에요)?))?(?:\h*%2)?)"
        R"(|(?<countedRole>%1)\h*(?<needed>[1-9][0-9]?)\h*분(?:\h*%2)?)"
        R"(|(?<roles>%1(?:(?:\h*[/,·]\h*|\h+)%1){0,3})\h+%2)%3[.!]{0,3}\z)")
        .arg(koreanRecruitmentRolePattern(), invitation, optionalPartySize));
    const auto match = syntax.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    auto text = koreanChatLabel(match.capturedView(u"dungeon")).toString() + u'、';
    if (const auto level = match.capturedView(u"level"); !level.isEmpty()) {
        text += QStringLiteral("Lv%1以上、").arg(level);
    }
    if (!match.capturedView(u"any").isEmpty()) {
        text += QStringLiteral("誰でも参加可");
        if (!match.capturedView(u"depart").isEmpty()) {
            text += QStringLiteral("、まもなく出発");
        }
    } else if (const auto needed = match.capturedView(u"needed"); !needed.isEmpty()) {
        const auto present = match.capturedView(u"present");
        if (!present.isEmpty() && needed.toInt() > match.capturedView(u"capacity").toInt() - present.toInt()) {
            return {};
        }
        text += QStringLiteral("%1%2人募集").arg(recruitmentRoleLabel(match.capturedView(u"countedRole")), needed);
    } else {
        static const QRegularExpression roleToken(koreanRecruitmentRolePattern());
        const auto roles = recruitmentRoles(match.captured(u"roles"), roleToken);
        text += roles.join(u'／') + QStringLiteral("募集");
    }
    return addRecruitmentPartySize(std::move(text), match);
}

QString translateKoreanHardDungeonInvitation(const QString &message, const TermDictionary *dictionary)
{
    static const QRegularExpression syntax(QStringLiteral(
        R"rx(\A(?<first>어[가-힣])(?:\h+(?<second>어[가-힣]))?(?:\h+(?<sessions>[1-9][0-9]?)\h*탐)?)rx"
        R"rx(\h*가실\h*(?:(?:분\h*)?(?<needed>%2)\h*)?분(?:\h*%3)?%1)rx"
        R"rx((?:\h*(?<classes>클래스\h*안\h*겹치게\h*(?:갈게요|갑니다))[.!]?)?)rx"
        R"rx((?:\h*(?<whisper>귓(?:말|속말)?\h*(?:부탁드(?:립니다|려요)|주세요)))?)rx"
        R"rx((?:\h+(?<englishFirst>vm|vg|ic|toh)\h*hard\h+(?<firstLevel>[1-9][0-9]{0,2})\+)rx"
        R"rx((?:\h+(?<englishSecond>vm|vg|ic|toh)\h*hard\h+(?<secondLevel>[1-9][0-9]{0,2})\+)?)?)rx"
        R"rx((?(englishFirst)|(?:\h+(?<minimum>%4))?)(?:\h+(?<run>boss|full)\h+run)?[.!?]?\z)rx")
        .arg(optionalPartySize, KoreanRecruitmentHeadcount, KoreanRecruitmentInvitation, dungeonMinimumLevelPattern()),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = syntax.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    const auto present = match.capturedView(u"present");
    const auto capacity = match.capturedView(u"capacity");
    const int needed = koreanCount(match.capturedView(u"needed")).value_or(0);
    // When present, the English suffix repeats the dungeons and supplies their level limits.
    if (match.capturedStart(u"englishFirst") >= 0 &&
        (match.capturedView(u"second").isEmpty() != match.capturedView(u"englishSecond").isEmpty())) {
        return {};
    }

    QString result;
    for (const auto &[alias, english, level] : {
             std::array{match.capturedView(u"first"), match.capturedView(u"englishFirst"), match.capturedView(u"firstLevel")},
             std::array{match.capturedView(u"second"), match.capturedView(u"englishSecond"), match.capturedView(u"secondLevel")},
         }) {
        if (alias.isEmpty()) {
            continue;
        }
        const auto dungeon = koreanDungeonName(alias);
        if (!dungeon.term || !dungeon.hard ||
            (!english.isEmpty() && english.compare(dungeon.term->abbreviation, Qt::CaseInsensitive) != 0)) {
            return {};
        }
        auto label = dictionary ? dictionary->lookup(alias, TranslationLanguage::Korean, TranslationLanguage::Japanese)
                                : QString{};
        if (label.isEmpty()) {
            label = recruitmentDungeonLabel(dictionary, dungeon);
        }
        if (!result.isEmpty()) {
            result += u'・';
        }
        result += label;
        if (!level.isEmpty()) {
            result += QStringLiteral(" Lv%1以上").arg(level);
        }
    }
    const auto run = match.capturedView(u"run");
    const auto minimum = firstNumber(match.captured(u"minimum"));
    result += recruitmentRunLabel(run);
    if (const auto sessions = match.capturedView(u"sessions"); !sessions.isEmpty()) {
        result += QStringLiteral("、%1回分を一緒に回る方").arg(sessions);
        if (!minimum.isEmpty()) {
            result += QStringLiteral("（Lv%1以上）").arg(minimum);
        }
    } else if (!minimum.isEmpty()) {
        result += QStringLiteral("、Lv%1以上の参加者").arg(minimum);
    } else if (!run.isEmpty()) {
        result += QStringLiteral("、参加者");
    } else {
        result += QStringLiteral("に行く方");
    }
    result += needed == 0 ? QStringLiteral("募集") : QStringLiteral("をあと%1人募集").arg(needed);
    result = addRecruitmentPartySize(std::move(result), present, capacity, needed);
    if (result.isEmpty()) {
        return {};
    }
    if (match.capturedStart(u"classes") >= 0) {
        result += QStringLiteral("。職が重ならないように組みます");
    }
    if (match.capturedStart(u"whisper") >= 0) {
        result += QStringLiteral("。参加希望はささやきで連絡してください");
    }
    return result;
}

QString translateKoreanLevelRecruitment(const QString &message, const TermDictionary *dictionary)
{
    // The two minimum levels follow the named wings in order. The English
    // suffix repeats the same recruitment, including the roster when present.
    static const QRegularExpression wings(QStringLiteral(
        R"(\A수정(?:\h*동굴)?\h+(?<first>[동서])(?:쪽)?\h*[,/·]\h*(?<second>[동서])(?:쪽)?\h+)"
        R"((?:가실|갈)\h+(?<role>%1)%2\h*//\h*(?<firstLevel>%3)\h*&\h*(?<secondLevel>%3))"
        R"(\h+(?<dungeon>cc|crystal\h+cave)\h+(?<repeatRole>%4)%5[.!?~〜]*\z)")
        .arg(koreanRecruitmentRolePattern(), optionalPartySize, dungeonMinimumLevelPattern(),
             englishRecruitmentRolePattern(), optionalPartySizePattern.arg(QStringLiteral("repeat"))),
        QRegularExpression::CaseInsensitiveOption);
    if (const auto notice = wings.match(message); notice.hasMatch()) {
        const auto dungeon = englishDungeonName(notice.capturedView(u"dungeon"));
        const auto role = recruitmentRoleLabel(notice.capturedView(u"role"));
        const auto first = notice.capturedView(u"first");
        const auto second = notice.capturedView(u"second");
        const auto present = notice.capturedView(u"present");
        const auto capacity = notice.capturedView(u"capacity");
        const auto repeat = notice.capturedView(u"repeatpresent");
        if (!dungeon.term || dungeon != englishDungeonName(u"Crystal Cave") || first == second ||
            role != recruitmentRoleLabel(notice.capturedView(u"repeatRole")) || present.isEmpty() ||
            (!repeat.isEmpty() && (repeat != present || notice.capturedView(u"repeatcapacity") != capacity))) {
            return {};
        }
        const auto wing = [](QStringView side) -> QStringView { return side == u"동" ? u"東" : u"西"; };
        const auto text = QStringLiteral("%1、%2（Lv%3以上）・%4（Lv%5以上）、%6募集")
            .arg(recruitmentDungeonLabel(dictionary, dungeon), wing(first), firstNumber(notice.captured(u"firstLevel")),
                 wing(second), firstNumber(notice.captured(u"secondLevel")), role);
        return addRecruitmentPartySize(text, present, capacity);
    }

    static const QRegularExpression hard(QStringLiteral(
        R"(\A어려운\h*던전\h+(?<level>[1-9][0-9]{0,2})\h*\+\h*(?:가실|갈)\h*(?<role>%1)\h*분%2[.!?]?\z)")
        .arg(koreanRecruitmentRolePattern(), optionalPartySize));
    if (const auto match = hard.match(message); match.hasMatch()) {
        return addRecruitmentPartySize(QStringLiteral("ハードダンジョン、Lv%1以上の%2募集")
            .arg(match.capturedView(u"level"), recruitmentRoleLabel(match.capturedView(u"role"))), match);
    }

    static const QRegularExpression route(QStringLiteral(
        R"rx(\A(?<firstLevel>[1-9][0-9]{0,2})\+\h*(?<first>[가-힣]{2,6})\h+그리고\h+)rx"
        R"rx((?<secondLevel>[1-9][0-9]{0,2})\+\h*(?<hard>hard\h+)?(?<second>[가-힣]{2,6})\h+가실\h*분)rx"
        R"rx((?:\h*모십니다)?\h+(?<roles>%1(?:\h+%1){0,3})\h*(?:구해요|구합니다)%2(?(present)\h*\)?)\h*[.!?]?\z)rx")
        .arg(koreanRecruitmentRolePattern(), optionalPartySize), QRegularExpression::CaseInsensitiveOption);
    const auto match = route.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    const auto first = koreanDungeonName(match.capturedView(u"first"));
    const auto second = koreanDungeonName(match.capturedView(u"second"));
    if (!first.term || !second.term) {
        return {};
    }
    static const QRegularExpression roleToken(koreanRecruitmentRolePattern());
    const auto roles = recruitmentRoles(match.captured(u"roles"), roleToken);
    const auto firstLabel = recruitmentDungeonLabel(dictionary,
        first.term->english + (first.hard ? QStringLiteral(" hard") : QString{}));
    const auto secondLabel = recruitmentDungeonLabel(dictionary,
        second.term->english + (second.hard || match.capturedStart(u"hard") >= 0 ? QStringLiteral(" hard") : QString{}));
    return addRecruitmentPartySize(QStringLiteral("%1（Lv%2以上）・%3（Lv%4以上）、%5募集")
        .arg(firstLabel, match.captured(u"firstLevel"), secondLabel, match.captured(u"secondLevel"), roles.join(u'／')), match);
}

QString translateNamedKoreanRecruitment(const QString &message, const TermDictionary *dictionary,
                                        DungeonName headingDungeon = {}, QStringView headingLevel = {})
{
    static const QRegularExpression syntax(QStringLiteral(
        R"rx(\A(?:(?<leadingRoles>%4)\h+)?)rx"
        R"rx((?<bracket>\[\h*(?<nested>\[\h*)?)?(?<first>[가-힣]{2,6})(?:\h+(?<second>어[가-힣]|영던|사던|맹독|배덕|공허))?)rx"
        R"rx((?(bracket)(?:\h+(?<headerLevel>[1-9][0-9]{0,2})\h*dun(?:geon)?s?)?\h*\](?(nested)\h*\])))rx"
        R"rx((?:\h+(?<minLevel>[1-9][0-9]{0,2})\+)?(?(bracket)\h*|\h+)(?:가실\h+)?)rx"
        R"rx((?<roles>%2(?:\h*[,/·]?\h*%2){0,3})(?:\h*님)?)rx"
        R"rx((?:\h*(?<needed>[1-9][0-9]?|한|두|세|네)\h*분)?(?:\h*,?\h*외\h*(?<extra>[1-9][0-9]?)(?:\h*[명분])?)?)rx"
        R"rx(\h*(?:분\h*)?,?\h*%3(?:[.!](?=\h*(?:\(|[0-9])))?%1)rx"
        R"rx((?:\h+(?://\h*)?(?:%8|(?<englishBracket>\[\h*)?(?<englishLevel>[1-9](?:\h*[0-9]){0,2})\h*dun(?:geon)?s?)rx"
        R"rx((?(englishBracket)\h*\])\h+)rx"
        R"rx((?<englishRoles>%4)(?:\h+(?<englishNeeded>[1-9][0-9]?)(?![\p{N}]|\h*/))?)%5)?)rx"
        R"rx((?:\h+(?<openSuffix>아무나\h*오세[요여]))?)rx"
        R"rx((?:\h+(?<classes>%6(?:\h*[,·]\h*%6){0,3}))?(?<decoration>%7)\z)rx")
        .arg(optionalPartySize, koreanRecruitmentRolePattern(), KoreanRecruitmentInvitation, englishRecruitmentRoleListPattern(),
             optionalPartySizePattern.arg(QStringLiteral("en")), koreanRecruitmentClass, PartySizeDecoration,
             partySearchPattern()),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = syntax.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    const auto koreanMinimum = match.capturedView(u"minLevel");
    const auto partyMinimum = firstNumber(match.captured(u"partyMinimum"));
    const auto statedMinimum = koreanMinimum.isEmpty() ? QStringView(partyMinimum) : koreanMinimum;
    const auto minLevel = statedMinimum.isEmpty() ? headingLevel : statedMinimum;
    if (headingDungeon.term && (match.capturedStart(u"second") >= 0 ||
        koreanDungeonName(match.capturedView(u"first")) != headingDungeon ||
        (!headingLevel.isEmpty() && minLevel != headingLevel))) {
        return {};
    }
    const auto headerLevel = match.capturedView(u"headerLevel");
    const auto englishLevel = match.captured(u"englishLevel").simplified().remove(u' ');
    if (!headerLevel.isEmpty() && !englishLevel.isEmpty() && headerLevel != englishLevel) {
        return {};
    }
    const auto dunLevel = headerLevel.isEmpty() ? QStringView(englishLevel) : headerLevel;
    const auto englishNeeded = match.capturedView(u"englishNeeded").toInt();
    const auto needed = koreanCount(match.capturedView(u"needed")).value_or(0);
    const auto extra = match.capturedView(u"extra").toInt();
    QStringList names;
    for (const auto name : {match.capturedView(u"first"), match.capturedView(u"second")}) {
        if (name.isEmpty()) {
            continue;
        }
        const auto dungeon = koreanDungeonName(name);
        if (!dungeon.term || (!dunLevel.isEmpty() && (dungeon.hard || dunLevel.toInt() != dungeon.term->level))) {
            return {};
        }
        names.append(recruitmentDungeonLabel(dictionary,
            dungeon.term->english + (dungeon.hard ? QStringLiteral(" hard") : QString{})));
    }
    if (!dunLevel.isEmpty() && names.size() != 1) {
        return {};
    }
    static const QRegularExpression roleToken(koreanRecruitmentRolePattern());
    static const QRegularExpression englishRoleToken(recruitmentRoleOrAnyPattern(), QRegularExpression::CaseInsensitiveOption);
    const auto roles = recruitmentRoles(match.captured(u"roles"), roleToken);
    if (const auto leading = match.captured(u"leadingRoles"); !leading.isEmpty() &&
        (!headingDungeon.term || !std::ranges::is_permutation(roles, recruitmentRoles(leading, englishRoleToken)))) {
        return {};
    }
    const auto englishRoles = recruitmentRoles(match.captured(u"englishRoles"), englishRoleToken);
    const bool open = match.capturedStart(u"openSuffix") >= 0;
    const bool englishOpen = englishRoles.contains(u"職不問");
    if (englishNeeded > 0 && englishRoles.size() != 1) {
        return {};
    }
    const auto present = match.capturedView(u"present");
    const auto capacity = match.capturedView(u"capacity");
    const auto englishPresent = match.capturedView(u"enpresent");
    const auto englishCapacity = match.capturedView(u"encapacity");
    const bool sizeDiffers = !present.isEmpty() && !englishPresent.isEmpty() &&
        (present != englishPresent || capacity != englishCapacity);
    if (const auto partyDungeon = match.capturedView(u"partyDungeon"); !partyDungeon.isEmpty() &&
        (names.size() != 1 || koreanDungeonName(match.capturedView(u"first")) != englishDungeonName(partyDungeon) ||
         (!koreanMinimum.isEmpty() && !partyMinimum.isEmpty() && koreanMinimum != partyMinimum) || sizeDiffers)) {
        return {};
    }
    // Two versions of the notice can describe different openings or party sizes.
    const bool separate = !englishRoles.isEmpty() &&
        (extra > 0 || (!std::ranges::is_permutation(roles, englishRoles) && !(open && englishOpen && englishRoles.size() == 1)) ||
         (needed > 0 && englishNeeded > 0 && needed != englishNeeded) ||
         sizeDiffers);
    const auto requested = separate ? needed : std::max(needed, englishNeeded);
    auto text = names.join(u'・');
    if (!dunLevel.isEmpty()) {
        text += QStringLiteral("（Lv%1）").arg(dunLevel);
    }
    text += u'、';
    if (!minLevel.isEmpty()) {
        text += QStringLiteral("Lv%1以上の").arg(minLevel);
    }
    text += roles.join(u'／');
    if (requested > 0) {
        text += QStringLiteral("あと%1人").arg(requested);
    }
    text += QStringLiteral("募集");
    if (extra > 0) {
        text += QStringLiteral("、ほかに職不問で%1人").arg(extra);
    }
    if (open) {
        text += QStringLiteral("、他の職も歓迎");
    }
    const bool useEnglishSize = !separate && present.isEmpty();
    text = addRecruitmentPartySize(std::move(text), useEnglishSize ? englishPresent : present,
                                  useEnglishSize ? englishCapacity : capacity, std::max(1, requested) + extra);
    if (text.isEmpty()) {
        return {};
    }
    if (separate) {
        text += QStringLiteral("／英語欄は%1").arg(englishRoles.join(englishOpen ? u'＋' : u'／'));
        if (englishOpen) {
            text += u'で';
        }
        if (englishNeeded > 0) {
            text += QStringLiteral("あと%1人").arg(englishNeeded);
        }
        text = addRecruitmentPartySize(text + QStringLiteral("募集"), englishPresent, englishCapacity, englishNeeded);
        if (text.isEmpty()) {
            return {};
        }
    }
    if (const auto list = match.captured(u"classes"); !list.isEmpty()) {
        text += QStringLiteral("。募集職は%1").arg(recruitmentClassLabels(list).join(u'・'));
    }
    return addChatDecoration(std::move(text), match.capturedView(u"decoration"));
}

QString translateKoreanBossRecruitment(const QString &message, const TermDictionary *dictionary)
{
    static const QRegularExpression syntax(QStringLiteral(
        R"rx(\A(?<dungeon>[가-힣]{2,6})\h*보탐[\h.!?~〜]+(?:(?<excluded>%1)\h*제외\h+)?)rx"
        R"rx((?<role>%2)\h*(?:(?<needed>%6)\h*분|분)?)rx"
        R"rx((?(needed)(?:\h*%3)?|\h*%3)[\h.!?~〜]*%4)rx"
        R"rx((?<permitted>(?:[\h,;.!?~〜]+%1\h*도\h*(?:괜춘|괜찮아요|가능(?:해요)?|환영)){0,4}))rx"
        R"rx((?<decoration>%5)\z)rx")
        .arg(koreanRecruitmentClass, koreanRecruitmentRolePattern(), KoreanRecruitmentInvitation, optionalPartySize,
             PartySizeDecoration, KoreanRecruitmentHeadcount));
    const auto match = syntax.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    const auto dungeon = koreanDungeonName(match.capturedView(u"dungeon"));
    if (!dungeon.term) {
        return {};
    }
    auto title = dungeon.term->english;
    if (dungeon.hard) {
        title += QStringLiteral(" hard");
    }
    auto text = recruitmentDungeonLabel(dictionary, title) + recruitmentRunLabel(u"boss") + u'、';
    if (const auto excluded = match.capturedView(u"excluded"); !excluded.isEmpty()) {
        text += QStringLiteral("%1以外の").arg(recruitmentClassLabel(excluded));
    }
    const int needed = koreanCount(match.capturedView(u"needed")).value_or(0);
    text += recruitmentRoleLabel(match.capturedView(u"role"));
    text += needed == 0 ? QStringLiteral("募集") : QStringLiteral("をあと%1人募集").arg(needed);
    text = addRecruitmentPartySize(std::move(text), match.capturedView(u"present"), match.capturedView(u"capacity"), needed);
    if (text.isEmpty()) {
        return {};
    }
    const auto list = match.captured(u"permitted");
    if (!list.isEmpty()) {
        text += QStringLiteral("。%1も可").arg(recruitmentClassLabels(list).join(u'・'));
    }
    return addChatDecoration(std::move(text), match.capturedView(u"decoration"));
}

QString translateKoreanClassRestrictedRecruitment(const QString &message, const TermDictionary *dictionary)
{
    static const QRegularExpression syntax(QStringLiteral(
        R"rx(\A(?:(?<minimum>%1)\h*)?(?<alias>[가-힣]{2,6})(?:\h*\(\h*(?<englishDungeon>%2)\h*\))?\h+)rx"
        R"rx((?:(?<run>boss|full)\h+run\h+)?(?<role>%3)(?:\h+(?<englishRole>%4))?\h+)rx"
        R"rx((?<excluded>%5)\h*제외%6(?<decoration>%7)\z)rx")
        .arg(dungeonMinimumLevelPattern(), englishDungeonPattern(), koreanRecruitmentRolePattern(), englishRecruitmentRolePattern(),
             koreanRecruitmentClassList, optionalPartySize, PartySizeDecoration),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = syntax.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    const auto dungeon = koreanDungeonName(match.capturedView(u"alias"));
    const auto englishDungeon = match.capturedView(u"englishDungeon");
    const auto role = recruitmentRoleLabel(match.capturedView(u"role"));
    const auto englishRole = match.capturedView(u"englishRole");
    if (!dungeon.term || (!englishDungeon.isEmpty() && englishDungeonName(englishDungeon) != dungeon) ||
        (!englishRole.isEmpty() && recruitmentRoleLabel(englishRole) != role)) {
        return {};
    }
    auto text = recruitmentDungeonLabel(dictionary, dungeon) + recruitmentRunLabel(match.capturedView(u"run")) + u'、';
    if (const auto level = firstNumber(match.captured(u"minimum")); !level.isEmpty()) {
        text += QStringLiteral("Lv%1以上の").arg(level);
    }
    text = addRecruitmentPartySize(text + role + QStringLiteral("募集"), match);
    if (text.isEmpty()) {
        return {};
    }
    const auto excluded = recruitmentClassLabels(match.captured(u"excluded"));
    text += QStringLiteral("。%1は対象外").arg(excluded.join(u'・'));
    return addChatDecoration(std::move(text), match.capturedView(u"decoration"));
}

QString translateKoreanRoleFirstRecruitment(const QString &message, const TermDictionary *dictionary)
{
    static const QRegularExpression syntax(QStringLiteral(
        R"rx(\A(?:(?<greeting>멋진|심심하신)\h+)?(?<roles>%1(?:\h*[,/·]?\h*%1){0,3})\h*(?:님\h*)?)rx"
        R"rx((?:오세[요여]|와\h*주세[요여])(?:[.!?~〜]*\h*(?<wish>오시면\h*좋겠어[요여]))?[.!?~〜]*\h*)rx"
        R"rx((?<dungeon>[가-힣]{2,6})\h*팟%2)rx"
        R"rx((?:[.!?~〜]*\h*(?:(?<again>다시\h*(?:말씀드리지만|말하지만)|누차\h*말하지만)\h*,?\h*)?)rx"
        R"rx((?:(?:쪼[렙랩]|저[렙랩])\h+(?<speaker>%1)(?:은|는)\h+)?(?:다른\h+)?(?<welcome>%1)(?:도)?\h*환영)rx"
        R"rx((?:(?<reported>이(?:랩니다|랍니다|래요))|해요|합니다)?)?)rx"
        R"rx((?:[.!?~〜]*\h*(?<contact>%3))?(?<decoration>%4)\z)rx")
        .arg(koreanRecruitmentRolePattern(), optionalPartySize, RecruitmentContact.toString(), PartySizeDecoration.toString()));
    const auto match = syntax.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    const auto dungeon = koreanDungeonName(match.capturedView(u"dungeon"));
    if (!dungeon.term) {
        return {};
    }

    static const QRegularExpression roleToken(koreanRecruitmentRolePattern());
    const auto roles = recruitmentRoles(match.captured(u"roles"), roleToken);
    auto title = dungeon.term->english;
    if (dungeon.hard) {
        title += QStringLiteral(" hard");
    }
    auto text = recruitmentDungeonLabel(dictionary, title) + QStringLiteral("PT、");
    const auto greeting = match.capturedView(u"greeting");
    if (greeting == u"멋진") {
        text += QStringLiteral("頼もしい");
    } else if (greeting == u"심심하신") {
        text += QStringLiteral("手が空いている");
    }
    text = addRecruitmentPartySize(text + roles.join(u'／') + QStringLiteral("募集"), match);
    if (text.isEmpty()) {
        return {};
    }
    if (match.capturedStart(u"wish") >= 0) {
        text += QStringLiteral("。来てくれると嬉しいです");
    }
    if (const auto welcome = match.capturedView(u"welcome"); !welcome.isEmpty()) {
        text += u'。';
        const auto again = match.capturedView(u"again");
        if (!again.isEmpty()) {
            text += again.startsWith(u"누차") ? QStringLiteral("繰り返しになりますが、") : QStringLiteral("改めて、");
        }
        if (const auto speaker = match.capturedView(u"speaker"); !speaker.isEmpty()) {
            text += QStringLiteral("低レベルの%1さんいわく、").arg(recruitmentRoleLabel(speaker));
        }
        text += recruitmentRoleLabel(welcome);
        text += match.capturedStart(u"reported") >= 0 ? QStringLiteral("の追加も歓迎だそうです")
                                                       : QStringLiteral("も歓迎です");
    }
    if (const auto contact = match.capturedView(u"contact"); !contact.isEmpty()) {
        text += recruitmentContactLabel(contact);
    }
    return addChatDecoration(std::move(text), match.capturedView(u"decoration"));
}

QString translateKoreanRecruitmentWithoutRole(const QString &message, const TermDictionary *dictionary)
{
    static const QRegularExpression syntax(QStringLiteral(
        R"rx(\A(?<dungeon>[가-힣]{2,6})\h+(?<absent>%1)\h*없이\h*(?:가실|갈)\h*(?:분\h*)?)rx"
        R"rx((?<needed>%2)\h*[분명](?:\h+%3\h+(?<alternative>%1)(?:\h+님)?)?)rx"
        R"rx((?:\h*%4)?%5[.!?]?\z)rx")
        .arg(koreanRecruitmentRolePattern(), KoreanRecruitmentHeadcount, KoreanRecruitmentAlternative,
             KoreanRecruitmentInvitation, optionalPartySize));
    const auto match = syntax.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    const auto dungeon = koreanDungeonName(match.capturedView(u"dungeon"));
    const auto needed = koreanCount(match.capturedView(u"needed"));
    if (!dungeon.term || !needed) {
        return {};
    }
    auto text = QStringLiteral("%1、%2なしで行ける方をあと%3人")
        .arg(recruitmentDungeonLabel(dictionary, dungeon), recruitmentRoleLabel(match.capturedView(u"absent")))
        .arg(*needed);
    if (const auto alternative = match.capturedView(u"alternative"); !alternative.isEmpty()) {
        text += QStringLiteral("、または%1").arg(recruitmentRoleLabel(alternative));
    }
    return addRecruitmentPartySize(text + QStringLiteral("募集"), match.capturedView(u"present"),
                                   match.capturedView(u"capacity"), *needed);
}

QString translateKoreanDungeonRuns(const QString &message, const TermDictionary *dictionary)
{
    // The purpose can precede or follow the dungeon. 판 counts runs, not party members.
    static const QRegularExpression syntax(QStringLiteral(
        R"(\A(?<before>%1)?(?<normal>일반\h*)?(?<dungeon>[가-힣]{2,8}?)\h*(?<after>%1)?)"
        R"((?<quick>후딱|후닥)?\h*(?:(?<runs>[1-9][0-9]?)\h*판\h*)?)"
        R"((?:(?:가실|갈)\h*분|돌\h*[분뿐])[.!?~〜]*%2[\h.!?~〜]*\z)")
        .arg(QStringLiteral(R"(넷피\h*벌[러로]\h*)"), optionalPartySize));
    const auto match = syntax.match(message);
    if (!match.hasMatch() || (match.hasCaptured(u"before") && match.hasCaptured(u"after"))) {
        return {};
    }
    const auto dungeon = koreanDungeonName(match.capturedView(u"dungeon"));
    if (!dungeon.term || (match.hasCaptured(u"normal") && dungeon.hard)) {
        return {};
    }
    QString text;
    if (match.hasCaptured(u"before") || match.hasCaptured(u"after")) {
        const auto currency = koreanChatLabel(u"넷피");
        if (currency.isEmpty()) {
            return {};
        }
        text = QStringLiteral("%1稼ぎに").arg(currency);
    }
    text += recruitmentDungeonLabel(dictionary, dungeon);
    if (match.hasCaptured(u"normal")) {
        text += QStringLiteral("ノーマル");
    }
    if (const auto runs = match.capturedView(u"runs"); !runs.isEmpty()) {
        text += QStringLiteral("%1周").arg(runs);
    }
    text += match.hasCaptured(u"quick") ? QStringLiteral("、サクッと行く人いる？") : QStringLiteral("、行く人いる？");
    return addRecruitmentPartySize(std::move(text), match);
}

QString translateKoreanRecruitment(const QString &message, const TermDictionary *dictionary,
                                  DungeonAliasObservation *observation)
{
    static const QRegularExpression mentor(QStringLiteral(
        R"(\A스승(?:님)?(?:을)?\h*(?:구합니다|구해요|구함|모집합니다|모십니다)[.!]?\z)"));
    if (mentor.match(message).hasMatch()) {
        return QStringLiteral("師匠募集");
    }
    if (auto field = translateKoreanFieldRecruitment(message); !field.isEmpty()) {
        return field;
    }
    if (auto runs = translateKoreanDungeonRuns(message, dictionary); !runs.isEmpty()) {
        return runs;
    }
    if (auto invitation = translateKoreanHardDungeonInvitation(message, dictionary); !invitation.isEmpty()) {
        return invitation;
    }
    if (auto withoutRole = translateKoreanRecruitmentWithoutRole(message, dictionary); !withoutRole.isEmpty()) {
        return withoutRole;
    }
    if (auto tour = translateKoreanDungeonTour(message, dictionary); !tour.isEmpty()) {
        return tour;
    }
    if (auto leveled = translateKoreanLevelRecruitment(message, dictionary); !leveled.isEmpty()) {
        return leveled;
    }
    if (auto invited = translateKoreanRoleFirstRecruitment(message, dictionary); !invited.isEmpty()) {
        return invited;
    }
    if (auto boss = translateKoreanBossRecruitment(message, dictionary); !boss.isEmpty()) {
        return boss;
    }
    if (auto restricted = translateKoreanClassRestrictedRecruitment(message, dictionary); !restricted.isEmpty()) {
        return restricted;
    }
    if (auto counted = translateShortKoreanRecruitment(message, dictionary); !counted.isEmpty()) {
        return counted;
    }
    if (auto open = translateOpenRecruitment(message, dictionary, observation); !open.isEmpty()) {
        return open;
    }
    static const QRegularExpression firstCome(QStringLiteral(
        R"(\A영던\h+탱(?:커)?\h*외\h+아무나\h+선착순\h*(?<count>[1-9][0-9]?)\h*명[.!]?\z)"));
    const auto firstComeMatch = firstCome.match(message);
    if (firstComeMatch.hasMatch()) {
        return recruitmentDungeonLabel(dictionary, u"TOH") +
            QStringLiteral("、タンク以外なら誰でも先着%1人").arg(firstComeMatch.captured(u"count"));
    }

    static const QRegularExpression eitherRole(QStringLiteral(
        R"rx(\A(?:\[\h*\+\h*(?<level>[1-9][0-9]{0,2})\h*\]\h*)?영던\h+탱(?:커)?\h*/\h*딜(?:러)?\h+모십니다)rx"
        R"rx((?:\h+toh\h+tank\h*/\h*dps)?\h*\(\h*(?<present>0|[1-9][0-9]?)\h*/\h*(?<capacity>[1-9][0-9]?)\h*\)[.!]?\z)rx"),
        QRegularExpression::CaseInsensitiveOption);
    const auto eitherRoleMatch = eitherRole.match(message);
    if (eitherRoleMatch.hasMatch()) {
        auto result = recruitmentDungeonLabel(dictionary, u"TOH") + u'、';
        const auto level = eitherRoleMatch.capturedView(u"level");
        if (!level.isEmpty()) {
            result += QStringLiteral("Lv%1以上、").arg(level);
        }
        return result + QStringLiteral("タンク／火力役募集（%1/%2人）")
            .arg(eitherRoleMatch.captured(u"present")).arg(eitherRoleMatch.captured(u"capacity"));
    }

    static const QRegularExpression countedRoles(QStringLiteral(
        R"rx(\A영던(?:\h*가실)?\h+탱(?:커)?\h*(?<tank>[1-9][0-9]?)\h+딜(?:러)?\h*(?<dps>[1-9][0-9]?)\h+모십니다)rx"
        R"rx(\h*\(\h*(?<present>0|[1-9][0-9]?)\h*/\h*(?<capacity>[1-9][0-9]?)\h*\))rx"
        R"rx((?:\h*//\h*toh\h+(?<level>[1-9][0-9]{0,2})\+\h+tank\h*(?<enTank>[1-9][0-9]?)\h*,\h*dps\h*(?<enDps>[1-9][0-9]?))?[.!]?\z)rx"),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = countedRoles.match(message);
    if (!match.hasMatch()) {
        if (auto party = translateKoreanDungeonParty(message); !party.isEmpty()) {
            return party;
        }
        return translateNamedKoreanRecruitment(message, dictionary);
    }
    const auto tank = match.capturedView(u"tank");
    const auto dps = match.capturedView(u"dps");
    const auto enTank = match.capturedView(u"enTank");
    const auto enDps = match.capturedView(u"enDps");
    const auto level = match.capturedView(u"level");
    const bool hasEnglish = !level.isEmpty();
    const bool differentCounts = hasEnglish && (tank != enTank || dps != enDps);
    auto result = recruitmentDungeonLabel(dictionary, u"TOH") + u'、';
    if (hasEnglish && !differentCounts) {
        result += QStringLiteral("Lv%1以上、").arg(level);
    }
    result += QStringLiteral("タンク%1人・火力役%2人募集（%3/%4人）")
        .arg(tank).arg(dps).arg(match.captured(u"present")).arg(match.captured(u"capacity"));
    if (differentCounts) {
        result += QStringLiteral("／英語欄はLv%1以上、タンク%2人・火力役%3人募集")
            .arg(level).arg(enTank).arg(enDps);
    }
    return result;
}

QString translateEnglishPartyNotice(const QString &message, const TermDictionary *dictionary)
{
    static const QRegularExpression headerSyntax(QStringLiteral(
        R"rx(\A(?:(?<koreanPrefix>[가-힣]{2,6})\h+)?)rx"
        R"rx((?:(?<leadingLevel>%2)\h+(?<leadingDungeon>%1)(?=\z|[\h,(])|(?<dungeon>%1)(?:\h*(?<level>%2)|(?=\z|[\h,(])))rx"
        R"rx(|(?<numbered>%3)|(?<unnamedLevel>%2)\h*(?<activity>hard(?:\h+dun(?:geon)?s?)?|dun(?:geon)?s?)(?=\z|[\h,(])))rx"
        R"rx((?:(?:\h+(?<repeatedDungeon>%1)\h*(?<repeatedLevel>%2))?(?:\h*dun(?:geon)?s?)?)rx"
        R"rx((?=(?:\h+%4)?\h+[가-힣]))?)rx"
        R"rx((?<body>.*)\z)rx")
        .arg(englishDungeonPattern(), dungeonMinimumLevelPattern(), BracketedDungeonLevels, englishRecruitmentRoleListPattern()),
        QRegularExpression::CaseInsensitiveOption);
    const auto header = headerSyntax.match(message);
    if (!header.hasMatch()) {
        return {};
    }
    const bool levelFirst = header.capturedStart(u"leadingLevel") >= 0;
    const auto dungeon = englishDungeonName(header.capturedView(levelFirst ? u"leadingDungeon" : u"dungeon"));
    const auto numbered = header.captured(u"numbered");
    const auto activity = header.capturedView(u"activity");
    const auto koreanPrefix = header.capturedView(u"koreanPrefix");
    if ((!dungeon.term && numbered.isEmpty() && activity.isEmpty()) ||
        (!koreanPrefix.isEmpty() && (!dungeon.term || koreanDungeonName(koreanPrefix) != dungeon))) {
        return {};
    }
    const auto levelGroup = levelFirst ? u"leadingLevel" : (activity.isEmpty() ? u"level" : u"unnamedLevel");
    auto level = firstNumber(header.captured(levelGroup));
    const auto repeatedDungeon = header.capturedView(u"repeatedDungeon");
    if (!repeatedDungeon.isEmpty() &&
        (!dungeon.term || englishDungeonName(repeatedDungeon) != dungeon ||
         level != firstNumber(header.captured(u"repeatedLevel")))) {
        return {};
    }
    const auto body = header.captured(u"body").trimmed();
    if (dungeon.term && !body.isEmpty()) {
        auto korean = body.front().script() == QChar::Script_Hangul
            ? translateKoreanDungeonTour(body, dictionary, dungeon, level) : QString{};
        if (korean.isEmpty()) {
            korean = translateNamedKoreanRecruitment(body, dictionary, dungeon, level);
        }
        if (!korean.isEmpty()) {
            return korean;
        }
    }

    const auto unnamedDungeon = activity.startsWith(u"hard", Qt::CaseInsensitive)
        ? QStringLiteral("ハードダンジョン") : QStringLiteral("ダンジョン");
    if (!activity.isEmpty() && body.isEmpty()) {
        return QStringLiteral("Lv%1以上の%2").arg(level, unnamedDungeon);
    }

    static const auto anyRole = QStringLiteral(R"((?:any(?:one|\h+class)?|anny))");
    static const auto countSyntax = QStringLiteral(R"((?:[1-9][0-9]?|one))");
    static const auto roleName = QStringLiteral(R"((?:%1|%2))")
        .arg(englishRecruitmentRolePattern(), koreanRecruitmentRolePattern());
    static const auto role = QStringLiteral(R"((?:%1(?:\h*(?:only\h+)?%2)?|%3))")
        .arg(roleName, countSyntax, anyRole);
    static const auto runSyntax = QStringLiteral(R"((?:full(?:\h+run)?|boss\h+(?:run|only)))");
    static const auto openingSyntax = QStringLiteral(R"((?:last\h+(?:slot|spot)|last\h+[1-9][0-9]?\h+(?:slots?|spots?)))");
    static const QRegularExpression syntax(QStringLiteral(
        R"rx(\A,?\h*(?:(?<koreanRepeat>[가-힣]{2,6})\h*(?:가실|갈)\h*분(?:\h*있나[요여])?[.!?~〜]*\h*)?)rx"
        R"rx((?:(?<possible>possible)\h+)?)rx"
        R"rx((?:(?<leadingRun>%5)(?:\h*//)?\h*,?\h*)?(?<runLevel>%6)?\h*(?:req\h+(?=\(?\h*[0-9]+\h*/))?%3\h*,?\h*)rx"
        R"rx((?:(?<leadingRequest>%4|req(?:uired)?)\h*)?(?<requestLevel>%6)?\h*(?<earlyOpenings>%7)?\h*)rx"
        R"rx((?:(?<only>only)\h+)?(?:(?<lastRole>last)\h+)?)rx"
        R"rx((?<roles>%1(?:(?:\h*[-,.;/+]\h*|\h+)(?:(?:and|or)\h+)?%1){0,4})?(?:\h*(?<request>req(?:uired)?|needed|save))?)rx"
        R"rx((?:\h+(?:pls|plz|please|pelase))?(?:\h*(?<lateOpenings>%7))?)rx"
        R"rx((?:\h*(?<trailingRun>%5)(?:\h*//)?)?[\h!?]*,?%2)rx"
        R"rx((?(present)(?:\h*(?<partyPlus>\+)(?![0-9]))?(?(open)|\h*\)?))(?:\h+(?<lastLevel>%6))?)rx"
        R"rx((?:\h+(?<departure>없으면\h*(?:그냥\h*)?가[요여영]))?[.!?]?\z)rx")
        .arg(role, optionalPartySize, optionalPartySizePattern.arg(QStringLiteral("early")), EnglishRecruitmentRequest,
             runSyntax, dungeonMinimumLevelPattern(), openingSyntax),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = syntax.match(body);
    if (!match.hasMatch()) {
        return {};
    }
    const bool sizeBeforeRoles = match.capturedStart(u"earlypresent") >= 0;
    const bool sizeAfterRoles = match.capturedStart(u"present") >= 0;
    const auto leadingRequest = match.capturedView(u"leadingRequest");
    const bool only = match.capturedStart(u"only") >= 0;
    const auto request = match.capturedView(u"request");
    const auto roleText = match.captured(u"roles");
    const auto firstRun = recruitmentRunLabel(match.capturedView(u"leadingRun"));
    const auto lastRun = recruitmentRunLabel(match.capturedView(u"trailingRun"));
    const auto run = firstRun.isEmpty() ? lastRun : firstRun;
    const bool lastRole = match.capturedStart(u"lastRole") >= 0;
    const auto earlyOpenings = match.captured(u"earlyOpenings");
    const auto lateOpenings = match.captured(u"lateOpenings");
    const auto openingsText = earlyOpenings.isEmpty() ? lateOpenings : earlyOpenings;
    const bool hasOpenings = lastRole || !openingsText.isEmpty();
    const bool hasRecruitment = sizeBeforeRoles || sizeAfterRoles || hasOpenings ||
        !leadingRequest.isEmpty() || !request.isEmpty() || (!run.isEmpty() && !roleText.isEmpty());
    if ((sizeBeforeRoles && sizeAfterRoles) || (!earlyOpenings.isEmpty() && !lateOpenings.isEmpty()) ||
        (lastRole && !openingsText.isEmpty()) || !hasRecruitment ||
        ((only || lastRole || (!leadingRequest.isEmpty() && !leadingRequest.startsWith(u"req", Qt::CaseInsensitive))) &&
         roleText.isEmpty()) ||
        (!firstRun.isEmpty() && !lastRun.isEmpty() && firstRun != lastRun)) {
        return {};
    }
    for (const auto group : {u"runLevel", u"requestLevel", u"lastLevel"}) {
        if (auto otherLevel = firstNumber(match.captured(group)); !otherLevel.isEmpty()) {
            if (!level.isEmpty() && level != otherLevel) {
                return {};
            }
            level = std::move(otherLevel);
        }
    }
    const auto koreanRepeat = match.capturedView(u"koreanRepeat");
    if (!koreanRepeat.isEmpty() && (!dungeon.term || koreanDungeonName(koreanRepeat) != dungeon)) {
        return {};
    }
    static const QRegularExpression roleToken(QStringLiteral(
        R"((?:(?<role>%1)(?:\h*(?:only\h+)?(?<count>%2))?|(?<any>%3)))")
        .arg(roleName, countSyntax, anyRole), QRegularExpression::CaseInsensitiveOption);
    QStringList labels;
    QHash<QString, QChar::Script> uncountedRoles;
    int needed = 0;
    bool any = false;
    for (const auto &token : roleToken.globalMatch(roleText)) {
        if (token.capturedStart(u"any") >= 0) {
            any = true;
            continue;
        }
        const auto alias = token.capturedView(u"role");
        auto label = recruitmentRoleLabel(alias).toString();
        if (const auto count = token.capturedView(u"count"); !count.isEmpty()) {
            const int number = count.compare(u"one", Qt::CaseInsensitive) == 0 ? 1 : count.toInt();
            needed += number;
            label += QStringLiteral("%1人").arg(number);
        } else {
            const auto script = alias.front().script();
            if (const auto prior = uncountedRoles.constFind(label); prior != uncountedRoles.cend() && *prior != script) {
                continue;
            }
            uncountedRoles.insert(label, script);
        }
        labels.append(std::move(label));
    }
    const auto present = match.capturedView(sizeBeforeRoles ? u"earlypresent" : u"present");
    const auto capacity = match.capturedView(sizeBeforeRoles ? u"earlycapacity" : u"capacity");
    const int openings = hasOpenings ? std::max(1, firstNumber(openingsText).toInt()) : 0;
    if ((only && any) || (lastRole && (labels.size() != 1 || any)) || (hasOpenings && needed > openings) ||
        (request.compare(u"save", Qt::CaseInsensitive) == 0 && activity.isEmpty() &&
         match.capturedStart(u"possible") < 0 && labels.size() < 2 && run.isEmpty())) {
        return {};
    }
    auto result = dungeon.term ? recruitmentDungeonLabel(dictionary, dungeon) : recruitmentDungeonList(dictionary, numbered);
    if (!activity.isEmpty()) {
        result = unnamedDungeon;
    }
    result += run;
    result += u'、';
    if (!level.isEmpty()) {
        result += QStringLiteral("Lv%1以上%2").arg(level, any && hasOpenings && labels.isEmpty() ? u"、" : u"の");
    }
    if (labels.isEmpty()) {
        if (hasOpenings) {
            result += (any ? QStringLiteral("職不問であと%1人募集") : QStringLiteral("参加者をあと%1人募集")).arg(openings);
        } else {
            result += any ? QStringLiteral("参加者募集、職不問") : QStringLiteral("参加者募集");
        }
    } else if (hasOpenings && needed == 0 && labels.size() == 1 && !any) {
        result += labels.first();
        result += (only ? QStringLiteral("のみ、あと%1人募集") : QStringLiteral("をあと%1人募集")).arg(openings);
    } else {
        result += labels.join(u'／') + (only ? QStringLiteral("のみ募集") : QStringLiteral("募集"));
        if (any) {
            result += QStringLiteral("、他の職も可");
        }
        if (hasOpenings && needed != openings) {
            result += QStringLiteral("、空き%1枠").arg(openings);
        }
    }
    const auto sizeSuffix = match.capturedStart(u"partyPlus") >= 0 ? QStringView(u"人＋") : QStringView(u"人");
    result = addRecruitmentPartySize(std::move(result), present, capacity, std::max(needed, openings), sizeSuffix);
    if (!result.isEmpty() && match.capturedStart(u"departure") >= 0) {
        result += QStringLiteral("。ほかに参加希望がなければ出発します");
    }
    return result;
}

QString translateEnglishDungeonInvitation(const QString &message, const TermDictionary *dictionary)
{
    static const QRegularExpression countedRuns(QStringLiteral(
        R"(\Aany(?:one|body)\h+(?:up\h+)?for\h+(?<runs>[1-9][0-9]?)\h+(?<dungeon>%1))"
        R"(\h+(?:(?<type>boss|full)\h+)?runs?(?<neffy>\h+to\h+farm\h+neffy)?[?!~.]*%2[\h?!~.]*\z)")
        .arg(englishDungeonPattern(), optionalPartySize), QRegularExpression::CaseInsensitiveOption);
    if (const auto match = countedRuns.match(message); match.hasMatch()) {
        const auto label = recruitmentDungeonLabel(dictionary, match.capturedView(u"dungeon"));
        if (label.isEmpty()) {
            return {};
        }
        auto text = match.hasCaptured(u"neffy") ? QStringLiteral("Neffy稼ぎに") : QString{};
        const auto run = match.capturedView(u"type");
        text += label;
        if (run.compare(u"boss", Qt::CaseInsensitive) == 0) {
            text += QStringLiteral("のボスを");
        } else {
            text += run.isEmpty() ? QStringLiteral("を") : QStringLiteral("を通しで");
        }
        text += QStringLiteral("%1周、行く人いる？").arg(match.capturedView(u"runs"));
        return addRecruitmentPartySize(std::move(text), match);
    }
    static const QRegularExpression invitation(QStringLiteral(
        R"(\A(?<dungeon>%1)(?:\h+[-–]\h+(?<next>%1))?\h+(?:any|anyone|(?-i:anny))\h*\?\z)").arg(englishDungeonPattern()),
        QRegularExpression::CaseInsensitiveOption);
    if (const auto match = invitation.match(message); match.hasMatch()) {
        auto text = recruitmentDungeonLabel(dictionary, match.capturedView(u"dungeon"));
        if (const auto next = match.capturedView(u"next"); !next.isEmpty()) {
            text += u'・' + recruitmentDungeonLabel(dictionary, next);
        }
        return text + QStringLiteral("に行く方いますか？");
    }
    static const QRegularExpression minimumInvitation(QStringLiteral(
        R"(\Aany(?:one)?\h+(?<level>%2)\h+for\h+(?<dungeon>%1)\h+(?<run>full|boss)\h+run[.!?]?\z)")
        .arg(englishDungeonPattern(), dungeonMinimumLevelPattern()), QRegularExpression::CaseInsensitiveOption);
    if (const auto match = minimumInvitation.match(message); match.hasMatch()) {
        return QStringLiteral("Lv%1以上で%2%3に行く方いますか？")
            .arg(firstNumber(match.captured(u"level")),
                 recruitmentDungeonLabel(dictionary, match.capturedView(u"dungeon")),
                 recruitmentRunLabel(match.capturedView(u"run")));
    }
    static const auto listing = QStringLiteral(R"((?:[1-9][0-9]{0,2}|%1)(?:\h*,\h*\.?\h*(?:[1-9][0-9]{0,2}|%1)){0,9})")
        .arg(englishDungeonPattern());
    static const QRegularExpression syntax(QStringLiteral(
        R"(\A(?:any\h+dungeon\h+goers?|anyone\h+(?:up\h+)?for\h+dungeons?))"
        R"((?:(?:\h*\?\h*|\h+)(?<choices>%1))?\h*[.!?]?\z)").arg(listing),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression seekingParty(QStringLiteral(
        R"(\Aany\h+(?<choices>%1)\h+runs?\h*[.!?]?\z)").arg(listing), QRegularExpression::CaseInsensitiveOption);
    const auto runs = seekingParty.match(message);
    const auto match = runs.hasMatch() ? runs : syntax.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    static const QRegularExpression separator(QStringLiteral(R"(\h*,\h*\.?\h*)"));
    QStringList labels;
    for (const auto &choice : match.captured(u"choices").split(separator, Qt::SkipEmptyParts)) {
        labels.append(choice.front().isDigit() ? QStringLiteral("Lv%1").arg(choice)
                                               : recruitmentDungeonLabel(dictionary, choice));
    }
    const auto choices = labels.join(u'・');
    if (runs.hasMatch()) {
        return choices + (labels.size() > 1 ? QStringLiteral("のどれかに行くPTありますか？")
                                           : QStringLiteral("の攻略に行くPTありますか？"));
    }
    return (choices.isEmpty() ? QString{} : choices + u'の') + QStringLiteral("ダンジョンに行く方いますか？");
}

QString translateQuestRecruitment(const QString &message)
{
    static const auto levelRange = QStringLiteral(
        R"((?:lv\.?\h*)?(?<first>[1-9][0-9]{0,2})\h*[~〜–-]\h*(?<last>[1-9][0-9]{0,2}))");
    static const QRegularExpression dailyFieldMission(QStringLiteral(
        R"(\A%1\h+(?:daily|dayliy|daliy)\h+field\h+missions?\h+any(?:one)?[.!?]?\z)").arg(levelRange),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression fieldMission(QStringLiteral(
        R"(\Afield\h+missi?ons?\h+at\h+%1[,.!?]?\z)").arg(levelRange),
        QRegularExpression::CaseInsensitiveOption);
    const auto dailyField = dailyFieldMission.match(message);
    const auto field = dailyField.hasMatch() ? dailyField : fieldMission.match(message);
    if (field.hasMatch()) {
        const auto first = field.capturedView(u"first");
        const auto last = field.capturedView(u"last");
        if (first.toInt() <= last.toInt()) {
            return (dailyField.hasMatch() ? QStringLiteral("Lv%1〜%2のデイリーフィールドミッションに行く方いますか？")
                                          : QStringLiteral("Lv%1〜%2のフィールドミッション")).arg(first, last);
        }
        return {};
    }
    static const QRegularExpression syntax(QStringLiteral(
        R"rx(\A(?:(?:(?<star>star)\h+)?(?<traveler>travell?er)(?:['’]s)?\h+)?)rx"
        R"rx(daily(?:\h+quest)?\h+(?:need|looking\h+for)\h+(?:(?<needed>[1-9][0-9]?)\h+)?(?<role>%1)%2)rx"
        R"rx((?:\h*[,.;]?\h+%3(?<ownRole>%1))?[.!?]?\z)rx")
        .arg(englishRecruitmentRolePattern(), optionalPartySize, EnglishOwnRole), QRegularExpression::CaseInsensitiveOption);
    const auto match = syntax.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    QString text;
    if (match.capturedStart(u"star") >= 0) {
        text += QStringLiteral("星の旅人の");
    } else if (match.capturedStart(u"traveler") >= 0) {
        text += QStringLiteral("旅人の");
    }
    text += QStringLiteral("デイリークエスト、") + recruitmentRoleLabel(match.capturedView(u"role"));
    const auto needed = match.capturedView(u"needed");
    if (!needed.isEmpty()) {
        text += QStringLiteral("をあと%1人").arg(needed);
    }
    text = addRecruitmentPartySize(text + QStringLiteral("募集"), match.capturedView(u"present"),
                                  match.capturedView(u"capacity"), needed.toInt());
    if (const auto ownRole = match.capturedView(u"ownRole"); !text.isEmpty() && !ownRole.isEmpty()) {
        text += QStringLiteral("。自分は%1です").arg(recruitmentRoleLabel(ownRole));
    }
    return text;
}

QString translateChineseGuildRecruitment(const QString &message)
{
    static const QRegularExpression syntax(QStringLiteral(
        R"(\A(?:想|要)加入\h*(?<taiwan>台灣|臺灣|台湾)?\h*(?:公[會会]|工[會会])\h*的(?:玩家|朋友)?[\h,，]*)"
        R"([請请]\h*加\h*好友\h*(?<contact>[\p{L}\p{M}\p{N}_-]{1,32})[.!。！]?\z)"));
    const auto match = syntax.match(message);
    if (!match.hasMatch()) {
        return {};
    }
    auto text = match.capturedStart(u"taiwan") >= 0 ? QStringLiteral("台湾") : QString{};
    return text + QStringLiteral("ギルドに入りたい方は、%1にフレンド申請してください")
                      .arg(match.capturedView(u"contact"));
}

QString translateGameRecruitment(QStringView text, const TermDictionary *dictionary, DungeonAliasObservation *observation)
{
    const auto message = text.trimmed().toString().normalized(QString::NormalizationForm_KC);
    if (auto korean = translateKoreanRecruitment(message, dictionary, observation); !korean.isEmpty()) {
        return korean;
    }
    if (auto guild = translateChineseGuildRecruitment(message); !guild.isEmpty()) {
        return guild;
    }
    if (auto invitation = translateEnglishDungeonInvitation(message, dictionary); !invitation.isEmpty()) {
        return invitation;
    }
    if (auto quest = translateQuestRecruitment(message); !quest.isEmpty()) {
        return quest;
    }
    static const QRegularExpression joinDungeon(QStringLiteral(
        R"(\A(?:(?<dungeon>%1)\h+%2|%2\h+(?<after>%1))(?:\h+(?:pls|plz|please))?[.!?]?\z)")
        .arg(englishDungeonPattern(), QStringLiteral(R"((?:inv|invite)\h+me)")), QRegularExpression::CaseInsensitiveOption);
    if (const auto match = joinDungeon.match(message); match.hasMatch()) {
        return recruitmentDungeonLabel(dictionary, match.capturedView(match.capturedStart(u"dungeon") >= 0 ? u"dungeon" : u"after"))
            + QStringLiteral("のPTに入れて");
    }
    static const QRegularExpression lookingForParty(QStringLiteral(
        R"(\A%1%2[.!?]?\z)").arg(partySearchPattern(), optionalPartySize), QRegularExpression::CaseInsensitiveOption);
    if (const auto match = lookingForParty.match(message); match.hasMatch()) {
        auto text = recruitmentDungeonLabel(dictionary, match.capturedView(u"partyDungeon"));
        const auto level = firstNumber(match.captured(u"partyMinimum"));
        text += level.isEmpty() ? QStringLiteral("に行くPTを探しています")
                                : QStringLiteral("のLv%1以上のPTを探しています").arg(level);
        return addRecruitmentPartySize(std::move(text), match);
    }
    if (auto levelPrefixed = translateLevelPrefixedRecruitment(message, dictionary); !levelPrefixed.isEmpty()) {
        return levelPrefixed;
    }
    static const QRegularExpression runOnly(QStringLiteral(
        R"(\A(?<dungeon>%1)\h+(?<run>full|boss)\h+run[.!]?\z)")
        .arg(englishDungeonPattern()), QRegularExpression::CaseInsensitiveOption);
    if (const auto match = runOnly.match(message); match.hasMatch()) {
        return recruitmentDungeonLabel(dictionary, match.capturedView(u"dungeon")) +
            recruitmentRunLabel(match.capturedView(u"run"));
    }
    static const QRegularExpression request(QStringLiteral(
        R"(\A(?<dungeon>%1)\h+(?:(?<level>[1-9][0-9]{0,2})\+\h+)?req\h+)"
        R"((?<present>0|[1-9][0-9]?)\h*/\h*(?<capacity>[1-9][0-9]?)[.!]?\z)")
        .arg(englishDungeonPattern()), QRegularExpression::CaseInsensitiveOption);
    const auto requestMatch = request.match(message);
    if (requestMatch.hasMatch() &&
        requestMatch.capturedView(u"present").toInt() < requestMatch.capturedView(u"capacity").toInt()) {
        auto result = recruitmentDungeonLabel(dictionary, requestMatch.capturedView(u"dungeon"));
        result += u'、';
        if (const auto level = requestMatch.capturedView(u"level"); !level.isEmpty()) {
            result += QStringLiteral("Lv%1以上の").arg(level);
        }
        return result + QStringLiteral("参加者募集（%1/%2人）")
            .arg(requestMatch.capturedView(u"present"), requestMatch.capturedView(u"capacity"));
    }
    static const QRegularExpression syntax(QStringLiteral(
        R"rx(\A(?<dungeon>%1)(?:\h*[-–—&]\h*(?<nextDungeon>%1))?(?:\h+(?<run>full|boss)\h+run)?)rx"
        R"rx((?:\h+(?<bracket>\[\h*)?(?:lv\.?\h*)?(?<level>[1-9][0-9]{0,2}))rx"
        R"rx((?:\h*\+|\h*[-–—~〜]\h*(?<maxLevel>[1-9][0-9]{0,2}))?(?(bracket)\h*\]))?)rx"
        R"rx((?:\h+(?:(?<need>need)\h+(?:(?<needed>[1-9][0-9]?)\h*)?)?(?<role>%2))?)rx"
        R"rx((?:(?:(?<parenthesized>\h*\()|\h+)\h*(?<present>0|[1-9][0-9]?)\h*/\h*(?<capacity>[1-9][0-9]?))rx"
        R"rx((?(parenthesized)\h*\)))rx"
        R"rx((?:(?:(?<note>\h*\()|\h*[,;])\h*(?<reserved>[1-9][0-9]?)\h+%3)rx"
        R"rx((?:\h*,?\h+so\h+(?<total>[1-9][0-9]?)\h*/\h*(?<totalCapacity>[1-9][0-9]?))?)rx"
        R"rx((?(role)|(?:\h*[,;]?\h+need\h+(?:(?<noteNeeded>[1-9][0-9]?)\h*|an?\h+)?(?<noteRole>%2))?))rx"
        R"rx((?(note)(?:\h*\))?))?)?(?:(?:\h*[,;.!]\h*|\h+)(?<contact>%4))?[.!?]?\z)rx")
        .arg(englishDungeonPattern(), englishRecruitmentRolePattern(), EnglishSlotReservation.toString(), RecruitmentContact.toString()),
        QRegularExpression::CaseInsensitiveOption);
    const auto match = syntax.match(message);
    if (!match.hasMatch()) {
        return translateEnglishPartyNotice(message, dictionary);
    }

    const auto level = match.capturedView(u"level");
    const auto maxLevel = match.capturedView(u"maxLevel");
    const auto run = match.capturedView(u"run");
    const auto contact = match.capturedView(u"contact");
    const auto noteRole = match.capturedView(u"noteRole");
    const auto role = noteRole.isEmpty() ? match.capturedView(u"role") : noteRole;
    const int needed = match.capturedView(noteRole.isEmpty() ? u"needed" : u"noteNeeded").toInt();
    const bool hasOccupancy = match.capturedStart(u"present") >= 0;
    const int present = match.capturedView(u"present").toInt();
    const int capacity = match.capturedView(u"capacity").toInt();
    const int reserved = match.capturedView(u"reserved").toInt();
    const auto total = match.capturedView(u"total");
    const int occupied = total.isEmpty() ? present : total.toInt();
    if ((match.capturedStart(u"need") < 0 && !hasOccupancy && (level.isEmpty() || !contact.isEmpty())) ||
        (role.isEmpty() && !hasOccupancy) ||
        (!maxLevel.isEmpty() && maxLevel.toInt() < level.toInt()) ||
        (hasOccupancy && (occupied >= capacity || needed > capacity - occupied || reserved > capacity)) ||
        (!total.isEmpty() && (occupied != present + reserved || match.capturedView(u"totalCapacity").toInt() != capacity))) {
        return {};
    }

    auto translation = recruitmentDungeonLabel(dictionary, match.capturedView(u"dungeon"));
    const auto nextDungeon = match.capturedView(u"nextDungeon");
    if (!nextDungeon.isEmpty()) {
        translation += u'・';
        translation += recruitmentDungeonLabel(dictionary, nextDungeon);
    }
    translation += recruitmentRunLabel(run);
    translation += u'、';
    if (!maxLevel.isEmpty()) {
        translation += QStringLiteral("Lv%1〜%2の").arg(level).arg(maxLevel);
    } else if (!level.isEmpty()) {
        translation += QStringLiteral("Lv%1以上の").arg(level);
    }
    translation += recruitmentRoleLabel(role);
    if (needed > 0) {
        translation += QStringLiteral("あと%1人").arg(needed);
    }
    translation += QStringLiteral("募集");
    if (hasOccupancy) {
        translation += QStringLiteral("（%1/%2人").arg(present).arg(capacity);
        if (reserved > 0) {
            translation += QStringLiteral("、予約%1枠").arg(reserved);
            if (!total.isEmpty()) {
                translation += QStringLiteral("込みで%1/%2人").arg(occupied).arg(capacity);
            }
        }
        translation += u'）';
    }
    if (!contact.isEmpty()) {
        translation += recruitmentContactLabel(contact);
    }
    return translation;
}

} // namespace

QString localizeDungeonAbbreviations(QStringView text, QStringView source)
{
    struct Spellings {
        QRegularExpression code;
        QRegularExpression hardCode;
        QRegularExpression expandedWithCode;
        QString expandedName;
        QString shortName;
    };
    static const auto spellings = [] {
        const auto token = QStringLiteral(R"((?<![\p{sc=Latin}\p{N}_])%1(?![\p{sc=Latin}\p{N}_]))");
        const auto expanded = QStringLiteral(R"(%1(ハード)?\h*[（(]\h*%2\h*[）)])");
        constexpr auto caps = QRegularExpression::CaseInsensitiveOption;
        QList<Spellings> rules;
        for (const auto &dungeon : chatRules().dungeons) {
            if (dungeon.shortName.isEmpty()) {
                continue;
            }
            const auto code = QRegularExpression::escape(dungeon.abbreviation);
            auto hardCode = QStringLiteral(R"(hard\h+%1|%1\h*hard)").arg(code);
            for (const auto &alias : dungeon.englishHardAliases) {
                hardCode += u'|';
                hardCode += QRegularExpression::escape(alias).replace(QStringLiteral(R"(\ )"), QStringLiteral(R"(\h+)"));
            }
            rules.append({
                QRegularExpression(token.arg(code), caps),
                QRegularExpression(token.arg(QStringLiteral("(?:%1)").arg(hardCode)), caps),
                QRegularExpression(expanded.arg(QRegularExpression::escape(dungeon.japaneseFallback), code), caps),
                dungeon.japaneseFallback, dungeon.shortName,
            });
        }
        return rules;
    }();

    auto result = text.toString();
    const auto input = source.toString();
    for (const auto &rule : spellings) {
        const auto &shortName = rule.shortName;
        result.replace(rule.expandedWithCode, shortName + QStringLiteral("\\1"));
        if (rule.code.match(input).hasMatch() || rule.hardCode.match(input).hasMatch()) {
            result.replace(rule.expandedName, rule.shortName);
        }
        result.replace(rule.hardCode, shortName + QStringLiteral("ハード"));
        result.replace(rule.code, shortName);
    }
    return result;
}

namespace {

QString translateKoreanItemChat(QStringView text)
{
    const auto message = text.trimmed().toString().normalized(QString::NormalizationForm_KC);
    static const QRegularExpression purchase(QStringLiteral(
        R"(\A검투(?:사)?\h+켈카(?:록스)?(?:\h*템|\h*장비)?\h+(?<count>하나|한\h*개|둘|두\h*개|[1-9][0-9]?\h*개)\h*(?:삽니다|사요)[.!]?\z)"));
    if (const auto match = purchase.match(message); match.hasMatch()) {
        auto count = match.capturedView(u"count");
        if (count.endsWith(u"개")) {
            count = count.chopped(1).trimmed();
        }
        return QStringLiteral("剣闘士用のケルカロックス装備を%1点買います").arg(koreanCount(count).value_or(1));
    }
    static const QRegularExpression broken(QStringLiteral(
        R"(\A제련\h*실패(?:해서|서)\h*(?<chance>[0-9]{1,3}(?:\.[0-9]+)?)\h*%\h*확률로\h*(?:템|장비)[이가]\h*(?:뿌개|부서)졌습니다[.!]?)"
        R"((?:\h*(?<joke>운영자도\h*(?:뿌개|부서)질\h*예정(?:입니다)?))?[.!]?\z)"));
    if (const auto match = broken.match(message); match.hasMatch()) {
        auto result = QStringLiteral("精錬に失敗して、%1%の確率で装備が壊れました").arg(match.capturedView(u"chance"));
        if (match.capturedStart(u"joke") >= 0) {
            result += QStringLiteral("。運営もそのうちぶっ壊れる予定です");
        }
        return result;
    }
    return {};
}

QString formatGameChat(QStringView text, const TermDictionary *dictionary, DungeonAliasObservation *observation)
{
    if (auto recruitment = translateGameRecruitment(text, dictionary, observation); !recruitment.isEmpty()) {
        return localizeDungeonAbbreviations(recruitment, text);
    }
    if (auto itemChat = translateKoreanItemChat(text); !itemChat.isEmpty()) {
        return itemChat;
    }
    const auto localized = localizeDungeonAbbreviations(text);
    static const QRegularExpression latin(QStringLiteral(R"(\p{sc=Latin})"));
    return localized != text && hasJapaneseWriting(localized) && !latin.match(localized).hasMatch()
        ? localized : QString{};
}

} // namespace

QString translateGameChat(QStringView text, const TermDictionary *dictionary, QStringView saved)
{
    const auto body = publicChatBody(text.toString());
    if (auto shorthand = translateChatShorthand(body, {}, nullptr, saved); !shorthand.isEmpty()) {
        return shorthand;
    }
    return formatGameChat(body, dictionary, nullptr);
}

ChatTranslation::ChatTranslation(ChatHistory &history, TranslationBackend &backend, TermDictionary *dictionary,
                                 TranslationBackend *fallback, Routing routing)
    : history_(history)
    , backend_(backend)
    , dictionary_(dictionary)
    , fallback_(fallback)
    , routing_(routing)
{
    bindPrimary();
    if (fallback_) {
        connect(fallback_, &TranslationBackend::finished, this,
                [this](quint64 requestId, const QString &text, bool succeeded) {
                    finish(fallbackPending_.take(requestId), text, succeeded, true);
                });
    }
    restoredRetryTimer_.setInterval(std::chrono::milliseconds(500));
    connect(&restoredRetryTimer_, &QTimer::timeout, this, &ChatTranslation::retryNextRestoredChat);
}

void ChatTranslation::bindPrimary()
{
    primaryConnection_ = connect(&primary(), &TranslationBackend::finished, this,
        [this](quint64 id, const QString &text, bool ok) { finish(pending_.take(id), text, ok); });
}

void ChatTranslation::setLiveLocalBackend(TranslationBackend *backend)
{
    if (liveLocal_ == backend) {
        return;
    }
    // Switching never replays chat to the other provider. Cancel queued work before the active job.
    disconnect(primaryConnection_);
    const auto discard = [this](TranslationBackend &service, QHash<quint64, Pending> &requests) {
        auto ids = requests.keys();
        std::ranges::sort(ids, std::greater{});
        for (auto id : ids) {
            const auto pending = requests.take(id);
            service.cancel(id);
            history_.finishTranslation(pending.index, {}, false);
        }
    };
    discard(primary(), pending_);
    if (fallback_) {
        discard(*fallback_, fallbackPending_);
    }
    for (const auto &waiting : waitingForCloud_) {
        history_.finishTranslation(waiting.index, {}, false);
    }
    waitingForCloud_.clear();
    restoredRetryTimer_.stop();
    restoredRetries_.clear();
    viewedRetries_.clear();
    liveLocal_ = backend;
    bindPrimary();
}

bool ChatTranslation::append(ChatEvent event, TranslationLanguage source)
{
    return appendTranslation(std::move(event), source, false);
}

bool ChatTranslation::allowsCloudChat(const ChatEvent &event) const
{
    if (isScreenNotice(event)) {
        return true;
    }
    if (event.kind != MessageKind::Chat) {
        return false;
    }
    if (isPublicChatChannel(event.channel)) {
        return event.origin == MessageOrigin::Server || event.origin == MessageOrigin::Synthetic ||
               (event.origin == MessageOrigin::PublicScreen && event.channel == ChatChannel::Normal);
    }
    return privateChatTranslationEnabled_ && event.origin == MessageOrigin::Server &&
        (event.channel == ChatChannel::Party || event.channel == ChatChannel::Guild || event.channel == ChatChannel::Whisper);
}

void ChatTranslation::setPrivateChatTranslationEnabled(bool enabled)
{
    if (routing_ != Routing::ChatGptOnly || privateChatTranslationEnabled_ == enabled) {
        return;
    }
    privateChatTranslationEnabled_ = enabled;
    if (enabled) {
        return;
    }

    QList<quint64> canceled;
    for (auto entry = pending_.cbegin(); entry != pending_.cend(); ++entry) {
        if (entry->privateChat) {
            canceled.append(entry.key());
        }
    }
    // Remove queued requests before aborting the oldest request, which can start the next job.
    std::ranges::sort(canceled, std::greater{});
    for (const auto requestId : canceled) {
        const auto pending = pending_.take(requestId);
        backend_.cancel(requestId);
        history_.finishTranslation(pending.index, {}, false);
    }
}

bool ChatTranslation::appendTranslation(ChatEvent event, TranslationLanguage source, bool allowFallback,
                                        bool allowLocalRetry)
{
    const bool cloudOnly = !liveLocal_ && routing_ == Routing::ChatGptOnly;
    const bool publicChat = isPublicChatChannel(event.channel) || isScreenNotice(event);
    const bool waitForSession = cloudOnly && cloudRestoring_ && publicChat;
    if (cloudOnly && (!allowsCloudChat(event) || (!waitForSession && !backend_.isAvailable()))) {
        return history_.appendOriginal(std::move(event));
    }
    auto text = event.message;
    const auto index = history_.appendPending(std::move(event));
    if (!index.isValid()) {
        return false;
    }
    if (pending_.size() + fallbackPending_.size() + waitingForCloud_.size() >= ChatHistory::MaxEntries) {
        qCInfo(activityLog, "Chat translation skipped (history request limit)");
        history_.finishTranslation(index, {}, false);
        return true;
    }

    Pending pending{index, source, !liveLocal_ && allowFallback, !liveLocal_ && allowLocalRetry};
    pending.privateChat = cloudOnly && !publicChat;
    if (pending.allowFallback && directCloud_) {
        pending.allowLocalRetry = false;
        submitCloud(std::move(pending), publicChatBody(text));
    } else if (waitForSession) {
        waitForCloud(std::move(pending));
    } else {
        submit(std::move(pending), std::move(text));
    }
    return true;
}

void ChatTranslation::submit(Pending pending, QString text, TranslationRequest::Kind kind)
{
    if (!primary().isAvailable()) {
        finish(std::move(pending), {}, false);
        return;
    }
    const auto requestId = primary().reserveRequestId();
    const auto source = pending.source;
    pending_.insert(requestId, std::move(pending));
    primary().submit(requestId, {publicChatBody(text), source, TranslationLanguage::Japanese, kind});
}

void ChatTranslation::waitForCloud(Pending pending)
{
    waitingForCloud_.removeIf([](const auto &entry) { return !entry.index.isValid(); });
    if (waitingForCloud_.size() >= HttpTranslationBackend::MaxPendingRequests) {
        qCInfo(activityLog, "Chat translation skipped (credential wait limit)");
        history_.finishTranslation(pending.index, {}, false);
        return;
    }
    qCInfo(activityLog, "Waiting for translation credentials");
    waitingForCloud_.append(std::move(pending));
}

void ChatTranslation::setDirectCloudTranslation(bool enabled)
{
    if (directCloud_ == enabled) {
        return;
    }
    // Never forward an earlier local failure or a waiting message to a newly selected service.
    directCloud_ = enabled;
    for (auto &pending : pending_) {
        pending.allowFallback = false;
    }
    for (auto &pending : fallbackPending_) {
        pending.allowLocalRetry = false;
    }
    const auto waiting = std::exchange(waitingForCloud_, {});
    for (const auto &pending : waiting) {
        history_.finishTranslation(pending.index, {}, false);
    }
}

void ChatTranslation::submitCloud(Pending pending, QString body)
{
    if (cloudRestoring_) {
        waitForCloud(std::move(pending));
        return;
    }
    if (!fallback_ || !fallback_->isAvailable()) {
        history_.finishTranslation(pending.index, {}, false);
        return;
    }
    const auto id = fallback_->reserveRequestId();
    const auto source = pending.source;
    // Preserve the one local retry only if the local model already responded.
    // A retry must never send the same message to the cloud twice.
    pending.allowFallback = false;
    fallbackPending_.insert(id, std::move(pending));
    fallback_->submit(id, {std::move(body), source, TranslationLanguage::Japanese});
}

void ChatTranslation::setCloudRestoring(bool restoring)
{
    if (cloudRestoring_ == restoring) {
        return;
    }
    cloudRestoring_ = restoring;
    if (!restoring) {
        // Re-check availability and row lifetime after automatic credential restoration.
        auto waiting = std::exchange(waitingForCloud_, {});
        for (auto &pending : waiting) {
            if (!pending.index.isValid() || !pending.index.data(ChatHistory::TranslationPendingRole).toBool()) {
                continue;
            }
            auto original = pending.index.data(ChatHistory::MessageRole).toString();
            if (routing_ == Routing::ChatGptOnly) {
                submit(std::move(pending), std::move(original));
            } else if (directCloud_ || (fallback_ && fallback_->isAvailable())) {
                submitCloud(std::move(pending), publicChatBody(original));
            } else if (pending.allowLocalRetry) {
                pending.allowLocalRetry = false;
                submit(std::move(pending), std::move(original), TranslationRequest::Kind::KoreanChatRetry);
            } else {
                finish(std::move(pending), {}, false);
            }
        }
    }
}

void ChatTranslation::retryRestoredChat()
{
    if (liveLocal_ || routing_ == Routing::ChatGptOnly || !backend_.isAvailable()) {
        return;
    }
    constexpr qsizetype retryLimit = 16;
    for (int row = history_.rowCount() - 1; row >= 0 && restoredRetries_.size() < retryLimit; --row) {
        const auto index = history_.index(row, 0);
        if (!index.data(ChatHistory::OriginalOnlyRole).toBool()) {
            continue;
        }
        const auto channel = static_cast<ChatChannel>(index.data(ChatHistory::ChannelRole).toInt());
        const auto origin = static_cast<MessageOrigin>(index.data(ChatHistory::OriginRole).toInt());
        if (const auto source = sourceForArchivedChat(channel, origin, index.data(ChatHistory::MessageRole).toString())) {
            restoredRetries_.append({index, *source});
        }
    }
    if (!restoredRetries_.isEmpty()) {
        restoredRetryTimer_.start();
    }
}

void ChatTranslation::retryViewedChat(QList<ChatLog::Message> messages)
{
    if (liveLocal_ || routing_ == Routing::ChatGptOnly || !backend_.isAvailable()) {
        return;
    }
    viewedRetries_ = std::move(messages);
    if (!viewedRetries_.isEmpty() && !restoredRetryTimer_.isActive()) {
        restoredRetryTimer_.start();
    }
}

void ChatTranslation::retryNextRestoredChat()
{
    if (!pending_.isEmpty() || !fallbackPending_.isEmpty()) {
        return;
    }
    while (!viewedRetries_.isEmpty()) {
        auto message = viewedRetries_.takeFirst();
        if (!message.translation.isEmpty() || triedArchiveRows_.contains(message.location)) {
            continue;
        }
        const auto source = sourceForArchivedChat(message.event.channel, message.event.origin, message.event.message);
        if (!source || !history_.isArchivedUntranslated(message.location)) {
            continue;
        }
        triedArchiveRows_.insert(message.location);
        auto original = std::move(message.event.message);
        submit({{}, *source, false, *source == TranslationLanguage::Korean, message.location, original}, original);
        return;
    }
    while (!restoredRetries_.isEmpty()) {
        const auto [index, source] = restoredRetries_.takeFirst();
        const auto location = history_.logLocation(index);
        if (!triedArchiveRows_.contains(location) && history_.startRestoredTranslation(index)) {
            triedArchiveRows_.insert(location);
            const auto original = index.data(ChatHistory::MessageRole).toString();
            submit({index, source, false, source == TranslationLanguage::Korean, location, original}, original);
            break;
        }
    }
    if (restoredRetries_.isEmpty()) {
        restoredRetryTimer_.stop();
    }
}

void ChatTranslation::finish(Pending pending, const QString &text, bool succeeded, bool fromFallback)
{
    // An evicted row no longer needs translation or another request.
    const bool archived = pending.archiveLocation.id > 0;
    if (!archived && !pending.index.isValid()) {
        return;
    }
    auto original = archived ? pending.archiveOriginal : pending.index.data(ChatHistory::MessageRole).toString();
    auto body = publicChatBody(original);
    const auto display = pending.source == TranslationLanguage::Korean && text.size() <= ChatHistory::MaxFieldUnits
        ? localizeKoreanReactions(body, text) : text;
    const auto *failure = translationVerificationFailure(body, pending.source, display, succeeded);
    if (!failure && looksLikeChatCommentary(body, display)) {
        failure = "translation commentary";
    } else if (!failure && hasUntranslatedPartySearch(body, display)) {
        failure = "untranslated party search";
    } else if (!failure && pending.source == TranslationLanguage::Korean && hasUntranslatedEnglishClause(body, display)) {
        failure = "untranslated English clause";
    }
    if (failure && pending.allowFallback && fallback_ && (cloudRestoring_ || fallback_->isAvailable())) {
        pending.allowLocalRetry = pending.allowLocalRetry && succeeded;
        qCInfo(activityLog, "Trying OpenAI fallback (%s)", failure);
        submitCloud(std::move(pending), std::move(body));
        return;
    }
    if (failure && pending.allowLocalRetry && succeeded) {
        pending.allowLocalRetry = false;
        qCInfo(activityLog, "Retrying Korean chat locally (%s)%s", failure, fromFallback ? " after OpenAI fallback" : "");
        submit(std::move(pending), std::move(original), TranslationRequest::Kind::KoreanChatRetry);
        return;
    }
    const auto *route = fromFallback ? (directCloud_ ? " via Gemini" : " after OpenAI fallback") : "";
    if (failure) {
        qCInfo(activityLog, "Showing original chat (%s)%s", failure, route);
    } else {
        qCInfo(activityLog, "Chat translation accepted%s", route);
    }
    auto translated = failure ? QString{} : localizeDungeonAbbreviations(display, body);
    if (archived && !failure) {
        history_.saveArchiveTranslation(pending.archiveLocation, translated);
    } else {
        history_.finishTranslation(pending.index, std::move(translated), !failure);
    }
}

bool ChatTranslation::appendReceivedChat(ChatEvent event)
{
    // Never let excluded speakers reach history, conversation context or a translation backend.
    if (event.channel == ChatChannel::Normal &&
        (event.speaker == SpeakerKind::Npc || event.speaker == SpeakerKind::Anima ||
         (event.origin == MessageOrigin::Server && event.speaker != SpeakerKind::Player))) {
        return false;
    }
    // Consume the previous cue even if this line has to be shown verbatim.
    auto previous = slangContexts_.take(event.channel);
    const bool notice = isScreenNotice(event);
    const bool publicChat = isPublicChatChannel(event.channel) || notice;
    const bool translatable = notice || (liveLocal_ ? event.kind == MessageKind::Chat && publicChat
        : routing_ == Routing::ChatGptOnly ? allowsCloudChat(event)
        : event.kind == MessageKind::Chat && isTranslatableChatChannel(event.channel, event.origin));
    if (!translatable) {
        return history_.appendOriginal(std::move(event));
    }
    const bool fromPacket = event.origin == MessageOrigin::Server;
    const auto body = publicChatBody(event.message);
    const auto *channelLabel = publicChat ? "Public" : (routing_ == Routing::Local ? "Party" : "Private");
    qCInfo(activityLog, "%s chat received", channelLabel);
    const bool conversational = (isPublicChatChannel(event.channel) || event.channel == ChatChannel::Party ||
                                 event.channel == ChatChannel::Guild) && !event.sender.trimmed().isEmpty();
    if (!conversational || !previous.row.isValid() || previous.age.hasExpired(20000) ||
        previous.row.data(ChatHistory::OriginRole).toInt() != static_cast<int>(event.origin) ||
        previous.row.data(ChatHistory::SenderRole).toString() == event.sender) {
        previous.cue.clear();
    }
    QString matched;
    if (auto shorthand = translateChatShorthand(body, previous.cue, &matched); !shorthand.isEmpty()) {
        qCInfo(activityLog, "Chat translated by shorthand rule");
        const auto channel = event.channel;
        const bool appended = history_.append(std::move(event), std::move(shorthand));
        if (appended && conversational && !matched.isEmpty()) {
            auto &recent = slangContexts_[channel];
            recent.cue = std::move(matched);
            recent.row = history_.index(history_.rowCount() - 1, 0);
            recent.age.start();
        }
        return appended;
    }
    DungeonAliasObservation observation;
    auto localized = formatGameChat(body, dictionary_, publicChat && fromPacket && dictionary_ ? &observation : nullptr);
    if (!observation.alias.isEmpty()) {
        dictionary_->observeDungeonAlias(observation);
    }
    if (!localized.isEmpty()) {
        qCInfo(activityLog, "Chat translated by game chat rule");
        return history_.append(std::move(event), std::move(localized));
    }
    if (const auto source = inferSourceLanguage(body)) {
        const auto language = *source == TranslationLanguage::Chinese ? "zh" : *source == TranslationLanguage::Russian ? "ru" :
            *source == TranslationLanguage::Korean ? "ko" : "latin";
        qCInfo(activityLog, "%s chat source language (%s)", channelLabel, language);
        const bool allowFallback = routing_ == Routing::Local && publicChat &&
            (fromPacket || event.origin == MessageOrigin::Unverified || event.origin == MessageOrigin::PublicScreen);
        const bool allowLocalRetry = routing_ == Routing::Local && *source == TranslationLanguage::Korean;
        return appendTranslation(std::move(event), *source, allowFallback, allowLocalRetry);
    }
    qCInfo(activityLog, "Showing original chat (no supported source language)");
    return history_.appendOriginal(std::move(event));
}

} // namespace cact
