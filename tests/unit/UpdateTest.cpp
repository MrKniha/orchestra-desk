// Updater rules (spec 14.5, acceptance 32): SemVer order, manifest validation, Ed25519 envelope, downgrade protection.
#include <stdexcept>

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include "od/core/update/Update.hpp"
#include "od/infra/updater/Updater.hpp"

using namespace od::core::update;
namespace up = od::infra::updater;

namespace {

Version v(const char* s) {
  return Version::parse(s).value();
}

std::string manifestJson(const std::string& version, const std::string& channel = "stable",
                         const std::string& minimum = "0.1.0") {
  return "{\"schema\":1,\"channel\":\"" + channel + "\",\"version\":\"" + version + "\",\"minimumVersion\":\"" +
         minimum +
         "\",\"notes\":{\"en\":\"Fixes\",\"sk\":\"Opravy\"},\"packages\":{\"windows-x64\":{\"url\":\"https://"
         "example.org/od.exe\",\"sha256\":\"" +
         std::string(64, 'a') +
         "\",\"size\":5},\"linux-x86_64-deb\":{\"url\":\"https://example.org/od.deb\","
         "\"sha256\":\"" +
         std::string(64, 'b') + "\"}}}";
}

QByteArray qb(const std::string& s) {
  return QByteArray::fromStdString(s);
}

}  // namespace

TEST(Update, SemVerParsesAndOrders) {
  EXPECT_EQ(v("1.2.3").toString(), "1.2.3");
  EXPECT_EQ(v("1.0.0-beta.2+build.7").toString(), "1.0.0-beta.2+build.7");
  for (const char* bad : {"1.2", "01.2.3", "1.2.3-", "1.2.3-01", "a.b.c", "1.2.3.4", ""}) {
    EXPECT_FALSE(Version::parse(bad)) << bad;
  }
  // SemVer 2.0.0 section 11 example chain.
  const char* chain[] = {"1.0.0-alpha", "1.0.0-alpha.1", "1.0.0-alpha.beta",
                         "1.0.0-beta",  "1.0.0-beta.2",  "1.0.0-beta.11",
                         "1.0.0-rc.1",  "1.0.0",         "1.0.1",
                         "1.1.0",       "2.0.0"};
  for (std::size_t i = 0; i + 1 < std::size(chain); ++i) {
    EXPECT_TRUE(v(chain[i]) < v(chain[i + 1])) << chain[i] << " < " << chain[i + 1];
    EXPECT_FALSE(v(chain[i + 1]) < v(chain[i]));
  }
  EXPECT_TRUE(v("1.0.0+a") == v("1.0.0+b"));  // build metadata does not count
}

TEST(Update, ManifestRejectsUnsafeContent) {
  EXPECT_NO_THROW((void)parseManifest(manifestJson("1.0.0")));
  auto plainHttp = manifestJson("1.0.0");
  plainHttp.replace(plainHttp.find("https://"), 8, "http://");
  EXPECT_THROW((void)parseManifest(plainHttp), std::runtime_error);
  auto badHash = manifestJson("1.0.0");
  badHash.replace(badHash.find(std::string(64, 'a')), 64, std::string(63, 'a'));
  EXPECT_THROW((void)parseManifest(badHash), std::runtime_error);
  EXPECT_THROW((void)parseManifest(manifestJson("1.0")), std::runtime_error);
  EXPECT_THROW((void)parseManifest(manifestJson("1.0.0", "nightly")), std::runtime_error);
  EXPECT_THROW((void)parseManifest(manifestJson("1.0.0", "stable", "2.0.0")), std::runtime_error);
  EXPECT_THROW((void)parseManifest("{\"schema\":2}"), std::runtime_error);
  EXPECT_THROW((void)parseManifest("not json"), std::runtime_error);
  // Fields of the wrong type are manifest errors too (found by od_fuzz_update_manifest).
  EXPECT_THROW((void)parseManifest("{\"schema\":\"1\"}"), std::runtime_error);
  EXPECT_THROW((void)parseManifest("{\"schema\":1,\"channel\":7}"), std::runtime_error);
  auto wrongUrl = nlohmann::json::parse(manifestJson("1.0.0"));
  wrongUrl["packages"]["windows-x64"]["url"] = 5;
  EXPECT_THROW((void)parseManifest(wrongUrl.dump()), std::runtime_error);
}

