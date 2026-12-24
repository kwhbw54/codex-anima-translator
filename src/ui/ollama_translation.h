#pragma once

#include "term_dictionary.h"
#include "translation_http.h"

namespace cact {

class OllamaTranslationBackend final : public HttpTranslationBackend {
public:
    static constexpr quint16 DefaultPort = 11434;
    static constexpr auto DefaultTimeout = std::chrono::milliseconds(20'000);

    OllamaTranslationBackend(QString model, quint16 port, std::chrono::milliseconds timeout,
                             TermDictionary dictionary = {}, bool keepLoaded = false);

    [[nodiscard]] static bool isLocalModelName(const QString &model);
    void preload();
    [[nodiscard]] TermDictionary &dictionary() { return dictionary_; }
    [[nodiscard]] const TermDictionary &dictionary() const { return dictionary_; }

private:
    void requestPreload();
    QByteArray encode(const TranslationRequest &request) const override;
    QString decode(const QByteArray &response, const QNetworkRequest &request) const override;

    const QString model_;
    TermDictionary dictionary_;
    const bool keepLoaded_;
    std::chrono::seconds retryDelay_{2};
};

} // namespace cact
