#include "SmilParser.h"

#include <XmlParserUtils.h>

#include <cstring>

namespace mediaoverlay {

namespace {

constexpr size_t PARSE_CHUNK = 1024;

const char* attribute(const XML_Char** atts, const char* name) {
  for (size_t i = 0; atts[i]; i += 2) {
    if (std::strcmp(atts[i], name) == 0) return atts[i + 1];
  }
  return nullptr;
}

}  // namespace

SmilParser::~SmilParser() { destroyXmlParser(parser_); }

bool SmilParser::setup() {
  parser_ = XML_ParserCreate(nullptr);
  if (!parser_) return false;
  XML_SetUserData(parser_, this);
  XML_SetElementHandler(parser_, startElement, endElement);
  return true;
}

void SmilParser::fail(const Error error) {
  if (error_ == Error::None) error_ = error;
  if (parser_) XML_StopParser(parser_, XML_FALSE);
}

size_t SmilParser::write(const uint8_t* data, const size_t size) {
  if (!parser_ || error_ != Error::None) return 0;
  size_t done = 0;
  while (done < size) {
    const size_t n = size - done < PARSE_CHUNK ? size - done : PARSE_CHUNK;
    void* const buffer = XML_GetBuffer(parser_, static_cast<int>(n));
    if (!buffer) {
      fail(Error::Xml);
      return 0;
    }
    std::memcpy(buffer, data + done, n);
    if (XML_ParseBuffer(parser_, static_cast<int>(n), XML_FALSE) == XML_STATUS_ERROR) {
      fail(Error::Xml);
      return 0;
    }
    if (error_ != Error::None) return 0;
    done += n;
  }
  return size;
}

bool SmilParser::finish() {
  if (!parser_ || error_ != Error::None) return false;
  if (XML_Parse(parser_, nullptr, 0, XML_TRUE) == XML_STATUS_ERROR) fail(Error::Xml);
  return error_ == Error::None;
}

void SmilParser::onText(const XML_Char** atts) {
  const char* src = attribute(atts, "src");
  if (!src || std::strlen(src) > MAX_HREF_BYTES) return;
  std::string fragment;
  const std::string document = resolveHref(smilPath_, src, &fragment);
  // A sentence in another document cannot be shown with this chapter: the clip keeps its sound.
  if (document != contentPath_ || fragment.empty()) return;
  haveId_ = true;
  idHash_ = idHash(fragment);
}

void SmilParser::onAudio(const XML_Char** atts) {
  const char* src = attribute(atts, "src");
  if (!src || std::strlen(src) > MAX_HREF_BYTES) {
    fail(Error::UnknownAudio);
    return;
  }
  if (lastTrack_ < 0 || lastSrc_ != src) {
    const std::string path = resolveHref(smilPath_, src);
    lastTrack_ = -1;
    for (size_t i = 0; i < tracks_.size(); ++i) {
      if (tracks_[i] == path) {
        lastTrack_ = static_cast<int>(i);
        break;
      }
    }
    if (lastTrack_ < 0) {
      fail(Error::UnknownAudio);
      return;
    }
    lastSrc_ = src;
  }
  pending_.track = static_cast<uint16_t>(lastTrack_);

  pending_.beginMs = 0;
  pending_.endMs = CLIP_TO_END;
  const char* begin = attribute(atts, "clipBegin");
  const char* end = attribute(atts, "clipEnd");
  if (begin && !parseClockValue(begin, pending_.beginMs)) {
    fail(Error::BadClock);
    return;
  }
  if (end && !parseClockValue(end, pending_.endMs)) {
    fail(Error::BadClock);
    return;
  }
  if (pending_.endMs < pending_.beginMs) pending_.endMs = pending_.beginMs;
  haveAudio_ = true;
}

void SmilParser::endPar() {
  inPar_ = false;
  if (!haveAudio_) return;
  if (clipCount_ >= capacity_ || clipCount_ >= MAX_CLIPS) {
    fail(Error::TooManyClips);
    return;
  }
  Clip clip = pending_;
  clip.start = 0;
  clip.end = 0;
  clip.flags = 0;
  clips_[clipCount_] = clip;
  if (haveId_) ids_[idCount_++] = IdRef{idHash_, static_cast<uint32_t>(clipCount_)};
  ++clipCount_;
}

void XMLCALL SmilParser::startElement(void* userData, const XML_Char* name, const XML_Char** atts) {
  auto* self = static_cast<SmilParser*>(userData);
  if (self->error_ != Error::None) return;
  if (xmlLocalNameEquals(name, "par")) {
    self->inPar_ = true;
    self->haveAudio_ = false;
    self->haveId_ = false;
  } else if (!self->inPar_) {
    return;
  } else if (xmlLocalNameEquals(name, "text")) {
    self->onText(atts);
  } else if (xmlLocalNameEquals(name, "audio") && !self->haveAudio_) {
    self->onAudio(atts);
  }
}

void XMLCALL SmilParser::endElement(void* userData, const XML_Char* name) {
  auto* self = static_cast<SmilParser*>(userData);
  if (self->error_ != Error::None) return;
  if (self->inPar_ && xmlLocalNameEquals(name, "par")) self->endPar();
}

}  // namespace mediaoverlay
