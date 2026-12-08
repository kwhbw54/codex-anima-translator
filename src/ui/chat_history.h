#pragma once

#include "chat_event.h"

#include <QAbstractListModel>
#include <QList>

namespace cact {

class ChatHistory final : public QAbstractListModel {
    Q_OBJECT

public:
    static constexpr int MaxEntries = 100;

    enum Role {
        SenderRole = Qt::UserRole + 1,
        MessageRole,
        TranslationRole,
    };

    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void append(ChatEvent event, QString translation);

private:
    struct Entry {
        ChatEvent event;
        QString translation;
    };
    QList<Entry> entries_;
};

} // namespace cact
