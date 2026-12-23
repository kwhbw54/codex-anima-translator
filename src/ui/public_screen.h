#pragma once

#include "chat_event.h"

#include <QList>
#include <QStringList>

namespace cact {

// Only the explicit general-chat header is suitable for automatic OCR.
// Notices have no reliable label and must be reviewed by the player.
class GeneralScreenRows {
public:
    [[nodiscard]] QList<ChatEvent> update(const QString &text);
    void clear() { previous_.clear(); }

private:
    QStringList previous_;
};

[[nodiscard]] bool isScreenNotice(const ChatEvent &event);
[[nodiscard]] ChatEvent screenNotice(const QString &text);

} // namespace cact
