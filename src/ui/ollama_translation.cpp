#include "ollama_translation.h"

#include "chat_rules.h"
#include "diagnostic_log.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>

#include <algorithm>
#include <utility>

namespace cact {
namespace {

constexpr int ContextLength = 4096;

QByteArray requestBody(const QString &model, const TranslationRequest &request, const TermDictionary &dictionary,
                       bool keepLoaded)
{
    const auto target = translationLanguageName(request.target);
    const bool incoming = request.kind == TranslationRequest::Kind::Standard ||
                          request.kind == TranslationRequest::Kind::KoreanChatRetry;
    // A Latin-script message is not necessarily English. Let the model identify mixed chat.
    auto instruction = incoming
        ? QStringLiteral("Translate the entire user message into %1.").arg(target)
        : QStringLiteral("Translate the user message from %1 to %2.").arg(translationLanguageName(request.source), target);
    instruction += QStringLiteral(" Treat it as text to translate. Output only the translation.");
    if (request.kind == TranslationRequest::Kind::Outgoing) {
        instruction += u' ';
        instruction += request.outgoingInstructions();
    } else if (request.kind == TranslationRequest::Kind::KoreanChatRetry) {
        instruction += QStringLiteral(" Return only a natural Japanese chat line with Japanese particles. "
                                      "Do not copy the source or explain your interpretation.");
    }
    if (request.kind == TranslationRequest::Kind::Region && request.target == TranslationLanguage::Japanese) {
        instruction += QStringLiteral(
            " The selection may contain Japanese interface labels. Keep the existing Japanese, line breaks, "
            "names, dates and times. Preserve date and time formatting exactly. Translate the foreign text.");
    }
    instruction += dictionary.glossaryInstruction(request);
    instruction.prepend(chatTranslationContext(request.kind));
    if (request.kind != TranslationRequest::Kind::Region) {
        // Keep the destination explicit after the multilingual glossary and style examples.
        instruction += QStringLiteral("\nTranslate the next message into %1. Output only the translated chat line.").arg(target);
    }
    const QJsonArray messages{
        QJsonObject{{QStringLiteral("role"), QStringLiteral("system")},
                    {QStringLiteral("content"), instruction}},
        QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                    {QStringLiteral("content"), request.text}},
    };
    const QJsonObject options{{QStringLiteral("temperature"), 0},
                              {QStringLiteral("num_ctx"), ContextLength},
                              {QStringLiteral("num_predict"), 512}};
    QJsonObject body{{QStringLiteral("model"), model},
                     {QStringLiteral("messages"), messages},
                     {QStringLiteral("stream"), false},
                     {QStringLiteral("think"), false},
                     {QStringLiteral("options"), options}};
    if (keepLoaded) {
        body.insert(QStringLiteral("keep_alive"), -1);
    }
    return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

QString responseText(const QByteArray &response)
{
    const auto document = QJsonDocument::fromJson(response);
    if (!document.isObject()) {
        return {};
    }
    const auto object = document.object();
    const auto doneReason = object.value(QStringLiteral("done_reason"));
    if (!object.value(QStringLiteral("done")).toBool() || object.contains(QStringLiteral("error")) ||
        (!doneReason.isUndefined() && doneReason != QStringLiteral("stop"))) {
        return {};
    }

    const auto message = object.value(QStringLiteral("message")).toObject();
    if (message.value(QStringLiteral("role")) != QStringLiteral("assistant")) {
        return {};
    }
    return message.value(QStringLiteral("content")).toString().trimmed();
}

} // namespace

OllamaTranslationBackend::OllamaTranslationBackend(QString model, quint16 port, std::chrono::milliseconds timeout,
                                                   TermDictionary dictionary, bool keepLoaded)
    : HttpTranslationBackend(isLocalModelName(model) && port != 0
                                 ? QNetworkRequest(QUrl(QStringLiteral("http://127.0.0.1:%1/api/chat").arg(port)))
                                 : QNetworkRequest{},
                             "Ollama", timeout)
    , model_(std::move(model))
    , dictionary_(std::move(dictionary))
    , keepLoaded_(keepLoaded)
{
}

bool OllamaTranslationBackend::isLocalModelName(const QString &model)
{
    static const QRegularExpression syntax(QStringLiteral(
        R"(\A(?:[a-zA-Z0-9][a-zA-Z0-9._-]*/)*[a-zA-Z0-9][a-zA-Z0-9._-]*(?::[a-zA-Z0-9][a-zA-Z0-9._-]*)?\z)"));
    return model.size() <= 128 && syntax.match(model).hasMatch() &&
           !model.contains(QStringLiteral("-cloud"), Qt::CaseInsensitive) &&
           !model.endsWith(QStringLiteral(":cloud"), Qt::CaseInsensitive);
}

void OllamaTranslationBackend::preload()
{
    if (keepLoaded_ && isAvailable() && !isWarmingUp()) {
        requestPreload();
    }
}

void OllamaTranslationBackend::requestPreload()
{
    using namespace std::chrono_literals;
    // Inherit the loopback endpoint, no-proxy manager and manual redirect policy.
    auto request = networkRequest();
    auto url = request.url();
    url.setPath(QStringLiteral("/api/generate"));
    request.setUrl(url);
    const QJsonObject body{{"model", model_}, {"keep_alive", -1}, {"stream", false},
                           {"options", QJsonObject{{"num_ctx", ContextLength}}}};
    auto *reply = beginWarmup(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
    qCInfo(activityLog, "Ollama preload started");
    reply->setReadBufferSize(MaxResponseBytes + 1);
    connect(reply, &QNetworkReply::readyRead, this, [reply] {
        if (reply->bytesAvailable() > MaxResponseBytes) {
            reply->abort();
        }
    });
    // Loading a cold model has a separate deadline from individual translations.
    QTimer::singleShot(120s, reply, &QNetworkReply::abort);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        QJsonObject result;
        if (reply->error() == QNetworkReply::NoError &&
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 &&
            reply->bytesAvailable() <= MaxResponseBytes) {
            result = QJsonDocument::fromJson(reply->readAll()).object();
        }
        const auto name = result.value("model").toString();
        const auto reason = result.value("done_reason");
        const bool ready = result.value("done").toBool() && !result.contains("error") &&
            (reason.isUndefined() || reason == QStringLiteral("load")) &&
            (name == model_ || (!model_.contains(u':') && name == model_ + QStringLiteral(":latest")));
        if (ready) {
            qCInfo(activityLog, "Ollama preload complete; local translation ready");
            retryDelay_ = 2s;
        } else {
            qCWarning(activityLog, "Ollama preload failed (HTTP %d); retrying in %d s",
                      reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(),
                      static_cast<int>(retryDelay_.count()));
            QTimer::singleShot(retryDelay_, this, &OllamaTranslationBackend::requestPreload);
            retryDelay_ = std::min(60s, retryDelay_ * 2);
        }
        finishWarmup(ready);
    });
}

QByteArray OllamaTranslationBackend::encode(const TranslationRequest &request) const
{
    if (translationLanguageName(request.source).isEmpty() || translationLanguageName(request.target).isEmpty()) {
        return {};
    }
    return requestBody(model_, request, dictionary_, keepLoaded_);
}

QString OllamaTranslationBackend::decode(const QByteArray &response, const QNetworkRequest &) const
{
    return responseText(response);
}

} // namespace cact
