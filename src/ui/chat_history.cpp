#include "chat_history.h"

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
    if (entries_.size() == MaxEntries) {
        beginRemoveRows({}, 0, 0);
        entries_.removeFirst();
        endRemoveRows();
    }

    const int row = rowCount();
    beginInsertRows({}, row, row);
    entries_.append(std::move(entry));
    endInsertRows();
    return index(row, 0);
}

} // namespace cact
