#include <HalStorage.h>
#include <XtcPageRaster.h>
#include <XtcParser.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <vector>

#include "activities/reader/XtcMemoryRecovery.h"

using namespace xtc;

namespace {

constexpr const char* kPath = "/book.xtc";
constexpr uint16_t kSide = 8;
constexpr uint8_t kFill = 0x55;

// 1-bit pages are row-major ((w+7)/8 * h); 2-bit pages are two column-major planes (w * ceil(h/8) * 2).
uint32_t payloadSize(uint32_t pageMagic) { return pageMagic == XTH_MAGIC ? kSide * ((kSide + 7) / 8) * 2 : 8; }

// One-page book: header, one page table entry, one page.
std::vector<uint8_t> buildBook(uint32_t containerMagic, uint32_t pageMagic) {
  XtcHeader header{};
  header.magic = containerMagic;
  header.versionMajor = 1;
  header.pageCount = 1;
  header.pageTableOffset = sizeof(XtcHeader);
  header.dataOffset = sizeof(XtcHeader) + sizeof(PageTableEntry);

  XtgPageHeader page{};
  page.magic = pageMagic;
  page.width = kSide;
  page.height = kSide;
  page.dataSize = payloadSize(pageMagic);

  PageTableEntry entry{header.dataOffset, static_cast<uint32_t>(sizeof(XtgPageHeader) + page.dataSize), kSide, kSide};

  std::vector<uint8_t> bytes(header.dataOffset + sizeof(XtgPageHeader) + page.dataSize, kFill);
  std::memcpy(bytes.data(), &header, sizeof(header));
  std::memcpy(bytes.data() + header.pageTableOffset, &entry, sizeof(entry));
  std::memcpy(bytes.data() + header.dataOffset, &page, sizeof(page));
  return bytes;
}

PageTableEntry* firstEntry(std::vector<uint8_t>& bytes) {
  return reinterpret_cast<PageTableEntry*>(bytes.data() + sizeof(XtcHeader));
}

struct DepthCase {
  const char* name;
  uint32_t containerMagic;
  uint32_t pageMagic;
  uint8_t expectedDepth;
};

class XtcParserDepth : public ::testing::TestWithParam<DepthCase> {};

// Matching files keep working, and mismatched ones (xtctool writes "XTC\0" around
// "XTH\0" pages) follow the bit depth of their pages.
TEST_P(XtcParserDepth, BitDepthFollowsPagesAndPageLoads) {
  const DepthCase& c = GetParam();
  Storage.setFile(kPath, buildBook(c.containerMagic, c.pageMagic));

  XtcParser parser;
  ASSERT_EQ(parser.open(kPath), XtcError::OK);
  EXPECT_EQ(parser.getBitDepth(), c.expectedDepth);

  PageInfo info{};
  ASSERT_TRUE(parser.getPageInfo(0, info));
  EXPECT_EQ(info.bitDepth, c.expectedDepth);

  const size_t expected = payloadSize(c.pageMagic);
  uint8_t buffer[64]{};
  ASSERT_EQ(parser.loadPage(0, buffer, sizeof(buffer)), expected);
  for (size_t i = 0; i < expected; i++) EXPECT_EQ(buffer[i], kFill) << "byte " << i;

  EXPECT_EQ(parser.loadPage(0, buffer, expected - 1), 0u);
  EXPECT_EQ(parser.getLastError(), XtcError::MEMORY_ERROR);

  struct StreamState {
    size_t streamed = 0;
    bool gray;
  } state{0, c.expectedDepth == 2};
  const XtcError status = parser.loadPageStreaming(
      0, &state,
      [](void* context, const uint8_t* first, const uint8_t* second, size_t size, size_t offset) {
        auto& state = *static_cast<StreamState*>(context);
        EXPECT_EQ(offset, state.streamed);
        EXPECT_EQ(second != nullptr, state.gray);
        for (size_t i = 0; i < size; i++) {
          EXPECT_EQ(first[i], kFill);
          if (second) {
            EXPECT_EQ(second[i], kFill);
          }
        }
        state.streamed += size;
      },
      3);
  EXPECT_EQ(status, XtcError::OK);
  EXPECT_EQ(state.streamed, state.gray ? expected / 2 : expected);
}

INSTANTIATE_TEST_SUITE_P(Containers, XtcParserDepth,
                         ::testing::Values(DepthCase{"XtcWithXtgPages", XTC_MAGIC, XTG_MAGIC, 1},
                                           DepthCase{"XtchWithXthPages", XTCH_MAGIC, XTH_MAGIC, 2},
                                           DepthCase{"XtcWithXthPages", XTC_MAGIC, XTH_MAGIC, 2},
                                           DepthCase{"XtchWithXtgPages", XTCH_MAGIC, XTG_MAGIC, 1}),
                         [](const ::testing::TestParamInfo<DepthCase>& info) { return info.param.name; });

// An unknown first-page magic does not override the container; the page is still rejected.
TEST(XtcParser, UnknownPageMagicKeepsContainerDepth) {
  for (const uint32_t container : {XTC_MAGIC, XTCH_MAGIC}) {
    Storage.setFile(kPath, buildBook(container, 0x12345678));
    XtcParser parser;
    ASSERT_EQ(parser.open(kPath), XtcError::OK);
    EXPECT_EQ(parser.getBitDepth(), container == XTCH_MAGIC ? 2 : 1);
    uint8_t buffer[64]{};
    EXPECT_EQ(parser.loadPage(0, buffer, sizeof(buffer)), 0u);
    EXPECT_EQ(parser.getLastError(), XtcError::INVALID_MAGIC);
  }
}

// A first-page offset beyond the file (including one that would overflow offset + 4)
// is ignored by the probe: open still succeeds with the container depth, the page fails.
TEST(XtcParser, OutOfRangeFirstPageOffsetKeepsContainerDepth) {
  for (const uint64_t offset : {uint64_t{1} << 40, std::numeric_limits<uint64_t>::max() - 1}) {
    auto bytes = buildBook(XTC_MAGIC, XTH_MAGIC);
    firstEntry(bytes)->dataOffset = offset;
    Storage.setFile(kPath, std::move(bytes));
    XtcParser parser;
    ASSERT_EQ(parser.open(kPath), XtcError::OK);
    EXPECT_EQ(parser.getBitDepth(), 1);
    uint8_t buffer[64]{};
    EXPECT_EQ(parser.loadPage(0, buffer, sizeof(buffer)), 0u);
  }
}

// A first page cut off inside its magic is ignored the same way.
TEST(XtcParser, TruncatedFirstPageKeepsContainerDepth) {
  auto bytes = buildBook(XTC_MAGIC, XTH_MAGIC);
  bytes.resize(sizeof(XtcHeader) + sizeof(PageTableEntry) + 2);
  Storage.setFile(kPath, std::move(bytes));
  XtcParser parser;
  ASSERT_EQ(parser.open(kPath), XtcError::OK);
  EXPECT_EQ(parser.getBitDepth(), 1);
  uint8_t buffer[64]{};
  EXPECT_EQ(parser.loadPage(0, buffer, sizeof(buffer)), 0u);
}

// Compare every output pixel against the original decoder, including
// padding and chunk boundaries that split a row or column.
TEST(XtcRaster, StreamedMasksMatchOriginalPixelDecoder) {
  constexpr uint16_t width = 13;
  constexpr uint16_t height = 11;
  for (const bool gray : {false, true}) {
    const size_t stride = ((gray ? height : width) + 7) / 8;
    const size_t plane = stride * (gray ? width : height);
    std::vector<uint8_t> first(plane), second(plane);
    for (size_t i = 0; i < plane; ++i) {
      first[i] = static_cast<uint8_t>(i * 37 + 0x53);
      second[i] = static_cast<uint8_t>(i * 71 + 0x91);
    }
    for (auto mask : {PageMask::Base, PageMask::Lsb, PageMask::Msb}) {
      if (!gray && mask != PageMask::Base) continue;
      std::vector<uint8_t> expected(width * height), full(expected.size()), streamed(expected.size());
      for (uint16_t y = 0; y < height; ++y) {
        for (uint16_t x = 0; x < width; ++x) {
          const size_t offset = gray ? (width - 1 - x) * stride + y / 8 : y * stride + x / 8;
          const unsigned shift = 7 - (gray ? y : x) % 8;
          const unsigned a = (first[offset] >> shift) & 1;
          const unsigned b = (second[offset] >> shift) & 1;
          const unsigned value = a * 2 + b;
          expected[y * width + x] = !gray                    ? !a
                                    : mask == PageMask::Base ? value >= 1
                                    : mask == PageMask::Lsb  ? value == 1
                                                             : value == 1 || value == 2;
        }
      }
      auto drawFull = [&](uint16_t x, uint16_t y) {
        ASSERT_LT(x, width);
        ASSERT_LT(y, height);
        full[y * width + x] = 1;
      };
      auto drawStreamed = [&](uint16_t x, uint16_t y) {
        ASSERT_LT(x, width);
        ASSERT_LT(y, height);
        streamed[y * width + x] = 1;
      };
      paintPageChunk(width, height, first.data(), gray ? second.data() : nullptr, plane, 0, mask, drawFull);
      for (size_t offset = 0; offset < plane; offset += 3) {
        const size_t count = std::min<size_t>(3, plane - offset);
        paintPageChunk(width, height, first.data() + offset, gray ? second.data() + offset : nullptr, count, offset,
                       mask, drawStreamed);
      }
      EXPECT_EQ(full, expected);
      EXPECT_EQ(streamed, expected);
    }
  }
}

TEST(XtcParser, StreamingPairsDistinctPlanesAndRejectsMalformedPages) {
  auto book = buildBook(XTCH_MAGIC, XTH_MAGIC);
  const size_t start = sizeof(XtcHeader) + sizeof(PageTableEntry) + sizeof(XtgPageHeader);
  for (size_t i = 0; i < 8; ++i) {
    book[start + i] = static_cast<uint8_t>(i + 1);
    book[start + 8 + i] = static_cast<uint8_t>(0x80 + i);
  }
  Storage.setFile(kPath, book);
  XtcParser parser;
  ASSERT_EQ(parser.open(kPath), XtcError::OK);
  size_t seen = 0;
  const auto callback = [](void* context, const uint8_t* first, const uint8_t* second, size_t count, size_t offset) {
    auto& seen = *static_cast<size_t*>(context);
    EXPECT_EQ(offset, seen);
    ASSERT_NE(second, nullptr);
    for (size_t i = 0; i < count; ++i) {
      EXPECT_EQ(first[i], offset + i + 1);
      EXPECT_EQ(second[i], 0x80 + offset + i);
    }
    seen += count;
  };
  EXPECT_EQ(parser.loadPageStreaming(0, &seen, callback, 0), XtcError::MEMORY_ERROR);
  EXPECT_EQ(parser.loadPageStreaming(0, nullptr, nullptr), XtcError::MEMORY_ERROR);
  EXPECT_EQ(parser.loadPageStreaming(1, &seen, callback), XtcError::PAGE_OUT_OF_RANGE);
  EXPECT_EQ(parser.loadPageStreaming(0, &seen, callback, 3), XtcError::OK);
  EXPECT_EQ(seen, 8u);
  EXPECT_EQ(parser.getLastError(), XtcError::OK);
  seen = 0;
  EXPECT_EQ(parser.loadPageStreaming(0, &seen, callback, std::numeric_limits<size_t>::max()), XtcError::OK);
  EXPECT_EQ(seen, 8u);
  parser.close();

  for (bool truncate : {false, true}) {
    auto bad = book;
    if (truncate) {
      bad.pop_back();
    } else {
      firstEntry(bad)->width++;
    }
    Storage.setFile(kPath, std::move(bad));
    ASSERT_EQ(parser.open(kPath), XtcError::OK);
    seen = 0;
    EXPECT_EQ(parser.loadPageStreaming(0, &seen, callback), XtcError::CORRUPTED_HEADER);
    EXPECT_EQ(seen, 0u);
    uint8_t buf[64]{};
    EXPECT_EQ(parser.loadPage(0, buf, sizeof(buf)), 0u);
    parser.close();
  }
}

TEST(XtcParser, FullSizePagesStreamWithinBoundedChunks) {
  constexpr uint16_t width = 480;
  constexpr uint16_t height = 800;
  for (bool gray : {false, true}) {
    auto book = buildBook(gray ? XTCH_MAGIC : XTC_MAGIC, gray ? XTH_MAGIC : XTG_MAGIC);
    const size_t start = sizeof(XtcHeader) + sizeof(PageTableEntry) + sizeof(XtgPageHeader);
    const size_t plane = static_cast<size_t>(width) * height / 8;
    const size_t payload = plane * (gray ? 2 : 1);
    book.resize(start + payload);
    auto* entry = firstEntry(book);
    entry->width = width;
    entry->height = height;
    entry->dataSize = static_cast<uint32_t>(sizeof(XtgPageHeader) + payload);
    XtgPageHeader header{};
    header.magic = gray ? XTH_MAGIC : XTG_MAGIC;
    header.width = width;
    header.height = height;
    header.dataSize = static_cast<uint32_t>(payload);
    std::memcpy(book.data() + start - sizeof(header), &header, sizeof(header));
    for (size_t i = 0; i < payload; ++i) book[start + i] = static_cast<uint8_t>(i * 37 + i / 251);
    Storage.setFile(kPath, std::move(book));
    XtcParser parser;
    ASSERT_EQ(parser.open(kPath), XtcError::OK);
    std::vector<uint8_t> full(payload);
    ASSERT_EQ(parser.loadPage(0, full.data(), full.size()), payload);
    struct Context {
      const std::vector<uint8_t>& full;
      size_t plane;
      bool gray;
      size_t seen = 0;
    } context{full, plane, gray};
    const auto callback = [](void* data, const uint8_t* first, const uint8_t* second, size_t count, size_t offset) {
      auto& ctx = *static_cast<Context*>(data);
      ASSERT_LE(count, 512u);
      ASSERT_EQ(offset, ctx.seen);
      ASSERT_LE(offset + count, ctx.plane);
      ASSERT_EQ(second != nullptr, ctx.gray);
      EXPECT_EQ(std::memcmp(first, ctx.full.data() + offset, count), 0);
      if (second) {
        EXPECT_EQ(std::memcmp(second, ctx.full.data() + ctx.plane + offset, count), 0);
      }
      ctx.seen += count;
    };
    ASSERT_EQ(parser.loadPageStreaming(0, &context, callback, 4096), XtcError::OK);
    EXPECT_EQ(context.seen, plane);
  }
}

TEST(XtcMemoryRecovery, FreshFailureArmsOnlyOneRestart) {
  MemoryRecovery recovery;
  EXPECT_FALSE(recovery.pending());
  EXPECT_FALSE(recovery.request(true));
  EXPECT_TRUE(recovery.request(false));
  EXPECT_TRUE(recovery.pending());
  EXPECT_FALSE(recovery.request(false));
  recovery.finish();
  EXPECT_FALSE(recovery.pending());
  EXPECT_FALSE(recovery.request(false));
}

TEST(XtcMemoryRecovery, RetryBootNeverRestartsAgain) {
  MemoryRecovery retry(true);
  EXPECT_FALSE(retry.pending());
  EXPECT_FALSE(retry.request(false));
  EXPECT_FALSE(retry.request(true));
  MemoryRecovery newBook;
  EXPECT_TRUE(newBook.request(false));
}

}  // namespace
