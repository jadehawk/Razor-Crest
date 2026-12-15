#include "AudiobookActivity.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <ArduinoJson.h>
#include <FsHelpers.h>
#include <Memory.h>
#include <algorithm>
#include <cstdio>
#include "activities/home/FileBrowserActivity.h"
#include "components/UITheme.h"

namespace fui=freeink::ui;
namespace {
constexpr char PROGRESS_DIR[]="/.crosspoint/audiobooks";
void formatTime(char* out,size_t n,uint32_t ms) {
  unsigned s=ms/1000;
  std::snprintf(out,n,"%u:%02u:%02u",s/3600,(s/60)%60,s%60);
}
}

void AudiobookActivity::buildScreen(UiScreen& screen) {
  const auto& metrics=UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding+metrics.headerHeight),0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight),0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
  const auto st=state.load();
  const bool ready=duration.load()>0 && st!=State::Loading;
  const auto pos=position.load(),end=duration.load();
  const auto vol=volume.load();
  const auto ch=chapter.load(),nch=chapters.load();
  const char* text="Choose an audiobook";
  switch(st) {
    case State::Loading:
      if(!end){std::snprintf(loadingText,sizeof(loadingText),"Indexing... %u%%",indexing.load());text=loadingText;}
      else text="Initializing audio";
      break;
    case State::Paused: text="Paused"; break;
    case State::Playing: text="Playing"; break;
    case State::Finished: text="Finished"; break;
    case State::Failed: text="Failed - check serial log"; break;
    default: break;
  }
  char a[16],b[16];
  formatTime(a,sizeof(a),pos);formatTime(b,sizeof(b),end);
  std::snprintf(timeText,sizeof(timeText),"%s / %s",a,b);
  if(nch) std::snprintf(chapterText,sizeof(chapterText),"%u / %u",ch,nch);
  else std::snprintf(chapterText,sizeof(chapterText),"No chapter markers");
  std::snprintf(volumeText,sizeof(volumeText),"%u%%",static_cast<unsigned>(vol));
  const char* labels[]={"Browse SD card","Audiobook","Position",st==State::Playing?"Pause":"Play / Resume",
                       "Back 30 seconds","Forward 30 seconds","Previous chapter","Next chapter",
                       "Restart book","Volume -","Volume +"};
  for(int i=0;i<RowCount;++i) {
    rows[i]={};rows[i].label=labels[i];rows[i].actionValue=i;rows[i].enabled=ready;
  }
  rows[Browse].enabled=st!=State::Loading;
  rows[Book].enabled=false;rows[Book].label=title.empty()?"No book selected":title.c_str();rows[Book].subtitle=text;
  rows[Position].enabled=false;rows[Position].value=timeText;rows[Position].subtitle=chapterText;
  rows[Back30].enabled=ready&&pos>0;
  rows[Forward30].enabled=ready&&pos<end;
  rows[PrevChapter].enabled=ready&&nch&&pos>0;
  rows[NextChapter].enabled=ready&&ch<nch;
  rows[VolumeDown].enabled=st!=State::Loading&&vol>0;rows[VolumeDown].value=volumeText;
  rows[VolumeUp].enabled=st!=State::Loading&&vol<100;rows[VolumeUp].value=volumeText;
  fui::ListProps props;
  props.items=rows;props.count=RowCount;props.action=ACTION_ROW;props.inputMask=fui::InputTouch;
  props.valueInset=8;props.labelText=screen.theme().bodyText;props.labelText.maxLines=2;
  props.subtitleText=screen.theme().smallText;props.subtitleText.maxLines=2;
  syncListViewport(screen,props);
  screen.list(props);
}

std::string AudiobookActivity::progressPath() const {
  uint64_t hash=14695981039346656037ULL;
  for(unsigned char c:path){hash^=c;hash*=1099511628211ULL;}
  char key[32];std::snprintf(key,sizeof(key),"/%016llx.json",static_cast<unsigned long long>(hash));
  return std::string(PROGRESS_DIR)+key;
}

void AudiobookActivity::loadProgress() {
  savedPosition=UINT32_MAX;savedVolume=255;
  position=0;
  std::string json;
  if(!Storage.readFileToString("AUDIO",progressPath(),4096,json))return;
  JsonDocument doc;
  if(deserializeJson(doc,json))return;
  const char* oldPath=doc["path"]|"";
  if(path!=oldPath||doc["size"].as<uint64_t>()!=audio.bookSize()||
      doc["mtime"].as<uint32_t>()!=audio.bookMtime())return;
  position=std::min(doc["positionMs"].as<uint32_t>(),duration.load());
  volume=std::min<uint8_t>(100,doc["volume"]|uint8_t(50));
  savedPosition=position.load();savedVolume=volume.load();
}

void AudiobookActivity::saveProgress() {
  if(path.empty()||!duration.load()||!audio.bookSize()||state==State::Loading)return;
  const auto pos=position.load();const auto vol=volume.load();
  if(savedPosition==pos&&savedVolume==vol)return;
  if(!Storage.ensureDirectoryExists(PROGRESS_DIR))return;
  JsonDocument doc;
  doc["path"]=path;doc["size"]=audio.bookSize();doc["mtime"]=audio.bookMtime();
  doc["positionMs"]=pos;doc["volume"]=vol;
  std::string data;
  if(!serializeJson(doc,data)||data.size()>4096)return;
  const auto dest=progressPath(),tmp=dest+".tmp";
  HalFile file;
  if(!Storage.openFileForWrite("AUDIO",tmp,file))return;
  const bool written=file.write(data.data(),data.size())==data.size();
  file.flush();
  const bool closed=file.close();
  if(!written||!closed||!Storage.replaceFile(tmp.c_str(),dest.c_str())){
    Storage.remove(tmp.c_str());LOG_ERR("AUDIO","Audiobook progress save failed");return;
  }
  savedPosition=pos;savedVolume=vol;
}

