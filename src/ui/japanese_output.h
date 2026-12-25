#pragma once

#include <QRegularExpression>

namespace cact {

// Some backends return reasoning as ordinary text, without <think> tags.
// Require both a description of the user and a discussion of the model's task.
inline bool containsTranslationReasoning(const QString &original, const QString &text)
{
    static const QRegularExpression reasoning(QStringLiteral(
        R"(\A[\s#>*_]*(?:since\s+)?the\s+user\b.{0,512}?\b(?:my role is|the instructions? says?|)"
        R"(re-?read the instructions?|no target language|return only the translation|i(?:'ll| will) translate)\b)"),
        QRegularExpression::CaseInsensitiveOption | QRegularExpression::DotMatchesEverythingOption);
    return reasoning.match(text).hasMatch() && !reasoning.match(original).hasMatch();
}

// A model may explain a short chat message in English and include just enough
// Japanese in its examples to pass a writing-system check. Keep OCR separate.
inline bool looksLikeChatCommentary(const QString &original, const QString &text)
{
    static const QRegularExpression heading(QStringLiteral(
        R"rx(\A[\s#>*_]*(?:(?:the\h+)?(?:input|(?:user(?:'s)?\h+)?message)\b[^\r\n]{0,100}\b(?:ambiguous|could\h+mean)\b)rx"
        R"rx(|(?:the\h+)?user(?:'s)?\h+message(?:\h+is)?\h*[:：])rx"
        R"rx(|(?:most\h+likely\h+|possible\h+|here(?:'s|\h+is)\h+the\h+)?translations?\**\h*[:：])rx"
        R"rx(|(?:訳文|翻訳結果|考えられる訳)\**\h*[:：]|</?(?:think|analysis|reasoning)>))rx"),
        QRegularExpression::CaseInsensitiveOption);
    if (text.isEmpty() || text == original) {
        return false;
    }
    if (containsTranslationReasoning(original, text) ||
        (heading.match(text).hasMatch() && !heading.match(original).hasMatch())) {
        return true;
    }
    return original.trimmed().size() <= 16 && text.size() > 96 &&
        (text.contains(u"**") || text.count(u'\n') >= 2);
}

// Han is shared by Japanese and Chinese. Keep short Japanese lines such as
// 北門集合 and 準備完了. A name in a Japanese sentence can also contain Han variants.
inline bool looksLikeChineseReply(const QString &text)
{
    static const QRegularExpression chinese(QStringLiteral(
        R"([进过这吗们请让还说谢为样帮给现队组级击发经卖买换见觉问欢带开门])"
        R"(|没有|怎么|什么|哪里|一个|那个|来了|我[会能想]|[你妳]们)"
        R"(|我們|你們|他們|她們|這[個裡邊是次些樣麼]|那[個裡邊些麼]|什麼|怎麼|為什麼|哪裡)"
        R"(|沒有|還有|已經|謝謝|請問|幫忙|組隊|等你|等我|我[在是會要想有能]|[你妳][在是會要想有能好])"
        R"(|[嗎吧呢啦](?=[\s\p{P}]|$))"));
    static const QRegularExpression kana(QStringLiteral(R"([\p{sc=Hiragana}\p{sc=Katakana}])"));
    auto matches = chinese.globalMatch(text);
    if (!matches.hasNext()) {
        return false;
    }
    matches.next();
    return matches.hasNext() || !kana.match(text).hasMatch();
}

} // namespace cact
