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
#define LOG_INF(...) ((void)0)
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
struct ConfirmationActivity {};
template<class T, class... Args> std::unique_ptr<T> makeUniqueNoThrow(Args&&...) { return std::make_unique<T>(); }
struct ActivityResult { bool isCancelled; };
struct Session {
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
  void startActivityForResult(std::unique_ptr<ConfirmationActivity>, std::function<void(const ActivityResult&)> cb) {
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
  listed = true; a.restoreAudioOutput(); assert(prompts == 1);
  speakerOK = false; a.result({true}); assert(remembered == 0 && !saved.address.empty());
  speakerOK = true; a.result({true}); assert(remembered == 1 && saved.address.empty());
  a.restoreAudioOutput(); assert(prompts == 1 && connects == 1);
  assert(saved.startup == StartupOutput::Ask);

  // Recovery resumes the actual previously selected route, not the startup
  // prompt policy, and never leaks audio to speaker if the headset is absent.
  saved.address = "last-headset"; saved.startup = StartupOutput::Ask;
  a.resumeAfterWifiRestart();
  assert(a.session.plays==1&&a.session.automaticSpeaker&&prompts==1);
  a.resumeBluetooth=true;listed=false;a.resumeAfterWifiRestart();
  assert(a.session.plays==1&&connects==1);
  listed=true;headsetOK=false;a.resumeAfterWifiRestart();
  assert(a.session.plays==1&&connects==2);
  headsetOK=true;a.resumeAfterWifiRestart();
  assert(a.session.plays==2&&connects==3&&prompts==1);
  a.session.playable=false;a.resumeAfterWifiRestart();
  assert(a.session.plays==2&&connects==3);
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

assert "audiobookVolume = mappedInput.hasTouch() && !media && audiobook.featureEnabled() && audiobook.hasBook()" in panel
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
""" + panel_method("void FrontlightPanelActivity::onVolumeEvent(", "void FrontlightPanelActivity::runAudiobookControl(") + panel_method("void FrontlightPanelActivity::applyVolume(", "void FrontlightPanelActivity::onToggleEvent(") + r"""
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
