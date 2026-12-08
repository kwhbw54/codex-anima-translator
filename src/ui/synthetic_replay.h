#pragma once

#include "translation_backend.h"

namespace cact {

class ChatTranslation;

class SyntheticTranslationBackend final : public TranslationBackend {
public:
    using TranslationBackend::TranslationBackend;

    void submit(quint64 requestId, TranslationRequest request) override;
};

[[nodiscard]] bool replaySyntheticChat(ChatTranslation &translation);
[[nodiscard]] bool appendSyntheticSample(ChatTranslation &translation, unsigned int sample);

} // namespace cact
