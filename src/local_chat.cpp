#include "local_chat.h"

#include "chat_rules.h"
#include "term_dictionary.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <utility>

namespace cact {

QUrl LocalChatConfig::endpoint() const
{
    // Only the port is configurable. Never accept a remote URL, credentials or an Ollama Cloud tag.
    static const QRegularExpression name(QStringLiteral(
        R"(\A(?:[a-zA-Z0-9][a-zA-Z0-9._-]*/)*[a-zA-Z0-9][a-zA-Z0-9._-]*(?::[a-zA-Z0-9][a-zA-Z0-9._-]*)?\z)"));
    if ((engine != LlamaCpp && engine != Strata && engine != Ollama) || port < 1 || port > 65535 ||
        model.size() > 128 || !name.match(model).hasMatch() || model.contains(u"cloud", Qt::CaseInsensitive)) {
        return {};
    }
    QUrl url(QStringLiteral("http://127.0.0.1"));
    url.setPort(port);
    url.setPath(engine == Ollama ? QStringLiteral("/api/chat") : QStringLiteral("/v1/chat/completions"));
    return url;
}

QByteArray LocalChatConfig::encode(const TranslationRequest &request, const TermDictionary *dictionary) const
{
    const auto target = translationLanguageName(request.target);
    if (endpoint().isEmpty() || target.isEmpty() || translationLanguageName(request.source).isEmpty()) {
        return {};
    }
    // A single user turn works with translation-specific chat templates that do not accept a system role.
    auto prompt = chatTranslationContext(request.kind);
    if (dictionary) {
        const auto matches = dictionary->hints(request.text, request.source, request.target);
        if (!matches.isEmpty()) {
            prompt += QStringLiteral("Reference the following translations:\n");
            for (const auto &hint : matches) {
                prompt += hint.source + QStringLiteral(" translates to ") + hint.target + u'\n';
            }
        }
    }
    prompt += QStringLiteral("Translate this game chat into %1. Keep names, numbers and party sizes. ").arg(target);
    if (request.kind == TranslationRequest::Kind::Outgoing) {
        prompt += request.outgoingInstructions();
        prompt += u'\n';
    } else {
        if (const auto rate = request.koreanRateInstructions(); !rate.isEmpty()) {
            prompt += rate.trimmed() + u' ';
        }
        prompt += QStringLiteral("Output only the translation, without explanations:\n");
    }
    prompt += request.text;
    const QJsonArray messages{QJsonObject{{"role", "user"}, {"content", prompt}}};
    QJsonObject body{{"model", model}, {"messages", messages}, {"stream", false}};
    if (engine == Ollama) {
        body.insert("think", false);
        body.insert("keep_alive", "5m");
        body.insert("options", QJsonObject{{"num_thread", 2}, {"num_gpu", 0}, {"num_ctx", 2048},
                                            {"num_predict", 192}, {"temperature", 0.1}});
    } else {
        body.insert("max_tokens", 192);
        body.insert("temperature", 0.1);
        if (engine == Strata) {
            body.insert("reasoning_effort", "none");
        }
    }
    return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

QString LocalChatConfig::decode(const QByteArray &response) const
{
    const auto root = QJsonDocument::fromJson(response).object();
    if (root.contains("error")) {
        return {};
    }
    QJsonObject message;
    if (engine == Ollama) {
        if (!root.value("done").toBool() || root.value("done_reason").toString() != u"stop") {
            return {};
        }
        message = root.value("message").toObject();
    } else {
        const auto choices = root.value("choices").toArray();
        if (choices.size() != 1 || choices.first().toObject().value("finish_reason").toString() != u"stop") {
            return {};
        }
        message = choices.first().toObject().value("message").toObject();
    }
    const auto text = message.value("content").toString().trimmed();
    if (message.value("role").toString() != u"assistant" || !message.value("tool_calls").toArray().isEmpty() ||
        !message.value("refusal").toString().isEmpty() || text.contains(u"<think>", Qt::CaseInsensitive) ||
        text.contains(u"</think>", Qt::CaseInsensitive)) {
        return {};
    }
    return text;
}

LocalChatBackend::LocalChatBackend(LocalChatConfig config)
    : HttpTranslationBackend(QNetworkRequest(config.endpoint()), "Local chat", DefaultTimeout)
    , config_(std::move(config))
{
}

} // namespace cact
