"""Exercise actual audiobook side-button handling and startup route decisions."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
src = (root / "src/activities/settings/AudiobookActivity.cpp").read_text()
header = (root / "src/activities/settings/AudiobookActivity.h").read_text()
repeat = re.search(r"ButtonNavigator volumeButtons\{(\d+, \d+)\};", header).group(1)
adjust = src[src.index("void AudiobookActivity::adjustVolume("):src.index("void AudiobookActivity::setControlCenterVolume(")]
restore = src[src.index("void AudiobookActivity::restoreAudioOutput()"):src.index("void AudiobookActivity::resumeAfterWifiRestart()")]
resume = src[src.index("void AudiobookActivity::resumeAfterWifiRestart()"):src.index("void AudiobookActivity::connectStartupHeadphones(")]
keys = "\n".join(line for line in src.splitlines() if "volumeButtons.onPressAndContinuous" in line)
assert len(keys.splitlines()) == 2

with tempfile.TemporaryDirectory(prefix="audiobook-controls-") as directory:
    temp = Path(directory)
    (temp / "MappedInputManager.h").write_text(r"""
#pragma once
#include <cstdint>
inline uint32_t now = 0;
inline uint32_t millis() { return now; }
class MappedInputManager {
 public:
  enum class Button { Up, Down, NavNext, NavPrevious };
  Button key = Button::Up;
  bool pressed = false, held = false, released = false;
  unsigned heldTime = 0;
  bool wasPressed(Button b) const { return b == key && pressed; }
  bool isPressed(Button b) const { return b == key && held; }
  bool wasReleased(Button b) const { return b == key && released; }
  unsigned getHeldTime() const { return heldTime; }
};
""")
    code = r"""
