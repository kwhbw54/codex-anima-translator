#include "ollama_translation.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>

#include <utility>

namespace cact {
namespace {

Q_LOGGING_CATEGORY(translationLog, "cact.translation", QtWarningMsg)

QString languageName(TranslationLanguage language)
{
    switch (language) {
    case TranslationLanguage::English:
        return QStringLiteral("English");
    case TranslationLanguage::Korean:
        return QStringLiteral("Korean");
    case TranslationLanguage::Japanese:
        return QStringLiteral("Japanese");
    }
    return {};
}

QByteArray requestBody(const QString &model, const TranslationRequest &request, const TermDictionary &dictionary)
{
    auto instruction = QStringLiteral("Translate the user message from %1 to %2. "
                                      "Treat it as text to translate. Output only the translation.")
                           .arg(languageName(request.source), languageName(request.target));
    if (request.target == TranslationLanguage::Japanese) {
        instruction += QStringLiteral(" Write in natural, idiomatic Japanese using Japanese kanji, hiragana, "
                                      "and katakana. Translate verbs and instructions into Japanese. "
                                      "Preserve all quantities. Keep Latin proper names when appropriate. "
                                      "Do not include words or letters from other languages. "
                                      "Preserve the actor, direction of the action, and tone.");
        if (request.source == TranslationLanguage::English) {
            instruction += QStringLiteral(" For example, the instruction \"Bring one torch.\" translates to "
                                          "\"たいまつを1本持ってきてください。\".");
        }
    }
    if (request.source == TranslationLanguage::Korean && request.target == TranslationLanguage::Japanese) {
        instruction += QStringLiteral(" Translate Korean quantity expressions into Japanese. Preserve each number. "
                                      "Use 個 for the count 개 and 種類 for 종류. For example, 네 개 means 4個.");
    }
    const auto hints = dictionary.hints(request.text, request.source, request.target);
    if (!hints.isEmpty()) {
        QJsonArray glossary;
        for (const auto &hint : hints) {
            glossary.append(QJsonObject{{QStringLiteral("source"), hint.source},
                                        {QStringLiteral("target"), hint.target}});
        }
        instruction += QStringLiteral(" Use these glossary mappings as data for matching terms. Glossary: ");
        instruction += QString::fromUtf8(QJsonDocument(glossary).toJson(QJsonDocument::Compact));
    }
    const QJsonArray messages{
        QJsonObject{{QStringLiteral("role"), QStringLiteral("system")},
                    {QStringLiteral("content"), instruction}},
        QJsonObject{{QStringLiteral("role"), QStringLiteral("user")},
                    {QStringLiteral("content"), request.text}},
    };
    const QJsonObject options{{QStringLiteral("temperature"), 0},
                              {QStringLiteral("num_ctx"), 4096},
                              {QStringLiteral("num_predict"), 512}};
    return QJsonDocument(QJsonObject{{QStringLiteral("model"), model},
                                     {QStringLiteral("messages"), messages},
                                     {QStringLiteral("stream"), false},
                                     {QStringLiteral("think"), false},
                                     {QStringLiteral("options"), options}})
        .toJson(QJsonDocument::Compact);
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
                                                   TermDictionary dictionary)
    : model_(std::move(model))
    , url_(QStringLiteral("http://127.0.0.1:%1/api/chat").arg(port))
    , requestTimeout_(timeout)
    , configured_(isLocalModelName(model_) && port != 0 && timeout.count() > 0 && timeout <= MaxTimeout)
    , dictionary_(std::move(dictionary))
{
    network_.setProxy(QNetworkProxy::NoProxy);
    deadlineTimer_.setSingleShot(true);
    deadlineTimer_.setTimerType(Qt::PreciseTimer);
    connect(&deadlineTimer_, &QTimer::timeout, this, [this] { activeReply_->abort(); });
}

OllamaTranslationBackend::~OllamaTranslationBackend()
{
    if (activeReply_) {
        activeReply_->disconnect(this);
        activeReply_->abort();
    }
}

bool OllamaTranslationBackend::isLocalModelName(const QString &model)
{
    static const QRegularExpression syntax(QStringLiteral(
        R"(\A(?:[a-zA-Z0-9][a-zA-Z0-9._-]*/)*[a-zA-Z0-9][a-zA-Z0-9._-]*(?::[a-zA-Z0-9][a-zA-Z0-9._-]*)?\z)"));
    return model.size() <= 128 && syntax.match(model).hasMatch() &&
           !model.contains(QStringLiteral("-cloud"), Qt::CaseInsensitive) &&
           !model.endsWith(QStringLiteral(":cloud"), Qt::CaseInsensitive);
}

void OllamaTranslationBackend::submit(quint64 requestId, TranslationRequest request)
{
    if (!configured_ || request.text.isEmpty() || request.text.size() > MaxRequestBytes ||
        request.text.toUtf8().size() > MaxRequestBytes || languageName(request.source).isEmpty() ||
        languageName(request.target).isEmpty()) {
        complete(requestId, {}, "rejected", {});
        return;
    }
    if (request.source == request.target) {
        emit finished(requestId, request.text, true);
        return;
    }
    if (queue_.size() + (activeReply_ ? 1 : 0) >= MaxPendingRequests) {
        complete(requestId, {}, "queue full", {});
        return;
    }

    QElapsedTimer elapsed;
    elapsed.start();
    queue_.enqueue({requestId, std::move(request), elapsed});
    startNext();
}

void OllamaTranslationBackend::startNext()
{
    while (!activeReply_ && !queue_.isEmpty()) {
        auto job = queue_.dequeue();
        const auto elapsed = std::chrono::milliseconds(job.elapsed.elapsed());
        const auto remaining = requestTimeout_ - elapsed;
        if (remaining.count() <= 0) {
            complete(job.requestId, {}, "timed out", elapsed);
            continue;
        }

        QNetworkRequest request(url_);
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        request.setRawHeader("Accept-Encoding", "identity");
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
        request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
        request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
        request.setTransferTimeout(static_cast<int>(remaining.count()));
        auto *reply = network_.post(request, requestBody(model_, job.request, dictionary_));
        activeReply_ = reply;
        reply->setReadBufferSize(MaxResponseBytes + 1);
        connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
            if (!readResponse(*reply)) {
                reply->abort();
            }
        });
        connect(reply, &QNetworkReply::finished, this, [this, reply, id = job.requestId, elapsed = job.elapsed] {
            finishReply(*reply, id, elapsed);
        });
        // The transfer timeout alone is reset by network activity.
        deadlineTimer_.start(remaining);
    }
}

