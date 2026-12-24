#pragma once

#include "translation_backend.h"

#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QQueue>
#include <QTimer>

#include <chrono>

namespace cact {

class HttpTranslationBackend : public TranslationBackend {
public:
    static constexpr auto DefaultTimeout = std::chrono::milliseconds(8'000);
    static constexpr auto MaxTimeout = std::chrono::milliseconds(60'000);
    static constexpr qsizetype MaxPendingRequests = 8;
    static constexpr qsizetype MaxRequestBytes = 2 * 1024;
    static constexpr qsizetype MaxResponseBytes = 16 * 1024;

    ~HttpTranslationBackend() override;
    void submit(quint64 requestId, TranslationRequest request) final;
    void cancel(quint64 requestId) final;
    [[nodiscard]] bool isAvailable() const final { return !request_.url().isEmpty(); }
    [[nodiscard]] bool isWarmingUp() const final { return warmingUp_; }

protected:
    HttpTranslationBackend(QNetworkRequest request, const char *provider, std::chrono::milliseconds timeout);
    void setRequest(QNetworkRequest request);
    [[nodiscard]] const QNetworkRequest &networkRequest() const { return request_; }
    QNetworkReply *beginWarmup(const QNetworkRequest &request, const QByteArray &body);
    void finishWarmup(bool ready);

private:
    struct Job {
        quint64 requestId;
        QByteArray body;
        QNetworkRequest request;
        QElapsedTimer elapsed;
        std::chrono::milliseconds timeout;
    };

    virtual QByteArray encode(const TranslationRequest &request) const = 0;
    virtual QString decode(const QByteArray &response, const QNetworkRequest &request) const = 0;
    virtual void handleFailedResponse(const QNetworkRequest &, int, const QByteArray &, const QByteArray &) {}
    [[nodiscard]] virtual qsizetype responseLimit() const { return MaxResponseBytes; }
    void startNext();
    bool readResponse(QNetworkReply &reply);
    void finishReply(QNetworkReply &reply, quint64 requestId, QElapsedTimer started,
                     std::chrono::milliseconds timeout);
    void complete(quint64 requestId, const QString &text, const char *status, std::chrono::milliseconds elapsed);

    QNetworkRequest request_;
    const char *const provider_;
    const std::chrono::milliseconds requestTimeout_;
    QQueue<Job> queue_;
    QByteArray response_;
    QTimer deadlineTimer_;
    QNetworkReply *activeReply_ = nullptr;
    quint64 activeRequestId_ = 0;
    bool canceling_ = false;
    bool warmingUp_ = false;
    QNetworkAccessManager network_;
};

} // namespace cact
