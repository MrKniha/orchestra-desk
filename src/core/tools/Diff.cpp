#include "od/core/tools/Diff.hpp"

#include <algorithm>
#include <vector>

namespace od::core::tools {
namespace {

// Edit scripts longer than this are summarized instead of computed: the trace grows as D·(n+m).
constexpr int kMaxEdits = 4000;

std::vector<std::string_view> lines(std::string_view text) {
  std::vector<std::string_view> out;
  std::size_t start = 0;
  while (start < text.size()) {
    const auto end = text.find('\n', start);
    if (end == std::string_view::npos) {
      out.push_back(text.substr(start));
      break;
    }
    out.push_back(text.substr(start, end - start + 1));
    start = end + 1;
  }
  return out;
}

enum class Op { Keep, Del, Add };

struct Edit {
  Op op;
  int a;  // index in before (Keep/Del)
  int b;  // index in after (Keep/Add)
};

// Returns false when the edit distance exceeds kMaxEdits.
bool myers(const std::vector<std::string_view>& a, const std::vector<std::string_view>& b, std::vector<Edit>& script) {
  const int n = static_cast<int>(a.size());
  const int m = static_cast<int>(b.size());
  const int max = std::min(n + m, kMaxEdits);
  const int offset = max + 1;
  std::vector<int> v(static_cast<std::size_t>(2 * max + 3), 0);
  std::vector<std::vector<int>> trace;
  auto at = [&](std::vector<int>& vec, int k) -> int& { return vec[static_cast<std::size_t>(k + offset)]; };
  int found = -1;
  for (int d = 0; d <= max && found < 0; ++d) {
    trace.push_back(v);
    for (int k = -d; k <= d; k += 2) {
      int x = (k == -d || (k != d && at(v, k - 1) < at(v, k + 1))) ? at(v, k + 1) : at(v, k - 1) + 1;
      int y = x - k;
      while (x < n && y < m && a[static_cast<std::size_t>(x)] == b[static_cast<std::size_t>(y)]) {
        ++x;
        ++y;
      }
      at(v, k) = x;
      if (x >= n && y >= m) {
        found = d;
        break;
      }
    }
  }
  if (found < 0) {
    return false;
  }
  // Walk back through the trace.
  int x = n;
  int y = m;
  std::vector<Edit> rev;
  for (int d = found; d >= 0; --d) {
    auto& vd = trace[static_cast<std::size_t>(d)];
    const int k = x - y;
    const int prevK = (k == -d || (k != d && at(vd, k - 1) < at(vd, k + 1))) ? k + 1 : k - 1;
    const int prevX = d == 0 ? 0 : at(vd, prevK);
    const int prevY = prevX - prevK;
    while (x > prevX && y > prevY) {
      --x;
      --y;
      rev.push_back({Op::Keep, x, y});
    }
    if (d > 0) {
      if (x == prevX) {
        rev.push_back({Op::Add, x, y - 1});
      } else {
        rev.push_back({Op::Del, x - 1, y});
      }
    }
    x = prevX;
    y = prevY;
  }
  script.assign(rev.rbegin(), rev.rend());
  return true;
}

void appendLine(std::string& out, char sign, std::string_view line) {
  out += sign;
  out += line;
  if (line.empty() || line.back() != '\n') {
    out += "\n\\ No newline at end of file\n";
  }
}

}  // namespace

DiffResult unifiedDiff(std::string_view before, std::string_view after, std::string_view fromName,
                       std::string_view toName, int context) {
  DiffResult r;
  if (before == after) {
    return r;
  }
  const auto a = lines(before);
  const auto b = lines(after);
  std::vector<Edit> script;
  if (!myers(a, b, script)) {
    r.truncated = true;
    r.unified = "--- " + std::string(fromName) + "\n+++ " + std::string(toName) + "\n(diff too large to show)\n";
    return r;
  }
  r.unified = "--- " + std::string(fromName) + "\n+++ " + std::string(toName) + "\n";
  const int total = static_cast<int>(script.size());
  int i = 0;
  while (i < total) {
    // Find the next change.
    while (i < total && script[static_cast<std::size_t>(i)].op == Op::Keep) {
      ++i;
    }
    if (i >= total) {
      break;
    }
    const int start = std::max(0, i - context);
    int end = i;
    // Extend the hunk while changes are within 2*context lines of each other.
    int lastChange = i;
    while (end < total) {
      if (script[static_cast<std::size_t>(end)].op != Op::Keep) {
        lastChange = end;
      } else if (end - lastChange > 2 * context) {
        break;
      }
      ++end;
    }
    end = std::min(total, lastChange + context + 1);

    int aStart = -1;
    int bStart = -1;
    int aLen = 0;
    int bLen = 0;
    std::string body;
    for (int j = start; j < end; ++j) {
      const Edit& e = script[static_cast<std::size_t>(j)];
      switch (e.op) {
        case Op::Keep:
          if (aStart < 0) aStart = e.a;
          if (bStart < 0) bStart = e.b;
          ++aLen;
          ++bLen;
          appendLine(body, ' ', a[static_cast<std::size_t>(e.a)]);
          break;
        case Op::Del:
          if (aStart < 0) aStart = e.a;
          if (bStart < 0) bStart = e.b;
          ++aLen;
          ++r.removed;
          appendLine(body, '-', a[static_cast<std::size_t>(e.a)]);
          break;
        case Op::Add:
          if (aStart < 0) aStart = e.a;
          if (bStart < 0) bStart = e.b;
          ++bLen;
          ++r.added;
          appendLine(body, '+', b[static_cast<std::size_t>(e.b)]);
          break;
      }
    }
    // Unified format: an empty range names the line before it.
    const int aFirst = aLen == 0 ? aStart : aStart + 1;
    const int bFirst = bLen == 0 ? bStart : bStart + 1;
    r.unified += "@@ -" + std::to_string(aFirst) + (aLen == 1 ? "" : "," + std::to_string(aLen)) + " +" +
                 std::to_string(bFirst) + (bLen == 1 ? "" : "," + std::to_string(bLen)) + " @@\n" + body;
    i = end;
  }
  return r;
}

}  // namespace od::core::tools
