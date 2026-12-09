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

/**
 * @brief Returns the last NPC response waiting for player acknowledgement.
 *
 * The UI shows this text until the player presses Enter, preventing the
 * message from disappearing before it can be read.
 */
std::string GetPendingResponseText();

/** @brief True when there is an NPC response waiting for Enter acknowledgement. */
bool HasPendingResponse();

/** @brief Clears the pending response after the player acknowledges it (Enter). */
void AcknowledgePendingResponse();

// Synchronous debug helper (not used by game loop).
std::string DebugAsk(const std::string &npc, const std::string &text);

} // namespace aion
} // namespace devilution
