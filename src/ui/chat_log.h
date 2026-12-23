#pragma once

#include "chat_event.h"

#include <QDateTime>
#include <QDir>
#include <QHashFunctions>
#include <QLockFile>
#include <QSqlDatabase>
#include <QTimer>

#include <optional>

namespace cact {

class ChatLog final {
public:
    static constexpr int RetentionDays = 365;

    struct Location {
        QDate day;
        qint64 id = 0;

        bool operator==(const Location &) const = default;
        friend size_t qHash(const Location &location, size_t seed = 0) noexcept
        {
            return qHashMulti(seed, location.day, location.id);
        }
    };

    struct Message {
        ChatEvent event;
        QString translation;
        Location location;
    };

    enum class Direction { Older, Newer };

    explicit ChatLog(const QString &directory, bool includePartyGuildWhisper = false);
    ~ChatLog();

    [[nodiscard]] bool isOpen() const { return lock_.isLocked(); }
    [[nodiscard]] QList<Message> recent(int limit);
    [[nodiscard]] QList<Message> recentPerChannel(int limit);
    [[nodiscard]] QList<Message> page(const Location &cursor, Direction direction, int limit, quint32 channels);
    [[nodiscard]] Location append(const ChatEvent &event, const QString &translation,
                                  const QDateTime &received = QDateTime::currentDateTime());
    [[nodiscard]] bool isUntranslated(const Location &location);
    void saveTranslation(const Location &location, const QString &translation);

private:
    [[nodiscard]] std::optional<QString> replaceableTranslation(const Location &location);
    [[nodiscard]] bool canStore(const ChatEvent &event) const;
    [[nodiscard]] bool openDay(QDate day, bool create);
    void closeDay();
    void prune(QDate today);

    QDir directory_;
    QLockFile lock_;
    QSqlDatabase database_;
    QDate openDay_;
    QDate lastPruned_;
    QTimer retentionTimer_;
    const bool includePartyGuildWhisper_;
};

} // namespace cact
