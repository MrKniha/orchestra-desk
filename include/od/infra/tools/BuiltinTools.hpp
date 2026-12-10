#pragma once

#include <functional>

#include "od/core/tools/ITool.hpp"

namespace od::infra::net {
class IHttpClient;
}
namespace od::infra::sandbox {
class ISandbox;
}

namespace od::infra::tools {

struct BuiltinToolsConfig {
  sandbox::ISandbox* sandbox = nullptr;     // platform sandbox for process.run
  sandbox::ISandbox* unconfined = nullptr;  // used only when allowUnsandboxed() says so (spec 11.3)
  std::function<bool()> allowUnsandboxed;   // the user's explicit setting, read at call time
  net::IHttpClient* http = nullptr;         // for net.fetch
};

// fs.read, fs.list, fs.write, fs.delete, process.run, net.fetch (spec M4).
void registerBuiltinTools(core::tools::ToolRegistry& registry, const BuiltinToolsConfig& config);

}  // namespace od::infra::tools
