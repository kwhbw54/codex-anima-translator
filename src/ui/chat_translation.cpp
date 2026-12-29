#include "chat_translation.h"
#include "public_screen.h"

#include "chat_history.h"
#include "chat_rules.h"
#include "diagnostic_log.h"
#include "japanese_output.h"
#include "term_dictionary.h"
#include "translation_http.h"
#include "translation_quantity.h"

#include <QChar>
#include <QRegularExpression>

#include <algorithm>
#include <chrono>
#include <functional>
#include <optional>
#include <utility>

namespace cact {
namespace {

bool isChatEmoticon(QStringView text)
{
    static const QRegularExpression face(QStringLiteral(
        R"(\A(?:[Oo0](?:[.,3]|_+)[Oo0][bB]?|[ㅇᄋᆼ](?:[.3ㅅᄉᆺㅁᄆᆷ]|_+)[ㅇᄋᆼ]|A_A|QAQ|=w=|凸+|\+[ㅁᄆᆷ]\+|\([\h\p{S}\p{P}\p{M}]+\))\z)"));
    return face.match(text.trimmed().toString()).hasMatch();
}

bool hasJapaneseWriting(const QString &text)
{
    for (const auto codePoint : text.toUcs4()) {
        const auto script = QChar::script(codePoint);
        if (script == QChar::Script_Han || script == QChar::Script_Hiragana || script == QChar::Script_Katakana) {
            return true;
        }
    }
    return false;
}

} // namespace

const char *translationVerificationFailure(const QString &original, TranslationLanguage source, const QString &text,
                                           bool succeeded)
{
    if (!succeeded || text.size() > ChatHistory::MaxFieldUnits || text.trimmed().isEmpty()) {
        return "translation service failed";
    }
    if (source != TranslationLanguage::Japanese && (!hasJapaneseWriting(text) || text.trimmed() == original.trimmed())) {
        return "unexpected writing system";
    }
    if (source != TranslationLanguage::Japanese && looksLikeChineseReply(text)) {
        return "Chinese instead of Japanese";
    }
    return nullptr;
}

std::optional<TranslationLanguage> inferSourceLanguage(const QString &text, TranslationRequest::Kind kind)
{
    if (kind != TranslationRequest::Kind::Region && isChatEmoticon(text)) {
        return std::nullopt;
    }
    bool hasHangul = false;
    bool hasLatin = false;
    bool hasCyrillic = false;
    bool hasHanOrBopomofo = false;
    bool hasKana = false;
    for (const auto codePoint : text.toUcs4()) {
        switch (QChar::script(codePoint)) {
        case QChar::Script_Hangul:
            hasHangul = true;
            break;
        case QChar::Script_Latin:
            hasLatin = true;
            break;
        case QChar::Script_Cyrillic:
            hasCyrillic = true;
            break;
        case QChar::Script_Han:
        case QChar::Script_Bopomofo:
            hasHanOrBopomofo = true;
            break;
        case QChar::Script_Hiragana:
        case QChar::Script_Katakana:
            hasKana = true;
            break;
        case QChar::Script_Common:
        case QChar::Script_Inherited:
            break;
        default:
            return std::nullopt;
        }
    }
    if (hasHangul) {
        return TranslationLanguage::Korean;
    }
    if (!hasKana && hasHanOrBopomofo) {
        // Han-only text may also be Japanese. The Chinese prompt preserves such Japanese text.
        return TranslationLanguage::Chinese;
    }
    if (hasCyrillic && (!hasKana || kind == TranslationRequest::Kind::Region)) {
        return TranslationLanguage::Russian;
    }
    if (hasLatin && (!hasKana || kind == TranslationRequest::Kind::Region)) {
        return TranslationLanguage::English;
    }
    if (kind == TranslationRequest::Kind::Region && hasHanOrBopomofo) {
        // The selected body may be Chinese even when its interface labels contain kana.
        return TranslationLanguage::Chinese;
    }
    return std::nullopt;
}

namespace {

QString publicChatBody(const QString &original)
{
    constexpr QStringView channel = u"/all";
    const auto text = QStringView(original).trimmed();
    if (text.startsWith(channel, Qt::CaseInsensitive) &&
        (text.size() == channel.size() || text.at(channel.size()).isSpace())) {
        return text.sliced(channel.size()).trimmed().toString();
    }
    return original;
}

std::optional<TranslationLanguage> sourceForArchivedChat(ChatChannel channel, MessageOrigin origin,
                                                        const QString &original)
{
    if (!isLocalArchiveTranslationChannel(channel, origin)) {
        return std::nullopt;
    }
    const auto source = inferSourceLanguage(publicChatBody(original));
    if ((channel == ChatChannel::Normal || channel == ChatChannel::Shout) && source != TranslationLanguage::Korean) {
        return std::nullopt;
    }
    return source;
}

QString translateChatShorthand(QStringView message, const QString &previous = {}, QString *matched = nullptr)
{
    const auto normalized = message.trimmed().toString().normalized(QString::NormalizationForm_KC);
    auto phrase = normalized.simplified().toCaseFolded();
    const auto &rules = chatRules();
    auto configured = rules.phrases.constFind(phrase);
    while (!phrase.isEmpty() && QStringView(u".!-~").contains(phrase.back())) {
        phrase.chop(1);
    }
    phrase = phrase.trimmed();
    if (configured == rules.phrases.cend()) {
        configured = rules.phrases.constFind(phrase);
    }
    if (configured != rules.phrases.cend()) {
        return normalized.contains(u'!') && !configured->exclamation.isEmpty() ? configured->exclamation : configured->japanese;
    }
    if (auto configuredPattern = rules.translatePattern(normalized); !configuredPattern.isEmpty()) {
        return configuredPattern;
    }

    return rules.translateSlang(message, previous, matched);
}

} // namespace

QString formatArchivedChat(QStringView original, QStringView saved)
{
    if (!saved.isEmpty()) {
        return saved.toString();
    }
    return translateChatShorthand(publicChatBody(original.toString()));
}

ChatTranslation::ChatTranslation(ChatHistory &history, TranslationBackend &backend, TermDictionary *dictionary,
                                 TranslationBackend *fallback, Routing routing)
    : history_(history)
    , backend_(backend)
    , dictionary_(dictionary)
    , fallback_(fallback)
    , routing_(routing)
{
    bindPrimary();
    if (fallback_) {
        connect(fallback_, &TranslationBackend::finished, this,
                [this](quint64 requestId, const QString &text, bool succeeded) {
                    finish(fallbackPending_.take(requestId), text, succeeded, true);
                });
    }
    restoredRetryTimer_.setInterval(std::chrono::milliseconds(500));
    connect(&restoredRetryTimer_, &QTimer::timeout, this, &ChatTranslation::retryNextRestoredChat);
}

void ChatTranslation::bindPrimary()
{
    primaryConnection_ = connect(&primary(), &TranslationBackend::finished, this,
        [this](quint64 id, const QString &text, bool ok) { finish(pending_.take(id), text, ok); });
}

void ChatTranslation::setLiveLocalBackend(TranslationBackend *backend)
{
    if (liveLocal_ == backend) {
        return;
    }
    // Switching never replays chat to the other provider. Cancel queued work before the active job.
    disconnect(primaryConnection_);
    const auto discard = [this](TranslationBackend &service, QHash<quint64, Pending> &requests) {
        auto ids = requests.keys();
        std::ranges::sort(ids, std::greater{});
        for (auto id : ids) {
            const auto pending = requests.take(id);
            service.cancel(id);
            history_.finishTranslation(pending.index, {}, false);
        }
    };
    discard(primary(), pending_);
    if (fallback_) {
        discard(*fallback_, fallbackPending_);
    }
    for (const auto &waiting : waitingForCloud_) {
        history_.finishTranslation(waiting.index, {}, false);
    }
    waitingForCloud_.clear();
    restoredRetryTimer_.stop();
    restoredRetries_.clear();
    viewedRetries_.clear();
    liveLocal_ = backend;
    bindPrimary();
}

bool ChatTranslation::append(ChatEvent event, TranslationLanguage source)
{
    return appendTranslation(std::move(event), source, false);
}

bool ChatTranslation::allowsManagedChat(const ChatEvent &event) const
{
    if (isScreenNotice(event)) {
        return true;
    }
    if (event.kind != MessageKind::Chat) {
        return false;
    }
    if (isPublicChatChannel(event.channel)) {
        return routing_ == Routing::Local || liveLocal_ || event.origin == MessageOrigin::Server ||
               event.origin == MessageOrigin::Synthetic ||
               (event.origin == MessageOrigin::PublicScreen && event.channel == ChatChannel::Normal);
    }
    if (event.origin != MessageOrigin::Server) {
        return false;
    }
    return event.channel == ChatChannel::Party || event.channel == ChatChannel::Guild ||
           event.channel == ChatChannel::Whisper || event.isReceivedMiniChat();
}

bool ChatTranslation::selected(ChatChannel channel) const
{
    const auto index = static_cast<unsigned>(channel);
    return index < static_cast<unsigned>(ChatChannel::Mail) && (channels_ & (quint32{1} << index));
}

void ChatTranslation::setTranslationChannels(quint32 channels)
{
    if (channels_ == channels) {
        return;
    }
    channels_ = channels;
    qCInfo(activityLog, "Overlay translation channels=0x%x normal=%d shout=%d world=%d party=%d guild=%d whisper=%d private=%d announcement=%d",
           channels_, selected(ChatChannel::Normal), selected(ChatChannel::Shout), selected(ChatChannel::World),
           selected(ChatChannel::Party), selected(ChatChannel::Guild), selected(ChatChannel::Whisper), selected(ChatChannel::Private),
           selected(ChatChannel::Announcement));
    cancelExcludedRequests();
}

void ChatTranslation::cancelExcludedRequests()
{
    // Drop queued jobs before aborting the active one, which can dispatch its successor.
    const auto cancel = [this](TranslationBackend &backend, auto &jobs) {
        auto ids = jobs.keys();
        std::ranges::sort(ids, std::greater{});
        for (const auto id : ids) {
            const auto it = jobs.constFind(id);
            if (it == jobs.cend() || selected(it->channel)) {
                continue;
            }
            const auto pending = jobs.take(id);
            backend.cancel(id);
            history_.finishTranslation(pending.index, {}, false);
        }
    };
    cancel(primary(), pending_);
    if (fallback_) {
        cancel(*fallback_, fallbackPending_);
    }
    waitingForCloud_.removeIf([this](const Pending &pending) {
        if (selected(pending.channel)) {
            return false;
        }
        history_.finishTranslation(pending.index, {}, false);
        return true;
    });
}

bool ChatTranslation::appendTranslation(ChatEvent event, TranslationLanguage source, bool allowFallback,
                                        bool allowLocalRetry)
{
    const bool cloudOnly = !liveLocal_ && routing_ == Routing::ChatGptOnly;
    const bool waitForSession = cloudOnly && cloudRestoring_;
    if (!selected(event.channel) || ((cloudOnly || liveLocal_) && !allowsManagedChat(event))) {
        return history_.appendOriginal(std::move(event));
    }
    if (cloudOnly && !waitForSession && !backend_.isAvailable()) {
        qCInfo(activityLog, "Chat translation skipped reason=unavailable");
        return history_.appendOriginal(std::move(event));
    }
    const auto channel = event.channel;
    auto text = event.message;
    const auto index = history_.appendPending(std::move(event));
    if (!index.isValid()) {
        return false;
    }
    if (pending_.size() + fallbackPending_.size() + waitingForCloud_.size() >= ChatHistory::MaxEntries) {
        qCInfo(activityLog, "Chat translation skipped (history request limit)");
        history_.finishTranslation(index, {}, false);
        return true;
    }

    Pending pending{index, source, !liveLocal_ && allowFallback, !liveLocal_ && allowLocalRetry};
    pending.channel = channel;
    const bool useCloudDuringLoad = primary().isWarmingUp() && fallback_ &&
        (cloudRestoring_ || fallback_->isAvailable());
    if (pending.allowFallback && (cloudRoute_ == CloudRoute::GeminiDirect || useCloudDuringLoad)) {
        pending.allowLocalRetry = false;
        submitCloud(std::move(pending), publicChatBody(text));
    } else if (waitForSession) {
        waitForCloud(std::move(pending));
    } else {
        submit(std::move(pending), std::move(text));
    }
    return true;
}

void ChatTranslation::submit(Pending pending, QString text, TranslationRequest::Kind kind)
{
    if (!primary().isAvailable()) {
        finish(std::move(pending), {}, false);
        return;
    }
    const auto requestId = primary().reserveRequestId();
    const auto source = pending.source;
    pending_.insert(requestId, std::move(pending));
    primary().submit(requestId, {publicChatBody(text), source, TranslationLanguage::Japanese, kind});
}

void ChatTranslation::waitForCloud(Pending pending)
{
    waitingForCloud_.removeIf([](const auto &entry) { return !entry.index.isValid(); });
    if (waitingForCloud_.size() >= HttpTranslationBackend::MaxPendingRequests) {
        qCInfo(activityLog, "Chat translation skipped (credential wait limit)");
        history_.finishTranslation(pending.index, {}, false);
        return;
    }
    qCInfo(activityLog, "Waiting for translation credentials");
    waitingForCloud_.append(std::move(pending));
}

void ChatTranslation::setCloudRoute(CloudRoute route)
{
    // Switching keys can change the destination even when the route stays the same.
    cloudRoute_ = route;
    for (auto &pending : pending_) {
        pending.allowFallback = false;
    }
    for (auto &pending : fallbackPending_) {
        pending.allowLocalRetry = false;
    }
    const auto waiting = std::exchange(waitingForCloud_, {});
    for (const auto &pending : waiting) {
        history_.finishTranslation(pending.index, {}, false);
    }
}

void ChatTranslation::submitCloud(Pending pending, QString body)
{
    if (cloudRestoring_) {
        waitForCloud(std::move(pending));
        return;
    }
    if (!fallback_ || !fallback_->isAvailable()) {
        history_.finishTranslation(pending.index, {}, false);
        return;
    }
    const auto id = fallback_->reserveRequestId();
    const auto source = pending.source;
    // Preserve the one local retry only if the local model already responded.
    // A retry must never send the same message to the cloud twice.
    pending.allowFallback = false;
    fallbackPending_.insert(id, std::move(pending));
    fallback_->submit(id, {std::move(body), source, TranslationLanguage::Japanese});
}

void ChatTranslation::setCloudRestoring(bool restoring)
{
    if (cloudRestoring_ == restoring) {
        return;
    }
    cloudRestoring_ = restoring;
    if (!restoring) {
        // Re-check availability and row lifetime after automatic credential restoration.
        auto waiting = std::exchange(waitingForCloud_, {});
        for (auto &pending : waiting) {
            if (!pending.index.isValid() || !pending.index.data(ChatHistory::TranslationPendingRole).toBool()) {
                continue;
            }
            auto original = pending.index.data(ChatHistory::MessageRole).toString();
            if (routing_ == Routing::ChatGptOnly) {
                submit(std::move(pending), std::move(original));
            } else if (cloudRoute_ == CloudRoute::GeminiDirect || (fallback_ && fallback_->isAvailable())) {
                submitCloud(std::move(pending), publicChatBody(original));
            } else if (pending.allowLocalRetry) {
                pending.allowLocalRetry = false;
                submit(std::move(pending), std::move(original), TranslationRequest::Kind::KoreanChatRetry);
            } else {
                finish(std::move(pending), {}, false);
            }
        }
    }
}

void ChatTranslation::retryRestoredChat()
{
    if (liveLocal_ || routing_ == Routing::ChatGptOnly || !backend_.isAvailable()) {
        return;
    }
    constexpr qsizetype retryLimit = 16;
    for (int row = history_.rowCount() - 1; row >= 0 && restoredRetries_.size() < retryLimit; --row) {
        const auto index = history_.index(row, 0);
        if (!index.data(ChatHistory::OriginalOnlyRole).toBool()) {
            continue;
        }
        const auto channel = static_cast<ChatChannel>(index.data(ChatHistory::ChannelRole).toInt());
        const auto origin = static_cast<MessageOrigin>(index.data(ChatHistory::OriginRole).toInt());
        if (!selected(channel)) {
            continue;
        }
        if (const auto source = sourceForArchivedChat(channel, origin, index.data(ChatHistory::MessageRole).toString())) {
            restoredRetries_.append({index, *source});
        }
    }
    if (!restoredRetries_.isEmpty()) {
        restoredRetryTimer_.start();
    }
}

void ChatTranslation::retryViewedChat(QList<ChatLog::Message> messages)
{
    if (liveLocal_ || routing_ == Routing::ChatGptOnly || !backend_.isAvailable()) {
        return;
    }
    viewedRetries_ = std::move(messages);
    if (!viewedRetries_.isEmpty() && !restoredRetryTimer_.isActive()) {
        restoredRetryTimer_.start();
    }
}

void ChatTranslation::retryNextRestoredChat()
{
    if (primary().isWarmingUp() || !pending_.isEmpty() || !fallbackPending_.isEmpty()) {
        return;
    }
    while (!viewedRetries_.isEmpty()) {
        auto message = viewedRetries_.takeFirst();
        if (!selected(message.event.channel) || !message.translation.isEmpty() || triedArchiveRows_.contains(message.location)) {
            continue;
        }
        const auto source = sourceForArchivedChat(message.event.channel, message.event.origin, message.event.message);
        if (!source || !history_.isArchivedUntranslated(message.location)) {
            continue;
        }
        triedArchiveRows_.insert(message.location);
        auto original = std::move(message.event.message);
        submit({{}, *source, false, *source == TranslationLanguage::Korean, message.location, original, message.event.channel}, original);
        return;
    }
    while (!restoredRetries_.isEmpty()) {
        const auto [index, source] = restoredRetries_.takeFirst();
        const auto channel = static_cast<ChatChannel>(index.data(ChatHistory::ChannelRole).toInt());
        if (!selected(channel)) {
            continue;
        }
        const auto location = history_.logLocation(index);
        if (!triedArchiveRows_.contains(location) && history_.startRestoredTranslation(index)) {
            triedArchiveRows_.insert(location);
            const auto original = index.data(ChatHistory::MessageRole).toString();
            submit({index, source, false, source == TranslationLanguage::Korean, location, original, channel}, original);
            break;
        }
    }
    if (restoredRetries_.isEmpty()) {
        restoredRetryTimer_.stop();
    }
}

void ChatTranslation::finish(Pending pending, const QString &text, bool succeeded, bool fromFallback)
{
    // An evicted row no longer needs translation or another request.
    const bool archived = pending.archiveLocation.id > 0;
    if (!archived && !pending.index.isValid()) {
        return;
    }
    auto original = archived ? pending.archiveOriginal : pending.index.data(ChatHistory::MessageRole).toString();
    auto body = publicChatBody(original);
    const auto *failure = translationVerificationFailure(body, pending.source, text, succeeded);
    if (!failure && looksLikeChatCommentary(body, text)) {
        failure = "translation commentary";
    }
    const auto *route = cloudRoute_ == CloudRoute::GeminiDirect ? " via Gemini" :
        cloudRoute_ == CloudRoute::GeminiFallback ? " after Gemini fallback" : " after OpenAI fallback";
    if (failure && pending.allowFallback && fallback_ && (cloudRestoring_ || fallback_->isAvailable())) {
        pending.allowLocalRetry = pending.allowLocalRetry && succeeded;
        qCInfo(activityLog, "Trying %s fallback (%s)", cloudRoute_ == CloudRoute::GeminiFallback ? "Gemini" : "OpenAI", failure);
        submitCloud(std::move(pending), std::move(body));
        return;
    }
    if (failure && pending.allowLocalRetry && succeeded) {
        pending.allowLocalRetry = false;
        qCInfo(activityLog, "Retrying Korean chat locally (%s)%s", failure, fromFallback ? route : "");
        submit(std::move(pending), std::move(original), TranslationRequest::Kind::KoreanChatRetry);
        return;
    }
    if (failure) {
        qCInfo(activityLog, "Showing original chat (%s)%s", failure, fromFallback ? route : "");
    } else {
        qCInfo(activityLog, "Chat translation accepted%s", fromFallback ? route : "");
    }
    // Quantity checks are diagnostic only. They must never suppress or rewrite a model response.
    if (!failure && checkTranslationQuantities(body, pending.source, text) == QuantityCheck::Mismatch) {
        qCWarning(activityLog, "Possible quantity mismatch in displayed chat translation");
    }
    auto translated = failure ? QString{} : text;
    if (archived && !failure) {
        history_.saveArchiveTranslation(pending.archiveLocation, translated);
    } else {
        history_.finishTranslation(pending.index, std::move(translated), !failure);
    }
}

bool ChatTranslation::appendReceivedChat(ChatEvent event)
{
    // Never let excluded speakers reach history, conversation context or a translation backend.
    if (event.channel == ChatChannel::Normal &&
        (event.speaker == SpeakerKind::Npc || event.speaker == SpeakerKind::Anima ||
         (event.origin == MessageOrigin::Server && event.speaker != SpeakerKind::Player))) {
        return false;
    }
    // Consume the previous cue even if this line has to be shown verbatim.
    auto previous = slangContexts_.take(event.channel);
    const bool notice = isScreenNotice(event);
    const bool publicChat = isPublicChatChannel(event.channel) || notice;
    if (!selected(event.channel)) {
        qCInfo(activityLog, "Chat translation skipped reason=overlay_filter");
        return history_.appendOriginal(std::move(event));
    }
    if (!allowsManagedChat(event)) {
        return history_.appendOriginal(std::move(event));
    }
    const bool fromPacket = event.origin == MessageOrigin::Server;
    const auto body = publicChatBody(event.message);
    const auto *channelLabel = publicChat ? "Public" : "Private";
    qCInfo(activityLog, "%s chat received", channelLabel);
    const bool conversational = (isPublicChatChannel(event.channel) || event.channel == ChatChannel::Party ||
                                 event.channel == ChatChannel::Guild) && !event.sender.trimmed().isEmpty();
    if (!conversational || !previous.row.isValid() || previous.age.hasExpired(20000) ||
        previous.row.data(ChatHistory::OriginRole).toInt() != static_cast<int>(event.origin) ||
        previous.row.data(ChatHistory::SenderRole).toString() == event.sender) {
        previous.cue.clear();
    }
    QString matched;
    if (auto shorthand = translateChatShorthand(body, previous.cue, &matched); !shorthand.isEmpty()) {
        qCInfo(activityLog, "Chat translated by shorthand rule");
        const auto channel = event.channel;
        const bool appended = history_.append(std::move(event), std::move(shorthand));
        if (appended && conversational && !matched.isEmpty()) {
            auto &recent = slangContexts_[channel];
            recent.cue = std::move(matched);
            recent.row = history_.index(history_.rowCount() - 1, 0);
            recent.age.start();
        }
        return appended;
    }
    if (publicChat && fromPacket && dictionary_) {
        dictionary_->observePublicDungeonAlias(body);
    }
    if (const auto source = inferSourceLanguage(body)) {
        const auto language = *source == TranslationLanguage::Chinese ? "zh" : *source == TranslationLanguage::Russian ? "ru" :
            *source == TranslationLanguage::Korean ? "ko" : "latin";
        qCInfo(activityLog, "%s chat source language (%s)", channelLabel, language);
        const bool allowFallback = routing_ == Routing::Local &&
            (fromPacket || event.origin == MessageOrigin::Unverified || event.origin == MessageOrigin::PublicScreen);
        const bool allowLocalRetry = routing_ == Routing::Local && *source == TranslationLanguage::Korean;
        return appendTranslation(std::move(event), *source, allowFallback, allowLocalRetry);
    }
    qCInfo(activityLog, "Showing original chat (no supported source language)");
    return history_.appendOriginal(std::move(event));
}

} // namespace cact
