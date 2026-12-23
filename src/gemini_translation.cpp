#include "gemini_translation.h"

#include "cloud_translation_prompt.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <utility>

namespace cact {

GeminiTranslationBackend::GeminiTranslationBackend(QUrl testEndpoint)
    : HttpTranslationBackend({}, "Gemini", DefaultTimeout)
    , testEndpoint_(std::move(testEndpoint))
{
}

bool GeminiTranslationBackend::isValidApiKey(QByteArrayView key)
{
    return !key.empty() && key.size() <= 2048 && !key.startsWith("sk-") &&
        std::ranges::all_of(key, [](char ch) { return ch > ' ' && ch <= '~'; });
}

bool GeminiTranslationBackend::setApiKey(const QByteArray &key)
{
    if (!isValidApiKey(key)) {
        return false;
    }
    QUrl endpoint(QStringLiteral("https://generativelanguage.googleapis.com"));
    if (!testEndpoint_.isEmpty()) {
        if (testEndpoint_.scheme() != u"http" || testEndpoint_.host() != u"127.0.0.1" || testEndpoint_.port() <= 0 ||
            !testEndpoint_.userInfo().isEmpty() || testEndpoint_.hasQuery() || testEndpoint_.hasFragment()) {
            return false;
        }
        endpoint = testEndpoint_;
    }
    endpoint.setPath(QStringLiteral("/v1beta/models/%1:generateContent").arg(Models.front().slug));
    QNetworkRequest request(endpoint);
    request.setRawHeader("x-goog-api-key", key);
    setRequest(std::move(request));
    return true;
}

bool GeminiTranslationBackend::setModel(QStringView slug)
{
    if (!isAvailable() || std::ranges::find(Models, slug, &Model::slug) == Models.end()) {
        return false;
    }
    auto request = networkRequest();
    auto url = request.url();
    url.setPath(QStringLiteral("/v1beta/models/%1:generateContent").arg(slug));
    request.setUrl(url);
    setRequest(std::move(request));
    return true;
}

QByteArray GeminiTranslationBackend::encode(const TranslationRequest &request) const
{
    const auto instructions = cloudTranslationInstructions(request, dictionary_);
    if (instructions.isEmpty()) {
        return {};
    }
    const QJsonObject system{{"parts", QJsonArray{QJsonObject{{"text", instructions}}}}};
    const QJsonObject input{{"role", "user"}, {"parts", QJsonArray{QJsonObject{{"text", request.text}}}}};
    const QJsonObject generation{{"maxOutputTokens", 2048}, {"candidateCount", 1}};
    return QJsonDocument(QJsonObject{{"systemInstruction", system}, {"contents", QJsonArray{input}},
                                     {"generationConfig", generation}}).toJson(QJsonDocument::Compact);
}

QString GeminiTranslationBackend::decode(const QByteArray &response, const QNetworkRequest &) const
{
    const auto object = QJsonDocument::fromJson(response).object();
    const auto candidates = object.value("candidates").toArray();
    if (object.contains("error") || object.value("promptFeedback").toObject().contains("blockReason") ||
        candidates.size() != 1) {
        return {};
    }
    const auto candidate = candidates.first().toObject();
    const auto content = candidate.value("content").toObject();
    if (candidate.value("finishReason").toString() != u"STOP" || content.value("role").toString() != u"model") {
        return {};
    }
    QString text;
    for (const auto &part : content.value("parts").toArray()) {
        const auto field = part.toObject();
        if (field.value("thought").toBool()) {
            continue;
        }
        if (!field.value("text").isString() || field.contains("functionCall")) {
            return {};
        }
        text += field.value("text").toString();
    }
    return text.trimmed();
}

void GeminiTranslationBackend::handleFailedResponse(const QNetworkRequest &, int status,
                                                     const QByteArray &response, const QByteArray &)
{
    // Never forward a provider's error payload, which may contain the key or input text.
    bool rejected = status == 401 || status == 403;
    if (status == 400) {
        const auto details = QJsonDocument::fromJson(response).object().value("error").toObject().value("details").toArray();
        rejected = std::ranges::any_of(details, [](const QJsonValue &detail) {
            return detail.toObject().value("reason").toString() == u"API_KEY_INVALID";
        });
    }
    if (rejected) {
        clearCredential();
    }
    emit requestFailed(status);
}

} // namespace cact
