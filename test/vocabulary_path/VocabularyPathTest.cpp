#include <gtest/gtest.h>

#include <map>
#include <string>

#include "vocabulary/VocabularyStore.h"

namespace {
struct Storage {
  std::map<std::string, std::string> files;
  bool failRename = false;
  int renames = 0;

  bool exists(const char* path) const { return files.count(path) != 0; }
  bool rename(const char* from, const char* to) {
    ++renames;
    if (failRename || !exists(from) || exists(to)) return false;
    files.emplace(to, files.at(from));
    files.erase(from);
    return true;
  }
};
}  // namespace

TEST(VocabularyPath, FreshCardDoesNotCreateFile) {
  Storage storage;
  EXPECT_TRUE(VocabularyStore::migrateLegacyHistory(storage));
  EXPECT_TRUE(storage.files.empty());
  EXPECT_EQ(storage.renames, 0);
}

TEST(VocabularyPath, RenamePreservesBytesAndIsIdempotent) {
  Storage storage;
  const std::string original = "{\"v\":1,\"id\":\"example\"}\n";
  storage.files[VocabularyStore::LEGACY_FILE_PATH] = original;
  ASSERT_TRUE(VocabularyStore::migrateLegacyHistory(storage));
  EXPECT_EQ(storage.files.at(VocabularyStore::FILE_PATH), original);
  EXPECT_FALSE(storage.exists(VocabularyStore::LEGACY_FILE_PATH));
  EXPECT_TRUE(VocabularyStore::migrateLegacyHistory(storage));
  EXPECT_EQ(storage.renames, 1);
}

TEST(VocabularyPath, BothFilesArePreserved) {
  Storage storage;
  storage.files[VocabularyStore::LEGACY_FILE_PATH] = "old";
  storage.files[VocabularyStore::FILE_PATH] = "new";
  EXPECT_TRUE(VocabularyStore::migrateLegacyHistory(storage));
  EXPECT_EQ(storage.files.at(VocabularyStore::LEGACY_FILE_PATH), "old");
  EXPECT_EQ(storage.files.at(VocabularyStore::FILE_PATH), "new");
  EXPECT_EQ(storage.renames, 0);
}

TEST(VocabularyPath, FailedRenamePreservesOriginal) {
  Storage storage;
  storage.files[VocabularyStore::LEGACY_FILE_PATH] = "old";
  storage.failRename = true;
  EXPECT_FALSE(VocabularyStore::migrateLegacyHistory(storage));
  EXPECT_EQ(storage.files.at(VocabularyStore::LEGACY_FILE_PATH), "old");
  EXPECT_FALSE(storage.exists(VocabularyStore::FILE_PATH));
  storage.failRename = false;
  EXPECT_TRUE(VocabularyStore::migrateLegacyHistory(storage));
  EXPECT_EQ(storage.files.at(VocabularyStore::FILE_PATH), "old");
}
