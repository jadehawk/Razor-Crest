#pragma once
// The audio session record: which feature holds the speaker, since when, and the memory at the last
// sample. The firmware keeps one copy in RTC memory and one on the SD card. At boot the reset reason
// and the two copies tell a clean end from a session that a reset cut off. Pure: the host tests drive it.
#include <AudioOwnerCore.h>
#include <CredentialIntegrity.h>

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string_view>

namespace audiocore {

inline constexpr size_t SESSION_RECORD_BYTES = 64;
inline constexpr size_t SESSION_CRC_OFFSET = 60;        // CRC-32 of the bytes before it
inline constexpr uint32_t SESSION_MAGIC = 0x31525341u;  // "ASR1" in file order
inline constexpr uint8_t SESSION_VERSION = 1;
inline constexpr uint8_t SESSION_NO_RESET = 0xFF;
inline constexpr uint32_t SESSION_SAMPLE_MS = 10000;     // RTC copy, while sound plays
inline constexpr uint32_t SESSION_EDGE_MS = 1000;        // a pause is recorded once it held this long; a play at once
inline constexpr uint32_t SESSION_CARD_MS = 60000;       // card copy, while sound plays; also the retry delay
inline constexpr uint32_t SESSION_CARD_GAP_MS = 2000;    // least time between card writes that edges ask for
inline constexpr size_t SESSION_BLOCK_BYTES = 1024;      // the crash-report block, log lines excluded
inline constexpr size_t CRASH_FILE_LIMIT_BYTES = 65536;  // crash_report.txt starts again above this size

// A session runs while a feature holds the speaker and sound plays or a start or output request works. The
// page turner's restart waits for it to end; a reset that ends it is reported at boot.
constexpr bool sessionRuns(const AudioUser holder, const bool sound) { return holder != AudioUser::None && sound; }

// Ended: no feature held the speaker at the last write. Active: one did. Slept: one still did when sleep began.
enum class SessionState : uint8_t { Ended, Active, Slept };

// How the chip last reset. Flash: a flash, a debugger, or a serial port's reset lines.
enum class ResetKind : uint8_t { PowerOn, Software, Panic, Watchdog, Brownout, DeepSleep, Flash, Other };

// esp_reset_reason() as a number: UNKNOWN 0, POWERON 1, EXT 2, SW 3, PANIC 4, INT_WDT 5, TASK_WDT 6, WDT 7,
// DEEPSLEEP 8, BROWNOUT 9, SDIO 10, USB 11, JTAG 12, EFUSE 13, PWR_GLITCH 14, CPU_LOCKUP 15. UNKNOWN follows a
// flash only with USB attached; without USB it is a reset the chip does not name, such as a power glitch.
constexpr ResetKind resetKindFromIdf(const int reason, const bool usbConnected) {
  switch (reason) {
    case 0:
      return usbConnected ? ResetKind::Flash : ResetKind::Other;
    case 1:
      return ResetKind::PowerOn;
    case 3:
      return ResetKind::Software;
    case 4:
    case 15:
      return ResetKind::Panic;
    case 5:
    case 6:
    case 7:
      return ResetKind::Watchdog;
    case 8:
      return ResetKind::DeepSleep;
    case 9:
    case 14:
      return ResetKind::Brownout;
    case 11:
    case 12:
      return ResetKind::Flash;
    default:  // EXT, SDIO, EFUSE, none stamped, and later additions
      return ResetKind::Other;
  }
}

constexpr const char* idfResetName(const int reason) {
  constexpr const char* NAMES[] = {"UNKNOWN",  "POWERON", "EXT",        "SW",        "PANIC", "INT_WDT",
                                   "TASK_WDT", "WDT",     "DEEPSLEEP",  "BROWNOUT",  "SDIO",  "USB",
                                   "JTAG",     "EFUSE",   "PWR_GLITCH", "CPU_LOCKUP"};
  return reason >= 0 && reason < 16 ? NAMES[reason] : "OTHER";
}

// The English names the crash-report block uses; the screen uses translated ones.
constexpr const char* featureName(const AudioUser user) {
  switch (user) {
    case AudioUser::Audiobook:
      return "Audiobook";
    case AudioUser::ReadAloud:
      return "Read Aloud";
    case AudioUser::ReadAlong:
      return "Book narration";
    case AudioUser::None:
      break;
  }
  return "none";
}

struct MemorySample {
  uint32_t uptimeMs = 0;
  uint32_t epoch = 0;  // seconds; 0 while the clock is not trusted
  uint32_t internalFree = 0;
  uint32_t internalLargest = 0;
  uint32_t internalLowest = 0;  // lowest free internal RAM since boot
  uint32_t dmaFree = 0;
  uint32_t dmaLargest = 0;  // at the last full sample
  uint32_t psramFree = 0;
  uint32_t psramLargest = 0;  // at the last full sample
  uint16_t fullAgeS = 0;      // seconds from the last full sample to this one, capped
  uint8_t battery = 0xFF;     // percent; 0xFF unknown
  bool sound = false;         // sound played, or a start or output request worked; set by claims and edges only
};

struct SessionRecord {
  SessionState state = SessionState::Ended;
  AudioUser user = AudioUser::None;
  bool turnerRestartRefused = false;
  uint32_t sequence = 0;  // counts sessions
  uint32_t startUptimeMs = 0;
  uint32_t startEpoch = 0;
  MemorySample last;
  uint8_t resetReason = SESSION_NO_RESET;  // esp_reset_reason() of the first boot that found it open
};

namespace session_detail {
inline void put32(uint8_t* out, const uint32_t value) {
  for (int i = 0; i < 4; ++i) out[i] = static_cast<uint8_t>(value >> (8 * i));
}
inline uint32_t get32(const uint8_t* in) {
  uint32_t value = 0;
  for (int i = 0; i < 4; ++i) value |= static_cast<uint32_t>(in[i]) << (8 * i);
  return value;
}
inline uint32_t crc(const uint8_t* bytes) {
  return credential_integrity::crc32(std::string_view(reinterpret_cast<const char*>(bytes), SESSION_CRC_OFFSET));
}
// Appends to out; on overflow sets length to cap and returns false.
__attribute__((format(printf, 4, 5))) inline bool appendf(char* out, const size_t cap, size_t& length,
                                                          const char* format, ...) {
  if (length >= cap) return false;
  va_list args;
  va_start(args, format);
  const int written = vsnprintf(out + length, cap - length, format, args);
  va_end(args);
  if (written < 0 || static_cast<size_t>(written) >= cap - length) {
    length = cap;
    return false;
  }
  length += static_cast<size_t>(written);
  return true;
}
inline void utcText(const uint32_t epoch, char (&out)[32]) {
  if (epoch == 0) {
    snprintf(out, sizeof(out), "clock not set");
    return;
  }
  const time_t seconds = static_cast<time_t>(epoch);
  tm utc{};
  gmtime_r(&seconds, &utc);
  // Not strftime: on the device it links newlib's integer printf, 11-13 KB of flash. The modulos change no
  // value (a 32-bit epoch ends in 2106); they bound each field's width for GCC's -Wformat-truncation warning.
  const auto field = [](const int value, const unsigned limit) { return static_cast<unsigned>(value) % limit; };
  snprintf(out, sizeof(out), "%04u-%02u-%02u %02u:%02u:%02u UTC", field(utc.tm_year + 1900, 10000),
           field(utc.tm_mon + 1, 100), field(utc.tm_mday, 100), field(utc.tm_hour, 100), field(utc.tm_min, 100),
           field(utc.tm_sec, 100));
}
}  // namespace session_detail

// Little-endian. The CRC-32 of bytes 0-59 sits last, so a copy cut short fails it.
inline void encodeSession(const SessionRecord& r, uint8_t (&out)[SESSION_RECORD_BYTES]) {
  using session_detail::put32;
  put32(out + 0, SESSION_MAGIC);
  out[4] = SESSION_VERSION;
  out[5] = static_cast<uint8_t>(r.state);
  out[6] = static_cast<uint8_t>(r.user);
  out[7] = static_cast<uint8_t>((r.last.sound ? 1u : 0u) | (r.turnerRestartRefused ? 2u : 0u));
  put32(out + 8, r.sequence);
  put32(out + 12, r.startUptimeMs);
  put32(out + 16, r.startEpoch);
  put32(out + 20, r.last.uptimeMs);
  put32(out + 24, r.last.epoch);
  put32(out + 28, r.last.internalFree);
  put32(out + 32, r.last.internalLargest);
  put32(out + 36, r.last.internalLowest);
  put32(out + 40, r.last.dmaFree);
  put32(out + 44, r.last.dmaLargest);
  put32(out + 48, r.last.psramFree);
  put32(out + 52, r.last.psramLargest);
  out[56] = r.last.battery;
  out[57] = r.resetReason;
  out[58] = static_cast<uint8_t>(r.last.fullAgeS);
  out[59] = static_cast<uint8_t>(r.last.fullAgeS >> 8);
  put32(out + SESSION_CRC_OFFSET, session_detail::crc(out));
}

// False for garbage, a torn copy, another version, or a value this build does not know.
inline bool decodeSession(const uint8_t* in, const size_t length, SessionRecord& out) {
  using session_detail::get32;
  if (in == nullptr || length < SESSION_RECORD_BYTES) return false;
  if (get32(in) != SESSION_MAGIC || in[4] != SESSION_VERSION ||
      get32(in + SESSION_CRC_OFFSET) != session_detail::crc(in)) {
    return false;
  }
  if (in[5] > static_cast<uint8_t>(SessionState::Slept) || in[6] > static_cast<uint8_t>(AudioUser::ReadAlong) ||
      (in[7] & ~3u) != 0) {
    return false;
  }
  SessionRecord r;
  r.state = static_cast<SessionState>(in[5]);
  r.user = static_cast<AudioUser>(in[6]);
  if (r.state != SessionState::Ended && r.user == AudioUser::None) return false;
  r.last.sound = (in[7] & 1u) != 0;
  r.turnerRestartRefused = (in[7] & 2u) != 0;
  r.sequence = get32(in + 8);
  r.startUptimeMs = get32(in + 12);
  r.startEpoch = get32(in + 16);
  r.last.uptimeMs = get32(in + 20);
  r.last.epoch = get32(in + 24);
  r.last.internalFree = get32(in + 28);
  r.last.internalLargest = get32(in + 32);
  r.last.internalLowest = get32(in + 36);
  r.last.dmaFree = get32(in + 40);
  r.last.dmaLargest = get32(in + 44);
  r.last.psramFree = get32(in + 48);
  r.last.psramLargest = get32(in + 52);
  r.last.battery = in[56];
  r.resetReason = in[57];
  r.last.fullAgeS = static_cast<uint16_t>(in[58] | (in[59] << 8));
  out = r;
  return true;
}

// NoSession: no copy says a feature held the speaker. Clean: one did, but the device slept or a flash reset it.
// Idle: a paused session was open. CutOff: a reset ended a running session.
enum class Ending : uint8_t { NoSession, Clean, Idle, CutOff };

struct BootFinding {
  Ending ending = Ending::NoSession;
  ResetKind reset = ResetKind::Other;
  uint8_t reason = SESSION_NO_RESET;  // the esp_reset_reason() the finding uses
  bool fromCard = false;              // the RTC copy did not survive; the card copy is older
  SessionRecord record;
};

// rtc and card are nullptr when absent or invalid. A valid RTC copy wins: every step writes it first, so on
// one device it is never behind the card copy. A reason stamped on an open record wins over this boot's, so a
// reset during setup() keeps the first cause.
constexpr BootFinding classifyBoot(const SessionRecord* rtc, const SessionRecord* card, const int bootReason,
                                   const bool usbConnected) {
  BootFinding finding;
  const SessionRecord* chosen = rtc != nullptr ? rtc : card;
  const bool open = chosen != nullptr && chosen->state != SessionState::Ended;
  finding.reason =
      open && chosen->resetReason != SESSION_NO_RESET ? chosen->resetReason : static_cast<uint8_t>(bootReason);
  finding.reset = resetKindFromIdf(finding.reason, usbConnected);
  if (!open) return finding;
  finding.record = *chosen;
  finding.fromCard = rtc == nullptr;
  if (chosen->state == SessionState::Slept || finding.reset == ResetKind::Flash) {
    finding.ending = Ending::Clean;
  } else if (!sessionRuns(chosen->user, chosen->last.sound)) {
    finding.ending = Ending::Idle;
  } else {
    finding.ending = Ending::CutOff;
  }
  return finding;
}

// What both copies hold once a boot has read them, so a finding shows at one boot only.
struct BootSettle {
  SessionRecord record;
  bool writeCard = false;  // the card copy is open and must be rewritten; the RTC copy is always written
};

constexpr BootSettle settleAtBoot(const SessionRecord* rtc, const SessionRecord* card, const BootFinding& finding) {
  BootSettle settle;
  if (rtc != nullptr) {
    settle.record = *rtc;
  } else if (card != nullptr) {
    settle.record = *card;
  }
  const uint32_t rtcSequence = rtc != nullptr ? rtc->sequence : 0;
  const uint32_t cardSequence = card != nullptr ? card->sequence : 0;
  settle.record.sequence = rtcSequence > cardSequence ? rtcSequence : cardSequence;
  if (settle.record.state != SessionState::Ended) {
    settle.record.state = SessionState::Ended;
    settle.record.resetReason = finding.reason;
  }
  settle.writeCard = card != nullptr && card->state != SessionState::Ended;
  return settle;
}

enum class ReportTitle : uint8_t { SystemCrash, AudioStopped };
enum class ReportSentence : uint8_t { RestartWithRam, Restart, PowerLost };
enum class ResetWord : uint8_t { Crash, Watchdog, LowVoltage, Firmware, Unknown };

struct ReportScreen {
  bool show = false;
  ReportTitle title = ReportTitle::AudioStopped;
  bool panicReason = false;  // "Crash reason:" and the panic message, as the crash screen shows them
  ReportSentence sentence = ReportSentence::Restart;
  ResetWord word = ResetWord::Unknown;
  uint32_t freeKb = 0;
  bool bugReport = true;  // ask for crash_report.txt in a bug report; false after a power loss
};

constexpr ResetWord resetWord(const ResetKind reset) {
  switch (reset) {
    case ResetKind::Panic:
      return ResetWord::Crash;
    case ResetKind::Watchdog:
      return ResetWord::Watchdog;
    case ResetKind::Brownout:
      return ResetWord::LowVoltage;
    case ResetKind::Software:
      return ResetWord::Firmware;
    default:
      return ResetWord::Unknown;
  }
}

// The RAM figure comes only from the RTC copy, sampled at most SESSION_SAMPLE_MS before the reset.
constexpr ReportScreen reportScreen(const BootFinding& finding, const bool panicBoot) {
  ReportScreen screen;
  if (finding.ending != Ending::CutOff) return screen;
  screen.show = true;
  screen.title = panicBoot ? ReportTitle::SystemCrash : ReportTitle::AudioStopped;
  screen.panicReason = panicBoot;
  screen.word = resetWord(finding.reset);
  if (finding.reset == ResetKind::PowerOn) {
    screen.sentence = ReportSentence::PowerLost;
    screen.bugReport = false;
  } else if (!finding.fromCard) {
    screen.sentence = ReportSentence::RestartWithRam;
    screen.freeKb = finding.record.last.internalFree / 1024;
  }
  return screen;
}

// Every cut-off goes into crash_report.txt; a paused session only beside a panic report.
constexpr bool writesBlock(const BootFinding& finding, const bool panicBoot) {
  return finding.ending == Ending::CutOff || (finding.ending == Ending::Idle && panicBoot);
}

// Appending keeps a report the user has not collected yet; a file over the limit starts again.
constexpr bool crashFileStartsAgain(const size_t existingBytes) { return existingBytes > CRASH_FILE_LIMIT_BYTES; }

// The crash-report block for a finding. Returns its length, or 0 when it does not fit in cap.
inline size_t formatSessionBlock(const BootFinding& f, const char* version, char* out, const size_t cap) {
  using session_detail::appendf;
  const SessionRecord& r = f.record;
  const MemorySample& m = r.last;
  char started[32];
  char sampled[32];
  session_detail::utcText(r.startEpoch, started);
  session_detail::utcText(m.epoch, sampled);
  size_t n = 0;
  bool ok = appendf(out, cap, n, "\n--- Audio session ---\nCrossPoint version: %s\nReset reason: %s\n", version,
                    idfResetName(f.reason));
  ok = ok && appendf(out, cap, n, "Result: %s\n",
                     f.ending == Ending::CutOff ? "cut off, reported at boot" : "paused, not reported");
  ok = ok && appendf(out, cap, n, "Feature: %s, session %lu, %s at the last sample\n", featureName(r.user),
                     static_cast<unsigned long>(r.sequence), m.sound ? "sound playing" : "paused");
  ok = ok && appendf(out, cap, n, "Started: %lu s after boot (%s)\n",
                     static_cast<unsigned long>(r.startUptimeMs / 1000), started);
  ok = ok && appendf(out, cap, n, "Last sample: %lu s after boot (%s), %s\n",
                     static_cast<unsigned long>(m.uptimeMs / 1000), sampled, f.fromCard ? "card copy" : "RTC copy");
  ok = ok && appendf(out, cap, n, "Internal RAM: free %lu B, largest %lu B, lowest since boot %lu B\n",
                     static_cast<unsigned long>(m.internalFree), static_cast<unsigned long>(m.internalLargest),
                     static_cast<unsigned long>(m.internalLowest));
  ok = ok && appendf(out, cap, n, "DMA RAM: free %lu B, largest %lu B read %u s before the last sample\n",
                     static_cast<unsigned long>(m.dmaFree), static_cast<unsigned long>(m.dmaLargest),
                     static_cast<unsigned>(m.fullAgeS));
  ok = ok && appendf(out, cap, n, "PSRAM: free %lu B, largest %lu B read %u s before the last sample\n",
                     static_cast<unsigned long>(m.psramFree), static_cast<unsigned long>(m.psramLargest),
                     static_cast<unsigned>(m.fullAgeS));
  ok = ok && (m.battery == 0xFF ? appendf(out, cap, n, "Battery: unknown\n")
                                : appendf(out, cap, n, "Battery: %u%%\n", static_cast<unsigned>(m.battery)));
  ok = ok && appendf(out, cap, n, "Page turner restart refused: %s\n", r.turnerRestartRefused ? "yes" : "no");
  return ok ? n : 0;
}

// When to sample memory and when to write each copy. Main loop only; the firmware takes the samples and
// performs the writes.
class SessionRecorder {
 public:
  enum class Sample : uint8_t { None, Light, Full };
  struct Work {
    Sample sample = Sample::None;  // take it, then pass it to sampled()
    bool writeRtc = false;         // store record() in RTC memory
    bool writeCard = false;        // store record() on the card, then call cardWritten()
  };

