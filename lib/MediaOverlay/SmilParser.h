#pragma once

// Streams one chapter's SMIL file into clips, in document order. Each <par> with an <audio> gives a
// clip; its <text> names the sentence's element id in the chapter. The caller owns the storage, so
// a large chapter can live in PSRAM.

#include <Print.h>
#include <expat.h>

#include <string>
#include <vector>

#include "MediaOverlay.h"

namespace mediaoverlay {

// A clip's sentence id, for SpanIndexer. Sorted by hash before use.
struct IdRef {
  uint64_t hash = 0;
  uint32_t clip = 0;
  bool operator<(const IdRef& other) const { return hash < other.hash || (hash == other.hash && clip < other.clip); }
};

class SmilParser final : public Print {
 public:
  enum class Error : uint8_t { None, Xml, TooManyClips, UnknownAudio, BadClock };

  // `smilPath` and `contentPath` are archive paths: hrefs resolve against the first, and a text
  // reference to another document than the second has no sentence. `tracks` are the book's audio
  // paths; an audio src must be one of them. `clips` and `ids` hold up to `capacity` entries.
  SmilParser(std::string smilPath, std::string contentPath, const std::vector<std::string>& tracks, Clip* clips,
             IdRef* ids, size_t capacity)
      : smilPath_(std::move(smilPath)),
        contentPath_(std::move(contentPath)),
        tracks_(tracks),
        clips_(clips),
        ids_(ids),
        capacity_(capacity) {}
  ~SmilParser() override;
  SmilParser(const SmilParser&) = delete;
  SmilParser& operator=(const SmilParser&) = delete;

  bool setup();
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* data, size_t size) override;
  // Ends the document. On success clipCount() clips were written and idCount() ids, unsorted.
  bool finish();

  size_t clipCount() const { return clipCount_; }
  size_t idCount() const { return idCount_; }
  Error error() const { return error_; }

 private:
  static void XMLCALL startElement(void* userData, const XML_Char* name, const XML_Char** atts);
  static void XMLCALL endElement(void* userData, const XML_Char* name);
  void onText(const XML_Char** atts);
  void onAudio(const XML_Char** atts);
  void endPar();
  void fail(Error error);

  std::string smilPath_;
  std::string contentPath_;
  const std::vector<std::string>& tracks_;
  Clip* clips_;
  IdRef* ids_;
  size_t capacity_;
  XML_Parser parser_ = nullptr;
  Error error_ = Error::None;
  size_t clipCount_ = 0;
  size_t idCount_ = 0;
  // The <par> being read.
  bool inPar_ = false;
  bool haveAudio_ = false;
  bool haveId_ = false;
  uint64_t idHash_ = 0;
  Clip pending_;
  int lastTrack_ = -1;  // the last src matched, tried first
  std::string lastSrc_;
};

}  // namespace mediaoverlay