void AudiobookActivity::updateChapter() {
  unsigned current=0;
  for(size_t i=0;i<audio.chapterCount();++i){
    if(audio.chapterMs(i)>position.load())break;
    current=static_cast<unsigned>(i+1);
  }
  chapter=current;
}

void AudiobookActivity::browse() {
  pause();
  auto picker=makeUniqueNoThrow<FileBrowserActivity>(renderer,mappedInput,"/",FileBrowserActivity::Mode::PickAudio);
  if(!picker)return;
  startActivityForResult(std::move(picker),[this](const ActivityResult& result){
    if(result.isCancelled)return;
    if(auto* selected=std::get_if<FilePathResult>(&result.data))openBook(selected->path);
  });
}

void AudiobookActivity::openBook(const std::string& selected) {
  pause();
  audio.stop();
  {
    RenderLock lock(*this);
    path=selected;
    title=path.substr(path.find_last_of('/')+1);
    duration=position=0;chapter=chapters=0;indexing=0;
    state=State::Loading;
  }
  requestUpdateAndWait();
  const auto format=FsHelpers::checkFileExtension(std::string_view(path),".mp3")?CompressedAudio::Format::Mp3:CompressedAudio::Format::Mp4;
  uint32_t lastIndexDraw=millis();
  if(!audio.openBook(path.c_str(),format,[this,&lastIndexDraw](unsigned pct){
        indexing=pct;
        if(millis()-lastIndexDraw>=1000){lastIndexDraw=millis();requestUpdate(true);}
      })||!audio.bookDurationMs()){
    state=State::Failed;requestUpdate();return;
  }
  duration=audio.bookDurationMs();chapters=audio.chapterCount();
  loadProgress();updateChapter();
  state=position.load()>=duration.load()?State::Finished:State::Paused;
  lastSave=lastUpdate=millis();
  requestUpdate();
}

void AudiobookActivity::play() {
  if(!duration.load()||state==State::Loading)return;
  if(position.load()>=duration.load())position=0;
  state=State::Loading;requestUpdateAndWait();
  if(audio.resumeBook(position.load(),volume.load())){
    state=State::Playing;lastSave=lastUpdate=millis();
  }else state=State::Failed;
  updateChapter();saveProgress();requestUpdate();
}

void AudiobookActivity::pause() {
  if(state==State::Playing){
    const bool finished=!audio.isPlaying()&&audio.playbackSucceeded();
    position=audio.pauseBook();
    if(finished){position=duration.load();state=State::Finished;}
    else state=State::Paused;
    updateChapter();
  }
  saveProgress();
}

void AudiobookActivity::seekTo(uint32_t ms) {
  if(!duration.load())return;
  const bool resume=state==State::Playing;
  pause();
  position=std::min(ms,duration.load());
  state=position.load()>=duration.load()?State::Finished:State::Paused;
  updateChapter();saveProgress();
  if(resume&&state!=State::Finished)play();
}

void AudiobookActivity::activateIndex(int i) {
  if(i<0||i>=RowCount||state==State::Loading)return;
  app.clearTapFlash();nav.selected=i;
  if(i==Browse){browse();return;}
  if(i==VolumeDown||i==VolumeUp){
    int next=static_cast<int>(volume.load())+(i==VolumeUp?10:-10);
    volume=static_cast<uint8_t>(std::clamp(next,0,100));audio.setVolume(volume.load());saveProgress();
  }else if(duration.load()){
    if(state==State::Playing)position=audio.bookPositionMs();
    const auto pos=position.load();
    switch(i){
      case PlayPause: if(state==State::Playing)pause();else play();break;
      case Back30: seekTo(pos>30000?pos-30000:0);break;
      case Forward30: seekTo(static_cast<uint32_t>(std::min<uint64_t>(duration.load(),uint64_t(pos)+30000)));break;
      case Restart: seekTo(0);break;
      case PrevChapter: {
        updateChapter();unsigned ch=chapter.load();
        if(ch){uint32_t start=audio.chapterMs(ch-1);
          if(ch>1&&pos-start<3000)start=audio.chapterMs(ch-2);
          seekTo(start);
        }break;
      }
      case NextChapter: {
        updateChapter();unsigned ch=chapter.load();
        if(ch<audio.chapterCount())seekTo(audio.chapterMs(ch));
        break;
      }
      default: break;
    }
  }
  requestUpdate();
}

void AudiobookActivity::loop() {
  if(state==State::Playing){
    const auto now=millis();
    if(!audio.isPlaying()){
      bool ok=audio.playbackSucceeded();position=audio.pauseBook();
      if(ok)position=duration.load();
      state=ok?State::Finished:State::Failed;updateChapter();saveProgress();requestUpdate();
    }else{
      position=audio.bookPositionMs();
      if(now-lastUpdate>=5000){lastUpdate=now;updateChapter();requestUpdate();}
      if(now-lastSave>=30000){lastSave=now;saveProgress();}
    }
  }
  UiListActivity::loop();
}

void AudiobookActivity::prepareForSleep(){pause();audio.stop();}
void AudiobookActivity::onExit(){pause();audio.stop();Activity::onExit();}
#endif