  // At boot, once the copies are settled. A session that began earlier in this boot is kept.
  void resume(const uint32_t sequence, const bool cardMayHoldOpen) {
    if (cardMayHoldOpen) cardMayHoldOpen_ = true;
    if (record_.state == SessionState::Ended && sequence > record_.sequence) record_.sequence = sequence;
  }

  // The speaker holder changed. A holder begins a session with sound on, since a claim starts something: a full
  // sample, then both copies at once, so a freeze during the start still leaves the card copy. None ends the
  // session.
  Work holderChanged(const AudioUser holder, const uint32_t nowMs, const uint32_t epoch) {
    Work work;
    edgeSeen_ = false;
    if (holder != AudioUser::None) {
      const uint32_t sequence = record_.sequence + 1;
      record_ = SessionRecord{};
      record_.state = SessionState::Active;
      record_.user = holder;
      record_.sequence = sequence;
      record_.startUptimeMs = nowMs;
      record_.startEpoch = epoch;
      record_.last.sound = true;
      cardDue_ = true;
      cardUrgent_ = true;
      work.sample = Sample::Full;
      return work;
    }
    if (record_.state != SessionState::Active) return work;
    record_.state = SessionState::Ended;
    work.writeRtc = true;
    cardDue_ = cardMayHoldOpen_;  // a card that never said Active needs no end
    cardUrgent_ = cardDue_;
    work.writeCard = cardWriteAllowed(nowMs);
    return work;
  }

