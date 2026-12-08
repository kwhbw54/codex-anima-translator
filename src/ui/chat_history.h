#pragma once

#include "chat_event.h"

#include <QAbstractListModel>
#include <QList>

namespace cact {

class ChatHistory final : public QAbstractListModel {
    Q_OBJECT

public:
    static constexpr int MaxEntries = 100;
    static constexpr qsizetype MaxFieldUnits = 64 * 1024;

    enum Role : int {
        SenderRole = Qt::UserRole + 1,
        MessageRole,
        TranslationRole,
        ChannelRole,
        KindRole,
        OriginRole,
    };

    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    [[nodiscard]] bool append(ChatEvent event, QString translation);

private:
    struct Entry {
        ChatEvent event;
        QString translation;
    };
    QList<Entry> entries_;
};

} // namespace cact
