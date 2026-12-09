#include "chat_translation.h"

#include "chat_history.h"
#include "translation_quantity.h"

#include <QChar>

#include <optional>
#include <utility>

namespace cact {
namespace {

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

std::optional<TranslationLanguage> inferSourceLanguage(const QString &text)
{
    bool hasHangul = false;
    bool hasLatin = false;
    for (const auto codePoint : text.toUcs4()) {
        switch (QChar::script(codePoint)) {
        case QChar::Script_Hangul:
            hasHangul = true;
            break;
        case QChar::Script_Latin:
            hasLatin = true;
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
    return hasLatin ? std::optional{TranslationLanguage::English} : std::nullopt;
}

} // namespace

ChatTranslation::ChatTranslation(ChatHistory &history, TranslationBackend &backend)
    : history_(history)
    , backend_(backend)
{
    connect(&backend_, &TranslationBackend::finished, this,
            [this](quint64 requestId, const QString &text, bool succeeded) {
                // The persistent index follows its row and becomes invalid on eviction.
                const auto pending = pending_.take(requestId);
                if (!pending.index.isValid()) {
                    return;
                }
                const auto original = pending.index.data(ChatHistory::MessageRole).toString();
                const bool verified = succeeded &&
                    (pending.source == TranslationLanguage::Japanese || hasJapaneseWriting(text)) &&
                    checkTranslationQuantities(original, pending.source, text) == QuantityCheck::Preserved;
                history_.finishTranslation(pending.index, verified ? text : QString{}, verified);
            });
}

bool ChatTranslation::append(ChatEvent event, TranslationLanguage source)
{
    auto text = event.message;
    const auto index = history_.appendPending(std::move(event));
    if (!index.isValid()) {
        return false;
    }
    if (pending_.size() >= ChatHistory::MaxEntries) {
        history_.finishTranslation(index, {}, false);
        return true;
    }

    const auto requestId = backend_.reserveRequestId();
    pending_.insert(requestId, {index, source});
    backend_.submit(requestId, {std::move(text), source, TranslationLanguage::Japanese});
    return true;
}

bool ChatTranslation::appendPublicChat(ChatEvent event)
{
    if (event.channel != ChatChannel::Normal || event.kind != MessageKind::Chat) {
        return false;
    }
    if (const auto source = inferSourceLanguage(event.message)) {
        return append(std::move(event), *source);
    }
    return history_.appendOriginal(std::move(event));
}

} // namespace cact
