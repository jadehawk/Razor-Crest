#pragma once
#include <cstdint>

namespace audiocore {

// Why the output is not ready, or why a holder was paused. OutputLink has a short and a long text for each.
enum class OutputCause : uint8_t {
  None,
  NoBus,            // the module UART or the audio bus did not open
  NoHeadset,        // Bluetooth chosen, no saved headset
  HeadphonesOff,    // Bluetooth chosen while headphones are Off
  HeadsetNotFound,  // the module sent CONNECT TIMEOUT
  NoAnswer,         // no connect result in time; the module sent bytes during the request
  ModuleSilent,     // no connect result in time; no byte from the module during the request
  NoClock,          // the check ladder found no clock, or the linked headset never became ready
  NoDmaMemory,      // the I2S channel could not be created
  AmpFailed,        // the amplifier I2C write returned an error
  WriterBusy,       // an audio task is still inside write() from the previous stream
  ModuleBusy,       // queue full, another request or a restore runs, or the request was dropped
  HeadphonesLost,   // the headset link dropped, or dropped since this holder's last Ready
  OutputStalled,    // 2 s of short writes while streaming
  OutputChanged,    // the user changed the output
  SpeakerReset,     // the driver re-sent the speaker commands under a running lease
  Pairing,          // the user started a search
};

}  // namespace audiocore
