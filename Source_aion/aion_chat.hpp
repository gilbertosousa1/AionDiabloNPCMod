#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace devilution {
enum _talker_id : uint8_t;

namespace aion {

void InitFromEnv();
void SetActiveTowner(_talker_id type);
void PollPendingResponse();
void OpenChatPrompt();

bool IsBusy();
std::string GetActiveNpcName();
std::string GetStatus();
std::vector<std::string> GetHistoryPreview(size_t maxItems);

// Synchronous debug helper (not used by game loop).
std::string DebugAsk(const std::string &npc, const std::string &text);

} // namespace aion
} // namespace devilution
