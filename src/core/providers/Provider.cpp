#include "od/core/providers/Provider.hpp"

#include <stdexcept>

namespace od::core::providers {

std::string ChatMessage::plainText() const {
  std::string out;
  for (const auto& block : content) {
    if (block.kind == ContentBlock::Kind::Text || block.kind == ContentBlock::Kind::ToolResult) {
      out += block.text;
    }
  }
  return out;
}

void ProviderRegistry::add(std::unique_ptr<IModelProvider> provider) {
  if (!provider) {
    throw std::invalid_argument("null provider");
  }
  auto id = provider->id();
  providers_[std::move(id)] = std::move(provider);
}

IModelProvider* ProviderRegistry::find(const std::string& id) const {
  const auto it = providers_.find(id);
  return it == providers_.end() ? nullptr : it->second.get();
}

std::vector<IModelProvider*> ProviderRegistry::all() const {
  std::vector<IModelProvider*> out;
  out.reserve(providers_.size());
  for (const auto& [id, p] : providers_) {
    out.push_back(p.get());
  }
  return out;
}

void ProviderRegistry::cancelAll() {
  for (const auto& [id, p] : providers_) {
    p->cancelAll();
  }
}

}  // namespace od::core::providers
