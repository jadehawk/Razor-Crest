#pragma once

// Which audio feature holds the speaker. One plays at a time: a feature claims the speaker before
// it plays, and a different holder is stopped first and told who took it. No feature calls another
// feature's stop.
//
// Pure (no Arduino or FreeRTOS), so the host tests cover it. claim(), release() and pauseHolder()
// belong to the main loop; holder() may be read from any task.

#include <OutputCause.h>

#include <atomic>
#include <cstdint>

namespace audiocore {

enum class AudioUser : uint8_t { None, Audiobook, ReadAloud, ReadAlong };

// A start by `user` asks first while another feature holds the speaker: the start stops it. An open
// audiobook holds the speaker also while paused.
constexpr bool startNeedsConfirm(const AudioUser holder, const AudioUser user) {
  return holder != AudioUser::None && holder != user;
}

class AudioOwnerCore {
 public:
  // Stops `holder`'s playback because `takenBy` claimed the speaker. Does nothing when that feature
  // has nothing open.
  using StopFn = void (*)(AudioUser takenBy);
  // Pauses the holder's playback for `cause`. The holder keeps the speaker.
  using PauseFn = void (*)(OutputCause cause);
  // Told the new holder after every change: a claim that changes it, and a release that clears it.
  using HolderFn = void (*)(AudioUser holder);

  constexpr AudioOwnerCore(StopFn audiobook, StopFn readAloud, StopFn readAlong, PauseFn pauseAudiobook = nullptr,
                           PauseFn pauseReadAloud = nullptr, PauseFn pauseReadAlong = nullptr,
                           HolderFn holderChanged = nullptr)
      : stops_{nullptr, audiobook, readAloud, readAlong},
        pauses_{nullptr, pauseAudiobook, pauseReadAloud, pauseReadAlong},
        holderChanged_(holderChanged) {}

  // `user` is about to play. A different holder is stopped first. Returns the feature that was
  // stopped, or None.
  AudioUser claim(const AudioUser user) {
    if (user == AudioUser::None) return AudioUser::None;
    const AudioUser previous = holder_.exchange(user);
    if (previous == user) return AudioUser::None;
    // The stopped feature's release() finds the new holder and leaves it.
    if (previous != AudioUser::None) {
      if (const StopFn stop = stops_[static_cast<uint8_t>(previous)]) stop(user);
    }
    if (holderChanged_) holderChanged_(user);
    return previous;
  }

  // `user` stopped playing. A claim by another feature since then is kept.
  void release(const AudioUser user) {
    if (user == AudioUser::None) return;
    AudioUser expected = user;
    if (holder_.compare_exchange_strong(expected, AudioUser::None) && holderChanged_) holderChanged_(AudioUser::None);
  }

  // Calls only the current holder's pause hook and leaves it the holder. Returns the paused feature,
  // or None when there is no holder or it has no hook.
  AudioUser pauseHolder(const OutputCause cause) {
    const AudioUser user = holder_.load();
    if (user == AudioUser::None) return AudioUser::None;
    const PauseFn pause = pauses_[static_cast<uint8_t>(user)];
    if (!pause) return AudioUser::None;
    pause(cause);
    return user;
  }

  AudioUser holder() const { return holder_.load(); }

 private:
  std::atomic<AudioUser> holder_{AudioUser::None};
  StopFn stops_[4];
  PauseFn pauses_[4];
  HolderFn holderChanged_;
};

}  // namespace audiocore
