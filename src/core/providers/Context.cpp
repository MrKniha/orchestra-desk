#include "od/core/providers/Context.hpp"

#include <algorithm>

namespace od::core::providers {

namespace {
constexpr std::size_t kMessageOverhead = 4;
constexpr std::size_t kImageTokens = 1600;  // typical cost of one downscaled image
}  // namespace

std::size_t estimateTokens(std::string_view text) noexcept {
  return (text.size() + 3) / 4;
}

std::size_t estimateTokens(const ChatMessage& message) noexcept {
  std::size_t n = kMessageOverhead;
  for (const auto& b : message.content) {
    switch (b.kind) {
      case ContentBlock::Kind::Text:
      case ContentBlock::Kind::ToolResult:
        n += estimateTokens(b.text);
        break;
      case ContentBlock::Kind::Image:
        n += kImageTokens;
        break;
      case ContentBlock::Kind::ToolUse:
        n += estimateTokens(b.toolName) + estimateTokens(b.input.dump());
        break;
    }
  }
  return n;
}

FitResult fitToContext(std::vector<ChatMessage> messages, std::string_view system, std::size_t budgetTokens) {
  FitResult r;
  std::size_t total = estimateTokens(system);
  std::vector<std::size_t> cost;
  cost.reserve(messages.size());
  for (const auto& m : messages) {
    cost.push_back(estimateTokens(m));
    total += cost.back();
  }
  std::size_t first = 0;
  const auto startsCleanly = [&](std::size_t i) {
    if (messages[i].role != chat::Role::User) {
      return false;
    }
    return std::none_of(messages[i].content.begin(), messages[i].content.end(),
                        [](const ContentBlock& b) { return b.kind == ContentBlock::Kind::ToolResult; });
  };
  while (first + 1 < messages.size() && total > budgetTokens) {
    total -= cost[first++];
  }
  // A cut window must not open with an assistant turn or a tool result whose tool call was dropped.
  while (first > 0 && first + 1 < messages.size() && !startsCleanly(first)) {
    total -= cost[first++];
  }
  r.droppedMessages = first;
  r.estimatedTokens = total;
  r.messages.assign(std::make_move_iterator(messages.begin() + static_cast<std::ptrdiff_t>(first)),
                    std::make_move_iterator(messages.end()));
  return r;
}

}  // namespace od::core::providers