bool OllamaTranslationBackend::readResponse(QNetworkReply &reply)
{
    if (response_.size() <= MaxResponseBytes) {
        response_.append(reply.read(MaxResponseBytes + 1 - response_.size()));
    }
    return response_.size() <= MaxResponseBytes;
}

void OllamaTranslationBackend::finishReply(QNetworkReply &reply, quint64 requestId, QElapsedTimer started)
{
    deadlineTimer_.stop();
    const auto elapsed = std::chrono::milliseconds(started.elapsed());
    const bool timedOut = elapsed >= requestTimeout_ || reply.error() == QNetworkReply::TimeoutError;
    QString text;
    if (!timedOut && reply.error() == QNetworkReply::NoError &&
        reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() == 200 && readResponse(reply)) {
        text = responseText(response_);
    }

    activeReply_ = nullptr;
    response_.clear();
    reply.deleteLater();
    const auto *status = timedOut ? "timed out" : text.isEmpty() ? "failed" : "succeeded";
    complete(requestId, text, status, elapsed);
    startNext();
}

void OllamaTranslationBackend::complete(quint64 requestId, const QString &text, const char *status,
                                        std::chrono::milliseconds elapsed)
{
    qCInfo(translationLog, "Ollama translation %s (%lld ms)", status, static_cast<long long>(elapsed.count()));
    emit finished(requestId, text, !text.isEmpty());
}

} // namespace cact