TEST(Update, NeverOffersADowngradeOrTheSameVersion) {
  const auto m = parseManifest(manifestJson("1.0.0"));
  EXPECT_TRUE(decide(m, v("2.0.0"), Channel::Stable, kWindowsX64, "en").verdict == Verdict::UpToDate);
  EXPECT_TRUE(decide(m, v("1.0.0"), Channel::Stable, kWindowsX64, "en").verdict == Verdict::UpToDate);
  EXPECT_TRUE(decide(m, v("1.0.1-beta.1"), Channel::Beta, kWindowsX64, "en").verdict == Verdict::UpToDate);
  const auto d = decide(m, v("1.0.0-rc.1"), Channel::Stable, kWindowsX64, "sk");
  ASSERT_TRUE(d.verdict == Verdict::Offer);
  EXPECT_EQ(d.offer->notes, "Opravy");
  EXPECT_FALSE(d.offer->required);
}

TEST(Update, ChannelsPlatformsAndRequiredUpdates) {
  const auto beta = parseManifest(manifestJson("2.0.0-beta.1", "beta", "1.5.0"));
  EXPECT_TRUE(decide(beta, v("1.0.0"), Channel::Stable, kWindowsX64, "en").verdict == Verdict::WrongChannel);
  const auto d = decide(beta, v("1.0.0"), Channel::Beta, kWindowsX64, "de");
  ASSERT_TRUE(d.verdict == Verdict::Offer);
  EXPECT_TRUE(d.offer->required);      // 1.0.0 is below minimumVersion 1.5.0
  EXPECT_EQ(d.offer->notes, "Fixes");  // falls back to English
  EXPECT_TRUE(decide(beta, v("1.0.0"), Channel::Beta, kMacArm64, "en").verdict == Verdict::NoPackage);
  const auto deb = decide(beta, v("1.0.0"), Channel::Beta, kLinuxDeb, "en");
  ASSERT_TRUE(deb.offer);
  EXPECT_TRUE(deb.offer->notifyOnly);
}

TEST(Update, EnvelopeAcceptsOnlyTheRightSignature) {
  const auto keys = up::generateKeyPair();
  EXPECT_EQ(up::publicKeyFor(keys.privateKey), keys.publicKey);
  const QByteArray payload = qb(manifestJson("1.0.0"));
  const QByteArray envelope = up::makeEnvelope(payload, keys.privateKey);
  EXPECT_EQ(up::openEnvelope(envelope, keys.publicKey).version.toString(), "1.0.0");

  // Another key.
  EXPECT_THROW((void)up::openEnvelope(envelope, up::generateKeyPair().publicKey), std::runtime_error);
  // A changed payload with the old signature: a downgrade or a swapped package must not pass.
  QByteArray tampered = envelope;
  const QByteArray oldB64 = payload.toBase64();
  const QByteArray newB64 = qb(manifestJson("9.0.0")).toBase64();
  tampered.replace(oldB64, newB64);
  ASSERT_NE(tampered, envelope);
  EXPECT_THROW((void)up::openEnvelope(tampered, keys.publicKey), std::runtime_error);
  // Not an envelope, a raw manifest, a short key.
  EXPECT_THROW((void)up::openEnvelope(payload, keys.publicKey), std::runtime_error);
  EXPECT_THROW((void)up::openEnvelope(envelope, keys.publicKey.left(31)), std::runtime_error);
  EXPECT_FALSE(up::verifyEd25519(keys.publicKey, payload, QByteArray(64, '\0')));
}
