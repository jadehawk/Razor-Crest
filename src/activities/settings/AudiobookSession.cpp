#include "AudiobookSession.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <Arduino.h>
#include <AudiobookTimeStretch.h>
#include <FsHelpers.h>
#include <Logging.h>
#include <MetalioAudio.h>
#include <algorithm>
#include <string_view>
#include "activities/RenderLock.h"

namespace bt=freeink::metalio;

void AudiobookSession::scheduleBootPreparation() {
  warmupScheduled=true;warmupAt=millis();
}

void AudiobookSession::cancelBootPreparation() {
  warmupScheduled=false;pendingWarmPlay=false;
  if(isPreparingSpeaker())bt::cancelSpeakerWarmup();
  preparingSpeaker=false;
}

bool AudiobookSession::networkPreparationActive() const {
  return (networkPrepared.load() && millis()-networkPreparedAt.load()<5000) || wifiActive();
}

void AudiobookSession::prepareForNetwork() {
  networkPreparedAt=millis();networkPrepared=true;
  if(warmupScheduled||isPreparingSpeaker()){
    const bool requested=pendingWarmPlay.load();
    cancelBootPreparation();
    pendingWarmPlay=requested; // honor a queued Play once networking is idle
  }
  // The playback task owns the stretch buffer while playing. Do not stop
  // audio, drop its connection or discard the decoder's PSRAM-backed index.
  if(!isPlaying()&&!isRecovering()&&state!=State::Loading)audio.releaseIdleBuffers();
}

bool AudiobookSession::serviceBootPreparation() {
  if(!featureEnabled())return false;
  if(!warmupScheduled&&!isPreparingSpeaker()&&!pendingWarmPlay.load())return false;
  if(networkPreparationActive()){
    if(warmupScheduled||isPreparingSpeaker()){
      const bool requested=pendingWarmPlay.load();
      cancelBootPreparation();pendingWarmPlay=requested;return true;
    }
    return false;
  }
  if(!warmupScheduled&&!isPreparingSpeaker()&&pendingWarmPlay.exchange(false)){
    if(hasBook()&&state!=State::Loading)play();
    return true;
  }
  auto result=bt::SpeakerWarmupResult::Pending;
  if(warmupScheduled){
    if(millis()-warmupAt<1000)return false;
    warmupScheduled=false;
    result=bt::beginSpeakerWarmup();
    preparingSpeaker=result==bt::SpeakerWarmupResult::Pending;
    if(isPreparingSpeaker())return true;
  }else if(isPreparingSpeaker()){
    result=bt::serviceSpeakerWarmup();
    if(result==bt::SpeakerWarmupResult::Pending)return false;
  }else return false;
  preparingSpeaker=false;
  const bool resume=pendingWarmPlay.exchange(false);
  if(resume&&hasBook()&&state!=State::Loading)play();
  return true;
}

void AudiobookSession::updateChapter() {
  unsigned current=0;
  for(size_t i=0;i<audio.chapterCount();++i){
    if(audio.chapterMs(i)>position.load())break;
    current=static_cast<unsigned>(i+1);
  }
  chapter=current;
}

void AudiobookSession::startRouteRecovery(bool retry,bool resume) {
  if(isRecovering())return;
  pause(); // join the decoder worker and save its confirmed source position
  resumeAfterRecovery=resume&&state==State::Paused&&(retry||disconnectPolicy==DisconnectPolicy::Continue);
  std::string address,name;
  if(retry)recoveryTarget(address,name);
  recovering=true;
  if(bt::beginRouteRecovery(address.c_str(),name.c_str(),retry)==bt::RouteRecoveryResult::Failed){
    recovering=false;resumeAfterRecovery=false;
    LOG_ERR("AUDIO","Could not begin audio route recovery");
  }
}

bool AudiobookSession::serviceRouteRecovery() {
  const auto result=bt::serviceRouteRecovery();
  if(result==bt::RouteRecoveryResult::Pending)return false;
  recovering=false;
  const bool resume=resumeAfterRecovery;
  resumeAfterRecovery=false;
  automaticSpeaker=result==bt::RouteRecoveryResult::Speaker;
  updateAudioOutput();
  if(resume && (result==bt::RouteRecoveryResult::Connected ||
      (automaticSpeaker&&(disconnectPolicy==DisconnectPolicy::Continue ||
                          disconnectPolicy==DisconnectPolicy::RetryContinue))))play();
  return true;
}