  // Every main-loop pass. sound: sound plays, or a start or output request works. A play edge is recorded at
  // once, so a reset right after Play is a cut-off; a pause edge once it held SESSION_EDGE_MS, so short gaps
  // write nothing. Each edge takes a light sample, which writes the RTC copy.
  Work tick(const uint32_t nowMs, const bool storageFree, const bool sound) {
    storageFree_ = storageFree;
    Work work;
    if (record_.state == SessionState::Active) {
      if (sound && !record_.last.sound) return recordEdge(true);
      if (!sound && record_.last.sound) {
        if (!edgeSeen_) {
          edgeSeen_ = true;
          edgeSinceMs_ = nowMs;
        }
        if (nowMs - edgeSinceMs_ >= SESSION_EDGE_MS) return recordEdge(false);
      } else {
        edgeSeen_ = false;
        if (sound && nowMs - record_.last.uptimeMs >= SESSION_SAMPLE_MS) {
          work.sample = Sample::Light;
          return work;
        }
      }
    } else if (cardMayHoldOpen_) {
      cardDue_ = true;  // an end or a boot settle whose card write was skipped or failed
    }
    work.writeCard = cardWriteAllowed(nowMs);
    return work;
  }

  // A sample asked for by holderChanged(), tick() or requestSample(). full: it read every heap's largest block.
  // Only the memory figures are taken; the recorded sound stays as claims and edges set it.
  Work sampled(const MemorySample& sample, const bool full) {
    Work work;
    if (record_.state != SessionState::Active) return work;
    MemorySample next = sample;
    next.sound = record_.last.sound;
    if (full) {
      lastFullMs_ = sample.uptimeMs;
    } else {
      next.dmaLargest = record_.last.dmaLargest;
      next.psramLargest = record_.last.psramLargest;
    }
    const uint32_t ageS = (sample.uptimeMs - lastFullMs_) / 1000;
    next.fullAgeS = ageS > 0xFFFF ? 0xFFFF : static_cast<uint16_t>(ageS);
    record_.last = next;
    if (next.sound && sample.uptimeMs - lastCardMs_ >= SESSION_CARD_MS) cardDue_ = true;
    work.writeRtc = true;
    work.writeCard = cardWriteAllowed(sample.uptimeMs);
    return work;
  }

