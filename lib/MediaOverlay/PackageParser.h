#pragma once

// Streams a package document (OPF) and keeps what Media Overlays need: which content documents
// have a SMIL file, the audio items, and the book's narration length and narrator. Items may come
// in any order; finish() pairs each overlaid document with its SMIL file.

#include <Print.h>
#include <expat.h>

#include <string>
#include <vector>

namespace mediaoverlay {

struct PackageInfo {
  struct Overlay {
    std::string contentPath;  // archive paths
    std::string smilPath;
  };
  struct Audio {
    std::string path;
    std::string mediaType;
  };
  std::vector<Overlay> overlays;  // manifest order
  std::vector<Audio> audio;       // manifest order
  uint32_t durationMs = 0;        // book-level media:duration, 0 when absent
  std::string narrator;           // media:narrator, empty when absent
};

class PackageParser final : public Print {
 public:
  // `opfPath` is the package document's archive path; its hrefs are relative to it.
  explicit PackageParser(std::string opfPath) : opfPath_(std::move(opfPath)) {}
  ~PackageParser() override;
  PackageParser(const PackageParser&) = delete;
  PackageParser& operator=(const PackageParser&) = delete;

  bool setup();
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* data, size_t size) override;
  // Ends the document and resolves the overlays. False on an XML error or past a cap
  // (MAX_TRACKS audio items, MAX_HREF_BYTES per href, one overlay per manifest item).
  bool finish(PackageInfo& out);

 private:
  struct SmilItem {
    std::string id;
    std::string path;
  };
  struct OverlaidItem {
    std::string contentPath;
    std::string overlayId;
  };
  enum class Capture : uint8_t { None, Duration, Narrator };

  static void XMLCALL startElement(void* userData, const XML_Char* name, const XML_Char** atts);
  static void XMLCALL endElement(void* userData, const XML_Char* name);
  static void XMLCALL characterData(void* userData, const XML_Char* s, int len);
  void onItem(const XML_Char** atts);
  void onMeta(const XML_Char** atts);
  void fail();

  std::string opfPath_;
  XML_Parser parser_ = nullptr;
  bool failed_ = false;
  bool inMetadata_ = false;
  bool inManifest_ = false;
  Capture capture_ = Capture::None;
  std::string text_;
  std::vector<SmilItem> smil_;
  std::vector<OverlaidItem> overlaid_;
  PackageInfo info_;
};

}  // namespace mediaoverlay
