#include "openai_translation.h"

#include "diagnostic_log.h"
#include "cloud_translation_prompt.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>
#include <optional>
#include <utility>

namespace cact {
namespace {

bool isBearer(QByteArrayView value, qsizetype maximum)
{
    return !value.isEmpty() && value.size() <= maximum &&
        std::ranges::all_of(value, [](char ch) { return ch > ' ' && ch <= '~'; });
}

QNetworkRequest responsesRequest(const QUrl &endpoint, const QByteArray &credential, bool streaming = false)
{
    // The production command line uses the fixed HTTPS URL. Loopback lets tests inspect the HTTP contract.
    const bool loopback = endpoint.scheme() == QStringLiteral("http") &&
        endpoint.host() == QStringLiteral("127.0.0.1") && endpoint.port() > 0 &&
        endpoint.path() == QStringLiteral("/v1/responses") && endpoint.userInfo().isEmpty() &&
        !endpoint.hasQuery() && !endpoint.hasFragment();
    if (!isBearer(credential, streaming ? 16384 : 2048) ||
        (!loopback && endpoint != QUrl(QStringLiteral("https://api.openai.com/v1/responses")))) {
        return {};
    }
    QNetworkRequest request(endpoint);
    request.setRawHeader("Authorization", QByteArrayLiteral("Bearer ") + credential);
    if (streaming) {
        request.setRawHeader("Accept", "text/event-stream");
    }
    return request;
}

QString errorCode(const QJsonValue &error)
{
    return error.isObject() ? error.toObject().value("code").toString() : error.toString();
}

struct StreamReply {
    QJsonObject completed;
    QString failureCode;
};

StreamReply parseStream(const QByteArray &stream)
{
    StreamReply result;
    QByteArray data;
    for (const auto &rawLine : stream.split('\n')) {
        const auto line = rawLine.endsWith('\r') ? rawLine.chopped(1) : rawLine;
        if (line.startsWith("data:")) {
            if (!data.isEmpty()) {
                data += '\n';
            }
            data += line.mid(5).trimmed();
        } else if (line.isEmpty() && !data.isEmpty()) {
            const auto event = QJsonDocument::fromJson(data).object();
            data.clear();
            const auto type = event.value("type").toString();
            if (type == u"response.completed") {
                result.completed = event.value("response").toObject();
            } else if (type == u"response.failed") {
                return {{}, errorCode(event.value("response").toObject().value("error"))};
            } else if (type == u"error") {
                const auto directCode = event.value("code").toString();
                return {{}, directCode.isEmpty() ? errorCode(event.value("error")) : directCode};
            } else if (type == u"response.incomplete") {
                return {};
            }
        }
    }
    return result;
}

std::optional<OpenAiTranslationBackend::PlanPauseReason> planPauseReason(int status, QStringView code)
{
    using enum OpenAiTranslationBackend::PlanPauseReason;
    if (code == u"subscription_sharing_user_not_eligible" || code == u"chatpass_v2_scope_not_authorized" ||
        code == u"chatpass_v2_invalid_authorization_context") {
        return Permission;
    }
    if (code == u"subscription_sharing_invalid_user" || code == u"invalid_token" || status == 401) {
        return Authentication;
    }
    if (code == u"subscription_sharing_usage_limit_exceeded" || status == 429) {
        return UsageLimit;
    }
    if (code == u"subscription_sharing_route_not_supported" || status == 403) {
        return AccessDenied;
    }
    return std::nullopt;
}

} // namespace

OpenAiTranslationBackend::OpenAiTranslationBackend(QByteArray apiKey, QUrl endpoint,
                                                   std::chrono::milliseconds timeout)
    : HttpTranslationBackend(responsesRequest(endpoint, apiKey), "OpenAI", timeout)
    , endpoint_(std::move(endpoint))
{
}

bool OpenAiTranslationBackend::isValidApiKey(QByteArrayView key)
{
    return isBearer(key, 2048);
}

bool OpenAiTranslationBackend::setApiKey(const QByteArray &key)
{
    auto request = responsesRequest(endpoint_, key);
    if (request.url().isEmpty()) {
        return false;
    }
    model_ = QStringLiteral("gpt-6-luna");
    useChatGptPlan_ = false;
    setRequest(std::move(request));
    return true;
}

bool OpenAiTranslationBackend::setChatGptSession(const QByteArray &accessToken, const QString &model)
{
    auto request = responsesRequest(endpoint_, accessToken, true);
    if (request.url().isEmpty() || !isChatGptModelName(model)) {
        return false;
    }
    model_ = model;
    useChatGptPlan_ = true;
    setRequest(std::move(request));
    return true;
}

bool OpenAiTranslationBackend::isChatGptModelName(const QString &model)
{
    static const QRegularExpression modelName(QStringLiteral(R"(\A[a-zA-Z0-9][a-zA-Z0-9_.-]{0,127}\z)"));
    return modelName.match(model).hasMatch();
}

bool OpenAiTranslationBackend::setChatGptModel(const QString &model)
{
    if (!isAvailable() || !useChatGptPlan_ || !isChatGptModelName(model)) {
        return false;
    }
    model_ = model;
    return true;
}

void OpenAiTranslationBackend::clearCredential()
{
    setRequest({});
}

QByteArray OpenAiTranslationBackend::encode(const TranslationRequest &request) const
{
    const auto instructions = cloudTranslationInstructions(request, dictionary_);
    if (instructions.isEmpty()) {
        return {};
    }
    QJsonObject body{
        {QStringLiteral("model"), model_},
        {QStringLiteral("instructions"), instructions},
        {QStringLiteral("store"), false},
    };
    if (useChatGptPlan_) {
        body.insert("input", QJsonArray{QJsonObject{{"role", "user"}, {"content", request.text}}});
        body.insert("stream", true);
        if (model_ == u"gpt-6.2-sol" || model_ == u"gpt-6.1-sol") {
            body.insert("reasoning", QJsonObject{{"effort", "low"}});
        }
    } else {
        body.insert("input", request.text);
        body.insert("max_output_tokens", 512);
        body.insert("reasoning", QJsonObject{{"effort", "none"}});
    }
    return QJsonDocument(body).toJson(QJsonDocument::Compact);
}

QString OpenAiTranslationBackend::decode(const QByteArray &response, const QNetworkRequest &request) const
{
    const auto object = request.rawHeader("Accept") == "text/event-stream" ? parseStream(response).completed
                                                                           : QJsonDocument::fromJson(response).object();
    if (object.value(QStringLiteral("status")) != QStringLiteral("completed")) {
        return {};
    }
    QString result;
    const auto output = object.value(QStringLiteral("output")).toArray();
    for (const auto &value : output) {
        const auto item = value.toObject();
        const auto type = item.value(QStringLiteral("type"));
        if (type == QStringLiteral("reasoning")) {
            continue;
        }
        if (type != QStringLiteral("message") || item.value(QStringLiteral("role")) != QStringLiteral("assistant") ||
            item.value(QStringLiteral("status")) != QStringLiteral("completed")) {
            return {};
        }
        if (item.value("phase").toString() == u"commentary") {
            continue;
        }
        const auto content = item.value(QStringLiteral("content")).toArray();
        for (const auto &part : content) {
            const auto text = part.toObject();
            if (text.value(QStringLiteral("type")) != QStringLiteral("output_text")) {
                return {};
            }
            result += text.value(QStringLiteral("text")).toString();
        }
    }
    return result.trimmed();
}

void OpenAiTranslationBackend::handleFailedResponse(const QNetworkRequest &request, int httpStatus,
                                                    const QByteArray &response, const QByteArray &requestId)
{
    if (request.rawHeader("Accept") != "text/event-stream") {
        return;
    }
    const auto code = httpStatus == 200 ? parseStream(response).failureCode
                                       : errorCode(QJsonDocument::fromJson(response).object().value("error"));
    static const QRegularExpression safeCode(QStringLiteral(R"(\A[a-z][a-z0-9_]{0,95}\z)"));
    static const QRegularExpression safeRequestId(QStringLiteral(R"(\A[a-zA-Z0-9_-]{1,128}\z)"));
    const auto id = QString::fromLatin1(requestId);
    QJsonObject diagnostic{{"stage", "inference"}, {"http_status", httpStatus}, {"response_bytes", response.size()}};
    if (safeCode.match(code).hasMatch()) {
        diagnostic.insert("error_code", code);
    }
    if (safeRequestId.match(id).hasMatch()) {
        diagnostic.insert("request_id", id);
    }
    qCWarning(openAiDiagnosticLog, "ChatGPT response error %s", QJsonDocument(diagnostic).toJson(QJsonDocument::Compact).constData());
    if (request.rawHeader("Authorization") != networkRequest().rawHeader("Authorization")) {
        return;
    }
    if (const auto reason = planPauseReason(httpStatus, code)) {
        clearCredential();
        emit planPaused(httpStatus, *reason);
    }
}

} // namespace cact
