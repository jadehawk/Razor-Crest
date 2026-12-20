#include "AudioOwner.h"
#if CROSSPOINT_TTS
#include <I18n.h>
#include "ReadAloudService.h"
#include "activities/settings/AudiobookSession.h"
namespace audiobook {
using audiocore::AudioUser;
audiocore::AudioOwnerCore& audioOwner() {
  static const auto stopSpeech = [](AudioUser) { READ_ALOUD.stop(); };
  static audiocore::AudioOwnerCore owner(
      [](AudioUser) { AudiobookSession::instance().cancelAudioRouteChange(); }, stopSpeech, stopSpeech);
  return owner;
}
const char* userName(const AudioUser user) {
  switch (user) {
    case AudioUser::Audiobook:
      return tr(STR_AUDIOBOOK_NAME_AUDIOBOOK);
    case AudioUser::ReadAloud:
      return tr(STR_AUDIOBOOK_NAME_READ_ALOUD);
    case AudioUser::ReadAlong:
      return tr(STR_AUDIOBOOK_NAME_NARRATION);
    case AudioUser::None:
      break;
  }
  return "";
}

}  // namespace audiobook

#endif
