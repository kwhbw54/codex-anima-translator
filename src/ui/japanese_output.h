#pragma once

#include <QRegularExpression>

namespace cact {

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
