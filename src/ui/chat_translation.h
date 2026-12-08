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

private:
    ChatHistory &history_;
    TranslationBackend &backend_;
    QHash<quint64, QPersistentModelIndex> pending_;
};

} // namespace cact
