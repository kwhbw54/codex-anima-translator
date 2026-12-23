#pragma once

#include "chat_log.h"

#include <QAbstractListModel>
#include <QList>

#include <functional>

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
        TranslationPendingRole,
        TranslationFailedRole,
        OriginalOnlyRole,
    };

    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    using ArchiveFormatter = std::function<QString(QStringView, QStringView)>;
    void restoreChatLog(ChatLog &log, ArchiveFormatter formatMessage = {});
    [[nodiscard]] QList<ChatLog::Message> archivePage(const ChatLog::Location &cursor, ChatLog::Direction direction,
                                                     int limit, quint32 channels);
    void showArchivePage(const QList<ChatLog::Message> &messages);
    [[nodiscard]] bool append(ChatEvent event, QString translation);
    [[nodiscard]] bool appendOriginal(ChatEvent event);
    [[nodiscard]] QPersistentModelIndex appendPending(ChatEvent event);
    [[nodiscard]] bool startRestoredTranslation(const QModelIndex &index);
    [[nodiscard]] ChatLog::Location logLocation(const QModelIndex &index) const;
    [[nodiscard]] bool isArchivedUntranslated(const ChatLog::Location &location);
    void finishTranslation(const QPersistentModelIndex &index, QString text, bool succeeded);
    void saveArchiveTranslation(const ChatLog::Location &location, const QString &text);
    void applyArchiveTranslation(const ChatLog::Location &location, const QString &text);

signals:
    void archiveTranslationSaved(const cact::ChatLog::Location &location, const QString &translation);

private:
    enum class TranslationState { Complete, Pending, Failed, OriginalOnly };

    struct Entry {
        ChatEvent event;
        QString translation;
        TranslationState translationState;
        ChatLog::Location logLocation{};
    };

    void formatArchiveMessages(QList<ChatLog::Message> &messages) const;
    [[nodiscard]] QModelIndex appendEntry(Entry entry);

    QList<Entry> entries_;
    ChatLog *log_ = nullptr;
    ArchiveFormatter archiveFormatter_;
};

} // namespace cact