#include "ButtonNavigator.h"
#include <algorithm>
#include <atomic>
#include <cassert>
#include <memory>
#include <string>
#include <variant>
#define LOG_INF(...) ((void)0)
#define LOG_ERR(...) ((void)0)
enum class StartupOutput { Speaker, Reconnect, Ask };
struct AudioPreferences {
  StartupOutput startup = StartupOutput::Ask;
  bool known = false;
  std::string address, name;
};
AudioPreferences saved;
bool listed = true, speakerOK = true, headsetOK = true, connected = false;
int prompts = 0, connects = 0, remembered = 0;
AudioPreferences readAudioPreferences() { return saved; }
bool findSavedHeadphone(AudioPreferences&) { return listed; }
void rememberAudioOutput() { ++remembered; saved.known = true; saved.address.clear(); }
namespace bt { bool selectLocalSpeaker(bool) { return speakerOK; } bool headphoneConnected(){return connected;} }
struct StartupAudioDialog {};
bool allocationOK=true;
template<class T, class... Args> std::unique_ptr<T> makeUniqueNoThrow(Args&&...) {
  return allocationOK?std::make_unique<T>():nullptr;
}
struct MenuResult { int action; };
struct ActivityResult { bool isCancelled; std::variant<std::monostate,MenuResult> data={}; };
struct Session {
  bool resumeAfterRecovery = false;
  bool isRecovering() const { return false; }
  std::atomic<uint8_t> volume{50};
  unsigned writes = 0, plays = 0;
  bool playable=true, automaticSpeaker=false;
  bool canPlay() const { return playable; }
  void play(std::function<void(bool)> redraw, bool allowRestart) {
    assert(!allowRestart); ++plays; redraw(false);
  }
  void setVolume(uint8_t v) { volume = v; ++writes; }
};
class AudiobookActivity {
 public:
  int renderer = 0;
  MappedInputManager mappedInput;
  Session session;
  const std::atomic<uint8_t>& volume = session.volume;
  ButtonNavigator volumeButtons{REPEAT};
  std::function<void(const ActivityResult&)> result;
  void startActivityForResult(std::unique_ptr<StartupAudioDialog>, std::function<void(const ActivityResult&)> cb) {
    ++prompts; result = std::move(cb);
  }
  void connectStartupHeadphones(const std::string&, const std::string&) { ++connects; connected=headsetOK; }
  void updateAudioOutput() {}
  bool resumeBluetooth=false;
  void requestUpdateAndWait() {}
  void requestUpdate(bool) {}
  void restoreAudioOutput();
  void resumeAfterWifiRestart();
  void adjustVolume(int delta);
  void input() { KEYS }
};
""".replace("REPEAT", repeat).replace("KEYS", keys) + adjust + restore + resume + r"""
int main() {
  AudiobookActivity a;
  auto& input = a.mappedInput;
  ButtonNavigator::setMappedInputManager(input);
  using B = MappedInputManager::Button;
  input.key = B::Up; input.pressed = input.held = true; a.input();
  assert(a.volume == 55 && a.session.writes == 1);
  input.pressed = false; now = input.heldTime = 499; a.input(); assert(a.volume == 55);
  now = input.heldTime = 501; a.input(); assert(a.volume == 60);
  now = input.heldTime = 600; a.input(); assert(a.volume == 60);
  now = input.heldTime = 702; a.input(); assert(a.volume == 65);
  input.held = false; input.released = true; a.input(); assert(a.volume == 65);
  input.key = B::Down; input.released = false; input.pressed = true; a.input(); assert(a.volume == 60);
  a.session.volume = 2; a.input(); assert(a.volume == 0);
  auto writes = a.session.writes; a.input(); assert(a.session.writes == writes);
  input.key = B::Up; a.session.volume = 98; a.input(); assert(a.volume == 100);
  writes = a.session.writes; a.input(); assert(a.session.writes == writes);

  saved = {StartupOutput::Ask, false, "", ""};
  a.restoreAudioOutput(); assert(prompts == 0 && connects == 0);
  saved.known = true;
  a.restoreAudioOutput(); assert(prompts == 0 && connects == 0);
  saved.address = "last-headset";
  saved.startup = StartupOutput::Speaker;
  a.restoreAudioOutput(); assert(prompts == 0 && connects == 0);
  saved.startup = StartupOutput::Reconnect;
  a.restoreAudioOutput(); assert(prompts == 0 && connects == 1);
  saved.startup = StartupOutput::Ask;
  listed = false; a.restoreAudioOutput(); assert(prompts == 0 && connects == 1);
  listed = true; allocationOK=false;
  a.restoreAudioOutput(); assert(prompts==0&&connects==1);
  allocationOK=true; a.restoreAudioOutput(); assert(prompts==1&&connects==1);
  // An empty/default activity result, cancellation, and malformed choice must not connect.
  a.result({false}); assert(connects==1&&remembered==0&&a.session.automaticSpeaker);
  a.result({true,MenuResult{1}}); assert(connects==1&&remembered==0);
  a.result({false,MenuResult{4}}); assert(connects==1&&remembered==0);
  a.result({false,MenuResult{1}}); assert(connects==2&&remembered==0);
  speakerOK=false; a.result({false,MenuResult{0}}); assert(remembered==0&&!saved.address.empty());
  speakerOK=true; a.result({false,MenuResult{0}}); assert(remembered==1&&saved.address.empty());
  a.restoreAudioOutput(); assert(prompts==1&&connects==2);
  assert(saved.startup == StartupOutput::Ask);

  // Recovery resumes the actual previously selected route, not the startup
  // prompt policy, and never leaks audio to speaker if the headset is absent.
  saved.address = "last-headset"; saved.startup = StartupOutput::Ask;
  a.resumeAfterWifiRestart();
  assert(a.session.plays==1&&a.session.automaticSpeaker&&prompts==1);
  a.resumeBluetooth=true;listed=false;a.resumeAfterWifiRestart();
  assert(a.session.plays==1&&connects==2);
  listed=true;headsetOK=false;a.resumeAfterWifiRestart();
  assert(a.session.plays==1&&connects==3);
  headsetOK=true;a.resumeAfterWifiRestart();
  assert(a.session.plays==2&&connects==4&&prompts==1);
  a.session.playable=false;a.resumeAfterWifiRestart();
  assert(a.session.plays==2&&connects==4);
}
"""
    (temp / "test.cpp").write_text(code)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I" + str(temp),
                    "-I" + str(root / "src/util"), str(temp / "test.cpp"),
                    str(root / "src/util/ButtonNavigator.cpp"), "-o", str(temp / "test")], check=True)
    subprocess.run([str(temp / "test")], check=True)

print("Audiobook side keys: step, hold, release and bounds passed; startup route and speaker choice passed.")


# Exercise the actual pull-down event dispatch and session volume binding.
panel = (root / "src/activities/util/FrontlightPanelActivity.cpp").read_text()
def panel_method(start, end):
    return panel[panel.index(start):panel.index(end, panel.index(start))]

assert "audiobookVolume = mappedInput.hasTouch() && !media && (readAloudShown || (audiobook.featureEnabled() && audiobook.hasBook()))" in panel
assert "if (audiobookVolume) volume = audiobook.currentVolume()" in panel
assert "if (audiobookVolume) AudiobookSession::instance().checkpoint()" in panel
assert "if (hasVolumeControl()) y +=" in panel
assert 'if (hasVolumeControl()) addSliderRow(screen, "Volume"' in panel
assert "volume = AudiobookSession::instance().currentVolume()" in panel
code = r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#define FREEINK_DEVICE_METALIO_EINK4_PLUS 1
namespace fui { struct ActionEvent { int dragPermille=-1; int value=0; }; }
uint8_t percentFromPermille(int16_t p) { return static_cast<uint8_t>(std::clamp((p*100+500)/1000,0,100)); }
struct AudiobookSession {
  int volume=50, changes=0;
  static AudiobookSession& instance(){static AudiobookSession a;return a;}
  void setVolume(uint8_t v){volume=v;++changes;}
};
struct Media {
  int volume=50, changes=0;
  void setControlCenterVolume(uint8_t v){volume=v;++changes;}
};
struct FrontlightPanelActivity {
  uint8_t volume=50;
  Media* media=nullptr;
  bool audiobookVolume=false;
  int updates=0;
  bool hasVolumeControl() const { return media || audiobookVolume; }
  void requestUpdate(){++updates;}
  static void onVolumeEvent(const fui::ActionEvent&, void*);
  static void onVolumeStepEvent(const fui::ActionEvent&, void*);
  void applyVolume(uint8_t);
  void adjustVolume(int);
};
""" + panel_method("void FrontlightPanelActivity::onVolumeEvent(", "void FrontlightPanelActivity::runAudioControl(") + panel_method("void FrontlightPanelActivity::applyVolume(", "void FrontlightPanelActivity::onToggleEvent(") + r"""
int main(){
  FrontlightPanelActivity p;
  auto& s=AudiobookSession::instance();
  p.adjustVolume(10);assert(s.volume==50&&p.updates==0);
  p.audiobookVolume=true;
  p.adjustVolume(5);assert(s.volume==55&&p.volume==55&&p.updates==1);
  p.onVolumeEvent({800,0},&p);assert(s.volume==80&&p.volume==80);
  p.onVolumeEvent({-1,0},&p);assert(s.volume==80);
  p.onVolumeStepEvent({-1,-5},&p);assert(s.volume==75);
  p.adjustVolume(100);assert(s.volume==100);
  auto changes=s.changes;p.adjustVolume(5);assert(s.changes==changes);
  p.adjustVolume(-200);assert(s.volume==0);
  Media m;p.media=&m;p.audiobookVolume=false;p.volume=50;
  p.adjustVolume(5);assert(m.volume==55&&s.volume==0);
  p.onVolumeEvent({250,0},&p);assert(m.volume==25&&s.volume==0);
}
"""
with tempfile.TemporaryDirectory(prefix="audiobook-panel-volume-") as directory:
    temp = Path(directory)
    (temp / "test.cpp").write_text(code)
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    str(temp / "test.cpp"), "-o", str(temp / "test")], check=True)
    subprocess.run([str(temp / "test")], check=True)
