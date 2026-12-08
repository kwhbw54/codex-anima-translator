#include "chat_translation.h"

#include "chat_history.h"
#include "translation_quantity.h"

#include <utility>

namespace cact {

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

} // namespace cact
