#pragma once

namespace cact {

class ChatHistory;

[[nodiscard]] bool replaySyntheticChat(ChatHistory &history);
[[nodiscard]] bool appendSyntheticSample(ChatHistory &history, unsigned int sample);

} // namespace cact