print("Pull-down volume: live session, media delegation, drag, step, bounds and persistence wiring passed.")

# The RTC restart ticket is consumed before setup dispatches any activity.
main_source = (root / "src/main.cpp").read_text()
assert main_source.index("silentRebootMagic = 0;") < main_source.index("activityManager.goToAudiobook(true, resumeAudiobookBluetooth)")
assert "silentRebootPayload |= extraPayload;" in main_source
assert "SILENT_REBOOT_AUDIOBOOK_BT" in main_source
checkpoint = src[src.index("bool AudiobookSession::preparePlaybackRestart("):src.index("void AudiobookSession::rememberOutput(")]
for check in ("checkpoint();", "savedPosition != position.load()", "savedVolume != volume.load()", "savedSpeed != speedPercent.load()", "readAudioJson(LAST_BOOK", "path != (doc", "headphonePeerAddress"):
    assert check in checkpoint
print("Audio recovery: RTC handoff, saved session identity and safe speaker/headphone resume passed.")

# Exercise the actual startup dialog's input/result contract without the panel.
dialog = src[src.index("class StartupAudioDialog final"):src.index("class HeadphoneActivity final")]
code = r"""
#include <cassert>
#include <functional>
#include <string>
#include <utility>
#include <variant>
struct MenuResult { int action; };
struct ActivityResult {
  bool isCancelled=false;
  std::variant<std::monostate,MenuResult> data;
  ActivityResult()=default;
  explicit ActivityResult(MenuResult m):data(m){}
};
struct MappedInputManager {
  enum class Button { Confirm };
  bool press=false,release=false;
  int discarded=0;
  bool wasPressed(Button) { return press; }
  bool wasReleased(Button) { return release; }
  void discardBufferedTouch(){++discarded;}
};
namespace HalDisplay { enum class RefreshMode { FAST_REFRESH }; }
struct GfxRenderer {
  void clearScreen(){}
  void displayBuffer(HalDisplay::RefreshMode){}
};
struct RenderLock {};
struct Activity {
  GfxRenderer& renderer; MappedInputManager& mappedInput;
  ActivityResult result; bool finished=false; int renders=0;
  Activity(const char*,GfxRenderer& r,MappedInputManager& i):renderer(r),mappedInput(i){}
  virtual void onEnter(){}
  virtual void loop(){}
  virtual void render(RenderLock&&){}
  void setResult(ActivityResult&& r){result=std::move(r);}
  void finish(){finished=true;}
  void requestUpdateAndWait(){++renders;render(RenderLock{});}
  void requestUpdate(){}
};
struct OptionPopup {
  static inline int count=0,selected=0,touch=-1;
  static inline bool dismiss=false;
  bool active=false;
  std::function<void(int)> choose;
  void showMessage(const char*,const char*,const char* const*,int n,int initial,std::function<void(int)> f){
    count=n;selected=initial;choose=std::move(f);active=true;
  }
  bool handleInput(MappedInputManager& i,std::function<void()> redraw,bool block){
    if(!active)return false;
    if(dismiss){active=false;return false;}
    if(touch>=0||(i.release&&!block)){
      const int choice=touch>=0?touch:selected;
      touch=-1;active=false;choose(choice);redraw();
    }
    return true;
  }
  bool isActive(){return active;}
  bool processRender(GfxRenderer&,MappedInputManager&){return active;}
};
""" + dialog + r"""
int main(){
  GfxRenderer renderer;MappedInputManager input;
  StartupAudioDialog ask(renderer,input,"Reconnect headphones?","Saved headset",true);
  ask.onEnter();
  assert(ask.renders==1&&input.discarded==1&&OptionPopup::count==2&&OptionPopup::selected==0);
  assert(ask.result.isCancelled&&!ask.finished);
  // An inherited confirmation release cannot select even the focused item.
  input.release=true;OptionPopup::selected=1;ask.loop();
  assert(!ask.finished&&ask.result.isCancelled);
  input.release=false;input.press=true;ask.loop();
  input.press=false;input.release=true;ask.loop();
  assert(ask.finished&&!ask.result.isCancelled&&std::get<MenuResult>(ask.result.data).action==1);
  input.release=false;
  StartupAudioDialog speaker(renderer,input,"Reconnect headphones?","Saved headset",true);
  speaker.onEnter();OptionPopup::touch=0;speaker.loop();
  assert(speaker.finished&&std::get<MenuResult>(speaker.result.data).action==0);
  StartupAudioDialog cancelled(renderer,input,"Reconnect headphones?","Saved headset",true);
  cancelled.onEnter();OptionPopup::dismiss=true;cancelled.loop();OptionPopup::dismiss=false;
  assert(cancelled.finished&&cancelled.result.isCancelled&&std::holds_alternative<std::monostate>(cancelled.result.data));
  StartupAudioDialog notice(renderer,input,"Headphones unavailable","Playback is paused",false);
  notice.onEnter(); assert(OptionPopup::count==1);OptionPopup::touch=0;notice.loop();assert(notice.finished);
}
"""
with tempfile.TemporaryDirectory(prefix="audiobook-startup-dialog-") as directory:
    temp = Path(directory)
    (temp / "test.cpp").write_text(code)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    str(temp / "test.cpp"), "-o", str(temp / "test")], check=True)
    subprocess.run([str(temp / "test")], check=True)
