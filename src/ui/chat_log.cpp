#include "chat_log.h"

#include "diagnostic_log.h"
#include "japanese_output.h"
#include "packet_chat.h"

#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSqlQuery>
#include <QUuid>
#include <QVariant>

#include <algorithm>
#include <chrono>
#include <utility>

namespace cact {
namespace {

constexpr auto FilePermissions = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
constexpr auto DirectoryPermissions = FilePermissions | QFileDevice::ExeOwner;

QString fileName(QDate day)
{
    return QStringLiteral("chat-%1.sqlite3").arg(day.toString(Qt::ISODate));
}

QDate firstRetainedDay(QDate today)
{
    return today.addDays(1 - ChatLog::RetentionDays);
}

bool isGroupOrWhisper(ChatChannel channel)
{
    return channel == ChatChannel::Party || channel == ChatChannel::Guild || channel == ChatChannel::Whisper;
}

bool needsJapaneseRetry(ChatChannel channel, const QString &original, const QString &translated)
{
    // Existing local retries support Korean public chat. Do not reprocess
    // private logs, Japanese originals or deliberate copies of the original.
    static const QRegularExpression hangul(QStringLiteral(R"(\p{sc=Hangul})"));
    return isPublicChatChannel(channel) && !translated.isEmpty() && original != translated &&
           hangul.match(original).hasMatch() && looksLikeChineseReply(translated);
}

constexpr ChatChannel HistoryChannels[]{ChatChannel::Normal, ChatChannel::Shout, ChatChannel::World,
                                        ChatChannel::Party, ChatChannel::Guild, ChatChannel::Whisper, ChatChannel::Private};

} // namespace

ChatLog::ChatLog(const QString &directory, bool includePartyGuildWhisper)
    : directory_(directory)
    , lock_(directory_.filePath(QStringLiteral("chat-history.lock")))
    , includePartyGuildWhisper_(includePartyGuildWhisper)
{
    lock_.setStaleLockTime(0);
    if (directory.isEmpty() || QFileInfo(directory).isSymLink() || !directory_.mkpath(QStringLiteral(".")) ||
        !QFile::setPermissions(directory, DirectoryPermissions) ||
        !QSqlDatabase::isDriverAvailable(QStringLiteral("QSQLITE")) || !lock_.tryLock(0)) {
        qCWarning(activityLog, "Local chat history unavailable");
        return;
    }
    database_ = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QUuid::createUuid().toString());
    // Allow a concurrent short history read to finish without a long GUI stall.
    database_.setConnectOptions(QStringLiteral("QSQLITE_BUSY_TIMEOUT=10"));
    prune(QDate::currentDate());
    QObject::connect(&retentionTimer_, &QTimer::timeout, &retentionTimer_, [this] { prune(QDate::currentDate()); });
    retentionTimer_.start(std::chrono::hours(1));
}

ChatLog::~ChatLog()
{
    if (database_.isValid()) {
        closeDay();
        const auto name = database_.connectionName();
        database_ = {};
        QSqlDatabase::removeDatabase(name);
    }
}

bool ChatLog::openDay(QDate day, bool create)
{
    if (!isOpen() || !day.isValid()) {
        return false;
    }
    if (openDay_ == day) {
        return true;
    }
    closeDay();

    const auto path = directory_.filePath(fileName(day));
    const QFileInfo info(path);
    if (info.isSymLink() || (info.exists() && !info.isFile())) {
        return false;
    }
    if (!info.exists()) {
        QFile file(path);
        if (!create || !file.open(QIODevice::WriteOnly | QIODevice::NewOnly, FilePermissions)) {
            return false;
        }
    }
    if (!QFile::setPermissions(path, FilePermissions)) {
        return false;
    }
    database_.setDatabaseName(path);
    if (!database_.open()) {
        return false;
    }
    if (create) {
        QSqlQuery schema(database_);
        if (!schema.exec(QStringLiteral(
                "CREATE TABLE IF NOT EXISTS messages (id INTEGER PRIMARY KEY, received_ms INTEGER NOT NULL, "
                "channel TEXT NOT NULL, sender TEXT NOT NULL, message TEXT NOT NULL, "
                "origin INTEGER NOT NULL, translation TEXT NOT NULL)"))) {
            closeDay();
            return false;
        }
    }
    openDay_ = day;
    return true;
}

