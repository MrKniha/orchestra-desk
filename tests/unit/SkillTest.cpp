#include <filesystem>
#include <fstream>

#include <gtest/gtest.h>

#include "od/core/skills/Skill.hpp"

using namespace od::core::skills;
namespace fs = std::filesystem;

namespace {

const char* kValid = R"(---
name: pdf-tools
description: Fill and merge PDF forms. Use when the user asks about PDF files.
version: 1.2.0
author: Book
requires:
  - base-utils@^1.0.0
  - name: other
    version: ">=2.0.0 <3.0.0"
permissions:
  - fs.read
  - permission: fs.write
    scope: workspace
runtimes: [python3]
allowed-tools: fs.read fs.write
x-custom: 1
---
# PDF tools

Steps go here.
)";

void write(const fs::path& p, const std::string& text) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << text;
}

}  // namespace

TEST(SkillParse, ReadsFrontMatterAndBody) {
  const auto s = parseSkillMd(kValid);
  ASSERT_TRUE(s.ok()) << s.errors.front();
  EXPECT_EQ(s.manifest.name, "pdf-tools");
  EXPECT_EQ(s.manifest.version, "1.2.0");
  ASSERT_EQ(s.manifest.requires_.size(), 2U);
  EXPECT_EQ(s.manifest.requires_[0].name, "base-utils");
  EXPECT_EQ(s.manifest.requires_[0].range, "^1.0.0");
  EXPECT_EQ(s.manifest.requires_[1].range, ">=2.0.0 <3.0.0");
  EXPECT_TRUE(s.manifest.declares("fs.write"));
  EXPECT_FALSE(s.manifest.declares("network"));
  EXPECT_EQ(s.manifest.runtimes, std::vector<std::string>{"python3"});
  EXPECT_EQ(s.manifest.allowedTools.size(), 2U);
  EXPECT_EQ(s.body.rfind("# PDF tools", 0), 0U);
  ASSERT_EQ(s.warnings.size(), 1U);
  EXPECT_NE(s.warnings[0].find("x-custom"), std::string::npos);
}

TEST(SkillParse, RejectsInvalidWithClearErrors) {
  const auto expectError = [](const std::string& text, const std::string& fragment) {
    const auto s = parseSkillMd(text);
    ASSERT_FALSE(s.ok()) << text;
    EXPECT_NE(s.errors.front().find(fragment), std::string::npos) << s.errors.front();
  };
  expectError("# no front matter", "must start with a '---'");
  expectError("---\nname: x\n", "not closed");
  expectError("---\nname: [unclosed\n---\n", "invalid YAML");
  expectError("---\ndescription: d\n---\n", "name");
  expectError("---\nname: Bad_Name\ndescription: d\n---\n", "name");
  expectError("---\nname: ok\ndescription: " + std::string(1100, 'x') + "\n---\n", "description");
  expectError("---\nname: ok\ndescription: d\nversion: 1.0\n---\n", "version");
  expectError("---\nname: ok\ndescription: d\npermissions: [root]\n---\n", "permissions");
  expectError("---\n- a\n- b\n---\n", "mapping");
  expectError("---\nname: ok\ndescription: d\nrequires: [\"x@>>1\"]\n---\n", "requires/x");
}

TEST(SkillParse, AcceptsCrlfAndBom) {
  const auto s = parseSkillMd("\xEF\xBB\xBF---\r\nname: a\r\ndescription: b\r\n---\r\nbody\r\n");
  ASSERT_TRUE(s.ok());
  EXPECT_EQ(s.body, "body\n");
}