print("Startup dialog: first render, inherited release, explicit touch/physical choice, dismissal and notice passed.")

# Compile the actual preference row construction and check both independent
# radio groups for every persisted value, including the original enum order.
radio = src[src.index("constexpr uint8_t RADIO_OFF"):src.index("// Both startup dialogs")]
prefs_rows_start = src.index("      const auto startup=startupMode.load();")
prefs_rows = src[prefs_rows_start:src.index("    }else{", prefs_rows_start)]
startup_enum = re.search(r"enum class StartupOutput[^;]+;", src).group(0)
session_header = (root / "src/activities/settings/AudiobookSession.h").read_text()
disconnect_enum = re.search(r"enum class DisconnectPolicy[^;]+;", session_header).group(0)
code = r"""
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstring>
#define tr(key) #key
namespace fui {
enum class BitmapFormat { BW1 };
struct BitmapRef { const uint8_t* data=nullptr; uint16_t width=0,height=0; BitmapFormat format=BitmapFormat::BW1; bool progmem=true; };
struct ListItem { const char* label=nullptr; const char* subtitle=nullptr; const char* value=nullptr; const char* sectionHeading=nullptr; BitmapRef icon{}; };
}
""" + startup_enum + disconnect_enum + radio + r"""
int main(){
  static_assert(static_cast<unsigned>(StartupOutput::Speaker)==0);
  static_assert(static_cast<unsigned>(StartupOutput::Reconnect)==1);
  static_assert(static_cast<unsigned>(StartupOutput::Ask)==2);
  static_assert(sizeof(RADIO_OFF)==72&&sizeof(RADIO_ON)==72);
  assert(std::memcmp(RADIO_OFF,RADIO_ON,sizeof(RADIO_ON))!=0);
  for(unsigned mode=0;mode<3;++mode)for(unsigned policy=0;policy<4;++policy){
    std::atomic<StartupOutput> startupMode{static_cast<StartupOutput>(mode)};
    std::atomic<DisconnectPolicy> disconnectMode{static_cast<DisconnectPolicy>(policy)};
    fui::ListItem rows[7]{};
    auto row=[&](int i,const char* name,const char* sub=nullptr){rows[i].label=name;rows[i].subtitle=sub;};
""" + prefs_rows + r"""
    constexpr unsigned expectedRow[]={1,2,0};
    for(unsigned i=0;i<7;++i){
      assert(rows[i].label&&rows[i].value==nullptr);
      assert(rows[i].icon.width==24&&rows[i].icon.height==24);
      assert(rows[i].icon.data==((i==expectedRow[mode]||i==policy+3)?RADIO_ON:RADIO_OFF));
      if(i<3)assert(rows[i].subtitle);
    }
    assert(rows[0].sectionHeading&&rows[3].sectionHeading);
    assert(std::strcmp(rows[0].label,"STR_METALIO_PLUS_AUDIO_ASK")==0);
    assert(std::strcmp(rows[1].label,"STR_METALIO_PLUS_AUDIO_SPEAKER")==0);
    assert(std::strcmp(rows[2].label,"STR_METALIO_PLUS_AUDIO_RECONNECT")==0);
  }
}
"""
with tempfile.TemporaryDirectory(prefix="audiobook-preferences-") as directory:
    temp = Path(directory)
    (temp / "test.cpp").write_text(code)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    str(temp / "test.cpp"), "-o", str(temp / "test")], check=True)
    subprocess.run([str(temp / "test")], check=True)
