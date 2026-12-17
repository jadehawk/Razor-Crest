#include <Epub/Epub/PageLink.h>
#include <gtest/gtest.h>

#include <cstring>
#include <new>
#include <string>

TEST(PageLinkTest, HitAreaIncludesFingerSlopAndMinimumWidth) {
  PageLink link;
  link.x = 100;
  link.y = 50;
  link.width = 8;
  link.height = 20;

  EXPECT_TRUE(link.contains(90, 44, 6, 28));
  EXPECT_TRUE(link.contains(117, 75, 6, 28));
  EXPECT_FALSE(link.contains(89, 50, 6, 28));
  EXPECT_FALSE(link.contains(118, 50, 6, 28));
  EXPECT_FALSE(link.contains(100, 76, 6, 28));
}

TEST(PageLinkTest, CacheHrefPreservesFixedWidthAndZeroPadding) {
  PageLink link;
  char field[FOOTNOTE_HREF_LEN];
  memset(field, 0xAA, sizeof(field));
  link.copyCacheHref(field);
  for (const auto ch : field) EXPECT_EQ(ch, '\0');
  ASSERT_TRUE(link.setHref("#note", 5));
  link.copyCacheHref(field);
  EXPECT_STREQ(field, "#note");
  for (size_t i = 5; i < sizeof(field); ++i) EXPECT_EQ(field[i], '\0');
}

TEST(PageLinkTest, FullPageUsesCompactRecordsAndRejectsOnlyInvalidOrExcessLinks) {
  static_assert(sizeof(PageLink) <= 2 * sizeof(void*) + 8);
  PageLinkList links;
  EXPECT_FALSE(links.add("", 0, 0, 8, 16));
  EXPECT_FALSE(links.add("#note", 0, 0, 0, 16));
  const std::string longest = "#" + std::string(FOOTNOTE_HREF_LEN - 2, 'h');
  ASSERT_TRUE(links.add(longest.c_str(), 0, 0, 8, 16));
  for (size_t i = 1; i < PageLinkList::CAPACITY; ++i) {
    const auto href = "#note-" + std::to_string(i);
    ASSERT_TRUE(links.add(href.c_str(), 0, i, 8, 16));
  }
  EXPECT_FALSE(links.add("#overflow", 0, 0, 8, 16));
  EXPECT_FALSE(links.allocationFailed());
  EXPECT_EQ(links.size(), PageLinkList::CAPACITY);
  EXPECT_STREQ(links[0].href(), longest.c_str());
  EXPECT_STREQ(links[31].href(), "#note-31");
}

TEST(PageLinkTest, CarryAndMovePreserveHrefOwnershipWithoutDuplicatingStrings) {
  PageLinkList from, to;
  ASSERT_TRUE(from.add("#one", 0, 0, 8, 16));
  ASSERT_TRUE(from.add("#two", 0, 16, 8, 16));
  ASSERT_TRUE(from.add("#three", 0, 32, 8, 16));
  auto* moved = from.begin() + 1;
  const char* original = moved->href();
  ASSERT_TRUE(to.append(std::move(*moved)));
  EXPECT_EQ(from.erase(moved), from.begin() + 1);
  EXPECT_STREQ(from[1].href(), "#three");
  EXPECT_EQ(to[0].href(), original);
  PageLinkList reader;
  reader = std::move(to);
  EXPECT_TRUE(to.empty());
  EXPECT_EQ(reader[0].href(), original);
  reader.clear();
  EXPECT_TRUE(reader.empty());
}
