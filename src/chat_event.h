#pragma once

#include <QString>

namespace cact {

enum class ChatChannel {
    Unknown,
    Normal,
    Shout,
    World,
    Party,
    Guild,
    Whisper,
    Private,
    Anima,
    System,
    Announcement,
    Mail,
};

enum class MessageKind { Unknown, Chat, Notification, Announcement, Mail };
enum class MessageOrigin { Unverified, Server, Client, Synthetic };

struct ChatEvent {
    QString sender;
    QString message;
    ChatChannel channel = ChatChannel::Unknown;
    MessageKind kind = MessageKind::Unknown;
    MessageOrigin origin = MessageOrigin::Unverified;
};

} // namespace cact
