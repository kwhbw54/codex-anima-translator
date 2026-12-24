#include "translation_http.h"

#include "diagnostic_log.h"

#include <QNetworkProxy>
#include <QNetworkReply>

#include <algorithm>
#include <utility>

namespace cact {

HttpTranslationBackend::HttpTranslationBackend(QNetworkRequest request, const char *provider,
                                               std::chrono::milliseconds timeout)
    : provider_(provider)
    , requestTimeout_(timeout)
{
    network_.setProxy(QNetworkProxy::NoProxy);
    setRequest(std::move(request));
    deadlineTimer_.setSingleShot(true);
    deadlineTimer_.setTimerType(Qt::PreciseTimer);
    connect(&deadlineTimer_, &QTimer::timeout, this, [this] { activeReply_->abort(); });
}

void HttpTranslationBackend::setRequest(QNetworkRequest request)
{
    request_ = std::move(request);
    request_.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request_.setRawHeader("Accept-Encoding", "identity");
    request_.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request_.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request_.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
}

HttpTranslationBackend::~HttpTranslationBackend()
{
    if (activeReply_) {
        activeReply_->disconnect(this);
        activeReply_->abort();
    }
}

void HttpTranslationBackend::submit(quint64 requestId, TranslationRequest request)
{
    if (request_.url().isEmpty() || requestTimeout_.count() <= 0 || requestTimeout_ > MaxTimeout ||
        request.text.isEmpty() || request.text.size() > MaxRequestBytes ||
        request.text.toUtf8().size() > MaxRequestBytes) {
        complete(requestId, {}, "rejected", {});
        return;
    }
    auto body = encode(request);
    if (body.isEmpty()) {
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
    const auto timeout = request.kind == TranslationRequest::Kind::Region ? MaxTimeout : requestTimeout_;
    queue_.enqueue({requestId, std::move(body), request_, elapsed, timeout});
    startNext();
}

void HttpTranslationBackend::cancel(quint64 requestId)
{
    if (activeReply_ && activeRequestId_ == requestId) {
        canceling_ = true;
        activeReply_->abort();
        return;
    }
    const auto queued = std::ranges::find(queue_, requestId, &Job::requestId);
    if (queued != queue_.end()) {
        const auto elapsed = std::chrono::milliseconds(queued->elapsed.elapsed());
        queue_.erase(queued);
        complete(requestId, {}, "canceled", elapsed);
    }
}

QNetworkReply *HttpTranslationBackend::beginWarmup(const QNetworkRequest &request, const QByteArray &body)
{
    warmingUp_ = true;
    return network_.post(request, body);
}

void HttpTranslationBackend::finishWarmup(bool ready)
{
    if (!ready) {
        // Keep routing eligible public chat to the fallback during the retry interval.
        // Local-only requests must not be held across repeated failed loads.
        const auto waiting = std::exchange(queue_, {});
        for (const auto &job : waiting) {
            complete(job.requestId, {}, "warmup failed", std::chrono::milliseconds(job.elapsed.elapsed()));
        }
        return;
    }
    warmingUp_ = false;
    startNext();
}

void HttpTranslationBackend::startNext()
{
    while (!warmingUp_ && !activeReply_ && !queue_.isEmpty()) {
        auto job = queue_.dequeue();
        const auto elapsed = std::chrono::milliseconds(job.elapsed.elapsed());
        if (job.request.rawHeader("Authorization") != request_.rawHeader("Authorization") ||
            job.request.rawHeader("x-goog-api-key") != request_.rawHeader("x-goog-api-key")) {
            complete(job.requestId, {}, "canceled after credential change", elapsed);
            continue;
        }
        const auto remaining = job.timeout - elapsed;
        if (remaining.count() <= 0) {
            complete(job.requestId, {}, "timed out", elapsed);
            continue;
        }

        job.request.setTransferTimeout(static_cast<int>(remaining.count()));
        auto *reply = network_.post(job.request, job.body);
        activeReply_ = reply;
        activeRequestId_ = job.requestId;
        reply->setReadBufferSize(responseLimit() + 1);
        connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
            if (!readResponse(*reply)) {
                reply->abort();
            }
        });
        connect(reply, &QNetworkReply::finished, this,
                [this, reply, id = job.requestId, elapsed = job.elapsed, timeout = job.timeout] {
                    finishReply(*reply, id, elapsed, timeout);
                });
        // The transfer timeout alone is reset by network activity.
        deadlineTimer_.start(remaining);
    }
}

bool HttpTranslationBackend::readResponse(QNetworkReply &reply)
{
    const auto limit = responseLimit();
    if (response_.size() <= limit) {
        response_.append(reply.read(limit + 1 - response_.size()));
    }
    return response_.size() <= limit;
}

void HttpTranslationBackend::finishReply(QNetworkReply &reply, quint64 requestId, QElapsedTimer started,
                                         std::chrono::milliseconds timeout)
{
    deadlineTimer_.stop();
    const auto elapsed = std::chrono::milliseconds(started.elapsed());
    const bool canceled = std::exchange(canceling_, false) ||
        reply.request().rawHeader("x-goog-api-key") != request_.rawHeader("x-goog-api-key");
    const bool timedOut = elapsed >= timeout || reply.error() == QNetworkReply::TimeoutError;
    const auto httpStatus = reply.attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const bool receivedResponse = !canceled && !timedOut && httpStatus > 0 && readResponse(reply);
    QString text;
    if (receivedResponse && reply.error() == QNetworkReply::NoError && httpStatus == 200) {
        text = decode(response_, reply.request());
    }
    if (text.isEmpty() && httpStatus >= 400) {
        qCInfo(activityLog, "%s HTTP status %d", provider_, httpStatus);
    }
    if (text.isEmpty() && !canceled && !timedOut && (httpStatus >= 400 || (httpStatus == 200 && receivedResponse))) {
        handleFailedResponse(reply.request(), httpStatus, receivedResponse ? response_ : QByteArray{},
                             reply.rawHeader("x-request-id"));
    }

    activeReply_ = nullptr;
    response_.clear();
    reply.deleteLater();
    const auto *status = canceled ? "canceled" : timedOut ? "timed out" : text.isEmpty() ? "failed" : "succeeded";
    complete(requestId, text, status, elapsed);
    startNext();
}

void HttpTranslationBackend::complete(quint64 requestId, const QString &text, const char *status,
                                      std::chrono::milliseconds elapsed)
{
    qCInfo(activityLog, "%s translation %s (%lld ms)", provider_, status, static_cast<long long>(elapsed.count()));
    emit finished(requestId, text, !text.isEmpty());
}

} // namespace cact
