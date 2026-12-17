#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <utility>

#include "FootnoteEntry.h"

// One laid-out internal EPUB link. Coordinates are relative to the page origin;
// the reader adds its oriented margins when hit-testing the displayed page.
struct PageLink {
 private:
  // The on-disk field is still 256 bytes, but only retain the actual string
  // in RAM. A link-heavy page must not require an 8 KiB contiguous allocation.
  std::unique_ptr<char[]> target;

 public:
  int16_t x = 0;
  int16_t y = 0;
  int16_t width = 0;
  int16_t height = 0;

  const char* href() const { return target ? target.get() : ""; }

  bool setHref(const char* value, const size_t length) {
    if (!value || length == 0 || length >= FOOTNOTE_HREF_LEN) return false;
    auto text = std::unique_ptr<char[]>(new (std::nothrow) char[length + 1]);
    if (!text) return false;
    memcpy(text.get(), value, length);
    text[length] = '\0';
    target = std::move(text);
    return true;
  }

  void copyCacheHref(char (&field)[FOOTNOTE_HREF_LEN]) const {
    memset(field, 0, sizeof(field));
    memcpy(field, href(), strlen(href()));
  }

  bool contains(const int pageX, const int pageY, const int slop, const int minWidth) const {
    const int horizontalSlop = std::max(slop, (minWidth - width) / 2);
    return pageX >= x - horizontalSlop && pageX < x + width + horizontalSlop && pageY >= y - slop &&
           pageY < y + height + slop;
  }
};

// Page links are already capped at 32. Keep the small geometry/owner records
// inline and move their strings between pages, rather than growing or
// duplicating a vector of 256-byte href buffers on the constrained X3 heap.
class PageLinkList {
 public:
  static constexpr size_t CAPACITY = 32;
  PageLinkList() = default;
  PageLinkList(PageLinkList&& other) noexcept { *this = std::move(other); }
  PageLinkList& operator=(PageLinkList&& other) noexcept {
    if (this != &other) {
      entries = std::move(other.entries);
      count = std::exchange(other.count, 0);
      oom = std::exchange(other.oom, false);
    }
    return *this;
  }

  size_t size() const { return count; }
  bool empty() const { return count == 0; }
  bool allocationFailed() const { return oom; }
  PageLink* begin() { return entries.data(); }
  PageLink* end() { return begin() + count; }
  const PageLink* begin() const { return entries.data(); }
  const PageLink* end() const { return begin() + count; }
  PageLink& operator[](size_t index) { return entries[index]; }
  const PageLink& operator[](size_t index) const { return entries[index]; }

  bool add(const char* href, int16_t x, int16_t y, int16_t width, int16_t height) {
    if (!href || width <= 0 || height <= 0 || count == CAPACITY) return false;
    const size_t length = strnlen(href, FOOTNOTE_HREF_LEN);
    if (length == 0 || length == FOOTNOTE_HREF_LEN) return false;

    PageLink link;
    if (!link.setHref(href, length)) {
      oom = true;
      return false;
    }
    link.x = x;
    link.y = y;
    link.width = width;
    link.height = height;
    return append(std::move(link));
  }

  bool append(PageLink&& link) {
    if (count == CAPACITY) return false;
    entries[count++] = std::move(link);
    return true;
  }

  PageLink* erase(PageLink* position) {
    for (auto* it = position; it + 1 != end(); ++it) *it = std::move(*(it + 1));
    entries[--count] = PageLink{};
    return position;
  }

  void clear() {
    while (count > 0) entries[--count] = PageLink{};
    oom = false;
  }

 private:
  std::array<PageLink, CAPACITY> entries{};
  size_t count = 0;
  bool oom = false;
};
