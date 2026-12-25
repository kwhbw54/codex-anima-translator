#include "chat_history.h"

#include "japanese_output.h"

#include <algorithm>
#include <utility>

namespace cact {

int ChatHistory::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(entries_.size());
}

QVariant ChatHistory::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.model() != this || index.row() >= entries_.size()) {
        return {};
    }

    const auto &entry = entries_.at(index.row());
    switch (static_cast<Role>(role)) {
    case SenderRole:
        return entry.event.sender;
    case MessageRole:
        return entry.event.message;
    case TranslationRole:
        return entry.translation;
    case ChannelRole:
        return static_cast<int>(entry.event.channel);
    case KindRole:
        return static_cast<int>(entry.event.kind);
    case OriginRole:
        return static_cast<int>(entry.event.origin);
    case TranslationPendingRole:
        return entry.translationState == TranslationState::Pending;
    case TranslationFailedRole:
        return entry.translationState == TranslationState::Failed;
    case OriginalOnlyRole:
        return entry.translationState == TranslationState::OriginalOnly;
    }
    return {};
}

QHash<int, QByteArray> ChatHistory::roleNames() const
{
    return {{SenderRole, "sender"}, {MessageRole, "message"}, {TranslationRole, "translation"},
            {ChannelRole, "channel"}, {KindRole, "messageKind"}, {OriginRole, "messageOrigin"},
            {TranslationPendingRole, "translationPending"}, {TranslationFailedRole, "translationFailed"},
            {OriginalOnlyRole, "originalOnly"}};
}

void ChatHistory::restoreChatLog(ChatLog &log, ArchiveFormatter formatMessage)
{
    Q_ASSERT(entries_.isEmpty() && !log_);
    log_ = &log;
    archiveFormatter_ = std::move(formatMessage);
    auto messages = log.recentPerChannel(MaxEntries);
    formatArchiveMessages(messages);
    showArchivePage(messages);
}

QList<ChatLog::Message> ChatHistory::archivePage(const ChatLog::Location &cursor, ChatLog::Direction direction,
                                               int limit, quint32 channels)
{
    if (!log_) {
        return {};
    }
    auto messages = log_->page(cursor, direction, limit, channels);
    formatArchiveMessages(messages);
    return messages;
}

void ChatHistory::formatArchiveMessages(QList<ChatLog::Message> &messages) const
{
    for (auto &message : messages) {
        // Sanitize only the displayed copy. Local shorthand rules can recover older entries.
        if (looksLikeChatCommentary(message.event.message, message.translation)) {
            message.translation.clear();
        }
        if (archiveFormatter_ && isLocalArchiveTranslationChannel(message.event.channel, message.event.origin)) {
            message.translation = archiveFormatter_(message.event.message, message.translation);
        }
    }
}

void ChatHistory::showArchivePage(const QList<ChatLog::Message> &messages)
{
    beginResetModel();
    entries_.clear();
    entries_.reserve(messages.size());
    for (const auto &message : messages) {
        const auto translation = message.translation.size() <= MaxFieldUnits ? message.translation : QString{};
        const auto state = translation.isEmpty() ? TranslationState::OriginalOnly : TranslationState::Complete;
        entries_.append({message.event, translation, state, message.location});
    }
    endResetModel();
}

bool ChatHistory::append(ChatEvent event, QString translation)
{
    return appendEntry({std::move(event), std::move(translation), TranslationState::Complete}).isValid();
}

bool ChatHistory::appendOriginal(ChatEvent event)
{
    return appendEntry({std::move(event), {}, TranslationState::OriginalOnly}).isValid();
}

QPersistentModelIndex ChatHistory::appendPending(ChatEvent event)
{
    return appendEntry({std::move(event), {}, TranslationState::Pending});
}

bool ChatHistory::startRestoredTranslation(const QModelIndex &index)
{
    if (!log_ || !index.isValid() || index.model() != this || index.row() >= entries_.size()) {
        return false;
    }
    auto &entry = entries_[index.row()];
    if (entry.translationState != TranslationState::OriginalOnly || entry.logLocation.id <= 0) {
        return false;
    }
    entry.translationState = TranslationState::Pending;
    emit dataChanged(index, index, {TranslationPendingRole, OriginalOnlyRole});
    return true;
}

ChatLog::Location ChatHistory::logLocation(const QModelIndex &index) const
{
    return index.isValid() && index.model() == this && index.row() < entries_.size()
        ? entries_.at(index.row()).logLocation : ChatLog::Location{};
}

bool ChatHistory::isArchivedUntranslated(const ChatLog::Location &location)
{
    return log_ && log_->isUntranslated(location);
}

void ChatHistory::saveArchiveTranslation(const ChatLog::Location &location, const QString &text)
{
    if (!log_ || text.isEmpty() || text.size() > MaxFieldUnits) {
        return;
    }
    log_->saveTranslation(location, text);
    applyArchiveTranslation(location, text);
    emit archiveTranslationSaved(location, text);
}

void ChatHistory::applyArchiveTranslation(const ChatLog::Location &location, const QString &text)
{
    const auto entry = std::ranges::find(entries_, location, &Entry::logLocation);
    if (entry == entries_.end() || !entry->translation.isEmpty()) {
        return;
    }
    entry->translation = text;
    entry->translationState = TranslationState::Complete;
    const auto row = index(static_cast<int>(entry - entries_.begin()), 0);
    emit dataChanged(row, row, {TranslationRole, TranslationPendingRole, TranslationFailedRole, OriginalOnlyRole});
}

void ChatHistory::finishTranslation(const QPersistentModelIndex &index, QString text, bool succeeded)
{
    if (!index.isValid() || index.model() != this || index.row() >= entries_.size()) {
        return;
    }
    auto &entry = entries_[index.row()];
    if (entry.translationState != TranslationState::Pending) {
        return;
    }

    if (succeeded && !text.isEmpty() && text.size() <= MaxFieldUnits) {
        entry.translation = std::move(text);
        entry.translationState = TranslationState::Complete;
        if (log_ && entry.logLocation.id > 0) {
            log_->saveTranslation(entry.logLocation, entry.translation);
            emit archiveTranslationSaved(entry.logLocation, entry.translation);
        }
    } else {
        entry.translationState = TranslationState::Failed;
    }
    emit dataChanged(index, index, {TranslationRole, TranslationPendingRole, TranslationFailedRole});
}

QModelIndex ChatHistory::appendEntry(Entry entry)
{
    if (entry.event.sender.size() > MaxFieldUnits || entry.event.message.size() > MaxFieldUnits ||
        entry.translation.size() > MaxFieldUnits) {
        return {};
    }
    if (log_) {
        entry.logLocation = log_->append(entry.event, entry.translation);
    }
    const auto &entries = std::as_const(entries_);
    const auto sameChannel = [&entry](const Entry &row) { return row.event.channel == entry.event.channel; };
    if (entries.size() >= MaxEntries && std::ranges::count_if(entries, sameChannel) >= MaxEntries) {
        const auto oldest = std::ranges::find_if(entries, sameChannel);
        const auto row = static_cast<int>(oldest - entries.cbegin());
        beginRemoveRows({}, row, row);
        entries_.removeAt(row);
        endRemoveRows();
    }

    const int row = rowCount();
    beginInsertRows({}, row, row);
    entries_.append(std::move(entry));
    endInsertRows();
    return index(row, 0);
}

} // namespace cact
