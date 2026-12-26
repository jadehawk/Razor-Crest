"""Exercise upstream end-of-book detection inside the Razor-Crest checkpoint path."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
reader = root / "src/activities/reader"
source = (reader / "EpubReaderActivity.cpp").read_text()
utils = (reader / "EpubReaderUtils.h").read_text()

def part(text, start, end):
    return text[text.index(start):text.index(end, text.index(start))]

methods = part(source, "bool EpubReaderActivity::saveProgress(", "void EpubReaderActivity::rememberCurrentContentOffset(")
methods += part(source, "bool EpubReaderActivity::onLastPageOfBook()", "int EpubReaderActivity::getProgressBasisPoints()")
record = part(utils, "inline ProgressCheckpoint::Record progressRecord(", "// Persists reader progress")
code = r"""
#include <cassert>
#include <optional>
#include <cstdint>
#include <string>
struct { bool exists(const char*) const { return false; } } Storage;
#include "ProgressCheckpoint.h"
#define LOG_ERR(...)
namespace EpubReaderUtils {
""" + record + r"""
}
struct Book {
  std::string getCachePath() const { return "/cache"; }
  int getSpineItemsCount() const {return 2;}
  float calculateProgress(int spine,float fraction) const {return (spine+fraction)/2;}
};
struct Section {
  int currentPage=97,pageCount=100;
  bool building=false,partial=false;
  int estimatedTotalPages() const{return pageCount;}
  bool isBuilding() const{return building;}
  bool isPartial() const{return partial;}
  std::optional<uint32_t> getVisibleTextOffsetForPage(uint16_t p) const{return p*100;}
};
struct EpubReaderActivity {
  Book storage;
  Book* epub=&storage;
  Section layout;
  Section* section=&layout;
  int currentSpineIndex=1;
  int lastObservedSpineIndex=-1,lastObservedPage=-1,lastObservedPageCount=-1;
  bool lastObservedAtEnd=false;
  std::optional<uint32_t> currentPageVisibleOffset;
  int fallbackSpineIndex=-1;
  ProgressCheckpoint progressCheckpoint;
  ProgressCheckpoint::Record written;
  int writes=0,attempts=0;
  uint32_t now=0;
  bool fail=false;
  void observeProgress(const ProgressCheckpoint::Record& record,bool urgent){progressCheckpoint.observe(record,now,urgent);}
  bool flushProgressCheckpoint(bool force){
    return progressCheckpoint.flush(now,force,[&](const auto& record){++attempts;if(fail)return false;written=record;++writes;return true;});
  }
  bool saveProgress(int spineIndex,int currentPage,int pageCount,bool force=true);
  bool onLastPageOfBook() const;
  int pageEndPercent() const;
};
""" + methods + r"""
int main(){
  EpubReaderActivity r;
  assert(r.saveProgress(1,97,100,false)&&r.writes==1&&!r.lastObservedAtEnd);
  r.layout.currentPage=98;
  assert(r.pageEndPercent()==99&&!r.onLastPageOfBook());
  assert(r.saveProgress(1,98,100,false)&&r.writes==1); // ordinary progress still coalesces
  r.layout.currentPage=99;r.layout.building=true;
  assert(r.pageEndPercent()==99&&!r.onLastPageOfBook());
  assert(r.saveProgress(1,99,100,false)&&r.writes==1);
  r.layout.building=false;r.layout.partial=true;
  assert(r.pageEndPercent()==99&&!r.onLastPageOfBook());
  r.layout.partial=false;
  assert(r.pageEndPercent()==100&&r.onLastPageOfBook());
  assert(r.saveProgress(1,99,100,false)&&r.writes==2&&r.lastObservedAtEnd);
  assert(r.written==EpubReaderUtils::progressRecord(2,0,0)); // canonical end sentinel
  assert(r.saveProgress(1,99,100,false)&&r.writes==2); // no repeated SD writes
  r.layout.currentPage=98;
  assert(r.saveProgress(1,98,100,false)&&r.writes==3&&!r.lastObservedAtEnd);
  assert(r.written==EpubReaderUtils::progressRecord(1,98,100,9800));
  // A failed end commit remains dirty and retries at the existing interval.
  r.layout.currentPage=99;r.fail=true;
  assert(!r.saveProgress(1,99,100,false)&&r.progressCheckpoint.dirty());
  const int attempts=r.attempts;
  assert(r.flushProgressCheckpoint(false)&&r.attempts==attempts);
  r.fail=false;r.now=ProgressCheckpoint::RETRY_MS;
  assert(r.flushProgressCheckpoint(false)&&!r.progressCheckpoint.dirty());
  assert(r.written==EpubReaderUtils::progressRecord(2,0,0));
  // Explicit end (cache deletion or plugin end screen) is canonical even without a section.
  r.section=nullptr;
  assert(r.saveProgress(2,99,100)&&r.written==EpubReaderUtils::progressRecord(2,0,0));
}
"""
with tempfile.TemporaryDirectory() as directory:
    tmp = Path(directory)
    cpp = tmp / "test.cpp"
    cpp.write_text(code)
    exe = tmp / "test"
    subprocess.run(["g++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I", str(reader), str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
print("EPUB end checkpoint: partial layout, exact 100%, canonical sentinel, debounce and failure retry passed.")
