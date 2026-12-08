#pragma once

class QQmlApplicationEngine;

namespace cact {

class ChatHistory;

bool loadSyntheticOverlay(QQmlApplicationEngine &engine, ChatHistory &history);

} // namespace cact
