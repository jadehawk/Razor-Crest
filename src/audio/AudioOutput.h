#pragma once
#if CROSSPOINT_TTS
#include <OutputPolicy.h>
#include <atomic>
#include <cstddef>
namespace audiobook {
enum class TextForm { Long };
size_t outputStatus(char* out, size_t cap);

// One SDK bus for the original player and both reader engines. Only write()
// runs on the PCM task. The session drains that task before releasing DMA.
class ReaderOutput {
  using User = audiocore::AudioUser;
  using Cause = audiocore::OutputCause;
  using Poll = audiocore::OutputPoll;
  User held = User::None;
  bool requested = false;
  bool headset = false;
  uint32_t changes = 0;
  std::atomic<bool> stalled{false};
  int32_t slots[128 * 2]{};
 public:
  bool open() const;
  bool busy() const;
  uint32_t revision() const { return changes; }
  Cause refusalAtOnce() const;
  Cause holdChannel(User user);
  void releaseChannel(User user);
  Poll poll(User user) const;
  Poll request(User user, audiocore::RequestKind kind);
  void cancel(User user);
  Cause startStream(User user);
  void stopStream(User user);
  size_t write(const int16_t* samples, size_t count);
  size_t progressText(char* out, size_t cap) const;
  size_t causeText(Cause cause, TextForm, char* out, size_t cap) const;
};
extern ReaderOutput readerOutput;
}
#define OUTPUT_LINK audiobook::readerOutput
#endif
