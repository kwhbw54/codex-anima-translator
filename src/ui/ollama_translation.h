#pragma once

#include "term_dictionary.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QNetworkAccessManager>
#include <QQueue>
#include <QTimer>
#include <QUrl>

#include <chrono>

namespace cact {

class OllamaTranslationBackend final : public TranslationBackend {
public:
    static constexpr quint16 DefaultPort = 11434;
    static constexpr auto DefaultTimeout = std::chrono::milliseconds(8'000);
    static constexpr auto MaxTimeout = std::chrono::milliseconds(60'000);
    static constexpr qsizetype MaxPendingRequests = 8;
    static constexpr qsizetype MaxRequestBytes = 2 * 1024;
    static constexpr qsizetype MaxResponseBytes = 16 * 1024;

    OllamaTranslationBackend(QString model, quint16 port, std::chrono::milliseconds timeout,
                             TermDictionary dictionary = {});
    ~OllamaTranslationBackend() override;

    [[nodiscard]] static bool isLocalModelName(const QString &model);
    void submit(quint64 requestId, TranslationRequest request) override;

private:
    struct Job {
        quint64 requestId;
        TranslationRequest request;
        QElapsedTimer elapsed;
    };

    void startNext();
    bool readResponse(QNetworkReply &reply);
    void finishReply(QNetworkReply &reply, quint64 requestId, QElapsedTimer elapsed);
    void complete(quint64 requestId, const QString &text, const char *status, std::chrono::milliseconds elapsed);

    const QString model_;
    const QUrl url_;
    const std::chrono::milliseconds requestTimeout_;
    const bool configured_;
    const TermDictionary dictionary_;
    QQueue<Job> queue_;
    QByteArray response_;
    QTimer deadlineTimer_;
    QNetworkReply *activeReply_ = nullptr;
    QNetworkAccessManager network_;
};

} // namespace cact
