#include "SpanIndexer.h"

#include <Epub/VisibleTextUtils.h>
#include <Epub/htmlEntities.h>
#include <Utf8.h>
#include <XmlParserUtils.h>
#include <strings.h>

#include <algorithm>
#include <cstring>

namespace mediaoverlay {

namespace {

constexpr size_t PARSE_CHUNK = 1024;

}  // namespace

SpanIndexer::~SpanIndexer() { destroyXmlParser(parser_); }

bool SpanIndexer::setup() {
  // As ChapterHtmlSlimParser: the document's own encoding, HTML entities through the default handler.
  parser_ = XML_ParserCreate(nullptr);
  if (!parser_) return false;
  XML_SetDefaultHandlerExpand(parser_, defaultHandlerExpand);
  XML_SetUserData(parser_, this);
  XML_SetElementHandler(parser_, startElement, endElement);
  XML_SetCharacterDataHandler(parser_, characterData);
  return true;
}

size_t SpanIndexer::write(const uint8_t* data, const size_t size) {
  if (!parser_ || failed_) return 0;
  size_t done = 0;
  while (done < size) {
    const size_t n = size - done < PARSE_CHUNK ? size - done : PARSE_CHUNK;
    void* const buffer = XML_GetBuffer(parser_, static_cast<int>(n));
    if (!buffer) {
      failed_ = true;
      return 0;
    }
    std::memcpy(buffer, data + done, n);
    if (XML_ParseBuffer(parser_, static_cast<int>(n), XML_FALSE) == XML_STATUS_ERROR) {
      failed_ = true;
      return 0;
    }
    done += n;
  }
  return size;
}

bool SpanIndexer::finish() {
  if (!parser_ || failed_) return false;
  if (XML_Parse(parser_, nullptr, 0, XML_TRUE) == XML_STATUS_ERROR) failed_ = true;
  return !failed_;
}

void SpanIndexer::fillMissing() {
  uint32_t last = 0;
  for (size_t i = 0; i < clipCount_; ++i) {
    Clip& clip = clips_[i];
    if (clip.flags & CLIP_FOUND) {
      last = clip.end;
    } else {
      clip.start = last;
      clip.end = last;
    }
  }
}

void SpanIndexer::count(const XML_Char* s, const int len) {
  if (!insideBody_ || nonVisibleDepth_ > 0 || len <= 0) return;
  const auto* ptr = reinterpret_cast<const unsigned char*>(s);
  const auto* end = ptr + len;
  while (ptr < end) {
    utf8NextCodepoint(&ptr);
    ++offset_;
  }
}

void XMLCALL SpanIndexer::startElement(void* userData, const XML_Char* name, const XML_Char** atts) {
  auto* self = static_cast<SpanIndexer*>(userData);
  if (strcasecmp(name, "body") == 0) self->insideBody_ = true;
  if (self->insideBody_ && (self->nonVisibleDepth_ > 0 || VisibleTextUtils::isNonVisibleElement(name))) {
    ++self->nonVisibleDepth_;
  }
  ++self->depth_;

  const char* id = nullptr;
  for (size_t i = 0; atts[i]; i += 2) {
    if (std::strcmp(atts[i], "id") == 0) {
      id = atts[i + 1];
      break;
    }
  }
  if (!id || !*id || self->idCount_ == 0) return;
  const IdRef key{idHash(id), 0};
  const IdRef* first = std::lower_bound(self->ids_, self->ids_ + self->idCount_, key);
  const IdRef* last = first;
  while (last < self->ids_ + self->idCount_ && last->hash == key.hash) ++last;
  if (first == last) return;
  // A repeated id names its first element only.
  bool any = false;
  for (const IdRef* ref = first; ref < last; ++ref) {
    Clip& clip = self->clips_[ref->clip];
    if (clip.flags & CLIP_FOUND) continue;
    clip.flags |= CLIP_FOUND;
    clip.start = self->offset_;
    clip.end = self->offset_;
    any = true;
  }
  if (!any || self->openCount_ >= MAX_OPEN) return;
  self->open_[self->openCount_++] =
      Open{self->depth_, static_cast<uint32_t>(first - self->ids_), static_cast<uint32_t>(last - first)};
}

void XMLCALL SpanIndexer::endElement(void* userData, const XML_Char* name) {
  auto* self = static_cast<SpanIndexer*>(userData);
  if (self->nonVisibleDepth_ > 0) --self->nonVisibleDepth_;
  if (self->openCount_ > 0 && self->open_[self->openCount_ - 1].depth == self->depth_) {
    const Open& open = self->open_[--self->openCount_];
    for (uint32_t i = 0; i < open.idCount; ++i) {
      Clip& clip = self->clips_[self->ids_[open.firstId + i].clip];
      if (clip.end == clip.start) clip.end = self->offset_;
    }
  }
  if (self->depth_ > 0) --self->depth_;
  if (std::strcmp(name, "body") == 0) self->insideBody_ = false;
}

void XMLCALL SpanIndexer::characterData(void* userData, const XML_Char* s, const int len) {
  static_cast<SpanIndexer*>(userData)->count(s, len);
}

void XMLCALL SpanIndexer::defaultHandlerExpand(void* userData, const XML_Char* s, const int len) {
  // As ChapterHtmlSlimParser::defaultHandlerExpand: a known entity counts as its text, an unknown
  // one as written, anything else not at all.
  auto* self = static_cast<SpanIndexer*>(userData);
  if (len >= 3 && s[0] == '&' && s[len - 1] == ';') {
    const char* value = lookupHtmlEntity(s, static_cast<size_t>(len));
    if (value) {
      self->count(value, static_cast<int>(std::strlen(value)));
    } else {
      self->count(s, len);
    }
  }
}

}  // namespace mediaoverlay
