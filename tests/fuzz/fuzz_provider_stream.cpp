// Fuzz target: provider stream decoders (Anthropic SSE, OpenAI SSE, Ollama NDJSON).
// Invariants: no crash, at most one terminal event and it is last, reasoning events never carry text.
#include <cstddef>
#include <cstdint>
#include <vector>

#include "od/infra/providers/Adapters.hpp"

using od::infra::providers::StreamEvent;
using Kind = StreamEvent::Kind;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 2) {
    return 0;
  }
  static const auto anthropic = od::infra::providers::makeAnthropicAdapter();
  static const auto openai = od::infra::providers::makeOpenAiAdapter();
  static const auto ollama = od::infra::providers::makeOllamaAdapter();
  const od::infra::providers::ProtocolAdapter* adapters[] = {anthropic.get(), openai.get(), ollama.get()};
  const auto& adapter = *adapters[data[0] % 3];
  const std::size_t step = 1 + data[1] % 31;
  const std::string_view input(reinterpret_cast<const char*>(data) + 2, size - 2);

  auto decoder = adapter.decoder();
  std::vector<StreamEvent> events;
  for (std::size_t i = 0; i < input.size(); i += step) {
    decoder->feed(input.substr(i, step), events);
  }
  decoder->finish(events);
  for (std::size_t i = 0; i < events.size(); ++i) {
    const bool terminal = events[i].kind == Kind::MessageEnd || events[i].kind == Kind::Error;
    if (terminal && i + 1 != events.size()) {
      __builtin_trap();
    }
    if (events[i].kind == Kind::Reasoning && !events[i].text.empty()) {
      __builtin_trap();
    }
  }
  if (events.empty()) {
    __builtin_trap();  // finish() must always end the stream
  }
  return 0;
}
