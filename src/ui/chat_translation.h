#pragma once

#include "chat_event.h"
#include "chat_log.h"
#include "translation_backend.h"

#include <QElapsedTimer>
#include <QHash>
#include <QPersistentModelIndex>
#include <QSet>
#include <QTimer>

#include <optional>
#include <utility>

namespace cact {

class ChatHistory;
class TermDictionary;

[[nodiscard]] QString formatArchivedChat(QStringView original, QStringView saved);
[[nodiscard]] std::optional<TranslationLanguage> inferSourceLanguage(
    const QString &text, TranslationRequest::Kind kind = TranslationRequest::Kind::Standard);
[[nodiscard]] const char *translationVerificationFailure(const QString &original, TranslationLanguage source,
                                                         const QString &text, bool succeeded);

class ChatTranslation final : public QObject {
public:
    enum class Routing { Local, ChatGptOnly };
    enum class CloudRoute { OpenAiFallback, GeminiDirect, GeminiFallback };
    enum class PrivateChatScope { None, ChatGptGroups, GeminiGroups, LocalParty };

    ChatTranslation(ChatHistory &history, TranslationBackend &backend, TermDictionary *dictionary = nullptr,
                    TranslationBackend *fallback = nullptr, Routing routing = Routing::Local);

    [[nodiscard]] bool append(ChatEvent event, TranslationLanguage source);
    [[nodiscard]] bool appendReceivedChat(ChatEvent event);
    void setCloudRestoring(bool restoring);
    void setCloudRoute(CloudRoute route);
    void setLiveLocalBackend(TranslationBackend *backend);
    void setPrivateChatScope(PrivateChatScope scope);
    void retryRestoredChat();
    void retryViewedChat(QList<ChatLog::Message> messages);

private:
    struct SlangContext {
        QString cue;
        QPersistentModelIndex row;
        QElapsedTimer age;
    };

    struct Pending {
        QPersistentModelIndex index;
        TranslationLanguage source = TranslationLanguage::Japanese;
        bool allowFallback = false;
        bool allowLocalRetry = false;
        ChatLog::Location archiveLocation{};
        QString archiveOriginal;
        bool privateChat = false;
    };

    [[nodiscard]] bool allowsManagedChat(const ChatEvent &event) const;
    void waitForCloud(Pending pending);
    void bindPrimary();
    TranslationBackend &primary() const { return liveLocal_ ? *liveLocal_ : backend_; }
    void submitCloud(Pending pending, QString body);
    bool appendTranslation(ChatEvent event, TranslationLanguage source, bool allowFallback, bool allowLocalRetry = false);
    void submit(Pending pending, QString text, TranslationRequest::Kind kind = TranslationRequest::Kind::Standard);
    void finish(Pending pending, const QString &text, bool succeeded, bool fromFallback = false);
    void retryNextRestoredChat();

    ChatHistory &history_;
    TranslationBackend &backend_;
    TranslationBackend *liveLocal_ = nullptr;
    QMetaObject::Connection primaryConnection_;
    TermDictionary *const dictionary_;
    TranslationBackend *const fallback_;
    const Routing routing_;
    PrivateChatScope privateChatScope_ = PrivateChatScope::None;
    QHash<ChatChannel, SlangContext> slangContexts_;
    QHash<quint64, Pending> pending_;
    QHash<quint64, Pending> fallbackPending_;
    bool cloudRestoring_ = false;
    CloudRoute cloudRoute_ = CloudRoute::OpenAiFallback;
    QList<Pending> waitingForCloud_;
    QList<std::pair<QPersistentModelIndex, TranslationLanguage>> restoredRetries_;
    QList<ChatLog::Message> viewedRetries_;
    QSet<ChatLog::Location> triedArchiveRows_;
    QTimer restoredRetryTimer_;
};

} // namespace cact
