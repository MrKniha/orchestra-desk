#include "od/core/tools/Tool.hpp"

#include <array>
#include <utility>

namespace od::core::tools {
namespace {

constexpr std::array<std::pair<RiskClass, std::string_view>, 6> kRisks{{
    {RiskClass::Read, "read"},
    {RiskClass::Write, "write"},
    {RiskClass::Delete, "delete"},
    {RiskClass::Execute, "execute"},
    {RiskClass::Network, "network"},
    {RiskClass::ExternalSideEffect, "external_side_effect"},
}};

}  // namespace

std::string_view toString(RiskClass risk) noexcept {
  for (const auto& [r, s] : kRisks) {
    if (r == risk) {
      return s;
    }
  }
  return "read";
}

std::optional<RiskClass> riskClassFromString(std::string_view text) noexcept {
  for (const auto& [r, s] : kRisks) {
    if (s == text) {
      return r;
    }
  }
  return std::nullopt;
}

std::string ToolCall::qualifiedName() const {
  return source + ":" + toolName;
}

}  // namespace od::core::tools
