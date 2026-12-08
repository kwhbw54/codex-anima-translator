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
    switch (role) {
    case SenderRole:
        return entry.event.sender;
    case MessageRole:
        return entry.event.message;
    case TranslationRole:
        return entry.translation;
    default:
        return {};
    }
}

QHash<int, QByteArray> ChatHistory::roleNames() const
{
    return {{SenderRole, "sender"}, {MessageRole, "message"}, {TranslationRole, "translation"}};
}

void ChatHistory::append(ChatEvent event, QString translation)
{
    if (entries_.size() == MaxEntries) {
        beginRemoveRows({}, 0, 0);
        entries_.removeFirst();
        endRemoveRows();
    }

    const int row = rowCount();
    beginInsertRows({}, row, row);
    entries_.append(Entry{std::move(event), std::move(translation)});
    endInsertRows();
}

} // namespace cact
