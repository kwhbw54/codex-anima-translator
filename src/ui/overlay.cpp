#include "overlay.h"

#include "chat_history.h"
#include "decoder.h"
#include "synthetic_chat.h"

#include <QQmlApplicationEngine>
#include <QUrl>

#include <utility>

namespace cact {

bool loadSyntheticOverlay(QQmlApplicationEngine &engine, ChatHistory &history)
{
    static_assert(fixture::DemoEntryCount <= ChatHistory::MaxEntries);
    StreamDecoder decoder;
    for (int i = 0; i < fixture::DemoEntryCount; ++i) {
        const auto sample = fixture::demoFrame(i);
        decoder.feed(sample.bytes,
                     [&history, &sample](ChatEvent event) {
                         history.append(std::move(event), sample.translation);
                     },
                     [](DecodeIssue issue) {
                         qWarning("Synthetic frame decode issue (%d)", static_cast<int>(issue));
                     });
    }

    const auto endIssue = decoder.finish();
    if (endIssue || history.rowCount() != fixture::DemoEntryCount) {
        qCritical("Could not load the synthetic chat history");
        return false;
    }

    engine.setInitialProperties({{QStringLiteral("chatHistory"), QVariant::fromValue(&history)}});
    engine.load(QUrl(QStringLiteral("qrc:/cact/Overlay.qml")));
    return !engine.rootObjects().isEmpty();
}

} // namespace cact