  // A feature reached its running state.
  Work requestSample() const {
    Work work;
    if (record_.state == SessionState::Active) work.sample = Sample::Full;
    return work;
  }

  void cardWritten(const bool ok, const uint32_t nowMs) {
    lastCardMs_ = nowMs;
    cardFailed_ = !ok;
    if (!ok) {
      cardMayHoldOpen_ = true;  // a failed write may have left anything: write the card again later
      return;
    }
    cardDue_ = false;
    cardUrgent_ = false;
    cardMayHoldOpen_ = record_.state != SessionState::Ended;
  }

  // The page turner asked to restart the device and was refused.
  Work turnerRestartRefused() {
    Work work;
    if (record_.state != SessionState::Active) return work;
    record_.turnerRestartRefused = true;
    work.writeRtc = true;
    return work;
  }

  // Sleep begins and every feature was asked to stop; a holder still set did not stop. No pass follows and
  // the card stops next, so a pending card write goes now, whatever the busy flag and the retry delay.
  Work beforeSleep(const AudioUser holder) {
    Work work;
    if (record_.state == SessionState::Active) {
      record_.state = holder != AudioUser::None ? SessionState::Slept : SessionState::Ended;
      work.writeRtc = true;
      cardDue_ = true;
    } else if (cardMayHoldOpen_) {
      cardDue_ = true;
    }
    work.writeCard = cardDue_;
    return work;
  }

  const SessionRecord& record() const { return record_; }

 private:
  Work recordEdge(const bool sound) {
    record_.last.sound = sound;
    edgeSeen_ = false;
    cardDue_ = true;
    Work work;
    work.sample = Sample::Light;
    return work;
  }

  bool cardWriteAllowed(const uint32_t nowMs) const {
    if (!cardDue_ || !storageFree_) return false;
    const uint32_t since = nowMs - lastCardMs_;
    if (cardFailed_) return since >= SESSION_CARD_MS;
    return cardUrgent_ || since >= SESSION_CARD_GAP_MS;
  }

  SessionRecord record_;
  uint32_t lastFullMs_ = 0;
  uint32_t lastCardMs_ = 0;
  uint32_t edgeSinceMs_ = 0;
  bool edgeSeen_ = false;  // sound stopped at edgeSinceMs_ and the pause is not recorded yet
  bool cardDue_ = false;
  bool cardUrgent_ = false;
  bool cardFailed_ = false;
  bool cardMayHoldOpen_ = false;
  bool storageFree_ = true;
};

}  // namespace audiocore