void ChatLog::closeDay()
{
    database_.close();
    openDay_ = {};
}

void ChatLog::prune(QDate today)
{
    if (today == lastPruned_) {
        return;
    }
    lastPruned_ = today;
    const auto cutoff = firstRetainedDay(today);
    if (openDay_.isValid() && openDay_ < cutoff) {
        closeDay();
    }
    static const QRegularExpression name(QStringLiteral(
        R"(\Achat-([0-9]{4}-[0-9]{2}-[0-9]{2})\.sqlite3(?:-journal|-wal|-shm)?\z)"));
    const auto files = directory_.entryList({QStringLiteral("chat-*.sqlite3*")},
                                          QDir::Files | QDir::NoSymLinks, QDir::Name);
    bool removed = true;
    for (const auto &file : files) {
        const auto day = QDate::fromString(name.match(file).captured(1), Qt::ISODate);
        if (!day.isValid() || day >= cutoff) {
            continue;
        }
        const auto databaseFile = fileName(day);
        if (file != databaseFile && directory_.exists(databaseFile)) {
            continue;
        }
        if (!directory_.remove(file)) {
            removed = false;
        }
    }
    if (!removed) {
        qCWarning(activityLog, "Could not remove expired chat history");
    }
}

bool ChatLog::canStore(const ChatEvent &event) const
{
    const bool publicChat = isPublicChatChannel(event.channel) &&
        (event.origin == MessageOrigin::Server || event.origin == MessageOrigin::Unverified);
    const bool groupChat = includePartyGuildWhisper_ && (isGroupOrWhisper(event.channel) || event.isReceivedMiniChat()) &&
        event.origin == MessageOrigin::Server;
    return event.kind == MessageKind::Chat && (publicChat || groupChat) && !isPartyControlMessage(event) &&
           isValidPublicChatText(event.sender, event.message);
}

QList<ChatLog::Message> ChatLog::recent(int limit)
{
    return page({}, Direction::Older, limit, ~quint32{0});
}

QList<ChatLog::Message> ChatLog::recentPerChannel(int limit)
{
    QList<Message> messages;
    for (const auto channel : HistoryChannels) {
        messages.append(page({}, Direction::Older, limit, quint32{1} << static_cast<int>(channel)));
    }
    std::ranges::sort(messages, {}, [](const Message &message) {
        return std::pair{message.location.day, message.location.id};
    });
    return messages;
}

QList<ChatLog::Message> ChatLog::page(const Location &cursor, Direction direction, int limit, quint32 channels)
{
    QList<Message> messages;
    if (!isOpen() || limit <= 0) {
        return messages;
    }
    QStringList selectedChannels;
    for (const auto channel : HistoryChannels) {
        if ((channels & (quint32{1} << static_cast<int>(channel))) != 0 &&
            (isPublicChatChannel(channel) || includePartyGuildWhisper_)) {
            selectedChannels.append(packetChatChannelName(channel));
        }
    }
    if (selectedChannels.isEmpty()) {
        return messages;
    }
    const bool older = direction == Direction::Older;
    const auto cutoff = firstRetainedDay(QDate::currentDate());
    const auto baseQuery = QStringLiteral(
        "SELECT id, channel, sender, message, origin, translation FROM messages WHERE channel IN (%1)")
        .arg(QStringList(selectedChannels.size(), QStringLiteral("?")).join(u','));
    const auto order = older ? QStringLiteral(" ORDER BY id DESC") : QStringLiteral(" ORDER BY id ASC");
    const auto files = directory_.entryList({QStringLiteral("chat-*.sqlite3")},
                                          QDir::Files | QDir::NoSymLinks,
                                          older ? QDir::Name | QDir::Reversed : QDir::Name);
    for (const auto &file : files) {
        const auto day = QDate::fromString(QStringView(file).mid(5, 10), Qt::ISODate);
        if (!day.isValid() || day < cutoff || file != fileName(day) ||
            (cursor.day.isValid() && (older ? day > cursor.day : day < cursor.day)) || !openDay(day, false)) {
            continue;
        }
        const bool inCursorDay = day == cursor.day;
        const auto boundary = inCursorDay ? (older ? QStringLiteral(" AND id < ?") : QStringLiteral(" AND id > ?"))
                                          : QString{};
        QSqlQuery query(database_);
        query.setForwardOnly(true);
        query.prepare(baseQuery + boundary + order);
        for (const auto &channel : selectedChannels) {
            query.addBindValue(channel);
        }
        if (inCursorDay) {
            query.addBindValue(cursor.id);
        }
        if (!query.exec()) {
            qCWarning(activityLog, "Could not read a daily chat history");
            continue;
        }
        // Rows from older archives must pass the current filter before counting toward the limit.
        while (messages.size() < limit && query.next()) {
            ChatEvent event{query.value(2).toString(), query.value(3).toString(),
                            packetChatChannel(query.value(1).toString()), MessageKind::Chat,
                            static_cast<MessageOrigin>(query.value(4).toInt())};
            // Only verified mini messages are archived under the private channel.
            event.miniChat = event.channel == ChatChannel::Private;
            if (canStore(event)) {
                auto translation = query.value(5).toString();
                if (needsJapaneseRetry(event.channel, event.message, translation)) {
                    translation.clear();
                }
                messages.append({std::move(event), std::move(translation), {day, query.value(0).toLongLong()}});
            }
        }
        if (messages.size() == limit) {
            break;
        }
    }
    closeDay();
    if (older) {
        std::ranges::reverse(messages);
    }
    return messages;
}

