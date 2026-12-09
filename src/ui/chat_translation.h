#pragma once

#include "chat_event.h"
#include "translation_backend.h"

#include <QHash>
#include <QPersistentModelIndex>

namespace cact {

class ChatHistory;

class ChatTranslation final : public QObject {
public:
    ChatTranslation(ChatHistory &history, TranslationBackend &backend);

    [[nodiscard]] bool append(ChatEvent event, TranslationLanguage source);
    [[nodiscard]] bool appendPublicScreenChat(ChatEvent event);

private:
    struct Pending {
        QPersistentModelIndex index;
        TranslationLanguage source = TranslationLanguage::Japanese;
    };

    ChatHistory &history_;
    TranslationBackend &backend_;
    QHash<quint64, Pending> pending_;
};

} // namespace cact
