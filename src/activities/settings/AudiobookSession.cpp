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

void AudiobookSession::updateChapter() {
  unsigned current=0;
  for(size_t i=0;i<audio.chapterCount();++i){
    if(audio.chapterMs(i)>position.load())break;
    current=static_cast<unsigned>(i+1);
  }
  chapter=current;
}

bool AudiobookSession::updateAudioOutput() {
  bt::pollHeadphones();
  const bool unresponsive=bt::headphoneUnresponsive();
  const unsigned next=!bt::headphoneSelected()?0:bt::headphoneConnected()?2:1;
  if(next!=outputState.load()||unresponsive!=outputUnresponsive.load()){
    outputUnresponsive=unresponsive;
    outputState=next;
    if(next==1&&state==State::Playing)pause();
    return true;
  }
  return false;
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
  updateAudioOutput();
  if(!canPlay()||isPlaying())return;
  if(position.load()>=duration.load())position=0;
  state=State::Loading;if(redraw)redraw(true);
  if(audio.resumeBook(position.load(),volume.load(),speedPercent.load())){
    state=State::Playing;lastSave=lastUpdate=millis();
    rememberOutput();
  }else state=State::Failed;
  updateChapter();saveProgress();if(redraw)redraw(false);
}

void AudiobookSession::pause() {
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
  if(isPlaying())pause();else play(redraw);
}

void AudiobookSession::setVolume(uint8_t value) {
  volume=std::min<uint8_t>(100,value);
  audio.setVolume(volume.load());
}

bool AudiobookSession::setSpeed(unsigned percent, const Redraw& redraw) {
  if (!AudiobookTimeStretch::validSpeed(percent) || state == State::Loading) return false;
  if (percent == speedPercent.load()) return true;
  // Allocate before interrupting active playback. Keep the old speed on OOM.
  if (hasBook() && !audio.preparePlaybackSpeed(percent)) return false;
  const bool resume = isPlaying();
  if (resume) pause();
  speedPercent = percent;
  persistAudioSettings();
  if (resume && state == State::Paused) play(redraw);
  else if (redraw) redraw(false);
  return true;
}

void AudiobookSession::checkpoint() {
  if(!engaged)return;
  if(isPlaying())position=audio.bookPositionMs();
  saveProgress();
  persistAudioSettings();
}

bool AudiobookSession::tick() {
  if(!engaged)return false;
  bt::serviceHeadphoneHealth(!isPlaying()||playbackHealthProbes.load());
  bool changed=updateAudioOutput();
  if(isPlaying()){
    const auto now=millis();
    if(!audio.isPlaying()){
      const bool ok=audio.playbackSucceeded();position=audio.pauseBook();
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

void AudiobookSession::release() {
  if(!engaged)return;
  pause();checkpoint();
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