ChatLog::Location ChatLog::append(const ChatEvent &event, const QString &translation, const QDateTime &received)
{
    if (!isOpen() || !canStore(event) || !received.isValid()) {
        return {};
    }
    const auto today = QDate::currentDate();
    prune(today);
    const auto day = received.toLocalTime().date();
    if (day < firstRetainedDay(today) || !openDay(day, true)) {
        qCWarning(activityLog, "Could not open a daily chat history for writing");
        return {};
    }
    QSqlQuery query(database_);
    query.prepare(QStringLiteral(
        "INSERT INTO messages (received_ms, channel, sender, message, origin, translation) VALUES (?, ?, ?, ?, ?, ?)"));
    query.addBindValue(received.toMSecsSinceEpoch());
    query.addBindValue(packetChatChannelName(event.channel));
    query.addBindValue(event.sender.isNull() ? QStringLiteral("") : event.sender);
    query.addBindValue(event.message);
    query.addBindValue(static_cast<int>(event.origin));
    query.addBindValue(translation.isNull() ? QStringLiteral("") : translation);
    if (!query.exec()) {
        qCWarning(activityLog, "Could not write a chat history entry");
        return {};
    }
    return {day, query.lastInsertId().toLongLong()};
}

bool ChatLog::isUntranslated(const Location &location)
{
    return replaceableTranslation(location).has_value();
}

std::optional<QString> ChatLog::replaceableTranslation(const Location &location)
{
    if (location.id <= 0 || location.day < firstRetainedDay(QDate::currentDate()) || !openDay(location.day, false)) {
        return std::nullopt;
    }
    QSqlQuery query(database_);
    query.prepare(QStringLiteral("SELECT channel, message, translation FROM messages WHERE id = ?"));
    query.addBindValue(location.id);
    if (query.exec() && query.next()) {
        const auto translated = query.value(2).toString();
        if (translated.isEmpty() || needsJapaneseRetry(packetChatChannel(query.value(0).toString()),
                                                       query.value(1).toString(), translated)) {
            return translated;
        }
    }
    return std::nullopt;
}

void ChatLog::saveTranslation(const Location &location, const QString &translation)
{
    const auto previous = replaceableTranslation(location);
    if (!previous || translation.isEmpty()) {
        return;
    }
    QSqlQuery query(database_);
    // Keep the old value intact until a validated replacement is available.
    query.prepare(QStringLiteral("UPDATE messages SET translation = ? WHERE id = ? AND translation = ?"));
    query.addBindValue(translation);
    query.addBindValue(location.id);
    query.addBindValue(*previous);
    if (!query.exec()) {
        qCWarning(activityLog, "Could not write a chat history translation");
    }
}

} // namespace cact
