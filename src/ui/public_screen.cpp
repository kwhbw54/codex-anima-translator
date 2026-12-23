#include "public_screen.h"
#include "packet_chat.h"

#include <QRegularExpression>

#include <algorithm>
#include <utility>

namespace cact {

QList<ChatEvent> GeneralScreenRows::update(const QString &text)
{
    static const QRegularExpression general(QStringLiteral(
        R"(\A\h*[\[［【]\h*一\h*般\h*[\]］】]\h*(?:(?:[\[［【]([^\[\]［］【】]{1,64})|([가-힣][가-힣0-9]{0,63}))[\]］】]\h*)?[:：]\h*(\S.*)\z)"));
    QStringList rows;
    QList<ChatEvent> events;
    const auto lines = text.split(u'\n');
    for (const auto &line : lines.last(std::min<qsizetype>(32, lines.size()))) {
        const auto match = general.match(line.trimmed());
        if (!match.hasMatch()) {
            continue;
        }
        // OCR can lose the opening name bracket next to the channel's closing bracket.
        const auto sender = match.captured(match.capturedStart(2) >= 0 ? 2 : 1).trimmed();
        const auto body = match.captured(3).trimmed();
        if (!isValidPublicChatText(sender, body)) {
            continue;
        }
        rows.append(sender + u'\n' + body);
        events.append({sender, body, ChatChannel::Normal, MessageKind::Chat, MessageOrigin::PublicScreen});
    }
    if (rows.isEmpty()) {
        return {};
    }
    qsizetype overlap = std::min(rows.size(), previous_.size());
    while (overlap && previous_.last(overlap) != rows.first(overlap)) {
        --overlap;
    }
    previous_ = std::move(rows);
    return events.last(std::min<qsizetype>(4, events.size() - overlap));
}

bool isScreenNotice(const ChatEvent &event)
{
    return event.channel == ChatChannel::Announcement && event.kind == MessageKind::Announcement &&
           event.origin == MessageOrigin::PublicScreen;
}

ChatEvent screenNotice(const QString &text)
{
    const auto body = text.simplified();
    if (!isValidPublicChatText({}, body)) {
        return {};
    }
    return {{}, body, ChatChannel::Announcement, MessageKind::Announcement, MessageOrigin::PublicScreen};
}

} // namespace cact
