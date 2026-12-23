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
enum class MessageOrigin { Unverified, Server, Client, Synthetic, PublicScreen };

[[nodiscard]] constexpr bool isPublicChatChannel(ChatChannel channel)
{
    return channel == ChatChannel::Normal || channel == ChatChannel::Shout || channel == ChatChannel::World;
}

[[nodiscard]] constexpr bool isTranslatableChatChannel(ChatChannel channel, MessageOrigin origin)
{
    return isPublicChatChannel(channel) || (channel == ChatChannel::Party && origin == MessageOrigin::Server);
}

struct ChatEvent {
    QString sender;
    QString message;
    ChatChannel channel = ChatChannel::Unknown;
    MessageKind kind = MessageKind::Unknown;
    MessageOrigin origin = MessageOrigin::Unverified;
};

} // namespace cact
