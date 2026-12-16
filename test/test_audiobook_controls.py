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
restore = src[src.index("void AudiobookActivity::restoreAudioOutput()"):src.index("void AudiobookActivity::connectStartupHeadphones(")]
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
enum class StartupOutput { Speaker, Reconnect, Ask };
struct AudioPreferences {
  StartupOutput startup = StartupOutput::Ask;
  bool known = false;
  std::string address, name;
};
AudioPreferences saved;
bool listed = true, speakerOK = true;
int prompts = 0, connects = 0, remembered = 0;
AudioPreferences readAudioPreferences() { return saved; }
bool findSavedHeadphone(AudioPreferences&) { return listed; }
void rememberAudioOutput() { ++remembered; saved.known = true; saved.address.clear(); }
namespace bt { bool selectLocalSpeaker(bool) { return speakerOK; } }
struct ConfirmationActivity {};
template<class T, class... Args> std::unique_ptr<T> makeUniqueNoThrow(Args&&...) { return std::make_unique<T>(); }
struct ActivityResult { bool isCancelled; };
struct Session {
  std::atomic<uint8_t> volume{50};
  unsigned writes = 0;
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
  void connectStartupHeadphones(const std::string&, const std::string&) { ++connects; }
  void updateAudioOutput() {}
  void restoreAudioOutput();
  void adjustVolume(int delta);
  void input() { KEYS }
};
""".replace("REPEAT", repeat).replace("KEYS", keys) + adjust + restore + r"""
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
}
"""
    (temp / "test.cpp").write_text(code)
    subprocess.run(["c++", "-std=c++17", "-Wall", "-Wextra", "-Werror", "-I" + str(temp),
                    "-I" + str(root / "src/util"), str(temp / "test.cpp"),
                    str(root / "src/util/ButtonNavigator.cpp"), "-o", str(temp / "test")], check=True)
    subprocess.run([str(temp / "test")], check=True)

print("Audiobook side keys: step, hold, release and bounds passed; startup route and speaker choice passed.")
