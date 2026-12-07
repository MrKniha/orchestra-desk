// Fuzz target: NDJSON parser. Invariant: chunking does not change the parsed values or error count.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "od/infra/net/StreamParsers.hpp"

namespace {

std::pair<std::vector<std::string>, int> run(std::string_view input, std::size_t step) {
  od::infra::net::NdjsonParser p(4096);
  std::vector<std::string> values;
  int errors = 0;
  const auto onValue = [&](nlohmann::json&& j) { values.push_back(j.dump()); };
  const auto onError = [&](const std::string&) { ++errors; };
  for (std::size_t i = 0; i < input.size(); i += step) {
    p.feed(input.substr(i, step), onValue, onError);
  }
  p.finish(onValue, onError);
  return {values, errors};
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size == 0) {
    return 0;
  }
  const std::size_t step = 1 + data[0] % 13;
  const std::string_view input(reinterpret_cast<const char*>(data) + 1, size - 1);
  if (run(input, input.size() + 1) != run(input, step)) {
    __builtin_trap();
  }
  return 0;
}
