#pragma once

class QQmlApplicationEngine;

namespace cact {

class ChatHistory;

bool loadOverlay(QQmlApplicationEngine &engine, ChatHistory &history);

} // namespace cact
