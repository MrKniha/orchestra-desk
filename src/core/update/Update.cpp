#include "od/core/update/Update.hpp"

#include <algorithm>
#include <charconv>
#include <stdexcept>

#include <nlohmann/json.hpp>

namespace od::core::update {

namespace {

using nlohmann::json;

bool isDigits(std::string_view s) {
  return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

bool isIdent(std::string_view s) {
  return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-';
  });
}

std::optional<std::uint64_t> number(std::string_view s) {
  if (!isDigits(s) || (s.size() > 1 && s.front() == '0')) {
    return std::nullopt;
  }
  std::uint64_t v = 0;
  const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
  if (ec != std::errc() || ptr != s.data() + s.size()) {
    return std::nullopt;
  }
  return v;
}

std::vector<std::string_view> split(std::string_view s, char sep) {
  std::vector<std::string_view> out;
  std::size_t start = 0;
  for (;;) {
    const auto pos = s.find(sep, start);
    out.push_back(s.substr(start, pos == std::string_view::npos ? std::string_view::npos : pos - start));
    if (pos == std::string_view::npos) {
      return out;
    }
    start = pos + 1;
  }
}

Version requireVersion(const json& j, const char* key) {
  if (!j.contains(key) || !j[key].is_string()) {
    throw std::runtime_error(std::string("manifest: missing ") + key);
  }
  auto v = Version::parse(j[key].get<std::string>());
  if (!v) {
    throw std::runtime_error(std::string("manifest: invalid ") + key);
  }
  return *v;
}

// Like json::value, but a field of the wrong type is a manifest error, not a json::type_error.
template <typename T>
T optionalField(const json& j, const char* key, T fallback) {
  const auto it = j.find(key);
  if (it == j.end()) return fallback;
  try {
    return it->get<T>();
  } catch (const json::exception&) {
    throw std::runtime_error(std::string("manifest: bad type for ") + key);
  }
}

bool isHttps(std::string_view url) {
  return url.substr(0, 8) == "https://" && url.size() > 8;
}

}  // namespace

std::optional<Version> Version::parse(std::string_view text) {
  Version v;
  if (const auto plus = text.find('+'); plus != std::string_view::npos) {
    v.build = std::string(text.substr(plus + 1));
    for (auto part : split(v.build, '.')) {
      if (!isIdent(part)) {
        return std::nullopt;
      }
    }
    text = text.substr(0, plus);
  }
  if (const auto dash = text.find('-'); dash != std::string_view::npos) {
    for (auto part : split(text.substr(dash + 1), '.')) {
      if (!isIdent(part) || (isDigits(part) && part.size() > 1 && part.front() == '0')) {
        return std::nullopt;
      }
      v.prerelease.emplace_back(part);
    }
    text = text.substr(0, dash);
  }
  const auto core = split(text, '.');
  if (core.size() != 3) {
    return std::nullopt;
  }
  const auto ma = number(core[0]);
  const auto mi = number(core[1]);
  const auto pa = number(core[2]);
  if (!ma || !mi || !pa) {
    return std::nullopt;
  }
  v.major = *ma;
  v.minor = *mi;
  v.patch = *pa;
  return v;
}

std::string Version::toString() const {
  std::string s = std::to_string(major) + '.' + std::to_string(minor) + '.' + std::to_string(patch);
  for (std::size_t i = 0; i < prerelease.size(); ++i) {
    s += (i == 0 ? '-' : '.') + prerelease[i];
  }
  if (!build.empty()) {
    s += '+' + build;
  }
  return s;
}

int compare(const Version& a, const Version& b) {
  for (auto [x, y] : {std::pair{a.major, b.major}, {a.minor, b.minor}, {a.patch, b.patch}}) {
    if (x != y) {
      return x < y ? -1 : 1;
    }
  }
  // A pre-release sorts before its release.
  if (a.prerelease.empty() || b.prerelease.empty()) {
    return a.prerelease.empty() == b.prerelease.empty() ? 0 : (a.prerelease.empty() ? 1 : -1);
  }
  const auto n = std::min(a.prerelease.size(), b.prerelease.size());
  for (std::size_t i = 0; i < n; ++i) {
    const auto& x = a.prerelease[i];
    const auto& y = b.prerelease[i];
    const bool xn = isDigits(x);
    const bool yn = isDigits(y);
    if (xn && yn) {
      if (x.size() != y.size()) {
        return x.size() < y.size() ? -1 : 1;  // no leading zeros, so length orders numbers
      }
      if (x != y) {
        return x < y ? -1 : 1;
      }
    } else if (xn != yn) {
      return xn ? -1 : 1;  // numeric identifiers sort first
    } else if (x != y) {
      return x < y ? -1 : 1;
    }
  }
  if (a.prerelease.size() == b.prerelease.size()) {
    return 0;
  }
  return a.prerelease.size() < b.prerelease.size() ? -1 : 1;
}

