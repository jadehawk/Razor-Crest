#include "AudioOutput.h"
#if CROSSPOINT_TTS
#include <MetalioAudio.h>
#include <algorithm>
#include <cstdio>
#include "activities/settings/AudiobookSession.h"
namespace audiobook {
namespace bus = freeink::metalio;
using audiocore::Verdict;
ReaderOutput readerOutput;

bool ReaderOutput::open() const { return bus::ensureBooted(); }
bool ReaderOutput::busy() const { return AudiobookSession::instance().isRecovering(); }

ReaderOutput::Cause ReaderOutput::refusalAtOnce() const {
  if (busy()) return Cause::ModuleBusy;
  if (bus::headphoneSelected() && !bus::headphoneConnected()) return Cause::HeadphonesLost;
  return Cause::None;
}

ReaderOutput::Cause ReaderOutput::holdChannel(User user) {
  if (held != User::None && held != user) return Cause::ModuleBusy;
  auto& session = AudiobookSession::instance();
  session.begin();
  session.cancelAudioRouteChange();
  const auto why = refusalAtOnce();
  if (why != Cause::None) return why;
  if (!bus::acquireAudio(this, false)) return Cause::NoBus;
  held = user;
  headset = bus::headphoneSelected();
  requested = false;
  stalled = false;
  ++changes;
  return Cause::None;
}

void ReaderOutput::releaseChannel(User user) {
  if (held != user) return;
  stopStream(user);
  bus::releaseAudio(this, false);
  held = User::None;
  requested = false;
  ++changes;
}

ReaderOutput::Poll ReaderOutput::poll(User user) const {
  if (held != user || !requested) return {};
  if (headset && !bus::headphoneConnected()) return {Verdict::Refused, Cause::HeadphonesLost};
  if (stalled) return {Verdict::Refused, Cause::OutputStalled};
  return {Verdict::Ready, Cause::None, audiocore::LinkState::Ready};
}

ReaderOutput::Poll ReaderOutput::request(User user, audiocore::RequestKind) {
  if (held != user) return {Verdict::Refused, Cause::NoBus};
  requested = true;
  stalled = false;
  return poll(user);
}

void ReaderOutput::cancel(User user) {
  if (held == user) requested = false;
}

ReaderOutput::Cause ReaderOutput::startStream(User user) {
  if (held != user || !requested) return Cause::ModuleBusy;
  if (!bus::startAudio(this, false)) return Cause::NoBus;
  // Fill beyond the DMA queue before consuming narration. A paired module
  // without I2S clocks cannot drain these silent frames.
  if (headset) {
    std::fill_n(slots, 256, 0);
    for (unsigned i=0; i<16; ++i) {
      size_t written=0;
      if (i2s_channel_write(bus::audioBus().tx, slots, sizeof(slots), &written, 100) != ESP_OK ||
          written != sizeof(slots)) {
        bus::stopAudio(this, false);
        return Cause::OutputStalled;
      }
    }
  }
  if (!bus::setAmplifier(!headset)) {
    bus::stopAudio(this, false);
    return Cause::AmpFailed;
  }
  return Cause::None;
}

void ReaderOutput::stopStream(User user) {
  if (held != user) return;
  bus::setAmplifier(false);
  bus::stopAudio(this, false);
}

size_t ReaderOutput::write(const int16_t* samples, size_t count) {
  const auto volume = AudiobookSession::instance().currentVolume();
  const size_t n = std::min<size_t>(count, 128);
  for (size_t i = 0; i < n; ++i)
    slots[2*i] = slots[2*i+1] = bus::outputSample(samples[i], volume);
  size_t written = 0;
  const auto status = i2s_channel_write(bus::audioBus().tx, slots, n * 8, &written, 100);
  if (status != ESP_OK && !written) stalled = true;
  return written / 8;
}

size_t outputStatus(char* out, size_t cap) {
  const char* label = !bus::headphoneSelected() ? "Built-in speaker" :
                      bus::headphoneConnected() ? "Bluetooth connected" : "Bluetooth disconnected";
  return snprintf(out, cap, "%s", label);
}

size_t ReaderOutput::progressText(char* out, size_t cap) const { return outputStatus(out, cap); }
size_t ReaderOutput::causeText(Cause cause, TextForm, char* out, size_t cap) const {
  const char* message = cause == Cause::HeadphonesLost ? "Headphones disconnected. Open Audio Output." :
                        cause == Cause::ModuleBusy ? "Audio is reconnecting. Try again." :
                        cause == Cause::OutputStalled ? "Audio clock stopped. Check output and resume." :
                        "Could not start audio. Check Audio Output.";
  return snprintf(out, cap, "%s", message);
}
}
#endif
