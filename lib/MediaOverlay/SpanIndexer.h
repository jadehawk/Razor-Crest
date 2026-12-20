#pragma once

// Streams a chapter's XHTML and records, for each clip, where its sentence element lies in the
// chapter's text: [start, end) in the offsets the chapter parser gives words. Offsets count every
// codepoint of character data inside <body>, outside head/style/script/title/rp, with HTML
// entities expanded, exactly as ChapterHtmlSlimParser::characterData does. Any change to that
// rule must be made in both places.

#include <Print.h>
#include <expat.h>

#include <cstdint>

#include "MediaOverlay.h"
#include "SmilParser.h"

namespace mediaoverlay {

class SpanIndexer final : public Print {
 public:
  // `ids` sorted (std::sort), `clips` from the SMIL parser. Found clips get start, end and CLIP_FOUND.
  SpanIndexer(const IdRef* ids, size_t idCount, Clip* clips, size_t clipCount)
      : ids_(ids), idCount_(idCount), clips_(clips), clipCount_(clipCount) {}
  ~SpanIndexer() override;
  SpanIndexer(const SpanIndexer&) = delete;
  SpanIndexer& operator=(const SpanIndexer&) = delete;

  bool setup();
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* data, size_t size) override;
  bool finish();

  // Clips whose element was not found get the previous clip's end as an empty range: a reading
  // position, never a highlight (they have no CLIP_FOUND). Call after finish().
  void fillMissing();
  uint32_t visibleCodepoints() const { return offset_; }

 private:
  static void XMLCALL startElement(void* userData, const XML_Char* name, const XML_Char** atts);
  static void XMLCALL endElement(void* userData, const XML_Char* name);
  static void XMLCALL characterData(void* userData, const XML_Char* s, int len);
  static void XMLCALL defaultHandlerExpand(void* userData, const XML_Char* s, int len);
  void count(const XML_Char* s, int len);

  // An open element whose id names clips: the clips are closed with it.
  struct Open {
    uint32_t depth;
    uint32_t firstId;  // into ids_
    uint32_t idCount;
  };
  static constexpr size_t MAX_OPEN = 32;

  const IdRef* ids_;
  size_t idCount_;
  Clip* clips_;
  size_t clipCount_;
  XML_Parser parser_ = nullptr;
  bool failed_ = false;
  bool insideBody_ = false;
  uint32_t nonVisibleDepth_ = 0;
  uint32_t depth_ = 0;
  uint32_t offset_ = 0;
  Open open_[MAX_OPEN];
  size_t openCount_ = 0;
};

}  // namespace mediaoverlay
