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
// A server-originated message does not by itself identify a player.
enum class SpeakerKind { Unknown, Player, Npc, Anima };

[[nodiscard]] constexpr bool isPublicChatChannel(ChatChannel channel)
{
    return channel == ChatChannel::Normal || channel == ChatChannel::Shout || channel == ChatChannel::World;
}

[[nodiscard]] constexpr bool isLocalArchiveTranslationChannel(ChatChannel channel, MessageOrigin origin)
{
    return isPublicChatChannel(channel) || (channel == ChatChannel::Party && origin == MessageOrigin::Server);
}

struct ChatEvent {
    QString sender;
    QString message;
    ChatChannel channel = ChatChannel::Unknown;
    MessageKind kind = MessageKind::Unknown;
    MessageOrigin origin = MessageOrigin::Unverified;
    SpeakerKind speaker = SpeakerKind::Unknown;
    // Only a verified /Mini frame may use the automatic private-chat path.
    bool miniChat = false;
    // A server echo names the peer, not the local character. Keep the fields
    // separate until the receiver formats the overlay's sender label.
    QString directRecipient{};

    [[nodiscard]] bool isReceivedMiniChat() const
    {
        return miniChat && channel == ChatChannel::Private && origin == MessageOrigin::Server &&
               kind == MessageKind::Chat;
    }
};

} // namespace cact
