#pragma once

#include "translation_http.h"

#include <array>

namespace cact {

class TermDictionary;

class GeminiTranslationBackend final : public HttpTranslationBackend {
    Q_OBJECT

public:
    explicit GeminiTranslationBackend(QUrl testEndpoint = {});
    struct Model { QStringView slug; QStringView name; };
    static constexpr std::array Models{
        Model{u"gemini-3.5-flash-lite", u"Gemini 3.5 Flash-Lite"},
        Model{u"gemini-3.6-flash", u"Gemini 3.6 Flash"},
        Model{u"gemini-3.8-flash", u"Gemini 3.8 Flash"},
    };
    [[nodiscard]] static bool isValidApiKey(QByteArrayView key);
    [[nodiscard]] bool setApiKey(const QByteArray &key);
    [[nodiscard]] bool setModel(QStringView slug);
    void setDictionary(const TermDictionary &dictionary) { dictionary_ = &dictionary; }
    void clearCredential() { setRequest({}); }

signals:
    void requestFailed(int httpStatus);

private:
    QByteArray encode(const TranslationRequest &request) const override;
    QString decode(const QByteArray &response, const QNetworkRequest &) const override;
    void handleFailedResponse(const QNetworkRequest &, int status, const QByteArray &, const QByteArray &) override;
    [[nodiscard]] qsizetype responseLimit() const override { return 256 * 1024; }

    const QUrl testEndpoint_;
    const TermDictionary *dictionary_ = nullptr;
};

} // namespace cact
