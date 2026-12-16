"""Compile the actual session core against deterministic hardware/storage doubles."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src/activities/settings"
STUBS = {
    "BoardConfig.h": "#pragma once\n#define FREEINK_DEVICE_METALIO_EINK4_PLUS 1\n",
    "HalMemory.h": """#pragma once
#include <memory>
#include <cstdint>
namespace HalMemory { using PsramBuffer=std::unique_ptr<uint8_t[]>; }
""",
    "Arduino.h": """#pragma once
#include <cstdint>
inline uint32_t nowMs=0;
inline uint32_t millis(){return nowMs;}
""",
    "FsHelpers.h": """#pragma once
#include <string_view>
namespace FsHelpers {
inline bool checkFileExtension(std::string_view path,std::string_view ext){
  return path.size()>=ext.size()&&path.substr(path.size()-ext.size())==ext;
}
}
""",
    "Logging.h": "#pragma once\n#define LOG_ERR(...) ((void)0)\n",
    "MetalioAudio.h": """#pragma once
namespace freeink::metalio {
inline bool selected=false,connected=false,unresponsive=false;
inline unsigned polls=0,health=0,releases=0;
inline void pollHeadphones(){++polls;}
inline void serviceHeadphoneHealth(bool){++health;}
inline bool headphoneSelected(){return selected;}
inline bool headphoneConnected(){return connected;}
inline bool headphoneUnresponsive(){return unresponsive;}
inline bool selectLocalSpeaker(bool){selected=connected=false;++releases;return true;}
}
""",
    "activities/RenderLock.h": """#pragma once
#include <cassert>
class RenderLock {
  inline static bool held=false;
 public:
  RenderLock(){assert(!held);held=true;}
  ~RenderLock(){assert(held);held=false;}
  static bool heldByCurrentTask(){return held;}
};
""",
    "HalAudio.h": """#pragma once
