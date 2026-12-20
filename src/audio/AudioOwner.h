#pragma once
#if CROSSPOINT_TTS
#include <AudioOwnerCore.h>
namespace audiobook {
audiocore::AudioOwnerCore& audioOwner();
const char* userName(audiocore::AudioUser user);
}
#define AUDIO_OWNER audiobook::audioOwner()
#endif
