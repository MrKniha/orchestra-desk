#include <filesystem>

#include <QCoreApplication>
#include <QDateTime>

#include <gtest/gtest.h>

#include "od/core/chat/Chat.hpp"
#include "od/infra/db/AppSchema.hpp"
#include "od/infra/db/ConversationRepository.hpp"
#include "od/infra/db/DbReadPool.hpp"

using namespace od::core::chat;
using od::infra::db::ConversationRepository;
using od::infra::db::Database;

namespace {

constexpr std::int64_t kDay = 86'400'000'000;

struct Repo : ::testing::Test {
  Database db = Database::openInMemory();
  std::int64_t now = 1'700'000'000'000'000;

  void SetUp() override { od::infra::db::migrate(db, od::infra::db::appMigrations()); }

  void conv(const std::string& id, const std::string& title) {
    ConversationRepository::create(db, {id, std::nullopt, title, now, now, false});
  }
  Message msg(const std::string& id, const std::string& convId, std::optional<std::string> parent, Role role,
              const std::string& text) {
    now += 1000;
    Message m{id, convId, std::move(parent), role, text, now, std::nullopt};
    ConversationRepository::appendMessage(db, m);
    return m;
  }
};

}  // namespace

TEST(Chat, RoleStrings) {
  EXPECT_EQ(toString(Role::Assistant), "assistant");
  EXPECT_EQ(roleFromString("tool"), Role::Tool);
  EXPECT_FALSE(roleFromString("thinking").has_value());
}

TEST(Chat, TitleFromFirstMessage) {
  EXPECT_EQ(titleFromFirstMessage("  Ahoj svet \n druhý riadok"), "Ahoj svet");
  EXPECT_EQ(titleFromFirstMessage("   "), "Nový chat");
  const auto t = titleFromFirstMessage(std::string(200, 'a'));
  EXPECT_LE(QString::fromStdString(t).size(), 60);
}