TEST(SemVerTest, ParsesOrdersAndMatchesRanges) {
  const auto v = [](const char* t) { return *SemVer::parse(t); };
  EXPECT_FALSE(SemVer::parse("1.2"));
  EXPECT_FALSE(SemVer::parse("01.2.3"));
  EXPECT_TRUE(v("1.0.0-beta") < v("1.0.0"));
  EXPECT_TRUE(v("1.2.3") < v("1.10.0"));
  EXPECT_TRUE(satisfies(v("1.4.0"), "^1.2.0"));
  EXPECT_FALSE(satisfies(v("2.0.0"), "^1.2.0"));
  EXPECT_TRUE(satisfies(v("0.2.5"), "^0.2.1"));
  EXPECT_FALSE(satisfies(v("0.3.0"), "^0.2.1"));
  EXPECT_TRUE(satisfies(v("1.2.9"), "~1.2.0"));
  EXPECT_FALSE(satisfies(v("1.3.0"), "~1.2.0"));
  EXPECT_TRUE(satisfies(v("2.5.0"), ">=2.0.0 <3.0.0"));
  EXPECT_FALSE(satisfies(v("3.0.0"), ">=2.0.0 <3.0.0"));
  EXPECT_TRUE(satisfies(v("1.0.0"), "1"));
  EXPECT_TRUE(satisfies(v("9.9.9"), "*"));
  std::string error;
  EXPECT_FALSE(satisfies(v("1.0.0"), "!1.0.0", &error));
  EXPECT_FALSE(error.empty());
}

TEST(SkillDeps, ReportsMissingDisabledVersionAndCycles) {
  auto problems = checkDependencies({{"a", "1.0.0", true, {{"b", "^1.0.0"}}}, {"b", "2.0.0", true, {}}});
  ASSERT_EQ(problems.size(), 1U);
  EXPECT_NE(problems[0].find("installed is 2.0.0"), std::string::npos);
  problems = checkDependencies({{"a", "1.0.0", true, {{"missing", ""}}}});
  EXPECT_NE(problems.at(0).find("not installed"), std::string::npos);
  problems = checkDependencies({{"a", "1.0.0", true, {{"b", ""}}}, {"b", "1.0.0", false, {}}});
  EXPECT_NE(problems.at(0).find("disabled"), std::string::npos);
  problems = checkDependencies({{"a", "1.0.0", true, {{"b", ""}}}, {"b", "1.0.0", true, {{"a", ""}}}});
  ASSERT_FALSE(problems.empty());
  EXPECT_NE(problems.back().find("cycle"), std::string::npos);
  EXPECT_TRUE(checkDependencies({{"a", "1.0.0", true, {{"b", "^1"}}}, {"b", "1.5.0", true, {}}}).empty());
}

TEST(SkillDir, ChecksFilesHashesAndBinaries) {
  const auto dir = fs::temp_directory_path() / "od_skill_dir_test";
  fs::remove_all(dir);
  write(dir / "SKILL.md", "---\nname: demo\ndescription: d\n---\nbody\n");
  write(dir / "references/a.md", "ref");
  write(dir / "scripts/tool.bin", std::string("MZ\0\0\x01", 5));
  write(dir / "assets/logo.png", std::string("\x89PNG\0\0", 6));
  auto c = checkSkillDir(dir);
  ASSERT_TRUE(c.ok()) << c.allErrors().front();
  EXPECT_EQ(c.files.size(), 4U);
  EXPECT_EQ(c.files[0].path, "SKILL.md");
  EXPECT_EQ(c.files[0].sha256.size(), 64U);
  ASSERT_EQ(c.warnings.size(), 1U);  // the binary outside assets/
  EXPECT_NE(c.warnings[0].find("scripts/tool.bin"), std::string::npos);
  const auto before = c.contentHash;
  write(dir / "references/a.md", "changed");
  EXPECT_NE(hashSkillDir(dir), before);

  SkillLimits tiny;
  tiny.maxFiles = 2;
  EXPECT_FALSE(checkSkillDir(dir, tiny).ok());
  fs::remove(dir / "SKILL.md");
  EXPECT_FALSE(checkSkillDir(dir).ok());
  fs::remove_all(dir);
}

#if !defined(_WIN32)
TEST(SkillDir, RefusesSymlinks) {
  const auto dir = fs::temp_directory_path() / "od_skill_symlink_test";
  fs::remove_all(dir);
  write(dir / "SKILL.md", "---\nname: demo\ndescription: d\n---\n");
  fs::create_symlink("/etc/passwd", dir / "passwd");
  const auto c = checkSkillDir(dir);
  ASSERT_FALSE(c.ok());
  EXPECT_NE(c.allErrors().front().find("symbolic link"), std::string::npos);
  fs::remove_all(dir);
}
#endif