void AudiobookSession::cancelAudioRouteChange() {
  cancelBootPreparation();
  pause();
  if(isRecovering())bt::cancelRouteRecovery();
  recovering=false;resumeAfterRecovery=false;automaticSpeaker=false;
  // An explicit output selection supersedes the previous automatic route.
  outputState=0;
}

bool AudiobookSession::updateAudioOutput() {
  if(isRecovering())return false;
  bt::pollHeadphones();
  const bool unresponsive=bt::headphoneUnresponsive();
  const unsigned next=!bt::headphoneSelected()?0:bt::headphoneConnected()?2:1;
  const auto previous=outputState.exchange(next);
  const bool changed=previous!=next||unresponsive!=outputUnresponsive.load();
  outputUnresponsive=unresponsive;
  if(previous==2&&next==1){
    if(manualPairing){pause();return true;}
    const bool resume=state==State::Playing;
    const bool retry=disconnectPolicy==DisconnectPolicy::RetryPause ||
                     disconnectPolicy==DisconnectPolicy::RetryContinue;
    startRouteRecovery(retry,resume);
    return true;
  }
  return changed;
}

void AudiobookSession::openBook(const std::string& selected,const Redraw& redraw) {
  pause();
  audio.stop();
  {
    RenderLock lock;
    path=selected;
    title=path.substr(path.find_last_of('/')+1);
    const auto dot=title.find_last_of('.');if(dot!=std::string::npos)title.resize(dot);
    author.clear();narrator.clear();coverPixels.reset();coverGrayPixels.reset();coverWidth=coverHeight=0;
    duration=position=0;chapter=chapters=0;indexing=0;
    state=State::Loading;
  }
  const auto format=FsHelpers::checkFileExtension(std::string_view(path),".mp3")?CompressedAudio::Format::Mp3:CompressedAudio::Format::Mp4;
  loadBookMedia(format);
  if(redraw)redraw(true);
  uint32_t lastIndexDraw=millis();
  if(!audio.openBook(path.c_str(),format,[this,&lastIndexDraw,&redraw](unsigned pct){
        indexing=pct;
        if(millis()-lastIndexDraw>=1000){lastIndexDraw=millis();if(redraw)redraw(false);}
      })||!audio.bookDurationMs()){
    audio.stop();state=State::Failed;if(redraw)redraw(false);return;
  }
  duration=audio.bookDurationMs();chapters=audio.chapterCount();
  loadProgress();updateChapter();rememberLastBook();
  state=position.load()>=duration.load()?State::Finished:State::Paused;
  lastSave=lastUpdate=millis();
  if(redraw)redraw(false);
}

void AudiobookSession::play(const Redraw& redraw) {
  if(!featureEnabled())return;
  updateAudioOutput();
  if(!canPlay()||isPlaying())return;
  if(isPreparingSpeaker()||warmupScheduled||(pendingWarmPlay.load()&&networkPreparationActive())){
    if(state==State::Finished){position=0;state=State::Paused;}
    pendingWarmPlay=true;
    if(redraw)redraw(false);
    return;
  }
  if(position.load()>=duration.load())position=0;
  state=State::Loading;if(redraw)redraw(true);
  if(audio.resumeBook(position.load(),volume.load(),speedPercent.load())){
    state=State::Playing;lastSave=lastUpdate=millis();
    rememberOutput();
  }else state=State::Failed;
  updateChapter();saveProgress();if(redraw)redraw(false);
}

void AudiobookSession::pause() {
  resumeAfterRecovery=false;pendingWarmPlay=false;
  if(state==State::Playing){
    const bool finished=!audio.isPlaying()&&audio.playbackSucceeded();
    position=audio.pauseBook();
    if(finished){position=duration.load();state=State::Finished;}
    else state=State::Paused;
    updateChapter();
  }
  saveProgress();
}

void AudiobookSession::seekTo(uint32_t ms,const Redraw& redraw) {
  if(!duration.load()||state==State::Loading)return;
  const bool resume=state==State::Playing;
  pause();
  position=std::min(ms,duration.load());
  state=position.load()>=duration.load()?State::Finished:State::Paused;
  updateChapter();saveProgress();
  if(resume&&state!=State::Finished)play(redraw);
}

AudiobookSession& AudiobookSession::instance() {
  static AudiobookSession session;
  return session;
}