#include <cassert>
#include <cstdint>
#include <cstddef>
#include <functional>
#include <algorithm>
namespace CompressedAudio { enum class Format { Mp3,Mp4 }; }
inline bool metadataReady=false;
class HalAudio {
 public:
  inline static unsigned opens=0,resumes=0,stops=0;
  inline static bool playing=false,success=false,opened=false,failOpen=false,failSpeed=false;
  inline static unsigned speed=100;
  inline static uint32_t pos=0;
  inline static uint8_t vol=0;
  bool openBook(const char*,CompressedAudio::Format,std::function<void(unsigned)> progress){
    assert(metadataReady);++opens;opened=!failOpen;progress(100);return opened;
  }
  void stop(){++stops;playing=opened=false;pos=0;}
  bool preparePlaybackSpeed(unsigned){return !failSpeed;}
  bool resumeBook(uint32_t at,uint8_t v,unsigned s){assert(opened);++resumes;pos=at;vol=v;speed=s;playing=true;success=false;return true;}
  uint32_t pauseBook(){playing=false;return pos;}
  bool isPlaying() const{return playing;}
  bool playbackSucceeded() const{return success;}
  uint32_t bookPositionMs() const{return pos;}
  uint32_t bookDurationMs() const{return opened?90000:0;}
  size_t chapterCount() const{return opened?3:0;}
  uint32_t chapterMs(size_t i) const{return static_cast<uint32_t>(i)*30000;}
  void setVolume(uint8_t v){vol=v;}
};
""",
}
TEST = r'''
#include "AudiobookSession.h"
#include <Arduino.h>
#include <MetalioAudio.h>
#include "activities/RenderLock.h"
#include <cassert>
#include <cstdio>

namespace bt=freeink::metalio;
static uint32_t saved=0;
static unsigned saves=0,mediaLoads=0,remembered=0,volumeSaves=0;
void AudiobookSession::begin(){if(!engaged){engaged=true;volume=50;}}
void AudiobookSession::loadBookMedia(CompressedAudio::Format){++mediaLoads;metadataReady=true;}
void AudiobookSession::rememberLastBook(){++remembered;}
void AudiobookSession::loadProgress(){position=saved;}
void AudiobookSession::saveProgress(){
  if(!hasBook()||state==State::Loading)return;
  saved=position.load();++saves;
}
void AudiobookSession::persistAudioSettings(){++volumeSaves;}
void AudiobookSession::rememberOutput(){}
class AudiobookActivity {
 public:
  void open(const char* path){
    auto& s=AudiobookSession::instance();s.begin();
    if(!s.hasBook())s.openBook(path,[](bool wait){if(wait)assert(metadataReady);});
  }
};

int main(){
  auto& s=AudiobookSession::instance();
  assert(!s.hasBook()&&!s.isPlaying()&&!s.tick());
  {AudiobookActivity screen;screen.open("/book.m4b");}
  assert(s.hasBook()&&mediaLoads==1&&HalAudio::opens==1&&remembered==1);
  bt::selected=bt::connected=true;
  s.play();assert(s.isPlaying()&&HalAudio::resumes==1);
  // The UI is gone. A new UI attaches without opening or resuming again.
  {AudiobookActivity screen;screen.open("/book.m4b");}
  s.play();assert(HalAudio::opens==1&&HalAudio::resumes==1);
  HalAudio::pos=35000;nowMs=31000;
  assert(s.tick()&&s.currentChapter()==2&&saved==35000&&volumeSaves>0);
  assert(s.isPlaying()&&bt::connected);
  auto before=HalAudio::resumes;
  assert(s.setSpeed(125)&&s.isPlaying()&&s.currentSpeed()==125&&HalAudio::speed==125);
  assert(HalAudio::resumes==before+1&&s.elapsedMs()==35000&&bt::connected);
  assert(s.setSpeed(125)&&HalAudio::resumes==before+1);
  HalAudio::failSpeed=true;
  assert(!s.setSpeed(150)&&s.isPlaying()&&s.currentSpeed()==125&&HalAudio::resumes==before+1);
  HalAudio::failSpeed=false;
  assert(!s.setSpeed(110));
  assert(s.setSpeed(200)&&s.isPlaying()&&HalAudio::speed==200&&s.elapsedMs()==35000);
  s.nextChapter();assert(s.isPlaying()&&s.elapsedMs()==60000&&s.currentChapter()==3);
  s.previousChapter();assert(s.isPlaying()&&s.elapsedMs()==30000&&s.currentChapter()==2&&HalAudio::speed==200);
  s.pause();before=HalAudio::resumes;assert(s.setSpeed(150)&&!s.isPlaying()&&HalAudio::resumes==before);
  s.play();assert(s.isPlaying()&&HalAudio::speed==150&&s.elapsedMs()==30000);
  s.setVolume(87);assert(HalAudio::vol==87&&s.currentVolume()==87);
  HalAudio::pos=41000;bt::connected=false;
  assert(s.tick()&&!s.isPlaying()&&!s.canPlay()&&saved==41000);
  s.play();assert(!s.isPlaying());
  bt::connected=true;s.play();assert(s.isPlaying());
  HalAudio::pos=90000;HalAudio::playing=false;HalAudio::success=true;
  assert(s.tick()&&!s.isPlaying()&&saved==90000);
  s.play();assert(s.isPlaying()&&s.elapsedMs()==0);
  HalAudio::pos=12000;
  {RenderLock alreadyHeld;s.release();}
  assert(!s.hasBook()&&!s.isPlaying()&&!HalAudio::opened&&!bt::selected&&saved==12000);
  const auto polls=bt::polls,releases=bt::releases;
  assert(!s.tick());s.release();assert(bt::polls==polls&&bt::releases==releases);
  {AudiobookActivity screen;screen.open("/book.m4b");}
  assert(s.hasBook()&&s.elapsedMs()==12000&&mediaLoads==2&&HalAudio::opens==2);
  s.release();HalAudio::failOpen=true;
  {AudiobookActivity screen;screen.open("/book.m4b");}
  assert(!s.hasBook()&&!HalAudio::opened&&!s.isPlaying());
  s.release();
  std::puts("Audiobook session: persistent ownership, checkpoint, chapter seek, disconnect, EOF, release and reopen passed");
}
'''

def test_audiobook_session():
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        for name, content in STUBS.items():
            target = tmp / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(content)
        test = tmp / "test.cpp"
        test.write_text(TEST)
        exe = tmp / "session_test"
        subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-I", str(tmp), "-I", str(SRC),
                        "-I", str(ROOT / "lib/CompressedAudio/src"),
                        str(SRC / "AudiobookSession.cpp"), str(test), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)

if __name__ == "__main__":
    test_audiobook_session()
