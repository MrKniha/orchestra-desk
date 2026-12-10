#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include <QCoreApplication>
#include <QTcpServer>

#include <gtest/gtest.h>

#include "od/infra/sandbox/Sandbox.hpp"

#ifndef _WIN32
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using namespace od::infra::sandbox;
using namespace std::chrono_literals;

namespace {

const std::string kProbe = OD_SANDBOX_PROBE;

struct SandboxTest : ::testing::Test {
  fs::path base = fs::temp_directory_path() / "od_sandbox_test";
  fs::path ws = base / "ws";
  fs::path outside = base / "outside";
  std::unique_ptr<ISandbox> sandbox = makePlatformSandbox();
  SandboxSpec spec;

  void SetUp() override {
    if (!sandbox->available()) {
      GTEST_SKIP() << sandbox->name() << " is not available here";
    }
    // Windows releases a killed process's handles asynchronously, so the folder can stay locked for a moment.
    std::error_code ec;
    for (int i = 0; i < 50 && (fs::remove_all(base, ec), ec); ++i) {
      std::this_thread::sleep_for(100ms);
    }
    ASSERT_FALSE(ec) << ec.message();
    fs::create_directories(ws);
    fs::create_directories(outside);
    std::ofstream(ws / "in.txt") << "inside";
    std::ofstream(outside / "secret.txt") << "secret";
    spec.workspace = ws;
  }
  void TearDown() override {
    std::error_code ec;
    fs::remove_all(base, ec);
  }

  RunResult probe(std::vector<std::string> args, RunOptions options = {}) {
    if (options.timeout == RunOptions{}.timeout) {
      options.timeout = 20s;
    }
    return run(*sandbox, spec, kProbe, args, options);
  }
  RunResult probe(std::vector<std::string> args, std::chrono::milliseconds timeout) {
    RunOptions o;
    o.timeout = timeout;
    return probe(std::move(args), o);
  }
};

bool runningAsRoot() {
#ifdef _WIN32
  return false;
#else
  return ::geteuid() == 0;
#endif
}

}  // namespace

TEST_F(SandboxTest, RunsAndCapturesOutput) {
  const auto r = probe({"echo", "ahoj"});
  ASSERT_TRUE(r.started) << r.error;
  EXPECT_EQ(r.exitCode, 0);
  EXPECT_NE(r.out.find("ahoj"), std::string::npos);
  EXPECT_FALSE(r.timedOut);
}

TEST_F(SandboxTest, ReadOnlyWorkspaceCanBeReadNotWritten) {
  EXPECT_EQ(probe({"read", (ws / "in.txt").string()}).exitCode, 0);
  EXPECT_EQ(probe({"write", (ws / "new.txt").string(), "x"}).exitCode, 3);
  EXPECT_FALSE(fs::exists(ws / "new.txt"));
}

TEST_F(SandboxTest, WritableWorkspaceButNothingOutside) {
  spec.writableWorkspace = true;
  EXPECT_EQ(probe({"write", (ws / "new.txt").string(), "x"}).exitCode, 0);
  EXPECT_TRUE(fs::exists(ws / "new.txt"));
  EXPECT_EQ(probe({"write", (outside / "escape.txt").string(), "x"}).exitCode, 3);
  EXPECT_FALSE(fs::exists(outside / "escape.txt"));
}

TEST_F(SandboxTest, CannotReadOutsideTheWorkspace) {
  const auto r = probe({"read", (outside / "secret.txt").string()});
  EXPECT_EQ(r.exitCode, 3);
  EXPECT_EQ(r.out.find("secret"), std::string::npos);
}

TEST_F(SandboxTest, NoNetworkMeansNoNetwork) {
  QTcpServer server;
  ASSERT_TRUE(server.listen(QHostAddress::LocalHost, 0));
  const auto port = std::to_string(server.serverPort());
  ASSERT_EQ(run(*makeUnconfined(), spec, kProbe, {"connect", port}).exitCode, 0);  // the probe itself works
  EXPECT_EQ(probe({"connect", port}).exitCode, 3);
}

TEST_F(SandboxTest, SecretsAreNotInheritedAndExtraEnvIs) {
  qputenv("OD_TEST_SECRET", "hunter2");
  RunOptions o;
  o.extraEnv = {{"OD_GIVEN", "yes"}};
  EXPECT_EQ(probe({"env", "OD_TEST_SECRET"}, o).out.find("hunter2"), std::string::npos);
  EXPECT_NE(probe({"env", "OD_GIVEN"}, o).out.find("yes"), std::string::npos);
}

TEST_F(SandboxTest, ProcessCountIsLimited) {
  if (runningAsRoot()) {
    GTEST_SKIP() << "RLIMIT_NPROC does not apply to root";
  }
  spec.maxProcesses = 8;
  const auto r = probe({"spawn", "200"}, 30s);
  ASSERT_TRUE(r.started) << r.error;
  EXPECT_LT(std::atoi(r.out.c_str()), 50) << r.out;
}

TEST_F(SandboxTest, TimeoutKillsTheWholeTree) {
  spec.writableWorkspace = true;
  const auto marker = ws / "orphan-alive.txt";
  const auto start = std::chrono::steady_clock::now();
  const auto r = probe({"spawn-orphan", marker.string()}, 500ms);
  EXPECT_TRUE(r.timedOut);
  EXPECT_LT(std::chrono::steady_clock::now() - start, 3s);  // graceful, then forced after 500 ms
  std::this_thread::sleep_for(2500ms);                      // the child would write the marker after 1.5 s
  EXPECT_FALSE(fs::exists(marker));
}

TEST_F(SandboxTest, CancelStopsTheRun) {
  std::atomic<bool> cancel{false};
  std::thread t([&] {
    std::this_thread::sleep_for(200ms);
    cancel = true;
  });
  RunOptions o;
  o.cancel = &cancel;
  const auto r = probe({"sleep", "30000"}, o);
  t.join();
  EXPECT_TRUE(r.cancelled);
}

TEST(SandboxRun, MissingProgramAndUnavailableSandboxAreReported) {
  auto none = makeUnconfined();
  SandboxSpec spec;
  spec.workspace = fs::temp_directory_path();
  const auto r = run(*none, spec, "od-no-such-program-xyz", {});
  EXPECT_FALSE(r.started);
  EXPECT_NE(r.error.find("not found"), std::string::npos);
  EXPECT_FALSE(none->confines());
}

int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