TEST(Chat, FtsQueryIsSanitized) {
  EXPECT_EQ(toFtsQuery("ahoj svet"), R"("ahoj"* "svet"*)");
  EXPECT_EQ(toFtsQuery(R"(x" OR 1=1 -- NEAR(*))"), R"("x"* "OR"* "1"* "1"* "NEAR"*)");
  EXPECT_EQ(toFtsQuery(" !!! "), "");
}

TEST(Chat, TimeGroups) {
  const std::int64_t now = QDateTime(QDate(2026, 12, 7), QTime(12, 0)).toMSecsSinceEpoch() * 1000;
  ConversationSummary c;
  c.updatedUs = now - 1'000'000;
  EXPECT_EQ(timeGroupFor(c, now), TimeGroup::Today);
  c.updatedUs = now - kDay;
  EXPECT_EQ(timeGroupFor(c, now), TimeGroup::Yesterday);
  c.updatedUs = now - 3 * kDay;
  EXPECT_EQ(timeGroupFor(c, now), TimeGroup::Last7Days);
  c.updatedUs = now - 30 * kDay;
  EXPECT_EQ(timeGroupFor(c, now), TimeGroup::Older);
  c.pinned = true;
  EXPECT_EQ(timeGroupFor(c, now), TimeGroup::Pinned);
}

TEST_F(Repo, ListOrdersPinnedThenRecent) {
  conv("a", "A");
  now += 10;
  conv("b", "B");
  ConversationRepository::setPinned(db, "a", true);
  const auto list = ConversationRepository::list(db, std::nullopt);
  ASSERT_EQ(list.size(), 2U);
  EXPECT_EQ(list[0].id, "a");
  EXPECT_TRUE(list[0].pinned);
  EXPECT_TRUE(ConversationRepository::list(db, std::string("proj")).empty());
}

TEST_F(Repo, BranchingKeepsBothPathsAndSwitches) {
  conv("c", "Chat");
  msg("u1", "c", std::nullopt, Role::User, "Ahoj");
  msg("a1", "c", "u1", Role::Assistant, "Dobrý deň");
  // Edit of u1 → sibling u1b starts a new branch.
  msg("u1b", "c", std::nullopt, Role::User, "Ahoj, upravené");
  msg("a1b", "c", "u1b", Role::Assistant, "Odpoveď 2");

  auto branch = ConversationRepository::activeBranch(db, "c");
  ASSERT_EQ(branch.size(), 2U);
  EXPECT_EQ(branch[0].id, "u1b");
  EXPECT_EQ(branch[1].id, "a1b");
  EXPECT_EQ(ConversationRepository::siblings(db, "u1b"), (std::vector<std::string>{"u1", "u1b"}));

  ConversationRepository::selectBranch(db, "c", "u1");
  branch = ConversationRepository::activeBranch(db, "c");
  ASSERT_EQ(branch.size(), 2U);
  EXPECT_EQ(branch[0].id, "u1");
  EXPECT_EQ(branch[1].id, "a1");
}

TEST_F(Repo, SearchFindsMessagesAndTitlesIgnoringDiacritics) {
  conv("c1", "Recept na guláš");
  conv("c2", "Iné");
  msg("m1", "c2", std::nullopt, Role::User, "Aký je najlepší žltý syr?");
  auto hits = ConversationRepository::search(db, "gulas");
  ASSERT_EQ(hits.size(), 1U);
  EXPECT_EQ(hits[0].conversationId, "c1");
  EXPECT_FALSE(hits[0].messageId.has_value());

  hits = ConversationRepository::search(db, "zlt");
  ASSERT_EQ(hits.size(), 1U);
  EXPECT_EQ(hits[0].messageId, "m1");
  EXPECT_NE(hits[0].snippet.find("[žltý]"), std::string::npos) << hits[0].snippet;
  EXPECT_TRUE(ConversationRepository::search(db, "\"; DROP TABLE messages; --").empty());
}

TEST_F(Repo, RenameUpdatesSearchAndDeleteCascades) {
  conv("c", "Staré meno");
  msg("m", "c", std::nullopt, Role::User, "text");
  ConversationRepository::rename(db, "c", "Nové meno", now + 1);
  EXPECT_EQ(ConversationRepository::get(db, "c")->title, "Nové meno");
  EXPECT_EQ(ConversationRepository::search(db, "nove").size(), 1U);
  EXPECT_TRUE(ConversationRepository::search(db, "stare").empty());
  ConversationRepository::remove(db, "c");
  EXPECT_FALSE(ConversationRepository::get(db, "c").has_value());
  EXPECT_TRUE(ConversationRepository::search(db, "text").empty());
}

TEST(DbReadPool, DeliversResultOnContextThread) {
  int argc = 1;
  char name[] = "t";
  char* argv[] = {name, nullptr};
  QCoreApplication app(argc, argv);
  const auto path = std::filesystem::temp_directory_path() / "od_readpool.db";
  std::filesystem::remove(path);
  {
    auto db = Database::open(path);
    od::infra::db::migrate(db, od::infra::db::appMigrations());
    ConversationRepository::create(db, {"x", std::nullopt, "X", 1, 1, false});
  }
  std::vector<ConversationSummary> got;
  std::string error;
  {
    od::infra::db::DbReadPool pool(path);
    QObject context;
    pool.read([](Database& db) { return ConversationRepository::list(db, std::nullopt); }, &context,
              [&](std::vector<ConversationSummary> list) { got = std::move(list); });
    pool.read([](Database& db) { return db.prepare("SELECT nope FROM nowhere").step(); }, &context, [](bool) {},
              [&](const std::string& e) { error = e; });
    pool.waitForDone();
    QCoreApplication::processEvents();
  }
  ASSERT_EQ(got.size(), 1U);
  EXPECT_EQ(got[0].title, "X");
  EXPECT_NE(error.find("no such"), std::string::npos);
  std::filesystem::remove(path);
}
