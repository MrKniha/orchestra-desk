#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace od::core::update {

// SemVer 2.0.0 (https://semver.org). Build metadata is kept but ignored when comparing.
struct Version {
  std::uint64_t major = 0;
  std::uint64_t minor = 0;
  std::uint64_t patch = 0;
  std::vector<std::string> prerelease;  // "beta.2" -> {"beta", "2"}
  std::string build;

  [[nodiscard]] static std::optional<Version> parse(std::string_view text);
  [[nodiscard]] std::string toString() const;
};

// <0, 0, >0 like strcmp; precedence rules of SemVer section 11.
[[nodiscard]] int compare(const Version& a, const Version& b);
inline bool operator<(const Version& a, const Version& b) {
  return compare(a, b) < 0;
}
inline bool operator==(const Version& a, const Version& b) {
  return compare(a, b) == 0;
}

enum class Channel : std::uint8_t { Stable, Beta };
[[nodiscard]] std::optional<Channel> channelFromString(std::string_view s);
[[nodiscard]] std::string_view toString(Channel c);

struct Package {
  std::string url;     // https only
  std::string sha256;  // lower-case hex, 64 chars
  std::uint64_t size = 0;
};

// Spec 14.5: the signed payload of update-manifest.json.
struct Manifest {
  Channel channel = Channel::Stable;
  Version version;
  Version minimumVersion;                    // older installs must update
  std::string released;                      // ISO date, informative
  std::map<std::string, std::string> notes;  // language -> text ("en" always present)
  std::map<std::string, Package> packages;   // platform key -> package
};

// Throws std::runtime_error with a reason on anything malformed or unsafe (non-https URL, bad hash, ...).
[[nodiscard]] Manifest parseManifest(std::string_view json);

// Platform keys used in Manifest::packages.
inline constexpr std::string_view kWindowsX64 = "windows-x64";
inline constexpr std::string_view kMacArm64 = "macos-arm64";
inline constexpr std::string_view kMacX64 = "macos-x86_64";
inline constexpr std::string_view kLinuxAppImage = "linux-x86_64-appimage";
inline constexpr std::string_view kLinuxDeb = "linux-x86_64-deb";

struct Offer {
  Version version;
  Package package;
  std::string notes;
  bool required = false;    // the running version is below minimumVersion
  bool notifyOnly = false;  // .deb: the system package manager installs it
};

enum class Verdict : std::uint8_t { Offer, UpToDate, WrongChannel, NoPackage };

struct Decision {
  Verdict verdict = Verdict::UpToDate;
  std::optional<Offer> offer;
};

// Never offers a version that is not strictly newer than `current` (downgrade protection, acceptance 32).
// The stable channel takes only stable manifests; the beta channel takes both.
[[nodiscard]] Decision decide(const Manifest& manifest, const Version& current, Channel channel,
                              std::string_view platform, std::string_view language);

[[nodiscard]] bool isSha256Hex(std::string_view s);

}  // namespace od::core::update
