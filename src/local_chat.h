#pragma once

#include "translation_http.h"

namespace cact {

class TermDictionary;

struct LocalChatConfig {
    enum Engine { LlamaCpp, Strata, Ollama };
    Engine engine = LlamaCpp;
    QString model = QStringLiteral("hy-mt3");
    int port = 18080;

    [[nodiscard]] QUrl endpoint() const;
    [[nodiscard]] QByteArray encode(const TranslationRequest &request, const TermDictionary *dictionary) const;
    [[nodiscard]] QString decode(const QByteArray &response) const;
};

class LocalChatBackend final : public HttpTranslationBackend {
public:
    explicit LocalChatBackend(LocalChatConfig config);
    void setDictionary(const TermDictionary *dictionary) { dictionary_ = dictionary; }

private:
    QByteArray encode(const TranslationRequest &request) const override { return config_.encode(request, dictionary_); }
    QString decode(const QByteArray &response, const QNetworkRequest &) const override { return config_.decode(response); }
    const LocalChatConfig config_;
    const TermDictionary *dictionary_ = nullptr;
};

} // namespace cact