void AudiobookSession::previousChapter(const Redraw& redraw) {
  if(!hasBook()||state==State::Loading)return;
  if(isPlaying())position=audio.bookPositionMs();
  updateChapter();
  const auto ch=chapter.load();
  const auto pos=position.load();
  if(ch){
    uint32_t start=audio.chapterMs(ch-1);
    if(ch>1&&pos-start<3000)start=audio.chapterMs(ch-2);
    seekTo(start,redraw);
  }
}

void AudiobookSession::nextChapter(const Redraw& redraw) {
  if(!hasBook()||state==State::Loading)return;
  if(isPlaying())position=audio.bookPositionMs();
  updateChapter();
  const auto ch=chapter.load();
  if(ch<audio.chapterCount())seekTo(audio.chapterMs(ch),redraw);
}

void AudiobookSession::togglePlayback(const Redraw& redraw) {
  if(isPlaying()||isRecovering()||pendingWarmPlay.load())pause();else play(redraw);
  if(redraw)redraw(false);
}

void AudiobookSession::setVolume(uint8_t value) {
  volume=std::min<uint8_t>(100,value);
  audio.setVolume(volume.load());
}

bool AudiobookSession::setSpeed(unsigned percent, const Redraw& redraw) {
  if (!AudiobookTimeStretch::validSpeed(percent) || state == State::Loading) return false;
  if (percent == speedPercent.load()) return true;
  // The audio worker latches the request at a pitch-cycle boundary. Do
  // not pause, seek, shut down I2S or renegotiate the Bluetooth profile.
  if (isPlaying()) {
    if (!audio.requestPlaybackSpeed(percent)) return false;
  } else if (hasBook() && !audio.preparePlaybackSpeed(percent)) return false;
  speedPercent = percent;
  persistAudioSettings();
  if (redraw) redraw(false);
  return true;
}

void AudiobookSession::checkpoint() {
  if(!engaged)return;
  if(isPlaying())position=audio.bookPositionMs();
  saveProgress();
  persistAudioSettings();
}

bool AudiobookSession::tick() {
  if(!featureEnabled())return false;
  const bool prepared=serviceBootPreparation();
  if(!engaged||isPreparingSpeaker())return prepared;
  if(isRecovering())return serviceRouteRecovery();
  bt::serviceHeadphoneHealth(!isPlaying()||playbackHealthProbes.load());
  bool changed=updateAudioOutput()||prepared;
  if(isPlaying()){
    const auto now=millis();
    if(!audio.isPlaying()){
      const bool ok=audio.playbackSucceeded();
      // The worker can invalidate I2S after the first poll in this tick.
      // Preserve the playing intent before publishing an ordinary failure.
      if(!ok&&updateAudioOutput()&&isRecovering())return true;
      position=audio.pauseBook();
      if(ok)position=duration.load();
      state=ok?State::Finished:State::Failed;updateChapter();checkpoint();changed=true;
    }else{
      position=audio.bookPositionMs();
      if(now-lastUpdate>=5000){lastUpdate=now;updateChapter();changed=true;}
      if(now-lastSave>=30000){lastSave=now;checkpoint();}
    }
  }
  return changed;
}

void AudiobookSession::release(bool confirmSpeaker) {
  cancelBootPreparation();
  if(!engaged)return;
  pause();checkpoint();
  if(isRecovering())bt::cancelRouteRecovery();
  recovering=false;resumeAfterRecovery=false;automaticSpeaker=false;manualPairing=false;
  // Explicitly disabling the feature should shut down the transmitter while
  // the device stays awake. Normal sleep/restart never waits for mode setup.
  if(confirmSpeaker&&bt::headphoneSelected()&&!bt::selectLocalSpeaker(true))
    LOG_ERR("AUDIO","Unable to confirm speaker mode while disabling audiobook");
  // The chapter picker can read the decoder's index on the render task.
  // A restart may already hold the render mutex (activity onExit).
  auto releaseResources=[this]{
    audio.stop();
    if(!bt::selectLocalSpeaker(false))LOG_ERR("AUDIO","Audio route release failed");
    coverPixels.reset();coverGrayPixels.reset();coverWidth=coverHeight=0;
    path.clear();title.clear();author.clear();narrator.clear();outputName.clear();
    duration=position=0;chapter=chapters=0;state=State::Empty;outputState=0;outputUnresponsive=false;
  };
  if(RenderLock::heldByCurrentTask())releaseResources();
  else {RenderLock lock;releaseResources();}
  engaged=false;restorePending=true;
}

#endif
