#include "od/core/providers/MockProvider.hpp"

#include <algorithm>
#include <fstream>
#include <functional>
#include <stdexcept>

#include <QPointer>
#include <QTimer>

namespace od::core::providers {

using json = nlohmann::json;
using Kind = StreamEvent::Kind;

struct MockProvider::Running {
  std::vector<StreamEvent> events;
  std::vector<int> delays;  // before each event
  std::size_t pos = 0;
  bool cancelled = false;
  QPointer<QObject> context;
  StreamCallback onEvent;
};

MockProvider::MockProvider(json scenario, std::string id) : scenario_(std::move(scenario)), id_(std::move(id)) {
  if (!scenario_.is_object()) {
    throw std::invalid_argument("mock scenario must be a JSON object");
  }
}

MockProvider MockProvider::fromFile(const std::string& path) {
  std::ifstream in(path);
  if (!in) {
    throw std::runtime_error("cannot open mock scenario: " + path);
  }
  return MockProvider(json::parse(in));
}

Capabilities MockProvider::capabilities(const std::string& /*model*/) const {
  Capabilities c;
  c.toolUse = true;
  c.reasoning = true;
  c.maxContextTokens = scenario_.value("contextTokens", 32000);
  return c;
}

void MockProvider::listModels(QObject* context, ModelsCallback done) {
  QPointer<QObject> guard(context);
  QTimer::singleShot(0, context, [guard, done = std::move(done), model = scenario_.value("model", "mock-1")] {
    if (guard) {
      done({{model, "Mock model", 32000}}, {});
    }
  });
}

std::vector<StreamEvent> MockProvider::script(const ModelRequest& request) {
  std::vector<StreamEvent> out;
  StreamEvent start;
  start.kind = Kind::MessageStart;
  start.model = scenario_.value("model", "mock-1");
  out.push_back(start);

  json response;
  const auto& responses = scenario_.value("responses", json::array());
  if (responses.is_array() && !responses.empty()) {
    response = responses[next_ % responses.size()];
    ++next_;
  } else {
    std::string last;
    if (!request.messages.empty()) {
      last = request.messages.back().plainText();
    }
    response = {{"steps", json::array({{{"text", "Mock: " + last}}})}};
  }
  const std::size_t chunk = std::max<std::size_t>(1, scenario_.value("chunkChars", 8U));
  for (const auto& step : response.value("steps", json::array())) {
    if (step.contains("text")) {
      const std::string text = step["text"].get<std::string>();
      for (std::size_t i = 0; i < text.size();) {
        // Never split a UTF-8 sequence: extend the chunk over continuation bytes.
        std::size_t end = std::min(text.size(), i + chunk);
        while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0U) == 0x80U) {
          ++end;
        }
        StreamEvent e;
        e.kind = Kind::TextDelta;
        e.text = text.substr(i, end - i);
        out.push_back(std::move(e));
        i = end;
      }
    } else if (step.value("reasoning", false)) {
      StreamEvent e;
      e.kind = Kind::Reasoning;
      out.push_back(std::move(e));
    } else if (step.contains("toolUse")) {
      const auto& t = step["toolUse"];
      StreamEvent s;
      s.kind = Kind::ToolUseStart;
      s.toolId = t.value("id", "tool_1");
      s.toolName = t.value("name", "tool");
      StreamEvent e = s;
      e.kind = Kind::ToolUseEnd;
      e.input = t.value("input", json::object());
      out.push_back(std::move(s));
      out.push_back(std::move(e));
    } else if (step.contains("error")) {
      const auto& err = step["error"];
      StreamEvent e;
      e.kind = Kind::Error;
      e.errorCode = err.value("code", "server");
      e.text = err.value("message", "mock error");
      e.retryable = err.value("retryable", false);
      out.push_back(std::move(e));
      return out;
    } else if (step.contains("delayMs")) {
      StreamEvent pause;  // marker: an empty TextDelta is skipped on delivery
      pause.kind = Kind::TextDelta;
      pause.input = step["delayMs"];
      out.push_back(std::move(pause));
    }
  }
  StreamEvent usage;
  usage.kind = Kind::Usage;
  const auto& u = response.value("usage", json::object());
  usage.usage.inputTokens = u.value("input", 0);
  usage.usage.outputTokens = u.value("output", 0);
  out.push_back(std::move(usage));
  StreamEvent end;
  end.kind = Kind::MessageEnd;
  end.stopReason = response.value("stopReason", "end_turn");
  out.push_back(std::move(end));
  return out;
}

StreamHandle MockProvider::stream(ModelRequest request, QObject* context, StreamCallback onEvent) {
  requests_.push_back(request);
  auto run = std::make_shared<Running>();
  run->context = context;
  run->onEvent = std::move(onEvent);
  const int interval = scenario_.value("intervalMs", 15);
  for (auto& e : script(request)) {
    int delay = interval;
    if (e.kind == Kind::TextDelta && e.text.empty() && e.input.is_number_integer()) {
      delay = e.input.get<int>();
    }
    run->delays.push_back(delay);
    run->events.push_back(std::move(e));
  }
  const StreamHandle handle = ++nextHandle_;
  running_[handle] = run;

  // Pending timers own the step; the step only weakly refers to itself, so a timer that never fires
  // (context destroyed, app quit) frees everything.
  auto step = std::make_shared<std::function<void()>>();
  std::weak_ptr<std::function<void()>> self = step;
  std::weak_ptr<int> alive = alive_;
  *step = [this, alive, run, self, handle] {
    if (alive.expired() || run->cancelled || !run->context || run->pos >= run->events.size()) {
      return;
    }
    const StreamEvent& e = run->events[run->pos++];
    const bool terminal = e.kind == Kind::MessageEnd || e.kind == Kind::Error;
    if (terminal) {
      running_.erase(handle);
    }
    if (!(e.kind == Kind::TextDelta && e.text.empty())) {
      run->onEvent(e);
    }
    if (!terminal && !run->cancelled && run->context && run->pos < run->events.size()) {
      if (auto next = self.lock()) {
        QTimer::singleShot(run->delays[run->pos], run->context, [next] { (*next)(); });
      }
    }
  };
  QTimer::singleShot(run->delays.front(), context, [step] { (*step)(); });
  return handle;
}

void MockProvider::cancel(StreamHandle handle) {
  const auto it = running_.find(handle);
  if (it != running_.end()) {
    it->second->cancelled = true;
    running_.erase(it);
  }
}

void MockProvider::cancelAll() {
  for (auto& [h, r] : running_) {
    r->cancelled = true;
  }
  running_.clear();
}

}  // namespace od::core::providers
