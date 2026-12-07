#include <array>
#include <filesystem>

#include <gtest/gtest.h>

#include "od/infra/db/AppSchema.hpp"
#include "od/infra/db/Database.hpp"

using namespace od::infra::db;

namespace {

std::filesystem::path tempDb(const char* name) {
  auto p = std::filesystem::temp_directory_path() / name;
  std::filesystem::remove(p);
  std::filesystem::remove(p.string() + "-wal");
  std::filesystem::remove(p.string() + "-shm");
  return p;
}

constexpr std::array kTwo{
    Migration{1, "a", "CREATE TABLE a(x INTEGER);"},
    Migration{2, "b", "CREATE TABLE b(y TEXT, a_id INTEGER REFERENCES a(rowid));"},
};

}  // namespace

TEST(Database, OpensWithWalAndForeignKeys) {
  auto db = Database::open(tempDb("od_db_wal.db"));
  auto jm = db.prepare("PRAGMA journal_mode");
  ASSERT_TRUE(jm.step());
  EXPECT_EQ(jm.text(0), "wal");
  auto fk = db.prepare("PRAGMA foreign_keys");
  ASSERT_TRUE(fk.step());
  EXPECT_EQ(fk.int64(0), 1);
}

TEST(Database, BindAndReadRoundTrip) {
  auto db = Database::openInMemory();
  db.exec("CREATE TABLE t(i INTEGER, r REAL, s TEXT, n TEXT)");
  db.prepare("INSERT INTO t VALUES(?,?,?,?)")
      .bind(1, std::int64_t{-5})
      .bind(2, 2.5)
      .bind(3, std::string_view("žluťoučký\0x", 11))
      .bind(4, std::optional<std::string>{})
      .run();
  auto st = db.prepare("SELECT i, r, s, n FROM t");
  ASSERT_TRUE(st.step());
  EXPECT_EQ(st.int64(0), -5);
  EXPECT_DOUBLE_EQ(st.real(1), 2.5);
  EXPECT_EQ(st.text(2), std::string("žluťoučký\0x", 11));
  EXPECT_FALSE(st.optText(3).has_value());
  EXPECT_FALSE(st.step());
}

TEST(Database, BadSqlThrowsDbError) {
  auto db = Database::openInMemory();
  EXPECT_THROW(db.exec("NOT SQL"), DbError);
  EXPECT_THROW((void)db.prepare("SELECT * FROM missing"), DbError);
}

TEST(Database, TransactionRollsBackWithoutCommit) {
  auto db = Database::openInMemory();
  db.exec("CREATE TABLE t(x)");
  {
    Transaction tx(db);
    db.exec("INSERT INTO t VALUES(1)");
  }
  auto st = db.prepare("SELECT COUNT(*) FROM t");
  st.step();
  EXPECT_EQ(st.int64(0), 0);
}

TEST(Migrations, AppliesOnceAndRecordsVersion) {
  auto db = Database::openInMemory();
  EXPECT_EQ(migrate(db, kTwo), 2);
  EXPECT_EQ(schemaVersion(db), 2);
  EXPECT_EQ(migrate(db, kTwo), 0);
}

TEST(Migrations, UpgradesFromEachPreviousVersion) {
  auto db = Database::openInMemory();
  EXPECT_EQ(migrate(db, std::span(kTwo).first(1)), 1);
  EXPECT_EQ(migrate(db, kTwo), 1);
  EXPECT_EQ(schemaVersion(db), 2);
}

TEST(Migrations, RefusesNewerDatabase) {
  auto db = Database::openInMemory();
  migrate(db, kTwo);
  EXPECT_THROW(migrate(db, std::span(kTwo).first(1)), DbError);
}

TEST(Migrations, FailedMigrationLeavesNoTrace) {
  auto db = Database::openInMemory();
  const std::array bad{
      Migration{1, "ok", "CREATE TABLE ok(x);"},
      Migration{2, "bad", "CREATE TABLE half(x); THIS IS NOT SQL;"},
  };
  EXPECT_THROW(migrate(db, bad), DbError);
  EXPECT_EQ(schemaVersion(db), 1);
  auto st = db.prepare("SELECT COUNT(*) FROM sqlite_master WHERE name = 'half'");
  st.step();
  EXPECT_EQ(st.int64(0), 0);
}

TEST(Migrations, RejectsUnorderedList) {
  auto db = Database::openInMemory();
  const std::array unordered{Migration{2, "b", "SELECT 1;"}, Migration{1, "a", "SELECT 1;"}};
  EXPECT_THROW(migrate(db, unordered), DbError);
}

TEST(AppSchema, MigratesCleanDatabase) {
  auto db = Database::open(tempDb("od_app_schema.db"));
  EXPECT_GE(migrate(db, appMigrations()), 1);
  EXPECT_EQ(schemaVersion(db), appMigrations().back().version);
}