std::optional<Channel> channelFromString(std::string_view s) {
  if (s == "stable") {
    return Channel::Stable;
  }
  if (s == "beta") {
    return Channel::Beta;
  }
  return std::nullopt;
}

std::string_view toString(Channel c) {
  return c == Channel::Beta ? "beta" : "stable";
}

bool isSha256Hex(std::string_view s) {
  return s.size() == 64 &&
         std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

Manifest parseManifest(std::string_view text) {
  json j;
  try {
    j = json::parse(text);
  } catch (const json::exception&) {
    throw std::runtime_error("manifest: not JSON");
  }
  if (!j.is_object() || !j.contains("schema") || !j["schema"].is_number_integer() || j["schema"].get<int>() != 1) {
    throw std::runtime_error("manifest: unsupported schema");
  }
  Manifest m;
  const auto channel = channelFromString(optionalField(j, "channel", std::string()));
  if (!channel) {
    throw std::runtime_error("manifest: unknown channel");
  }
  m.channel = *channel;
  m.version = requireVersion(j, "version");
  m.minimumVersion = j.contains("minimumVersion") ? requireVersion(j, "minimumVersion") : Version{};
  if (m.version < m.minimumVersion) {
    throw std::runtime_error("manifest: minimumVersion above version");
  }
  m.released = optionalField(j, "released", std::string());
  if (const auto it = j.find("notes"); it != j.end()) {
    if (it->is_string()) {
      m.notes["en"] = it->get<std::string>();
    } else if (it->is_object()) {
      const json notes = *it;
      for (const auto& [lang, value] : notes.items()) {
        if (value.is_string()) {
          m.notes[lang] = value.get<std::string>();
        }
      }
    }
  }
  const auto pk = j.find("packages");
  if (pk == j.end() || !pk->is_object() || pk->empty()) {
    throw std::runtime_error("manifest: no packages");
  }
  const json packages = *pk;
  for (const auto& [platform, p] : packages.items()) {
    if (!p.is_object()) {
      throw std::runtime_error("manifest: bad package " + platform);
    }
    Package pkg;
    pkg.url = optionalField(p, "url", std::string());
    pkg.sha256 = optionalField(p, "sha256", std::string());
    pkg.size = optionalField(p, "size", std::uint64_t{0});
    if (!isHttps(pkg.url)) {
      throw std::runtime_error("manifest: package URL must use https: " + platform);
    }
    if (!isSha256Hex(pkg.sha256)) {
      throw std::runtime_error("manifest: bad sha256 for " + platform);
    }
    m.packages.emplace(platform, std::move(pkg));
  }
  return m;
}

Decision decide(const Manifest& manifest, const Version& current, Channel channel, std::string_view platform,
                std::string_view language) {
  Decision d;
  if (channel == Channel::Stable && manifest.channel != Channel::Stable) {
    d.verdict = Verdict::WrongChannel;
    return d;
  }
  if (!(current < manifest.version)) {
    d.verdict = Verdict::UpToDate;  // same or older: never a downgrade
    return d;
  }
  const auto it = manifest.packages.find(std::string(platform));
  if (it == manifest.packages.end()) {
    d.verdict = Verdict::NoPackage;
    return d;
  }
  Offer o;
  o.version = manifest.version;
  o.package = it->second;
  o.required = current < manifest.minimumVersion;
  o.notifyOnly = platform == kLinuxDeb;
  if (const auto n = manifest.notes.find(std::string(language)); n != manifest.notes.end()) {
    o.notes = n->second;
  } else if (const auto en = manifest.notes.find("en"); en != manifest.notes.end()) {
    o.notes = en->second;
  }
  d.verdict = Verdict::Offer;
  d.offer = std::move(o);
  return d;
}

}  // namespace od::core::update
