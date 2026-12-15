#include "AudiobookActivity.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <ArduinoJson.h>
#include <FsHelpers.h>
#include <Memory.h>
#include <MetalioAudio.h>
#include <array>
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

namespace bt = freeink::metalio;

class HeadphoneActivity final : public UiListActivity {
 public:
  HeadphoneActivity(GfxRenderer& renderer, MappedInputManager& input)
      : UiListActivity("BluetoothHeadphones",renderer,input) {
    std::snprintf(versionText,sizeof(versionText),"%s",bt::headphoneFirmwareVersion());
  }
  void loop() override {
    bt::pollHeadphones();
    const auto current=output();
    const bool ready=bt::headphoneReady();
    if(current!=route.load()||ready!=modeReady.load()){route=current;modeReady=ready;requestUpdate();}
    UiListActivity::loop();
  }
 private:
  static constexpr int MaxDevices=64; // Match the manufacturer's discovery list.
  enum Row { ModuleStatus, FirmwareVersion, Enable, Scan, RestartAudio, Speaker, FixedRows };
  enum class Status { Ready, Initializing, Restarting, InitFailed, RestartFailed, Scanning, ScanComplete, Connecting, Switching, ScanFailed, ConnectFailed, SpeakerFailed };
  std::atomic<Status> status{Status::Ready};
  std::atomic<unsigned> route{output()};
  std::atomic<bool> modeReady{bt::headphoneReady()};
  char versionText[64]{};
  std::atomic<int> count{0};
  std::array<bt::HeadphoneDevice,MaxDevices> devices{};
  std::array<bt::HeadphoneDevice,MaxDevices> scanResults{};
  char scanStatus[64]{};
  fui::ListItem rows[FixedRows+MaxDevices]{};
  static unsigned output(){return !bt::headphoneSelected()?0:bt::headphoneConnected()?2:1;}
  const char* headerTitle() const override {return "Bluetooth Audio";}
  int listCount() const override {return FixedRows+count.load();}
  void buildScreen(UiScreen& screen) override {
    const auto& metrics=UITheme::getInstance().getMetrics();
    screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding+metrics.headerHeight),0,
                                                 static_cast<int16_t>(metrics.buttonHintsHeight),0});
    screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));
    const auto st=status.load();
    const auto r=route.load();
    const bool ready=modeReady.load();
    const bool busy=st==Status::Scanning||st==Status::Connecting||st==Status::Switching||st==Status::Initializing||st==Status::Restarting;
    const char* message=r==2?"Headphones connected":ready?"Mode 2 ready - scan for headphones":r==1?"Not initialized - enable audio":"Bluetooth audio disabled";
    switch(st){
      case Status::Initializing:message="Initializing Bluetooth audio";break;
      case Status::Restarting:message="Restarting audio module safely";break;
      case Status::InitFailed:message="Initialization failed - retry Enable";break;
      case Status::RestartFailed:message="Restart failed or cooling down (30s)";break;
      case Status::Scanning:message="Scanning (30 second inquiry limit)";break;
      case Status::ScanComplete:
        if(count.load()==0)message="No devices found - try pairing mode";
        else {std::snprintf(scanStatus,sizeof(scanStatus),"Found %d device(s)",count.load());message=scanStatus;}
        break;
      case Status::Connecting:message="Connecting (up to 20 seconds)";break;
      case Status::Switching:message="Restoring speaker mode";break;
      case Status::ScanFailed:message="Scan failed - check serial log";break;
      case Status::ConnectFailed:message="Connection failed - retry scan";break;
      case Status::SpeakerFailed:message="Speaker mode not confirmed";break;
      default:break;
    }
    const int n=count.load();
    for(int i=0;i<FixedRows+n;++i){rows[i]={};rows[i].actionValue=i;rows[i].enabled=!busy;}
    rows[ModuleStatus].label="Module status";rows[ModuleStatus].subtitle=message;rows[ModuleStatus].enabled=false;
    rows[FirmwareVersion].label="Module firmware";rows[FirmwareVersion].value=ready?(versionText[0]?versionText:"Not reported"):"Unknown";rows[FirmwareVersion].enabled=false;
    rows[Enable].label="Enable Bluetooth Audio";rows[Enable].value=ready?"Enabled":r?"Retry":"Off";rows[Enable].enabled=!busy&&!ready;
    rows[Scan].label="Scan for Bluetooth devices";rows[Scan].subtitle=ready?"Put headphones in pairing mode first":"Enable Bluetooth Audio first";
    rows[Scan].enabled=!busy&&ready&&r!=2;
    rows[RestartAudio].label="Restart Bluetooth Audio";rows[RestartAudio].subtitle="Guarded module power recovery";rows[RestartAudio].enabled=!busy&&r!=0;
    rows[Speaker].label="Use built-in speaker";rows[Speaker].value=r==0?"Selected":"";
    for(int i=0;i<n;++i){
      rows[FixedRows+i].label=devices[i].name;
      rows[FixedRows+i].subtitle=devices[i].address;
      rows[FixedRows+i].enabled=!busy&&ready&&r!=2;
    }
    fui::ListProps props;
    props.items=rows;props.count=FixedRows+n;props.action=ACTION_ROW;props.inputMask=fui::InputTouch;
    props.valueInset=8;props.labelText=screen.theme().bodyText;props.labelText.maxLines=2;
    props.subtitleText=screen.theme().smallText;props.subtitleText.maxLines=2;
    syncListViewport(screen,props);screen.list(props);
  }
  void activateIndex(int i) override {
    if(i<=FirmwareVersion||i>=listCount())return;
    const auto st=status.load();
    if(st==Status::Scanning||st==Status::Connecting||st==Status::Switching||st==Status::Initializing||st==Status::Restarting)return;
    app.clearTapFlash();nav.selected=i;
    if(i==Enable||i==RestartAudio){
      const bool restart=i==RestartAudio;
      if((restart&&!bt::headphoneSelected())||(!restart&&bt::headphoneReady()))return;
      status=restart?Status::Restarting:Status::Initializing;
      requestUpdateAndWait();
      const bool ok=bt::prepareHeadphoneMode(restart);
      {
        RenderLock lock(*this);
        route=output();modeReady=bt::headphoneReady();count=0;
        std::snprintf(versionText,sizeof(versionText),"%s",bt::headphoneFirmwareVersion());
        status=ok?Status::Ready:restart?Status::RestartFailed:Status::InitFailed;
        nav.selected=ok?Scan:Enable;
      }
    }else if(i==Speaker){
      status=Status::Switching;requestUpdateAndWait();
      const bool ok=bt::selectLocalSpeaker();
      route=output();modeReady=bt::headphoneReady();
      status=ok?Status::Ready:Status::SpeakerFailed;
      if(ok){finish();return;}
    }else if(i==Scan){
      if(!bt::headphoneReady()||bt::headphoneConnected())return;
      status=Status::Scanning;requestUpdateAndWait();
      const int n=bt::scanHeadphones(scanResults.data(),scanResults.size());
      {
        RenderLock lock(*this);
        devices=scanResults;count=n<0?0:n;nav.selected=Scan;
        route=output();modeReady=bt::headphoneReady();status=n<0?Status::ScanFailed:Status::ScanComplete;
      }
    }else{
      if(!bt::headphoneReady()||bt::headphoneConnected())return;
      status=Status::Connecting;requestUpdateAndWait();
      const bool ok=bt::connectHeadphones(devices[i-FixedRows].address);
      route=output();modeReady=bt::headphoneReady();status=ok?Status::Ready:Status::ConnectFailed;
      if(ok){finish();return;}
    }
    requestUpdate();
  }
};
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
  const char* labels[]={"Browse SD card","Audiobook","Position","Audio output",st==State::Playing?"Pause":"Play / Resume",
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
  const auto out=outputState.load();
  rows[AudioOutput].enabled=st!=State::Loading;
  rows[AudioOutput].value=out==2?"Headphones":out==1?"Not connected":"Speaker";
  if(out==1)rows[PlayPause].enabled=false;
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

void AudiobookActivity::updateAudioOutput() {
  bt::pollHeadphones();
  const unsigned next=!bt::headphoneSelected()?0:bt::headphoneConnected()?2:1;
  if(next!=outputState.load()){
    outputState=next;
    if(next==1&&state==State::Playing)pause();
    requestUpdate();
  }
}

void AudiobookActivity::chooseAudioOutput() {
  pause();
  auto picker=makeUniqueNoThrow<HeadphoneActivity>(renderer,mappedInput);
  if(!picker)return;
  startActivityForResult(std::move(picker),[this](const ActivityResult&){updateAudioOutput();});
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
  updateAudioOutput();
  if(!duration.load()||state==State::Loading||outputState.load()==1)return;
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
  if(i==AudioOutput){chooseAudioOutput();return;}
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
  updateAudioOutput();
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

void AudiobookActivity::prepareForSleep(){pause();audio.stop();bt::selectLocalSpeaker(false);}
void AudiobookActivity::onExit(){pause();audio.stop();bt::selectLocalSpeaker(false);Activity::onExit();}
#endif