print("Playback preferences: all 12 startup/disconnect combinations display exactly one radio marker per group.")

# The new strings must not increase the translation table of non-Plus builds.
from contextlib import redirect_stdout
from io import StringIO
import sys
sys.path.insert(0, str(root))
from scripts import gen_i18n

with tempfile.TemporaryDirectory(prefix="audiobook-i18n-") as directory:
    temp = Path(directory)
    for enabled in (False, True):
        generated = temp / ("plus" if enabled else "other")
        generated.mkdir()
        with redirect_stdout(StringIO()):
            gen_i18n.main(str(root / "lib/I18n/translations"), str(generated),
                          src_dirs=[str(root / "src"), str(root / "lib")],
                          strip_unused=True,
                          build_flags=("-DFREEINK_DEVICE_METALIO_EINK4_PLUS=1 -DCROSSPOINT_AUDIOBOOK=1 -DCROSSPOINT_TTS=1"
                                       if enabled else "-DFREEINK_DEVICE_X4=1"))
        keys = (generated / "I18nKeys.h").read_text()
        for name in ("ASK", "ASK_DESC", "SPEAKER", "SPEAKER_DESC", "RECONNECT", "RECONNECT_DESC"):
            assert ("STR_METALIO_PLUS_AUDIO_" + name in keys) == enabled
print("Playback preferences: Metalio Plus translation keys stripped from other boards.")
