"""Compile the actual session core against deterministic hardware/storage doubles."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src/activities/settings"
STUBS = {
    "audio/AudioOwner.h": "#pragma once\nnamespace audiocore { enum class AudioUser { Audiobook }; }\nstruct OwnerStub { void claim(audiocore::AudioUser) {} void release(audiocore::AudioUser) {} }; inline OwnerStub AUDIO_OWNER;\n",
    "audio/ReadAloudService.h": "#pragma once\nstruct SpeechStub { bool tasksStuck() const {return false;} bool isActive() const {return false;} void stop() {} }; inline SpeechStub READ_ALOUD;\n",
    "BoardConfig.h": "#pragma once\n#define FREEINK_DEVICE_METALIO_EINK4_PLUS 1\n",
    "HalMemory.h": """#pragma once
#include <memory>
#include <cstdint>
namespace HalMemory {
using PsramBuffer=std::unique_ptr<uint8_t[]>;
struct Stats { unsigned freeBytes,largestBlockBytes; };
inline Stats heap{106900,73716};
inline Stats getInternalHeap(){return heap;}
}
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
    "Logging.h": "#pragma once\n#define LOG_ERR(...) ((void)0)\n#define LOG_INF(...) ((void)0)\n",
    "SilentRestart.h": "#pragma once\ninline unsigned audioRestarts=0; inline bool restartBluetooth=false; inline void silentRestartToAudiobook(bool bt){++audioRestarts;restartBluetooth=bt;}\n",
    "network/MetalioWifiDiagnostics.h": "#pragma once\nnamespace MetalioWifiDiagnostics { inline bool initialized=false; inline bool initializedThisBoot(){return initialized;} }\n",
    "MetalioAudio.h": """#pragma once
namespace freeink::metalio {
inline bool selected=false,connected=false,unresponsive=false;
enum class SpeakerWarmupResult { Pending, Ready, Failed };
inline SpeakerWarmupResult warmResult=SpeakerWarmupResult::Pending;
inline unsigned warmStarts=0,warmCancels=0;
inline SpeakerWarmupResult beginSpeakerWarmup(){++warmStarts;return warmResult;}
inline SpeakerWarmupResult serviceSpeakerWarmup(){return warmResult;}
inline void cancelSpeakerWarmup(){++warmCancels;}

enum class RouteRecoveryResult { Pending, Connected, Speaker, Failed };
inline RouteRecoveryResult outcome=RouteRecoveryResult::Pending,beginOutcome=RouteRecoveryResult::Pending;
inline bool retryRequested=false;
inline unsigned attempts=0,cancels=0;
inline RouteRecoveryResult beginRouteRecovery(const char*,const char*,bool retry){
  ++attempts;retryRequested=retry;return beginOutcome;
}
inline RouteRecoveryResult serviceRouteRecovery(){
  if(outcome==RouteRecoveryResult::Speaker)selected=connected=false;
  if(outcome==RouteRecoveryResult::Connected)selected=connected=true;
  return outcome;
}
inline void cancelRouteRecovery(){++cancels;}

inline unsigned polls=0,health=0,releases=0;
inline void pollHeadphones(){++polls;}
inline void serviceHeadphoneHealth(bool){++health;}
inline bool headphoneSelected(){return selected;}
inline bool headphoneConnected(){return connected;}
inline bool headphoneUnresponsive(){return unresponsive;}
inline bool speakerSelectOK=true,lastSpeakerInitialize=true;
inline bool selectLocalSpeaker(bool initialize){lastSpeakerInitialize=initialize;++releases;if(!speakerSelectOK)return false;selected=connected=unresponsive=false;return true;}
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
  inline static unsigned opens=0,resumes=0,stops=0,pauses=0,liveRequests=0,idleReleases=0;
  inline static bool playing=false,success=false,opened=false,failOpen=false,failSpeed=false;
  inline static unsigned speed=100;
  inline static uint32_t pos=0;
  inline static uint8_t vol=0;
  bool openBook(const char*,CompressedAudio::Format,std::function<void(unsigned)> progress){
    assert(metadataReady);++opens;opened=!failOpen;progress(100);return opened;
  }
  void stop(){++stops;playing=opened=false;pos=0;}
  bool preparePlaybackSpeed(unsigned){return !failSpeed;}
  bool requestPlaybackSpeed(unsigned s){if(failSpeed)return false;speed=s;++liveRequests;return true;}
  bool resumeBook(uint32_t at,uint8_t v,unsigned s){assert(opened);++resumes;pos=at;vol=v;speed=s;playing=true;success=false;return true;}
  uint32_t pauseBook(){playing=false;++pauses;return pos;}
  void releaseIdleBuffers(){assert(!playing);++idleReleases;}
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
#include "SilentRestart.h"
#include "network/MetalioWifiDiagnostics.h"
#include <cassert>
#include <cstdio>

namespace bt=freeink::metalio;
static uint32_t saved=0;
static unsigned saves=0,mediaLoads=0,remembered=0,volumeSaves=0;
static bool wifiOn=false;
bool AudiobookSession::wifiActive() const{return wifiOn;}
void AudiobookSession::initializeFeature(){}
bool AudiobookSession::setFeatureEnabled(bool value){
  if(value==featureEnabled())return true;
  enabled=value;if(!value)release(true);return true;
}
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
static bool canSaveRestart=true;
bool AudiobookSession::preparePlaybackRestart(bool){checkpoint();return canSaveRestart;}
void AudiobookSession::recoveryTarget(std::string& a,std::string& n){a="001122334455";n="Test";}
class AudiobookActivity {
 public:
  void open(const char* path){
    auto& s=AudiobookSession::instance();s.begin();
    if(!s.hasBook())s.openBook(path,[](bool wait){if(wait)assert(metadataReady);});
  }
};

int main(){
  auto& s=AudiobookSession::instance();
  assert(!s.hasBook()&&!s.isPlaying()&&!s.tick()&&!s.featureEnabled());
  nowMs=5000;assert(!s.tick()&&bt::warmStarts==0);
  assert(s.setFeatureEnabled(true));nowMs+=10000;
  s.initializeFeature();
  assert(!s.tick()&&bt::warmStarts==0&&HalAudio::opens==0);
  assert(s.setFeatureEnabled(false)&&bt::warmStarts==0);
  assert(s.setFeatureEnabled(true));s.prepareForNetwork();
  assert(s.networkPreparationActive());
  wifiOn=true;nowMs+=6000;assert(s.networkPreparationActive()&&!s.tick());
  wifiOn=false;assert(!s.networkPreparationActive());
  {AudiobookActivity screen;screen.open("/book.m4b");}
  assert(s.hasBook()&&mediaLoads==1&&HalAudio::opens==1&&remembered==1);
  bt::selected=bt::connected=true;
  s.play();assert(s.isPlaying()&&HalAudio::resumes==1);
  const auto idleBefore=HalAudio::idleReleases;
  s.prepareForNetwork();assert(s.isPlaying()&&HalAudio::idleReleases==idleBefore&&bt::connected);
  // The UI is gone. A new UI attaches without opening or resuming again.
  {AudiobookActivity screen;screen.open("/book.m4b");}
  s.play();assert(HalAudio::opens==1&&HalAudio::resumes==1);
  HalAudio::pos=35000;nowMs+=31000;
  assert(s.tick()&&s.currentChapter()==2&&saved==35000&&volumeSaves>0);
  assert(s.isPlaying()&&bt::connected);
  auto before=HalAudio::resumes;
  const auto pausesBefore=HalAudio::pauses,stopsBefore=HalAudio::stops;
  assert(s.setSpeed(125)&&s.isPlaying()&&s.currentSpeed()==125&&HalAudio::speed==125);
  assert(HalAudio::resumes==before&&s.elapsedMs()==35000&&bt::connected);
  assert(s.setSpeed(125)&&HalAudio::resumes==before);
  HalAudio::failSpeed=true;
  assert(!s.setSpeed(150)&&s.isPlaying()&&s.currentSpeed()==125&&HalAudio::resumes==before);
  HalAudio::failSpeed=false;
  assert(!s.setSpeed(110));
  assert(s.setSpeed(200)&&s.isPlaying()&&HalAudio::speed==200&&s.elapsedMs()==35000);
  assert(HalAudio::resumes==before&&HalAudio::pauses==pausesBefore&&HalAudio::stops==stopsBefore&&HalAudio::liveRequests==2&&bt::connected);
  s.nextChapter();assert(s.isPlaying()&&s.elapsedMs()==60000&&s.currentChapter()==3);
  s.previousChapter();assert(s.isPlaying()&&s.elapsedMs()==30000&&s.currentChapter()==2&&HalAudio::speed==200);
  s.pause();s.prepareForNetwork();assert(HalAudio::idleReleases==idleBefore+1&&s.currentChapter()==2);before=HalAudio::resumes;assert(s.setSpeed(150)&&!s.isPlaying()&&HalAudio::resumes==before);
  s.play();assert(s.isPlaying()&&HalAudio::speed==150&&s.elapsedMs()==30000);
  s.setVolume(87);assert(HalAudio::vol==87&&s.currentVolume()==87);
  using Policy=AudiobookSession::DisconnectPolicy;
  using Result=bt::RouteRecoveryResult;
  HalAudio::pos=41000;bt::connected=false;
  assert(s.tick()&&!s.isPlaying()&&!s.canPlay()&&s.isRecovering()&&saved==41000);
  assert(!bt::retryRequested&&bt::attempts==1);
  assert(!s.tick());s.play();assert(!s.isPlaying());
  bt::outcome=Result::Speaker;assert(s.tick()&&!s.isPlaying()&&s.canPlay()&&!bt::selected);
  // Continue only if previously playing; fallback keeps source time and speed.
  bt::selected=bt::connected=true;s.play();
  s.setDisconnectPolicy(Policy::Continue);
  HalAudio::pos=42000;bt::connected=false;HalAudio::playing=false;
  assert(s.tick()&&s.isRecovering()&&saved==42000);
  assert(s.tick()&&s.isPlaying()&&!bt::selected&&s.elapsedMs()==42000&&HalAudio::speed==150);
  // Retry succeeds; both retry policies resume the previously playing book.
  bt::selected=bt::connected=true;s.tick();
  s.setDisconnectPolicy(Policy::RetryPause);bt::connected=false;bt::outcome=Result::Pending;
  assert(s.tick()&&s.isRecovering()&&bt::retryRequested);
  assert(!s.tick());bt::outcome=Result::Connected;
  assert(s.tick()&&s.isPlaying()&&bt::connected);
  bt::connected=false;assert(s.tick()&&s.isRecovering());
  bt::outcome=Result::Speaker;assert(s.tick()&&!s.isPlaying()&&s.canPlay());
  // Retry-and-continue resumes on confirmed speaker mode after timeout.
  bt::selected=bt::connected=true;s.play();s.setDisconnectPolicy(Policy::RetryContinue);
  bt::connected=false;assert(s.tick()&&s.isRecovering()&&s.hasPendingResume());
  assert(s.tick()&&s.isPlaying()&&!bt::selected);
  s.pause();
  // Loss while already paused must never start audible playback.
  s.setDisconnectPolicy(Policy::RetryContinue);
  bt::selected=bt::connected=true;s.tick();bt::connected=false;
  assert(s.tick()&&s.isRecovering());assert(s.tick()&&!s.isPlaying());
  // A silent UART cannot confirm Mode 1. Select speaker lazily and never auto-resume.
  bt::selected=bt::connected=true;s.play();bt::connected=false;
  bt::outcome=Result::Pending;assert(s.tick()&&s.isRecovering());
  auto resumesBeforeFailure=HalAudio::resumes;
  bt::outcome=Result::Failed;
  assert(s.tick()&&!s.isRecovering()&&!s.isPlaying()&&s.canPlay()&&!bt::selected);
  assert(!bt::lastSpeakerInitialize&&HalAudio::resumes==resumesBeforeFailure);
  s.play();assert(s.isPlaying()&&HalAudio::resumes==resumesBeforeFailure+1);
  // Failure to begin recovery must have the same paused, deferred outcome.
  bt::selected=bt::connected=true;s.tick();bt::connected=false;
  bt::beginOutcome=Result::Failed;
  assert(s.tick()&&!s.isRecovering()&&!s.isPlaying()&&s.canPlay()&&!bt::selected);
  // If even safe route selection fails, do not permit Play on unknown Bluetooth.
  bt::selected=bt::connected=true;s.tick();s.play();bt::connected=false;
  bt::speakerSelectOK=false;
  assert(s.tick()&&!s.isRecovering()&&!s.isPlaying()&&!s.canPlay()&&bt::selected);
  bt::speakerSelectOK=true;bt::beginOutcome=Result::Pending;bt::outcome=Result::Speaker;
  // The user can cancel pending automatic resume without cancelling safe routing.
  bt::selected=bt::connected=true;s.play();bt::connected=false;
  assert(s.tick()&&s.isRecovering());s.pause();
  assert(s.tick()&&!s.isPlaying());
  // An explicit route change cancels outstanding recovery.
  bt::selected=bt::connected=true;s.play();bt::connected=false;
  assert(s.tick()&&s.isRecovering());s.cancelAudioRouteChange();
  assert(!s.isRecovering()&&bt::cancels==1);
  bt::selected=bt::connected=true;s.play();assert(s.isPlaying());
  // Manual re-pair leaves Bluetooth available rather than auto-falling back.
  s.setManualPairing(true);bt::connected=false;assert(s.tick()&&!s.isRecovering()&&!s.isPlaying());
  s.setManualPairing(false);bt::connected=true;s.play();assert(s.isPlaying());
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
  assert(s.setFeatureEnabled(false)&&!s.hasBook()&&!s.featureEnabled());
  assert(s.setFeatureEnabled(true));nowMs+=6000;assert(!s.tick());
  {AudiobookActivity screen;screen.open("/book.m4b");}
  assert(!s.isPlaying()&&bt::warmStarts==0);
  s.play();assert(s.isPlaying()&&!s.hasPendingResume());
  s.pause();assert(!s.isPlaying());s.prepareForNetwork();
  wifiOn=true;nowMs+=6000;s.tick();assert(!s.isPlaying()&&bt::warmStarts==0);
  wifiOn=false;s.play();assert(s.isPlaying());
  // A post-Wi-Fi start uses a clean heap restart only when the radio is off
  // and the measured heap is fragmented. Never restart an ongoing session.
  using MetalioWifiDiagnostics::initialized;
  initialized=true;HalMemory::heap={86808,25588};
  auto oldResumes=HalAudio::resumes;
  s.play();assert(s.isPlaying()&&audioRestarts==0&&HalAudio::resumes==oldResumes);
  s.nextChapter();assert(s.isPlaying()&&audioRestarts==0); // in-session seek
  s.pause();wifiOn=true;s.play();assert(s.isPlaying()&&audioRestarts==0);
  s.pause();wifiOn=false;canSaveRestart=false;
  s.play();assert(!s.isPlaying()&&audioRestarts==0);
  canSaveRestart=true;s.play();assert(!s.isPlaying()&&audioRestarts==1&&!restartBluetooth);
  bt::selected=bt::connected=true;s.play();assert(!s.isPlaying()&&audioRestarts==2&&restartBluetooth);
  // Once booted into the player, the automatic resume is not recursive.
  s.play({},false);assert(s.isPlaying()&&audioRestarts==2);
  s.pause();HalMemory::heap={106900,73716};
  s.play();assert(s.isPlaying()&&audioRestarts==2); // sufficiently healthy heap
  s.pause();initialized=false;HalMemory::heap={86808,25588};
  s.play();assert(s.isPlaying()&&audioRestarts==2); // fresh boot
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
        test.write_text(TEST + "\nvoid AudiobookSession::addToRecents() {}\n")
        exe = tmp / "session_test"
        subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                        "-fsanitize=address,undefined", "-I", str(tmp), "-I", str(SRC), "-I", str(ROOT / "src"),
                        "-I", str(ROOT / "lib/CompressedAudio/src"),
                        str(SRC / "AudiobookSession.cpp"), str(test), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)

if __name__ == "__main__":
    test_audiobook_session()
