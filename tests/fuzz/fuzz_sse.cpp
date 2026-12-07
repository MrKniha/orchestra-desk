// Fuzz target: SSE parser. Invariant: any split of the input yields the same events as one feed.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "od/infra/net/StreamParsers.hpp"

using od::infra::net::SseEvent;
using od::infra::net::SseParser;

namespace {

std::vector<SseEvent> run(std::string_view input, std::size_t step) {
  SseParser p(4096);
  std::vector<SseEvent> out;
  for (std::size_t i = 0; i < input.size(); i += step) {
    p.feed(input.substr(i, step), [&](SseEvent&& e) { out.push_back(std::move(e)); });
  }
  return out;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0) {
    return 0;
  }
  const std::size_t step = 1 + data[0] % 17;
  const std::string_view input(reinterpret_cast<const char*>(data) + 1, size - 1);
  const auto whole = run(input, input.size() + 1);
  const auto split = run(input, step);
  if (whole.size() != split.size()) {
    __builtin_trap();
  }
  for (std::size_t i = 0; i < whole.size(); ++i) {
    if (whole[i].data != split[i].data || whole[i].event != split[i].event || whole[i].id != split[i].id) {
      __builtin_trap();
    }
  }
  return 0;
}
