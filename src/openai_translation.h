#pragma once

#include "translation_http.h"

namespace cact {

class TermDictionary;

class OpenAiTranslationBackend final : public HttpTranslationBackend {
    Q_OBJECT

public:
    enum class PlanPauseReason { Authentication, Permission, AccessDenied, UsageLimit };
    Q_ENUM(PlanPauseReason)

    explicit OpenAiTranslationBackend(QByteArray apiKey,
        QUrl endpoint = QUrl(QStringLiteral("https://api.openai.com/v1/responses")),
        std::chrono::milliseconds timeout = DefaultTimeout);

    [[nodiscard]] static bool isValidApiKey(QByteArrayView key);
    [[nodiscard]] static bool isChatGptModelName(const QString &model);
    [[nodiscard]] bool setApiKey(const QByteArray &key);
    [[nodiscard]] bool setChatGptSession(const QByteArray &accessToken, const QString &model);
    [[nodiscard]] bool setChatGptModel(const QString &model);
    void setDictionary(const TermDictionary &dictionary) { dictionary_ = &dictionary; }
    void clearCredential();
    [[nodiscard]] bool usesApiKey() const { return isAvailable() && !useChatGptPlan_; }

signals:
    void planPaused(int httpStatus, PlanPauseReason reason);

private:
    QByteArray encode(const TranslationRequest &request) const override;
    QString decode(const QByteArray &response, const QNetworkRequest &request) const override;
    void handleFailedResponse(const QNetworkRequest &request, int httpStatus, const QByteArray &response,
                              const QByteArray &requestId) override;
    [[nodiscard]] qsizetype responseLimit() const override { return 256 * 1024; }

    const QUrl endpoint_;
    const TermDictionary *dictionary_ = nullptr;
    QString model_ = QStringLiteral("gpt-6-luna");
    bool useChatGptPlan_ = false;
};

} // namespace cact
