#include "PackageParser.h"

#include <XmlParserUtils.h>

#include <cstring>

#include "MediaOverlay.h"

namespace mediaoverlay {

namespace {

constexpr size_t PARSE_CHUNK = 1024;
constexpr size_t MAX_META_TEXT = 512;

const char* attribute(const XML_Char** atts, const char* name) {
  for (size_t i = 0; atts[i]; i += 2) {
    if (std::strcmp(atts[i], name) == 0) return atts[i + 1];
  }
  return nullptr;
}

bool startsWith(const char* s, const char* prefix) { return std::strncmp(s, prefix, std::strlen(prefix)) == 0; }

}  // namespace

PackageParser::~PackageParser() { destroyXmlParser(parser_); }

bool PackageParser::setup() {
  parser_ = XML_ParserCreate(nullptr);
  if (!parser_) return false;
  XML_SetUserData(parser_, this);
  XML_SetElementHandler(parser_, startElement, endElement);
  XML_SetCharacterDataHandler(parser_, characterData);
  return true;
}

void PackageParser::fail() {
  failed_ = true;
  if (parser_) XML_StopParser(parser_, XML_FALSE);
}

size_t PackageParser::write(const uint8_t* data, const size_t size) {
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
    if (XML_ParseBuffer(parser_, static_cast<int>(n), XML_FALSE) == XML_STATUS_ERROR || failed_) {
      failed_ = true;
      return 0;
    }
    done += n;
  }
  return size;
}

bool PackageParser::finish(PackageInfo& out) {
  if (!parser_ || failed_) return false;
  if (XML_Parse(parser_, nullptr, 0, XML_TRUE) == XML_STATUS_ERROR || failed_) return false;
  for (const auto& item : overlaid_) {
    for (const auto& smil : smil_) {
      if (smil.id == item.overlayId) {
        info_.overlays.push_back({item.contentPath, smil.path});
        break;
      }
    }
  }
  out = std::move(info_);
  return true;
}

void PackageParser::onItem(const XML_Char** atts) {
  const char* id = attribute(atts, "id");
  const char* href = attribute(atts, "href");
  const char* type = attribute(atts, "media-type");
  if (!id || !href || !type) return;
  if (std::strlen(href) > MAX_HREF_BYTES || std::strlen(id) > MAX_HREF_BYTES) {
    fail();
    return;
  }
  const char* overlay = attribute(atts, "media-overlay");
  if (std::strcmp(type, "application/smil+xml") == 0) {
    smil_.push_back({id, resolveHref(opfPath_, href)});
  } else if (startsWith(type, "audio/")) {
    if (info_.audio.size() >= MAX_TRACKS) {
      fail();
      return;
    }
    info_.audio.push_back({resolveHref(opfPath_, href), type});
  }
  if (overlay && *overlay) {
    if (std::strlen(overlay) > MAX_HREF_BYTES) {
      fail();
      return;
    }
    overlaid_.push_back({resolveHref(opfPath_, href), overlay});
  }
}

void PackageParser::onMeta(const XML_Char** atts) {
  // Book-level values only: a refined media:duration belongs to one SMIL file.
  if (attribute(atts, "refines")) return;
  const char* property = attribute(atts, "property");
  if (!property) return;
  if (std::strcmp(property, "media:duration") == 0) {
    capture_ = Capture::Duration;
  } else if (std::strcmp(property, "media:narrator") == 0) {
    capture_ = Capture::Narrator;
  } else {
    return;
  }
  text_.clear();
}

void XMLCALL PackageParser::startElement(void* userData, const XML_Char* name, const XML_Char** atts) {
  auto* self = static_cast<PackageParser*>(userData);
  if (self->failed_) return;
  if (xmlLocalNameEquals(name, "metadata")) {
    self->inMetadata_ = true;
  } else if (xmlLocalNameEquals(name, "manifest")) {
    self->inManifest_ = true;
  } else if (self->inManifest_ && xmlLocalNameEquals(name, "item")) {
    self->onItem(atts);
  } else if (self->inMetadata_ && xmlLocalNameEquals(name, "meta")) {
    self->onMeta(atts);
  }
}

void XMLCALL PackageParser::endElement(void* userData, const XML_Char* name) {
  auto* self = static_cast<PackageParser*>(userData);
  if (self->failed_) return;
  if (xmlLocalNameEquals(name, "metadata")) {
    self->inMetadata_ = false;
  } else if (xmlLocalNameEquals(name, "manifest")) {
    self->inManifest_ = false;
  } else if (self->capture_ != Capture::None && xmlLocalNameEquals(name, "meta")) {
    if (self->capture_ == Capture::Duration) {
      uint32_t ms = 0;
      if (parseClockValue(self->text_, ms)) self->info_.durationMs = ms;
    } else if (self->info_.narrator.empty()) {
      size_t start = self->text_.find_first_not_of(" \t\r\n");
      size_t end = self->text_.find_last_not_of(" \t\r\n");
      if (start != std::string::npos) self->info_.narrator = self->text_.substr(start, end - start + 1);
    }
    self->capture_ = Capture::None;
    self->text_.clear();
  }
}

void XMLCALL PackageParser::characterData(void* userData, const XML_Char* s, const int len) {
  auto* self = static_cast<PackageParser*>(userData);
  if (self->capture_ == Capture::None || len <= 0) return;
  if (self->text_.size() + static_cast<size_t>(len) > MAX_META_TEXT) return;
  self->text_.append(s, static_cast<size_t>(len));
}

}  // namespace mediaoverlay
