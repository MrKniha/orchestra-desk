#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

#include "od/core/providers/Provider.hpp"

namespace od::core::providers {

// Rough token estimate without a provider tokenizer: ~4 UTF-8 bytes per token, plus per-message overhead.
// shortcut: heuristic only; switch to provider token counting endpoints when budgets must be exact (M8).
[[nodiscard]] std::size_t estimateTokens(std::string_view text) noexcept;
[[nodiscard]] std::size_t estimateTokens(const ChatMessage& message) noexcept;

struct FitResult {
  std::vector<ChatMessage> messages;
  std::size_t droppedMessages = 0;  // > 0: UI shows "Context truncated"
  std::size_t estimatedTokens = 0;
};

// Drops the oldest messages until system + messages fit `budgetTokens`. Always keeps the last message, and never
// starts the window with an assistant message or an orphaned tool result.
[[nodiscard]] FitResult fitToContext(std::vector<ChatMessage> messages, std::string_view system,
                                     std::size_t budgetTokens);

}  // namespace od::core::providers
