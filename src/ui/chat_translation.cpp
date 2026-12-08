#include "chat_translation.h"

#include "chat_history.h"

#include <utility>

namespace cact {

ChatTranslation::ChatTranslation(ChatHistory &history, TranslationBackend &backend)
    : history_(history)
    , backend_(backend)
{
    connect(&backend_, &TranslationBackend::finished, this,
            [this](quint64 requestId, const QString &text, bool succeeded) {
                // The persistent index follows its row and becomes invalid on eviction.
                const auto index = pending_.take(requestId);
                history_.finishTranslation(index, text, succeeded);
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
    pending_.insert(requestId, index);
    backend_.submit(requestId, {std::move(text), source, TranslationLanguage::Japanese});
    return true;
}

} // namespace cact
