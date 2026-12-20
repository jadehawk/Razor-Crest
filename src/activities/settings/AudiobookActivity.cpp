#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <AudioListing.h>
#endif
#include "RecentBooksStore.h"
#include "CrossPointSettings.h"
#include "AudiobookActivity.h"
#include "audio/ReadAloudService.h"
#include "audio/AudioOwner.h"
#include "AudiobookCoverCache.h"
#include "AudiobookArtwork.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <ArduinoJson.h>
#include <I18n.h>
#include <FreeInkUIIcon.h>
#include <AudiobookMetadata.h>
#include <Bitmap.h>
#include <JpegToBmpConverter.h>
#include <PngToBmpConverter.h>
#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"
#include <FsHelpers.h>
#include <Memory.h>
#include <MetalioAudio.h>
#include <esp_wifi.h>
#include <array>
#include <algorithm>
#include <cstdio>
#include "activities/home/FileBrowserActivity.h"
#include "components/UITheme.h"
#include "components/icons/listIcons.h"
#include "components/icons/AudiobookTransportIcons.h"

namespace fui=freeink::ui;
namespace {
constexpr char PROGRESS_DIR[]="/.crosspoint/audiobooks";
constexpr char AUDIO_PREFS[]="/.crosspoint/audiobooks/audio-settings.json";
constexpr char BT_DEVICES[]="/.crosspoint/audiobooks/bluetooth-devices.json";
constexpr char LAST_BOOK[]="/.crosspoint/audiobooks/last-book.json";



// replaceFile reserves .bak as the last complete generation. The HAL's
// bounded read opens the exact path, so recover that generation if publication
// was interrupted before the new main file appeared.
bool readAudioJson(const std::string& path,std::string& data) {
  if(Storage.exists(path.c_str()))return Storage.readFileToString("AUDIO",path,4096,data);
  const auto backup=path+".bak";
  return Storage.exists(backup.c_str())&&Storage.readFileToString("AUDIO",backup,4096,data);
}

bool writeAudioJson(const char* path, const JsonDocument& doc) {
  if(!Storage.ensureDirectoryExists(PROGRESS_DIR))return false;
  std::string data;
  if(!serializeJson(doc,data)||data.size()>4096)return false;
  const std::string tmp=std::string(path)+".tmp";
  HalFile file;
  if(!Storage.openFileForWrite("AUDIO",tmp,file))return false;
  const bool written=file.write(data.data(),data.size())==data.size();
  file.flush();
  const bool closed=file.close();
  if(!written||!closed||!Storage.replaceFile(tmp.c_str(),path)){
    Storage.remove(tmp.c_str());return false;
  }
  return true;
}
void formatTime(char* out,size_t n,uint32_t ms) {
  unsigned s=ms/1000;
  std::snprintf(out,n,"%u:%02u:%02u",s/3600,(s/60)%60,s%60);
}

namespace bt = freeink::metalio;

enum class StartupOutput : unsigned { Speaker, Reconnect, Ask };
using DisconnectPolicy=AudiobookSession::DisconnectPolicy;
struct AudioPreferences {
  bool enabled=false;
  DisconnectPolicy disconnect=DisconnectPolicy::Pause;
  StartupOutput startup=StartupOutput::Ask;
  bool known=false;
  uint8_t volume=50;
  unsigned speedPercent=100;
  std::string address;
  std::string name;
};
AudioPreferences readAudioPreferences() {
  AudioPreferences prefs;
  std::string data;
  // Existing installations with a saved book/valid audio settings stay on.
  if(!readAudioJson(AUDIO_PREFS,data)){
    prefs.enabled=readAudioJson(LAST_BOOK,data);return prefs;
  }
  JsonDocument doc;
  if(deserializeJson(doc,data))return prefs;
  prefs.enabled=doc["enabled"]|true;
  const auto mode=doc["startupOutput"]|2u;
  if(mode<=2)prefs.startup=static_cast<StartupOutput>(mode);
  const auto disconnect=doc["disconnectPolicy"]|0u;
  if(disconnect<=3)prefs.disconnect=static_cast<DisconnectPolicy>(disconnect);
  prefs.volume=static_cast<uint8_t>(std::min(100u,doc["volume"]|50u));
  const auto speed=doc["speedPercent"]|100u;
  if(AudiobookTimeStretch::validSpeed(speed))prefs.speedPercent=speed;
  prefs.known=doc["lastOutput"].is<const char*>();
  if(!strcmp(doc["lastOutput"]|"","bluetooth")){
    const char* address=doc["lastAddress"]|"";
    if(bt::validHeadphoneAddress(address)){
      prefs.address=address;
      const char* name=doc["lastName"]|"";
      prefs.name=std::string(name).substr(0,63);
    }
  }
  return prefs;
}
bool writeAudioPreferences(const AudioPreferences& prefs) {
  JsonDocument doc;
  doc["enabled"]=prefs.enabled;
  doc["startupOutput"]=static_cast<unsigned>(prefs.startup);
  doc["disconnectPolicy"]=static_cast<unsigned>(prefs.disconnect);
  doc["volume"]=prefs.volume;
  doc["speedPercent"]=prefs.speedPercent;
  if(prefs.known){
    doc["lastOutput"]=prefs.address.empty()?"speaker":"bluetooth";
    if(!prefs.address.empty()){doc["lastAddress"]=prefs.address;doc["lastName"]=prefs.name;}
  }
  const bool ok=writeAudioJson(AUDIO_PREFS,doc);
  if(!ok)LOG_ERR("AUDIO","Audio preferences save failed");
  return ok;
}
void rememberAudioOutput(const char* address=nullptr,const char* name=nullptr) {
  auto prefs=readAudioPreferences();
  const std::string next=address&&bt::validHeadphoneAddress(address)?address:"";
  const std::string label=next.empty()?"":name&&*name?name:next.c_str();
  if(prefs.known&&prefs.address==next&&prefs.name==label)return;
  prefs.known=true;prefs.address=next;prefs.name=label;
  writeAudioPreferences(prefs);
}
bool findSavedHeadphone(AudioPreferences& prefs) {
  std::string data;
  if(!readAudioJson(BT_DEVICES,data))return false;
  JsonDocument doc;
  if(deserializeJson(doc,data))return false;
  for(JsonObjectConst entry:doc["devices"].as<JsonArrayConst>()){
    const char* address=entry["address"]|"";
    if(!bt::validHeadphoneAddress(address))continue;
    if(prefs.address!=address)continue;
    prefs.address=address;
    const char* name=entry["name"]|"";
    prefs.name=std::string(*name?name:address).substr(0,63);
    return true;
  }
  return false;
}
// Radio markers are independent of the list's navigation highlight.
constexpr uint8_t RADIO_OFF[] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x00, 0x03, 0xff, 0xc0,
    0x07, 0x81, 0xe0, 0x0e, 0x00, 0x70, 0x1c, 0x00, 0x38, 0x18, 0x00, 0x18,
    0x38, 0x00, 0x1c, 0x30, 0x00, 0x0c, 0x30, 0x00, 0x0c, 0x30, 0x00, 0x0c,
    0x30, 0x00, 0x0c, 0x30, 0x00, 0x0c, 0x30, 0x00, 0x0c, 0x38, 0x00, 0x1c,
    0x18, 0x00, 0x18, 0x1c, 0x00, 0x38, 0x0e, 0x00, 0x70, 0x07, 0x81, 0xe0,
    0x03, 0xff, 0xc0, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};
constexpr uint8_t RADIO_ON[] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x00, 0x03, 0xff, 0xc0,
    0x07, 0x81, 0xe0, 0x0e, 0x00, 0x70, 0x1c, 0x00, 0x38, 0x18, 0x3c, 0x18,
    0x38, 0xff, 0x1c, 0x30, 0xff, 0x0c, 0x31, 0xff, 0x8c, 0x31, 0xff, 0x8c,
    0x31, 0xff, 0x8c, 0x31, 0xff, 0x8c, 0x30, 0xff, 0x0c, 0x38, 0xff, 0x1c,
    0x18, 0x3c, 0x18, 0x1c, 0x00, 0x38, 0x0e, 0x00, 0x70, 0x07, 0x81, 0xe0,
    0x03, 0xff, 0xc0, 0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};
fui::BitmapRef preferenceRadio(bool selected) {
  return {selected?RADIO_ON:RADIO_OFF,24,24,fui::BitmapFormat::BW1,true};
}
// Both startup dialogs use the shared popup, but only a new explicit choice
// can authorize starting the transmitter.
class StartupAudioDialog final : public Activity {
 public:
  StartupAudioDialog(GfxRenderer& renderer, MappedInputManager& input,
                     const char* heading, std::string message, bool ask)
      : Activity("AudiobookStartup",renderer,input), heading(heading),
        message(std::move(message)), ask(ask) {}
  void onEnter() override {
    Activity::onEnter();
    ActivityResult cancelled;
    cancelled.isCancelled=true;
    setResult(std::move(cancelled));
    const char* choices[]={"Use built-in speaker","Connect headphones"};
    const char* notice[]={"OK"};
    popup.showMessage(heading,message.c_str(),ask?choices:notice,ask?2:1,0,[this](int index){
      setResult(ActivityResult(MenuResult{index}));
      finish();
    });
    requestUpdateAndWait();
    mappedInput.discardBufferedTouch();
  }
  void loop() override {
    using Button=MappedInputManager::Button;
    if(mappedInput.wasPressed(Button::Confirm))confirmPressed=true;
    const bool blockConfirm=!confirmPressed;
    if(mappedInput.wasReleased(Button::Confirm))confirmPressed=false;
    if(popup.handleInput(mappedInput,[this]{if(popup.isActive())requestUpdate();},blockConfirm))return;
    finish();
  }
  void render(RenderLock&&) override {
    renderer.clearScreen();
    if(!popup.processRender(renderer,mappedInput))renderer.displayBuffer(HalDisplay::RefreshMode::FAST_REFRESH);
  }
 private:
  const char* heading;
  std::string message;
  bool ask,confirmPressed=false;
  OptionPopup popup;
};
class HeadphoneActivity final : public UiListActivity {
 public:
  HeadphoneActivity(GfxRenderer& renderer, MappedInputManager& input)
      : UiListActivity("BluetoothHeadphones",renderer,input) {
    loadRecent();
    const auto prefs=readAudioPreferences();startupMode=prefs.startup;disconnectMode=prefs.disconnect;
    cooldown=bt::audioRecoveryCooldownSeconds();
    if(bt::headphoneConnected()){
      std::snprintf(connectedAddress,sizeof(connectedAddress),"%s",bt::audioBus().headphonePeerAddress);
    }
    std::snprintf(versionText,sizeof(versionText),"%s",bt::headphoneFirmwareVersion());
  }
  void loop() override {
    const auto current=output();
    const bool ready=bt::headphoneReady();
    const unsigned remaining=bt::audioRecoveryCooldownSeconds();
    if(current!=route.load()||ready!=modeReady.load()||bt::headphoneLinkReported()!=linkReported.load()||bt::headphoneUnresponsive()!=moduleUnresponsive.load()){
      refreshState();requestUpdate();
    }
    if(remaining!=cooldown.exchange(remaining)&&(page==Advanced||status==Status::InitFailed||status==Status::RestartFailed||status==Status::SpeakerFailed))requestUpdate();
    UiListActivity::loop();
  }
  void onExit() override { AudiobookSession::instance().setManualPairing(false);Activity::onExit(); }
  bool preventAutoSleep() override { return (player.isPlaying() || player.isRecovering()); }
  int controlCenterVolume() const override { return player.currentVolume(); }
  void setControlCenterVolume(uint8_t value) override { player.setVolume(value); }
  void controlCenterClosed() override { player.checkpoint(); }
 private:
  AudiobookSession& player = AudiobookSession::instance();
  static constexpr int MaxDevices=64,MaxRecent=5;
  enum Page { Main, Device, PairGuide, ScanGuide, ForgetConfirm, Preferences, Advanced };
  enum MainRow { Speaker, Enable, FixedRows };
  static constexpr int FooterRows=3; // Pair action, preferences, advanced
  enum class Status { Ready, Initializing, Restarting, Scanning, Connecting, Switching, ScanComplete,
                      InitFailed, RestartFailed, ScanFailed, ConnectFailed, SpeakerFailed, Forgotten, SaveFailed, PairNotFound, PairLinkBusy };
  std::atomic<Page> page{Main};
  std::atomic<Status> status{Status::Ready};
  std::atomic<unsigned> route{output()};
  std::atomic<bool> modeReady{bt::headphoneReady()};
  std::atomic<bool> linkReported{bt::headphoneLinkReported()};
  std::atomic<bool> moduleUnresponsive{bt::headphoneUnresponsive()};
  std::atomic<StartupOutput> startupMode{StartupOutput::Ask};
  std::atomic<DisconnectPolicy> disconnectMode{DisconnectPolicy::Pause};
  std::atomic<unsigned> cooldown{0};
  std::array<bt::HeadphoneDevice,MaxRecent> recent{};
  int recentCount=0;
  std::array<bt::HeadphoneDevice,MaxDevices> devices{};
  int count=0;
  bt::HeadphoneDevice selected{};
  bool selectedSaved=false;
  char connectedAddress[13]{},versionText[64]{},scanStatus[64]{};
  fui::ListItem rows[FixedRows+MaxRecent+MaxDevices+FooterRows]{};
  static unsigned output(){return !bt::headphoneSelected()?0:bt::headphoneConnected()?2:1;}
  bool busy() const {
    const auto s=status.load();
    return s==Status::Initializing||s==Status::Restarting||s==Status::Scanning||
           s==Status::Connecting||s==Status::Switching;
  }
  const char* headerTitle() const override {
    switch(page.load()){
      case Device:return "Bluetooth device";
      case PairGuide:return "Re-pair device";
      case ScanGuide:return "Pair new device";
      case ForgetConfirm:return "Forget device";
      case Preferences:return "Playback preferences";
      case Advanced:return "Advanced settings";
      default:return "Audio Output";
    }
  }
  int listCount() const override {
    switch(page.load()){
      case Device:return selectedSaved?4:2;
      case PairGuide:case ScanGuide:case ForgetConfirm:return 2;
      case Preferences:return 7;
      case Advanced:return 4;
      default:return FixedRows+recentCount+count+FooterRows;
    }
  }
  bool isRecent(const char* address) const {
    for(int i=0;i<recentCount;++i)if(!strcmp(recent[i].address,address))return true;
    return false;
  }
  void loadRecent() {
    std::string data;
    if(!readAudioJson(BT_DEVICES,data))return;
    JsonDocument doc;
    if(deserializeJson(doc,data))return;
    for(JsonObjectConst entry:doc["devices"].as<JsonArrayConst>()){
      const char* address=entry["address"]|"";
      if(!bt::validHeadphoneAddress(address))continue;
      bt::HeadphoneDevice device{};
      std::snprintf(device.address,sizeof(device.address),"%s",address);
      for(char& c:device.address)if(c>='a'&&c<='f')c-='a'-'A';
      if(isRecent(device.address))continue;
      const char* name=entry["name"]|"";
      std::snprintf(device.name,sizeof(device.name),"%s",*name?name:device.address);
      for(char& c:device.name)if(c&&static_cast<unsigned char>(c)<32)c=' ';
      recent[recentCount++]=device;
      if(recentCount>=MaxRecent)break;
    }
  }
  bool saveRecent(const bt::HeadphoneDevice* first,const char* omit) const {
    JsonDocument doc;
    JsonArray list=doc["devices"].to<JsonArray>();
    auto append=[&](const bt::HeadphoneDevice& device){
      JsonObject entry=list.add<JsonObject>();
      entry["address"]=device.address;entry["name"]=device.name;
    };
    if(first)append(*first);
    for(int i=0;i<recentCount&&list.size()<static_cast<size_t>(MaxRecent);++i)
      if((!omit||strcmp(recent[i].address,omit))&&(!first||strcmp(recent[i].address,first->address)))append(recent[i]);
    return writeAudioJson(BT_DEVICES,doc);
  }
  void refreshState() {
    RenderLock lock(*this);
    route=output();modeReady=bt::headphoneReady();moduleUnresponsive=bt::headphoneUnresponsive();
    linkReported=bt::headphoneLinkReported();
    cooldown=bt::audioRecoveryCooldownSeconds();
    std::snprintf(versionText,sizeof(versionText),"%s",bt::headphoneFirmwareVersion());
    if(route==2){
      const auto& bus=bt::audioBus();
      std::snprintf(connectedAddress,sizeof(connectedAddress),"%s",bus.headphonePeerAddress);
    }else connectedAddress[0]=0;
  }
  void changePage(Page next) {
    AudiobookSession::instance().setManualPairing(next==PairGuide);
    {RenderLock lock(*this);closeRouting();page=next;nav.reset();}
    app.clearTapFlash();requestUpdate();
  }
  void onBackButton() override {
    if(busy())return;
    if(page==Main)finish();
    else if(page==PairGuide||page==ForgetConfirm)changePage(Device);
    else changePage(Main);
  }
  bool initialize(bool restart=false) {
    player.cancelAudioRouteChange();
    if(!restart&&bt::headphoneReady())return true;
    status=restart?Status::Restarting:Status::Initializing;requestUpdateAndWait();
    const bool ok=bt::prepareHeadphoneMode(restart);
    refreshState();status=ok?Status::Ready:restart?Status::RestartFailed:Status::InitFailed;
    return ok;
  }
  bool speaker() {
    player.cancelAudioRouteChange();
    status=Status::Switching;requestUpdateAndWait();
    const bool ok=bt::selectLocalSpeaker();
    refreshState();status=ok?Status::Ready:Status::SpeakerFailed;
    if(ok)rememberAudioOutput();
    return ok;
  }
  bool connectSelected(bool fresh) {
    player.cancelAudioRouteChange();
    status=Status::Connecting;requestUpdateAndWait();
    const bool ok=bt::connectHeadphones(selected.address,selected.name,fresh);
    refreshState();
    if(!ok){status=fresh&&bt::audioBus().headphoneLinkUp?Status::PairLinkBusy:Status::ConnectFailed;requestUpdate();return false;}
    if(!saveRecent(&selected,nullptr))LOG_ERR("AUDIO","Bluetooth recent devices save failed");
    else LOG_INF("AUDIO","Saved Bluetooth device");
    rememberAudioOutput(selected.address,selected.name);
    setResult(ActivityResult(KeyboardResult{selected.name}));finish();return true;
  }
  void recoverConnection() {
    // Reinitialize Mode 2 directly. Do not select the speaker or erase
    // saved devices. The SDK permits a rail reset only on a silent UART.
    bt::HeadphoneDevice target{};
    {
      const auto prefs=readAudioPreferences();
      if(!prefs.address.empty()){
        for(int i=0;i<recentCount;++i)
          if(!strcmp(recent[i].address,prefs.address.c_str())){target=recent[i];break;}
      }
    }
    if(!initialize(true)){requestUpdate();return;}
    if(!bt::validHeadphoneAddress(target.address)){requestUpdate();return;}
    {RenderLock lock(*this);selected=target;selectedSaved=isRecent(target.address);}
    connectSelected(false);
  }
  void scan(bool pairSelected) {
    player.cancelAudioRouteChange();
    if(!initialize()){requestUpdate();return;}
    status=Status::Scanning;requestUpdateAndWait();
    // The scan writes into the device array only while the render task is
    // displaying its busy screen (which never reads device rows).
    const int n=bt::scanHeadphones(devices.data(),devices.size(),pairSelected);
    if(pairSelected){
      int match=-1;
      for(int i=0;i<n;++i)if(!strcmp(devices[i].address,selected.address)){match=i;break;}
      if(match>=0){
        {RenderLock lock(*this);selected=devices[match];count=0;}
        connectSelected(true);return;
      }
      {RenderLock lock(*this);count=0;}
      refreshState();status=n<0?Status::ScanFailed:Status::PairNotFound;requestUpdate();return;
    }
    {
      RenderLock lock(*this);
      int shown=0;
      for(int i=0;i<n;++i)if(!isRecent(devices[i].address))devices[shown++]=devices[i];
      closeRouting();count=shown;
      if(n==0)std::snprintf(scanStatus,sizeof(scanStatus),"No devices found");
      else std::snprintf(scanStatus,sizeof(scanStatus),"Found %d device(s)",n);
      nav.reset();
    }
    refreshState();status=n<0?Status::ScanFailed:Status::ScanComplete;requestUpdate();
  }
  void forgetSelected() {
    // Remove only the selected SD record. The module's bond store is not
    // exposed by the published vendor commands.
    if(route==2&&!strcmp(selected.address,connectedAddress)){
      if(!speaker()){requestUpdate();return;}
    }
    if(!saveRecent(nullptr,selected.address)){status=Status::SaveFailed;requestUpdate();return;}
    if(readAudioPreferences().address==selected.address)rememberAudioOutput();
    {
      RenderLock lock(*this);
      closeRouting();
      int n=0;for(int i=0;i<recentCount;++i)if(strcmp(recent[i].address,selected.address))recent[n++]=recent[i];
      recentCount=n;selectedSaved=false;count=0;page=Main;nav.reset();
    }
    status=Status::Forgotten;requestUpdate();
  }
  void buildScreen(UiScreen& screen) override {
    const auto& m=UITheme::getInstance().getMetrics();
    const auto& theme=screen.theme();
    screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(m.topPadding+m.headerHeight),0,
                                                 static_cast<int16_t>(m.buttonHintsHeight),0});
    screen.insetContent(fui::Insets{4,12,4,12});
    const auto st=status.load();const auto pg=page.load();const auto r=route.load();
    const int16_t lh=screen.target().lineHeight(theme.bodyText.font);
    const int16_t sh=screen.target().lineHeight(theme.smallText.font);
    const int16_t gap=std::max<int16_t>(4,theme.spaceSm);
    const char* message=nullptr;
    char recoveryMessage[80]{};
    const unsigned remaining=cooldown.load();
    switch(st){
      case Status::Initializing:message="Enabling Bluetooth...";break;
      case Status::Restarting:message="Restarting Bluetooth...";break;
      case Status::Scanning:message="Looking for nearby devices...";break;
      case Status::Connecting:message="Connecting...";break;
      case Status::Switching:message="Switching to speaker...";break;
      case Status::InitFailed:message="Bluetooth could not start. Retry.";break;
      case Status::RestartFailed:message="Restart unavailable. Try again shortly.";break;
      case Status::ScanFailed:message="Scan failed. Try again.";break;
      case Status::ConnectFailed:message=pg==PairGuide?"Connection failed. Check pairing mode and retry.":"Connection failed. Try Re-pair.";break;
      case Status::SpeakerFailed:message="Speaker mode not confirmed.";break;
      case Status::ScanComplete:message=scanStatus;break;
      case Status::Forgotten:message="Removed from saved devices.";break;
      case Status::SaveFailed:message="Could not save changes to SD card.";break;
      case Status::PairNotFound:message="Device not found. Enter pairing mode and retry.";break;
      case Status::PairLinkBusy:message="Old link still reported. Disconnect on headset or restart Bluetooth, then retry.";break;
      default:break;
    }
    if(remaining&&(st==Status::InitFailed||st==Status::RestartFailed||st==Status::SpeakerFailed)){
      std::snprintf(recoveryMessage,sizeof(recoveryMessage),"Power recovery available in %u s. Software retry allowed.",remaining);
      message=recoveryMessage;
    }
    auto center=[&](const char* label,int16_t height,fui::TextStyle style){
      auto band=screen.takeTop(height,gap);style.align=fui::TextAlign::Center;
      if(!band.empty())screen.target().text(band,label,style);
    };
    if(pg==Device||pg==PairGuide||pg==ForgetConfirm){
      auto title=theme.titleText;title.maxLines=2;title.bold=true;
      center(selected.name,lh*2,title);
    }
    if(message){auto text=theme.smallText;text.maxLines=2;center(message,sh*2,text);}
    if(busy())return;
    const int n=listCount();
    for(int i=0;i<n;++i){rows[i]={};rows[i].actionValue=i;}
    auto row=[&](int i,const char* name,const char* sub=nullptr){
      rows[i].label=name;rows[i].subtitle=sub;
    };
    if(pg==Main){
      row(Speaker,"Built-in speaker");
      rows[Speaker].sectionHeading="OUTPUT";
      rows[Speaker].value=r==0?"Selected":nullptr;
      row(Enable,"Bluetooth Audio",AudiobookSession::instance().isRecovering()?"Recovering...":r==1?(moduleUnresponsive.load()?"Not responding":modeReady.load()?"Not connected":"Not ready"):nullptr);
      rows[Enable].toggle=true;rows[Enable].toggleChecked=r!=0;
      rows[Enable].icon=fui::bitmapFromIcon(icon_bluetooth_24);
      for(int i=0;i<recentCount;++i){
        const int j=FixedRows+i;row(j,recent[i].name);
        rows[j].icon=fui::bitmapFromIcon(icon_bluetooth_24);
        rows[j].value=r==2&&!strcmp(connectedAddress,recent[i].address)?"Connected":">";
        if(!i)rows[j].sectionHeading="SAVED DEVICES";
      }
      const int pair=FixedRows+recentCount;
      row(pair,"Pair new device");rows[pair].enabled=r!=2;
      if(!recentCount)rows[pair].sectionHeading="SAVED DEVICES";
      for(int i=0;i<count;++i){
        const int j=pair+1+i;row(j,devices[i].name);
        rows[j].icon=fui::bitmapFromIcon(icon_bluetooth_24);rows[j].value="Pair";
        rows[j].enabled=r!=2;
        if(!i)rows[j].sectionHeading="NEARBY DEVICES";
      }
      const int footer=pair+1+count;
      row(footer,"Playback preferences");rows[footer].sectionHeading="SETTINGS";
      rows[footer].icon=fui::bitmapFromIcon(icon_settings_24);rows[footer].value=">";
      row(footer+1,"Advanced settings");rows[footer+1].value=">";
    }else if(pg==Device){
      const bool connected=r==2&&!strcmp(connectedAddress,selected.address);
      row(0,connected?"Disconnect headset":selectedSaved?"Connect":"Pair",connected?"Switch to built-in speaker":nullptr);
      rows[0].enabled=r!=2||connected;
      if(selectedSaved){
        row(1,"Re-pair","Start a fresh discovery");
        row(2,"Forget","Remove from saved devices");
        row(3,"Back");
      }else row(1,"Back");
    }else if(pg==ScanGuide){
      auto text=theme.bodyText;text.maxLines=4;
      center("Put your headphones into pairing mode, then search for nearby devices.",lh*4,text);
      row(0,"Search for devices");
      row(1,"Cancel");
    }else if(pg==PairGuide){
      auto text=theme.bodyText;text.maxLines=4;
      center("Disconnect on the headphones and enter pairing mode. Bluetooth stays on. Then search again.",lh*4,text);
      row(0,"Search and pair");
      row(1,"Cancel");
    }else if(pg==ForgetConfirm){
      auto text=theme.bodyText;text.maxLines=4;
      center("Remove this saved device from the SD card? The headphone's Bluetooth bond is not erased.",lh*4,text);
      row(0,"Forget device");
      row(1,"Cancel");
    }else if(pg==Preferences){
      const auto startup=startupMode.load();
      row(0,tr(STR_METALIO_PLUS_AUDIO_ASK),tr(STR_METALIO_PLUS_AUDIO_ASK_DESC));rows[0].sectionHeading="STARTUP AUDIO OUTPUT";
      row(1,tr(STR_METALIO_PLUS_AUDIO_SPEAKER),tr(STR_METALIO_PLUS_AUDIO_SPEAKER_DESC));
      row(2,tr(STR_METALIO_PLUS_AUDIO_RECONNECT),tr(STR_METALIO_PLUS_AUDIO_RECONNECT_DESC));
      rows[0].icon=preferenceRadio(startup==StartupOutput::Ask);
      rows[1].icon=preferenceRadio(startup==StartupOutput::Speaker);
      rows[2].icon=preferenceRadio(startup==StartupOutput::Reconnect);
      row(3,"Switch to speaker and pause");rows[3].sectionHeading="WHEN HEADPHONES DISCONNECT";
      row(4,"Switch to speaker and continue");
      row(5,"Reconnect once, then pause");
      row(6,"Reconnect once, then continue");
      rows[5].subtitle=rows[6].subtitle="Use speaker if reconnect fails";
      const auto disconnect=static_cast<unsigned>(disconnectMode.load());
      for(unsigned i=0;i<4;++i)rows[3+i].icon=preferenceRadio(i==disconnect);
    }else{
      row(0,"Module firmware",versionText[0]?versionText:"Not reported");rows[0].enabled=false;
      row(1,"Transmitter status",moduleUnresponsive.load()?"Not responding":modeReady.load()?"Ready":"Inactive");rows[1].enabled=false;
      if(remaining)std::snprintf(recoveryMessage,sizeof(recoveryMessage),"Power recovery in %u s; software first",remaining);
      row(2,"Restart Bluetooth Audio",remaining?recoveryMessage:nullptr);
      rows[2].enabled=r!=0;
      const bool probes=player.playbackHealthProbesEnabled();
      row(3,"Playback health probes",probes?nullptr:"Diagnostic mode");
      rows[3].toggle=true;rows[3].toggleChecked=probes;
    }
    fui::ListProps props;
    props.items=rows;props.count=n;props.action=ACTION_ROW;props.inputMask=fui::InputTouch;
    props.valueInset=8;props.labelText=theme.bodyText;props.labelText.maxLines=2;
    props.subtitleText=theme.smallText;props.subtitleText.maxLines=2;
    syncListViewport(screen,props);screen.list(props);
  }
  void activateIndex(int i) override {
    if(busy()||i<0||i>=listCount())return;
    app.clearTapFlash();
    const auto pg=page.load();
    if(pg==Main){
      const int pair=FixedRows+recentCount;
      const int footer=pair+1+count;
      if(i==Enable){if(route!=0)speaker();else initialize();requestUpdate();}
      else if(i==Speaker){speaker();requestUpdate();}
      else if(i==pair){if(route!=2){status=Status::Ready;changePage(ScanGuide);}}
      else if(i==footer){status=Status::Ready;changePage(Preferences);}
      else if(i==footer+1){refreshState();status=Status::Ready;changePage(Advanced);}
      else{
        const int index=i-FixedRows;
        {RenderLock lock(*this);selectedSaved=i<pair;
          selected=selectedSaved?recent[index]:devices[i-pair-1];status=Status::Ready;}
        changePage(Device);
      }
    }else if(pg==Device){
      if(i==0){
        if(route==2&&!strcmp(connectedAddress,selected.address)){if(speaker())changePage(Main);else requestUpdate();}
        else if(route!=2&&initialize())connectSelected(!selectedSaved);
        else requestUpdate();
      }
      else if(selectedSaved&&i==1){
        // Keep Mode 2. The headset controls entry into pairing mode;
        // never switch to speaker just to rediscover it.
        player.cancelAudioRouteChange();status=Status::Ready;changePage(PairGuide);
      }else if(selectedSaved&&i==2)changePage(ForgetConfirm);
      else changePage(Main);
    }else if(pg==ScanGuide){
      changePage(Main);if(i==0)scan(false);
    }else if(pg==PairGuide){
      if(i==0)scan(true);else changePage(Device);
    }else if(pg==ForgetConfirm){
      if(i==0)forgetSelected();else changePage(Device);
    }else if(pg==Preferences){
      auto prefs=readAudioPreferences();
      if(i<3)prefs.startup=i==0?StartupOutput::Ask:i==1?StartupOutput::Speaker:StartupOutput::Reconnect;
      else prefs.disconnect=static_cast<DisconnectPolicy>(i-3);
      if(writeAudioPreferences(prefs)){
        LOG_INF("AUDIO","Saved startup output preference=%u, disconnect policy=%u",
                static_cast<unsigned>(prefs.startup),static_cast<unsigned>(prefs.disconnect));
        startupMode=prefs.startup;disconnectMode=prefs.disconnect;
        AudiobookSession::instance().setDisconnectPolicy(prefs.disconnect);status=Status::Ready;
      }else status=Status::SaveFailed;
      requestUpdate();
    }else if(pg==Advanced){
      if(i==2&&route!=0)recoverConnection();
      else if(i==3){
        player.setPlaybackHealthProbes(!player.playbackHealthProbesEnabled());
        requestUpdate();
      }

    }
  }
};

}

std::unique_ptr<Activity> makeHeadphonePicker(GfxRenderer& renderer, MappedInputManager& input) {
  READ_ALOUD.stop();
  if (READ_ALOUD.tasksStuck()) return nullptr;
  auto& session = AudiobookSession::instance();
  session.begin();
  auto picker = makeUniqueNoThrow<HeadphoneActivity>(renderer, input);
  if (picker) session.setManualPairing(true);
  return picker;
}

void AudiobookActivity::onEnter() {
  Activity::onEnter();
  READ_ALOUD.stop();
  if (READ_ALOUD.tasksStuck()) { finish(); return; }
  session.begin();
  resetUi();
  app.setScreen(&AudiobookActivity::screenFn,this);
  if (!session.restorePending && requestedBook.empty()) {
    if (session.hasBook()) session.addToRecents();
    requestUpdate();
  }
}

void AudiobookActivity::restoreLastBook() {
  std::string data;
  if(!readAudioJson(LAST_BOOK,data))return;
  JsonDocument doc;
  if(deserializeJson(doc,data))return;
  std::string selected=doc["path"]|"";
  if(selected.empty()||selected.front()!='/'||selected.size()>2048)return;
  const std::string_view ext(selected);
  if(!FsHelpers::checkFileExtension(ext,".mp3")&&!FsHelpers::checkFileExtension(ext,".m4a")&&
     !FsHelpers::checkFileExtension(ext,".m4b")&&!FsHelpers::checkFileExtension(ext,".mp4"))return;
  if(!Storage.exists(selected.c_str())){
    LOG_INF("AUDIO","Last audiobook unavailable");
    browse();return;
  }
  openBook(selected);
  if (duration.load() && !resumePlayback) session.addToRecents();
}
void AudiobookActivity::restoreAudioOutput() {
  auto prefs=readAudioPreferences();
  LOG_INF("AUDIO","Startup output preference=%u, last headset=%s",
          static_cast<unsigned>(prefs.startup),prefs.address.empty()?"no":"yes");
  if(prefs.startup==StartupOutput::Speaker)return;
  if(!prefs.known||prefs.address.empty())return;
  if(!findSavedHeadphone(prefs)){
    LOG_INF("AUDIO","Startup headset no longer saved; using speaker");
    return;
  }
  switch(prefs.startup){
    case StartupOutput::Speaker:return;
    case StartupOutput::Reconnect:
      LOG_INF("AUDIO","Startup automatic reconnect selected");
      connectStartupHeadphones(prefs.address,prefs.name);return;
    case StartupOutput::Ask:break;
  }
  auto prompt=makeUniqueNoThrow<StartupAudioDialog>(renderer,mappedInput,"Reconnect headphones?",
      std::string("Last saved headset: ")+prefs.name,true);
  if(!prompt){LOG_ERR("AUDIO","Startup prompt allocation failed; staying on speaker");return;}
  LOG_INF("AUDIO","Startup waiting for explicit headset choice");
  startActivityForResult(std::move(prompt),[this,prefs](const ActivityResult& result){
    const auto* choice=std::get_if<MenuResult>(&result.data);
    if(!result.isCancelled&&choice&&choice->action==1){
      LOG_INF("AUDIO","Startup headset connection confirmed by user");
      connectStartupHeadphones(prefs.address,prefs.name);return;
    }
    LOG_INF("AUDIO","Startup headset connection declined or dismissed");
    if(bt::selectLocalSpeaker(false)){
      if(!result.isCancelled&&choice&&choice->action==0){
        session.automaticSpeaker=false;rememberAudioOutput();
      }else session.automaticSpeaker=true;
    }
    updateAudioOutput();
  });
}
void AudiobookActivity::resumeAfterWifiRestart() {
  if (!session.canPlay()) return;
  const auto prefs = readAudioPreferences();
  if (resumeBluetooth) {
    auto target = prefs;
    // This is an already requested playback, not a new startup preference.
    // Do not silently play on the speaker if the selected headset is missing.
    if (!findSavedHeadphone(target)) return;
    connectStartupHeadphones(target.address, target.name);
    if (session.isRecovering()) {
      session.resumeAfterRecovery=true;
      return;
    }
    if (!bt::headphoneConnected()) return;
  } else {
    // An earlier automatic speaker fallback must not overwrite the preferred headset.
    session.automaticSpeaker = !prefs.address.empty();
  }
  LOG_INF("AUDIO", "Resuming playback after clean Wi-Fi heap recovery");
  session.play([this](bool wait){if(wait)requestUpdateAndWait();else requestUpdate(true);}, false);
}

void AudiobookActivity::connectStartupHeadphones(const std::string& address,const std::string& name) {
  if (bt::headphoneConnected() && address == bt::audioBus().headphonePeerAddress) {
    updateAudioOutput();
    return;
  }
  session.cancelAudioRouteChange();
  if (bt::prepareHeadphoneMode() &&
      bt::beginRouteRecovery(address.c_str(), name.c_str(), true) == bt::RouteRecoveryResult::Pending) {
    { RenderLock lock(*this); outputName=name; }
    session.startupRecovery=true;
    session.recoveryStarted=millis();
    session.recovering=true;
  } else {
    session.deferSpeakerRecovery();
  }
  startupFallbackNotice=true;
  updateAudioOutput();
  requestUpdate();
}

void AudiobookSession::rememberLastBook() {
  JsonDocument doc;doc["path"]=path;
  if(!writeAudioJson(LAST_BOOK,doc))LOG_ERR("AUDIO","Last audiobook save failed");
}

static std::string mediaDirectory(const std::string& path) {
  uint64_t hash=14695981039346656037ULL;
  for(unsigned char c:path){hash^=c;hash*=1099511628211ULL;}
  char key[32];std::snprintf(key,sizeof(key),"/books/%016llx",static_cast<unsigned long long>(hash));
  return std::string(PROGRESS_DIR)+key;
}

static uint64_t artworkStamp(const std::string& path) {
  uint64_t stamp = 0;
  audiobookcache::externalCovers(path, [&](const std::string& candidate) {
    HalFile image;
    if (Storage.exists(candidate.c_str()) && Storage.openFileForRead("AUDIO",candidate,image))
      stamp = stamp * 1099511628211ULL + audiobookcache::fingerprint(candidate,image.fileSize64(),image.modificationTime());
    return false;
  });
  return stamp;
}

void AudiobookSession::addToRecents() {
  if (path.empty() || !hasBook()) return;
  const auto& recent = RECENT_BOOKS.getBooks();
  if (!recent.empty() && recent.front().path == path && recent.front().coverBmpPath == coverBitmap &&
      recent.front().title == title && recent.front().author == author) return;
  RECENT_BOOKS.addBook(path,title,author,coverBitmap);
}

static bool readCoverPixels(const std::string& cache, unsigned w, unsigned h, uint32_t checksum,
                            HalMemory::PsramBuffer& mono, HalMemory::PsramBuffer& gray) {
  if (!audiobookcache::validDimensions(w,h)) return false;
  const size_t bytes = audiobookcache::grayStride(w)*h;
  HalFile file;
  const auto source = Storage.exists(cache.c_str()) ? cache : cache+".bak";
  if (!Storage.openFileForRead("AUDIO",source,file) || file.fileSize64()!=bytes) return false;
  gray = HalMemory::allocatePsram(bytes);
  if (!gray || file.read(gray.get(),bytes)!=static_cast<int>(bytes) ||
      audiobookcache::checksum(gray.get(),bytes)!=checksum) return false;
  mono = HalMemory::allocatePsram(audiobookcache::monoStride(w)*h);
  if (!mono) return false;
  audiobookcache::toMono(gray.get(),mono.get(),w,h);
  return true;
}

bool AudiobookSession::readHomeCover(const RecentBook& card, HalMemory::PsramBuffer& mono,
                                     HalMemory::PsramBuffer& gray) {
  return !card.coverBmpPath.empty() && readCoverPixels(mediaDirectory(card.path)+"/cover.gray4",
      card.audioWidth,card.audioHeight,card.audioChecksum,mono,gray);
}

int AudiobookSession::homeProgress(const std::string& file, RecentBook* card) const {
  const auto dir = mediaDirectory(file);
  uint32_t total=0, pos=0;
  unsigned number=0, count=0;
  if (file == path && hasBook()) {
    total=duration.load(); pos=position.load(); number=chapter.load(); count=chapters.load();
  } else {
    std::string json;
    JsonDocument doc;
    if (readAudioJson(dir+"/progress.json",json) && !deserializeJson(doc,json) && file==(doc["path"]|"")) {
      total=doc["durationMs"]|0u; pos=doc["positionMs"]|0u;
      number=doc["chapter"]|0u; count=doc["chapters"]|0u;
    }
  }
  if (card) {
    card->audioChapter=number;
    card->audioChapters=count;
    std::string json;
    JsonDocument doc;
    if (readAudioJson(dir+"/metadata.json",json) && !deserializeJson(doc,json) && file==(doc["path"]|"")) {
      card->coverBmpPath=doc["bitmap"]|"";
      if (!(doc["embedded"]|false) && doc["artStamp"].as<uint64_t>() != artworkStamp(file))
        card->coverBmpPath.clear();
      card->audioWidth=doc["width"]|0u;
      card->audioHeight=doc["height"]|0u;
      card->audioChecksum=doc["checksum"]|0u;
    }
  }
  if (!total) return -1;
  const int percent=static_cast<int>(uint64_t(std::min(pos,total))*100/total);
  return percent;
}

void AudiobookSession::loadBookMedia(CompressedAudio::Format format) {
  HalFile src;
  if(!Storage.openFileForRead("AUDIO",path,src))return;
  const auto dir=bookDirectory();
  const auto cache=dir+"/cover.gray4";
  const auto thumb=dir+"/cover.bmp";
  coverBitmap.clear();
  const auto meta=dir+"/metadata.json";
  const auto size=src.fileSize64(); const auto mtime=src.modificationTime();
  std::string cached;
  if(readAudioJson(meta,cached)){
    JsonDocument doc;
    if(!deserializeJson(doc,cached)&&doc["version"].as<int>()==3&&path==(doc["path"]|"")&&
       doc["size"].is<uint64_t>()&&size==doc["size"].as<uint64_t>()&&
       doc["mtime"].is<uint32_t>()&&mtime==doc["mtime"].as<uint32_t>()&&
       doc["title"].is<const char*>()&&doc["author"].is<const char*>()&&doc["narrator"].is<const char*>()&&
       doc["width"].is<unsigned>()&&doc["height"].is<unsigned>()&&doc["noCover"].is<bool>()){
      const unsigned w=doc["width"]|0u,h=doc["height"]|0u;
      HalMemory::PsramBuffer b,g;
      const bool noCover=doc["noCover"].as<bool>();
      const std::string bmp = doc["bitmap"] | "";
      const bool fresh = (doc["embedded"] | false) || doc["artStamp"].as<uint64_t>() == artworkStamp(path);
      bool valid=fresh&&noCover&&!w&&!h;
      if(fresh&&!noCover&&Storage.exists(bmp.c_str())&&audiobookcache::validDimensions(w,h)&&doc["checksum"].is<uint32_t>()){
        valid=readCoverPixels(cache,w,h,doc["checksum"].as<uint32_t>(),b,g);
      }
      if(valid){
        RenderLock lock;
        coverBitmap=bmp;
        title=doc["title"]|title.c_str();author=doc["author"]|"";narrator=doc["narrator"]|"";
        coverPixels=std::move(b);coverGrayPixels=std::move(g);coverWidth=w;coverHeight=h;
        LOG_INF("AUDIO","Media cache hit");return;
      }
    }
  }
  bool metadataReadOk=true;
  auto metadata=AudiobookMetadata::read(format,src.fileSize64(),[&](uint64_t at,uint8_t* dst,size_t n){
    const int got=src.seek64(at)?src.read(dst,n):-1;
    if(got<=0||static_cast<size_t>(got)>n)metadataReadOk=false;
    return got;
  });
  LOG_INF("AUDIO","Embedded cover: bytes=%u format=%u",static_cast<unsigned>(metadata.coverBytes),static_cast<unsigned>(metadata.cover));
  HalMemory::PsramBuffer pixels, grayPixels;
  uint16_t width=0,height=0;
  // Decode only when opening a book, never on the playback or render task.
  // Stream embedded art through the existing bounded image converters.
  constexpr char imagePath[]="/.crosspoint/audiobooks/.cover-source.tmp";
  constexpr char bmpPath[]="/.crosspoint/audiobooks/.cover-bitmap.tmp";
  bool embedded=false;
  auto readPixels = [&](const std::string& bitmap) {
      HalFile file;
      if(Storage.openFileForRead("AUDIO",bitmap,file)){
        Bitmap bmp(file);
        if(bmp.parseHeaders()==BmpReaderError::Ok&&bmp.getWidth()>0&&bmp.getWidth()<=400&&
           bmp.getHeight()>0&&bmp.getHeight()<=400&&bmp.getRowBytes()>0&&bmp.getRowBytes()<=2048){
          width=bmp.getWidth();height=bmp.getHeight();
          const size_t stride=(width+7)/8;
          pixels=HalMemory::allocatePsram(stride*height);
          const size_t grayStride=(width+1)/2;
          grayPixels=HalMemory::allocatePsram(grayStride*height);
          if(grayPixels) memset(grayPixels.get(),0,grayStride*height);
          auto row=HalMemory::allocatePsram(width+bmp.getRowBytes());
          if(pixels&&row){
            memset(pixels.get(),0,stride*height);
            for(int y=0;y<height;++y){
              if(bmp.readRowGray(y,row.get(),row.get()+width)!=BmpReaderError::Ok){pixels.reset();break;}
              for(int x=0;x<width;++x){
                if(row[x]<128)pixels[y*stride+x/8]|=0x80>>(x&7);
                if(grayPixels) audiobookcache::pack(grayPixels.get()+y*grayStride,x,audiobookcache::ink(row[x]));
              }
            }
          }else pixels.reset();
        }
      }
  };
  auto decode = [&](const std::string& source, bool jpeg, const std::string& target) {
    HalFile input,output;
    if (!Storage.openFileForRead("AUDIO",source,input) || !Storage.openFileForWrite("AUDIO",bmpPath,output)) return;
    const bool converted = jpeg
        ? JpegToBmpConverter::jpegFileToGray8BmpStreamLowMemory(input,output,400,400)
        : PngToBmpConverter::pngFileToGray8BmpStreamWithSize(input,output,400,400);
    output.flush();
    if (output.close() && converted) {
      readPixels(bmpPath);
      if (pixels && Storage.replaceFile(bmpPath,target.c_str())) coverBitmap=target;
    }
    Storage.remove(bmpPath);
  };
  if(metadata.coverBytes&&Storage.ensureDirectoryExists(dir.c_str())){
    auto scratch=HalMemory::allocatePsram(4096);
    HalFile image;
    bool copied=scratch&&src.seek64(metadata.coverOffset)&&Storage.openFileForWrite("AUDIO",imagePath,image);
    uint32_t left=metadata.coverBytes;
    while(copied&&left){
      size_t n=std::min<uint32_t>(left,4096);
      copied=src.read(scratch.get(),n)==static_cast<int>(n)&&image.write(scratch.get(),n)==n;
      left-=n;
      delay(1);
    }
    if(image){image.flush();copied=image.close()&&copied;}
    scratch.reset();src.close();
    if (copied) decode(imagePath, metadata.cover==AudiobookMetadata::Cover::Jpeg, thumb);
    embedded=bool(pixels);
    Storage.remove(imagePath);
  }
  const uint64_t stamp = embedded ? 0 : artworkStamp(path);
  if (!embedded && stamp && Storage.ensureDirectoryExists(PROGRESS_DIR)) {
    audiobookcache::externalCovers(path, [&](const std::string& candidate) {
      HalFile image;
      if (!Storage.exists(candidate.c_str()) || !Storage.openFileForRead("AUDIO",candidate,image)) return false;
      const auto bytes=image.fileSize64();
      if (bytes<8 || bytes>4*1024*1024) return false;
      const auto shared=mediaDirectory(candidate);
      const auto bitmap=shared+"/cover.bmp";
      const auto manifest=shared+"/source.json";
      const auto id=audiobookcache::fingerprint(candidate,bytes,image.modificationTime());
      image.close();
      std::string json;
      JsonDocument record;
      if (readAudioJson(manifest,json) && !deserializeJson(record,json) && record["id"].as<uint64_t>()==id &&
          Storage.exists(bitmap.c_str())) {
        readPixels(bitmap);
        if (pixels) coverBitmap=bitmap;
      }
      if (!pixels && Storage.ensureDirectoryExists(shared.c_str())) {
        decode(candidate,candidate.substr(candidate.size()-4)!=".png",bitmap);
        if (!coverBitmap.empty()) {
          record["id"]=id;
          writeAudioJson(manifest.c_str(),record);
        }
      }
      return bool(pixels);
    });
  }
  // Publish pixels first, then their manifest. The checksum rejects a mixed
  // generation if power is lost between the two safe replacements.
  if(metadataReadOk&&Storage.ensureDirectoryExists(dir.c_str())){
    JsonDocument doc;doc["version"]=3;doc["path"]=path;doc["size"]=size;doc["mtime"]=mtime;
    doc["embedded"]=embedded;doc["bitmap"]=coverBitmap;doc["artStamp"]=stamp;
    doc["title"]=metadata.title.empty()?title:metadata.title;
    doc["author"]=metadata.author;doc["narrator"]=metadata.narrator;
    bool publish=false;
    if(pixels&&grayPixels){
      const auto tmp=cache+".tmp";HalFile f;
      const size_t n=audiobookcache::grayStride(width)*height;
      if(Storage.openFileForWrite("AUDIO",tmp,f)){
        const bool written=f.write(grayPixels.get(),n)==n;f.flush();const bool closed=f.close();
        publish=written&&closed&&Storage.replaceFile(tmp.c_str(),cache.c_str());
        if(!publish)Storage.remove(tmp.c_str());
      }
      doc["width"]=width;doc["height"]=height;doc["noCover"]=false;
      doc["checksum"]=audiobookcache::checksum(grayPixels.get(),n);
    }else if(!metadata.coverBytes&&!stamp){
      doc["width"]=0;doc["height"]=0;doc["noCover"]=true;publish=true;
    }
    if(publish&&writeAudioJson(meta.c_str(),doc))LOG_INF("AUDIO","Media cache saved");
  }
  if(src)src.close();
  {
    RenderLock lock;
    if(!metadata.title.empty())title=std::move(metadata.title);
    author=std::move(metadata.author);narrator=std::move(metadata.narrator);
    coverGrayPixels=pixels?std::move(grayPixels):HalMemory::PsramBuffer{};
    coverPixels=std::move(pixels);
    coverWidth=coverPixels?width:0;coverHeight=coverPixels?height:0;
  }
  LOG_INF("AUDIO","Audiobook media: title=%u author=%u narrator=%u cover=%ux%u",
      static_cast<unsigned>(title.size()),static_cast<unsigned>(author.size()),
      static_cast<unsigned>(narrator.size()),static_cast<unsigned>(coverWidth),static_cast<unsigned>(coverHeight));
}

void AudiobookActivity::screenFn(UiScreen& screen,void* user) {
  static_cast<AudiobookActivity*>(user)->buildScreen(screen);
}
void AudiobookActivity::render(RenderLock&&) {
  const auto& metrics=UITheme::getInstance().getMetrics();
  renderer.clearScreen();

  renderUi();
  // Touch-first layout; physical controls remain available.
  if(!mappedInput.hasTouch()){
    auto hints=mappedInput.mapLabels("Back","Play/Pause","-30s","+30s");
    GUI.drawButtonHints(renderer,hints.btn1,hints.btn2,hints.btn3,hints.btn4);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
void AudiobookActivity::buildScreen(UiScreen& screen) {
  const auto& metrics=UITheme::getInstance().getMetrics();
  const auto& theme=screen.theme();
  const auto st=state.load();
  const bool idle=st!=State::Loading;
  const uint32_t end=duration.load(),pos=std::min(position.load(),end);
  const bool ready=end&&idle;
  const auto out=outputState.load();
  const auto ch=chapter.load(),nch=chapters.load();
  screen.setContentMarginFromScreen(fui::Insets{
    static_cast<int16_t>(std::max(metrics.topPadding,BaseTheme::headerStatusTopY(renderer)+BaseTheme::HEADER_STATUS_HEIGHT)),0,
    static_cast<int16_t>(mappedInput.hasTouch()?metrics.verticalSpacing:metrics.buttonHintsHeight),0});
  fui::HeaderProps statusHeader;
  GUI.applyHeaderStatus(renderer,statusHeader);
  statusHeader.styles=fui::plainStyles();
  statusHeader.borderEdges=0;
  const auto statusBand=BaseTheme::headerBand(renderer,fui::Rect{0,static_cast<int16_t>(metrics.topPadding),static_cast<int16_t>(renderer.getScreenWidth()),static_cast<int16_t>(metrics.headerHeight)},statusHeader);
  fui::header(screen.frame(),fui::Rect{statusBand.x,statusBand.y,statusBand.width,BaseTheme::HEADER_STATUS_HEIGHT},statusHeader);
  screen.insetContent(fui::Insets{4,12,4,12});
  const int16_t gap=std::max<int16_t>(4,theme.spaceSm);
  const int16_t lh=screen.target().lineHeight(theme.bodyText.font);
  const int16_t smallH=screen.target().lineHeight(theme.smallText.font);
  const int16_t titleH=screen.target().lineHeight(theme.titleText.font);
  const int16_t rowH=std::max<int16_t>(theme.minTouchSize,lh+12);
  auto centered=[&](fui::Rect r,const char* label,fui::TextStyle style){
    if(r.empty())return;
    style.align=fui::TextAlign::Center;
    screen.target().text(r,label,style);
  };
  auto slot=[](fui::Rect row,int index,int count,int inset=3){
    const int a=row.width*index/count,b=row.width*(index+1)/count;
    return fui::Rect{static_cast<int16_t>(row.x+a+inset),row.y,
                     static_cast<int16_t>(std::max(0,b-a-2*inset)),row.height};
  };
  auto control=[&](fui::Rect r,const char* label,Row action,bool enabled,bool primary=false,const uint8_t* icon=nullptr,bool outlined=false){
    if(r.empty())return;
    fui::ButtonProps props;
    props.label=label;props.action=ACTION_CONTROL;props.value=action;
    if(icon){props.icon={icon,24,24,fui::BitmapFormat::BW1,true};props.iconSize=std::min<int16_t>(24,r.height-8);}
    props.inputMask=fui::InputTouch;props.enabled=enabled;
    props.text=(primary||outlined)?theme.bodyText:theme.smallText;
    props.radius=primary?static_cast<uint8_t>(r.height/2):theme.controlRadius;
    if(primary){props.styles=theme.button;props.styles.normal.background=fui::Paint::solid(fui::Color::Black);
      props.styles.normal.foreground=fui::Paint::solid(fui::Color::White);}
    if(outlined){props.styles=theme.button;props.borderEdges=fui::EdgesAll;
      props.styles.normal.border=fui::Paint::solid(fui::Color::Black);
      props.styles.normal.borderWidth=2;}
    props.styles.disabled=props.styles.normal;
    screen.button(props,r);
  };
  // Reserve the action bands from the bottom first, so long metadata never
  // pushes playback controls off screen. Cover uses only the remaining space.
  const auto library=screen.takeBottom(rowH+6,gap+6);
  control(slot(library,0,2),"Library",Library,idle,false,nullptr,true);


  control(slot(library,1,2),session.isRecovering()?"Cancel reconnect":session.hasPendingResume()?"Initializing audio...":outputUnresponsive.load()?"Bluetooth unresponsive - Recover":out==2?(outputName.empty()?"Bluetooth connected":outputName.c_str()):out==1?"Bluetooth disconnected":"Built-in speaker",AudioOutput,idle,false,nullptr,true);
  auto bar=[&](fui::Rect hit,unsigned fraction,fui::ActionId action,bool enabled){
    if(hit.empty())return;
    fui::Rect track{hit.x,static_cast<int16_t>(hit.y+hit.height/2-3),hit.width,6};
    screen.target().fill(track,fui::Paint::dither(fui::Color::LightGray),3);
    const int16_t filled=static_cast<int16_t>(int32_t(track.width)*fraction/1000);
    if(filled)screen.target().fill({track.x,track.y,filled,track.height},fui::Paint::solid(fui::Color::Black),3);
    if(enabled)screen.frame().hit(hit,action,0,fui::InputTouch|fui::InputDrag);
  };
  const auto speeds=screen.takeBottom(rowH+6,gap+6);
  const char* speedLabels[]={"1x","1.25x","1.5x","2.0x"};
  constexpr unsigned speedValues[]={100,125,150,200};
  const unsigned currentSpeed=session.currentSpeed();
  int speedIndex = 0;
  while (speedIndex < 3 && speedValues[speedIndex] < currentSpeed) ++speedIndex;
  centered(slot(speeds,1,3),speedLabels[speedIndex],theme.bodyText);
  for (int direction : {-1,1}) {
    const int next = speedIndex + direction;
    const bool available = idle && next >= 0 && next < 4;
    auto r = slot(speeds,direction < 0 ? 0 : 2,3);
    const auto ink = available ? fui::Color::Black : fui::Color::LightGray;
    screen.target().stroke(r,fui::Paint::solid(ink),2,theme.controlRadius);
    auto style = theme.bodyText;
    style.color = ink;
    centered(r,direction < 0 ? "-" : "+",style);
    if (available) screen.frame().hit(r,ACTION_SPEED,static_cast<int16_t>(speedValues[next]),fui::InputTouch);
  }
  const auto transport=screen.takeBottom(static_cast<int16_t>(std::min<int>(speeds.width/5-6,rowH+46)),gap+6);
  auto playRect=slot(transport,2,5);
  const auto diameter=std::min(playRect.width,playRect.height);
  playRect.x+=(playRect.width-diameter)/2;
  playRect.y+=(playRect.height-diameter)/2;
  playRect.width=playRect.height=diameter;
  control(slot(transport,0,5),nullptr,PrevChapter,ready&&nch&&pos>0,false,audiobook_icons::PREV_ICON,true);
  control(slot(transport,1,5),"-30s",Back30,ready&&pos>0,false,nullptr,true);
  control(playRect,nullptr,PlayPause,session.isRecovering() || ready&&(out!=1||session.hasPendingResume()),true,st==State::Playing||session.hasPendingResume()?audiobook_icons::PAUSE_ICON:audiobook_icons::PLAY_ICON);
  control(slot(transport,3,5),"+30s",Forward30,ready&&pos<end,false,nullptr,true);
  control(slot(transport,4,5),nullptr,NextChapter,ready&&ch<nch,false,audiobook_icons::NEXT_ICON,true);
  // Time labels and book-wide scrubber (release commits a seek).
  auto timing=screen.takeBottom(rowH,gap);
  char elapsed[24],remaining[24],total[20];formatTime(elapsed,sizeof(elapsed),pos);formatTime(total,sizeof(total),end-pos);
  std::snprintf(remaining,sizeof(remaining),"-%s",total);
  auto left=theme.smallText;left.align=fui::TextAlign::Left;
  auto right=theme.smallText;right.align=fui::TextAlign::Right;
  screen.target().text(timing,elapsed,left);screen.target().text(timing,remaining,right);
  char chapterLabel[48];
  if(nch){
    std::snprintf(chapterLabel,sizeof(chapterLabel),"Chap. %u of %u",ch,nch);
    const auto r=fui::Rect{static_cast<int16_t>(timing.x+timing.width/4),timing.y,static_cast<int16_t>(timing.width/2),timing.height};
    screen.target().stroke(r,fui::Paint::solid(fui::Color::Black),1,theme.controlRadius);
    centered(r,chapterLabel,theme.smallText);
    if(ready)screen.frame().hit(r,ACTION_CONTROL,ChapterPicker,fui::InputTouch);
  }
  const auto scrub=screen.takeBottom(std::max<int16_t>(24,smallH),gap);
  bar(scrub,end?static_cast<unsigned>(uint64_t(pos)*1000/end):0,ACTION_SEEK,ready);
  const char* status="Choose an audiobook";
  switch(st){
    case State::Loading:
      if(end)status="Initializing audio";
      else {std::snprintf(loadingText,sizeof(loadingText),"Loading audiobook... %u%%",indexing.load());status=loadingText;}
      break;
    case State::Playing:status=nullptr;break;
    case State::Paused:status=outputUnresponsive.load()?"Paused - Bluetooth unresponsive":nullptr;break;
    case State::Finished:status="Finished";break;
    case State::Failed:status="Failed - check serial log";break;
    default:break;
  }
  centered(screen.takeBottom(smallH,gap),status?status:"",theme.smallText);
  {
    char spoken[560];std::snprintf(spoken,sizeof(spoken),"%s%s",narrator.empty()?"":"Narrated by ",narrator.c_str());
    centered(screen.takeBottom(smallH,gap),spoken,theme.smallText);
  }
  centered(screen.takeBottom(lh,gap),author.c_str(),theme.bodyText);
  auto titleStyle=theme.titleText;titleStyle.maxLines=2;titleStyle.bold=true;
  centered(screen.takeBottom(static_cast<int16_t>(titleH*2),gap),title.empty()?"No audiobook selected":title.c_str(),titleStyle);
  const auto art=screen.body();
  const int16_t sideArt=std::min<int16_t>(art.width*2/3,std::max<int16_t>(0,art.height));
  if(sideArt>=24){
    const auto rect=fui::centeredRect(art,fui::Size{sideArt,sideArt});
    if(coverPixels&&coverWidth&&coverHeight){
      const fui::BitmapRef cover{coverPixels.get(),coverWidth,coverHeight,fui::BitmapFormat::BW1,false};
      screen.target().bitmap(rect,cover,fui::BitmapMode::Contain,fui::Paint::solid(fui::Color::Black));
#if CROSSPOINT_GRAY_UI
      if (coverGrayPixels)
        renderer.drawGrayPhoto(coverGrayPixels.get(),coverWidth,coverHeight,rect.x,rect.y,rect.width,rect.height);
#endif
    }else{
      if (end) {
        screen.target().stroke(rect,fui::Paint::solid(fui::Color::Black),2,theme.controlRadius);
        const int16_t iconSize=std::min<int16_t>(sideArt/2,96);
        screen.target().bitmap(fui::centeredRect(rect,fui::Size{iconSize,iconSize}),
                               fui::bitmapFromIcon(icon_book_headphones_32),
                               fui::BitmapMode::Contain,fui::Paint::solid(fui::Color::Black));
      } else GUI.drawCoverPlaceholder(renderer,Rect{rect.x,rect.y,rect.width,rect.height});
    }
  }
}


std::string AudiobookSession::bookDirectory() const { return mediaDirectory(path); }

std::string AudiobookSession::progressPath() const { return bookDirectory()+"/progress.json"; }

void AudiobookSession::loadProgress() {
  savedPosition=UINT32_MAX;
  position=0;
  std::string json;
  if(!readAudioJson(progressPath(),json))return;
  JsonDocument doc;
  if(deserializeJson(doc,json))return;
  const char* oldPath=doc["path"]|"";
  if(path!=oldPath||!doc["size"].is<uint64_t>()||doc["size"].as<uint64_t>()!=audio.bookSize()||
      !doc["mtime"].is<uint32_t>()||doc["mtime"].as<uint32_t>()!=audio.bookMtime()||
      !doc["positionMs"].is<uint32_t>())return;
  position=std::min(doc["positionMs"].as<uint32_t>(),duration.load());
  if (doc["durationMs"].is<uint32_t>()) savedPosition=position.load();
}

void AudiobookSession::saveProgress() {
  if(path.empty()||!duration.load()||!audio.bookSize()||state==State::Loading)return;
  const auto pos=position.load();
  if(savedPosition==pos)return;
  if(!Storage.ensureDirectoryExists(bookDirectory().c_str()))return;
  JsonDocument doc;
  doc["path"]=path;doc["size"]=audio.bookSize();doc["mtime"]=audio.bookMtime();
  doc["positionMs"]=pos;
  doc["durationMs"]=duration.load();
  doc["chapter"]=chapter.load();
  doc["chapters"]=chapters.load();
  if(!writeAudioJson(progressPath().c_str(),doc)){
    LOG_ERR("AUDIO","Audiobook progress save failed");return;
  }
  savedPosition=pos;
}

namespace {
// Pickers borrow the player controls; the session is serviced globally.
class AudioLibraryPicker final : public FileBrowserActivity {
 public:
  AudioLibraryPicker(GfxRenderer& renderer,MappedInputManager& input,AudiobookActivity& player)
      :FileBrowserActivity(renderer,input,"/",Mode::PickAudio),player(player){}
  bool preventAutoSleep() override { return player.preventAutoSleep(); }
  int controlCenterVolume() const override { return player.controlCenterVolume(); }
  void setControlCenterVolume(uint8_t value) override { player.setControlCenterVolume(value); }
  void controlCenterClosed() override { player.controlCenterClosed(); }
 private:
  AudiobookActivity& player;
};

class AudioChapterPicker final : public UiListActivity {
 public:
  AudioChapterPicker(GfxRenderer& renderer,MappedInputManager& input,AudiobookActivity& player,
                     const HalAudio& audio,unsigned current)
      :UiListActivity("AudioChapters",renderer,input),player(player),audio(audio),page(current?(current-1)/PageSize:0){}
  bool preventAutoSleep() override { return player.preventAutoSleep(); }
  int controlCenterVolume() const override { return player.controlCenterVolume(); }
  void setControlCenterVolume(uint8_t value) override { player.setControlCenterVolume(value); }
  void controlCenterClosed() override { player.controlCenterClosed(); }
 private:
  static constexpr unsigned PageSize=12;
  AudiobookActivity& player;
  const HalAudio& audio;
  unsigned page=0;
  fui::ListItem items[PageSize+2]{};
  char labels[PageSize][24]{},times[PageSize][24]{};
  const char* headerTitle() const override{return "Audiobook chapters";}
  unsigned visible() const{
    const auto count=static_cast<unsigned>(audio.chapterCount()),first=page*PageSize;
    return first<count?std::min<unsigned>(PageSize,count-first):0;
  }
  int listCount() const override{return static_cast<int>(visible())+2;}
  void buildScreen(UiScreen& screen) override{
    const auto& m=UITheme::getInstance().getMetrics();
    screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(m.topPadding+m.headerHeight),0,
      static_cast<int16_t>(m.buttonHintsHeight),0});
    screen.insetContent(fui::Insets{4,12,4,12});
    const unsigned n=visible();
    for(unsigned i=0;i<n+2;++i){items[i]={};items[i].actionValue=i;}
    items[0].label="Previous chapter page";items[0].enabled=page>0;
    for(unsigned i=0;i<n;++i){
      unsigned index=page*PageSize+i;
      std::snprintf(labels[i],sizeof(labels[i]),"Chapter %u",index+1);
      formatTime(times[i],sizeof(times[i]),audio.chapterMs(index));
      items[i+1].label=labels[i];items[i+1].value=times[i];
    }
    items[n+1].label="Next chapter page";items[n+1].enabled=(page+1)*PageSize<audio.chapterCount();
    fui::ListProps props;props.items=items;props.count=n+2;props.action=ACTION_ROW;props.inputMask=fui::InputTouch;
    props.labelText=screen.theme().bodyText;props.valueInset=8;
    syncListViewport(screen,props);screen.list(props);
  }
  void activateIndex(int i) override{
    const unsigned n=visible();
    if(i<0||static_cast<unsigned>(i)>n+1)return;
    if(i==0||static_cast<unsigned>(i)==n+1){
      RenderLock lock(*this);
      if(i==0&&page)--page;
      else if(i!=0&&(page+1)*PageSize<audio.chapterCount())++page;
      nav.reset();requestUpdate();return;
    }
    app.clearTapFlash();
    setResult(ActivityResult(IntervalResult{audio.chapterMs(page*PageSize+i-1)}));finish();
  }
};
}

void AudiobookActivity::chooseChapter(){
  if(!audio.chapterCount()||state==State::Loading)return;
  session.tick();
  updateChapter();
  auto picker=makeUniqueNoThrow<AudioChapterPicker>(renderer,mappedInput,*this,audio,chapter.load());
  if(!picker)return;
  startActivityForResult(std::move(picker),[this](const ActivityResult& result){
    // The stream may have advanced or failed while the list was open.
    // Dismissing the list never restarts a session or clears a failure.
    session.tick();
    updateChapter();
    if(!result.isCancelled)if(const auto* chosen=std::get_if<IntervalResult>(&result.data)){
      const unsigned current=chapter.load();
      if(!current||chosen->value!=audio.chapterMs(current-1))seekTo(chosen->value);
    }
  });
}

void AudiobookActivity::chooseAudioOutput() {
  session.tick();
  auto picker=makeHeadphonePicker(renderer,mappedInput);
  if(!picker)return;
  startActivityForResult(std::move(picker),[this](const ActivityResult& result){
    {
      RenderLock lock(*this);
      if(auto* name=std::get_if<KeyboardResult>(&result.data))outputName=name->text;
      else if(!bt::headphoneSelected())outputName.clear();
    }
    session.tick();
  });
}

void AudiobookActivity::browse() {
  session.tick();
  auto picker=makeUniqueNoThrow<AudioLibraryPicker>(renderer,mappedInput,*this);
  if(!picker)return;
  startActivityForResult(std::move(picker),[this](const ActivityResult& result){
    session.tick();
    if(result.isCancelled)return;
    if(auto* selected=std::get_if<FilePathResult>(&result.data)){
      openSelection(selected->path);
    }
  });
}

bool AudiobookSession::wifiActive() const {
  wifi_mode_t mode = WIFI_MODE_NULL;
  return esp_wifi_get_mode(&mode)==ESP_OK && mode!=WIFI_MODE_NULL;
}

void AudiobookSession::initializeFeature() {
  bt::audioRailRecoveryPermission()=[](){
    return !AudiobookSession::instance().networkPreparationActive();
  };
  enabled=readAudioPreferences().enabled;
  library::audioPreference = [] {
    return library::audioVisible(AudiobookSession::instance().featureEnabled(), SETTINGS.listAudiobooks, false);
  };
  // Feature availability is purely a preference. Start hardware on demand.
}

bool AudiobookSession::setFeatureEnabled(bool value) {
  if(value==featureEnabled())return true;
  auto prefs=readAudioPreferences();prefs.enabled=value;
  if(!writeAudioPreferences(prefs))return false;
  enabled=value;
  if(!value)release(true);
  return true;
}

void AudiobookSession::begin() {
  if(engaged)return;
  engaged=true;
  const auto prefs=readAudioPreferences();
  volume=prefs.volume;speedPercent=prefs.speedPercent;disconnectPolicy=prefs.disconnect;
  savedVolume=volume.load();savedSpeed=speedPercent.load();
}

void AudiobookSession::persistAudioSettings() {
  if(savedVolume==volume.load()&&savedSpeed==speedPercent.load())return;
  auto prefs=readAudioPreferences();prefs.volume=volume.load();prefs.speedPercent=speedPercent.load();
  if(writeAudioPreferences(prefs)){savedVolume=volume.load();savedSpeed=speedPercent.load();}
}

void AudiobookSession::recoveryTarget(std::string& address,std::string& name) {
  auto prefs=readAudioPreferences();
  if(findSavedHeadphone(prefs)){address=prefs.address;name=prefs.name;}
}

bool AudiobookSession::preparePlaybackRestart(bool bluetooth) {
  checkpoint();
  if (savedPosition != position.load() || savedVolume != volume.load() ||
      savedSpeed != speedPercent.load()) return false;
  // Verify last-book identity before handing off to the startup restore path.
  std::string data;
  if (!readAudioJson(LAST_BOOK, data)) return false;
  JsonDocument doc;
  if (deserializeJson(doc, data) || path != (doc["path"] | "")) return false;
  if (bluetooth) {
    const auto prefs = readAudioPreferences();
    if (prefs.address != bt::audioBus().headphonePeerAddress) return false;
  }
  return true;
}

void AudiobookSession::rememberOutput() {
  if(bt::headphoneConnected()){
    LOG_INF("AUDIO","Bluetooth playback health probes: %s",playbackHealthProbes.load()?"ON":"OFF (diagnostic)");
    rememberAudioOutput(bt::audioBus().headphonePeerAddress,outputName.c_str());
  }else if(!bt::headphoneSelected()&&!automaticSpeaker)rememberAudioOutput();
}

void AudiobookActivity::openSelection(const std::string& selected) {
  if (selected != path || !duration.load()) {
    openBook(selected);
  } else if (!session.isPlaying()) {
    // Keep the decoder index and position when only a sidecar changed.
    const auto format = FsHelpers::checkFileExtension(std::string_view(path),".mp3")
        ? CompressedAudio::Format::Mp3 : CompressedAudio::Format::Mp4;
    session.loadBookMedia(format);
    requestUpdate();
  }
  if (duration.load()) session.addToRecents();
}

void AudiobookActivity::openBook(const std::string& selected) {
  session.openBook(selected,[this](bool wait){if(wait)requestUpdateAndWait();else requestUpdate(true);});
}
void AudiobookActivity::pause() { session.pause(); }
void AudiobookActivity::seekTo(uint32_t ms) {
  session.seekTo(ms,[this](bool wait){if(wait)requestUpdateAndWait();else requestUpdate(true);});
}
void AudiobookActivity::updateChapter() { session.updateChapter(); }
void AudiobookActivity::updateAudioOutput() { if(session.updateAudioOutput())requestUpdate(); }

void AudiobookActivity::activateIndex(int i) {
  if(i<0||i>=RowCount||state==State::Loading)return;
  app.clearTapFlash();
  if (session.isRecovering()) {
    if (i==PlayPause || i==AudioOutput) {
      session.cancelAudioRouteChange();
      session.deferSpeakerRecovery();
      startupFallbackNotice=false;
      updateAudioOutput();
      requestUpdate();
    }
    return;
  }
  if(i==ChapterPicker){chooseChapter();return;}
  if(i==Library){browse();return;}
  if(i==AudioOutput){chooseAudioOutput();return;}
  if(duration.load()){
    if(session.isPlaying())session.position=audio.bookPositionMs();
    const auto pos=position.load();
    const auto redraw=[this](bool wait){if(wait)requestUpdateAndWait();else requestUpdate(true);};
    switch(i){
      case PlayPause: session.togglePlayback(redraw);break;
      case Back30: seekTo(pos>30000?pos-30000:0);break;
      case Forward30: seekTo(static_cast<uint32_t>(std::min<uint64_t>(duration.load(),uint64_t(pos)+30000)));break;
      case PrevChapter: session.previousChapter(redraw);break;
      case NextChapter: session.nextChapter(redraw);break;
      default: break;
    }
  }
  requestUpdate();
}

void AudiobookActivity::adjustVolume(int delta) {
  const int current = volume.load();
  const auto next = static_cast<uint8_t>(std::clamp(current + delta, 0, 100));
  if (next != current) session.setVolume(next);
}

void AudiobookActivity::setControlCenterVolume(uint8_t value) { session.setVolume(value); }
void AudiobookActivity::controlCenterClosed() { session.checkpoint(); }
void AudiobookActivity::setPlaybackHealthProbes(bool enabled) {
  playbackHealthProbes=enabled;
  LOG_INF("AUDIO","Bluetooth playback health probes: %s",enabled?"ON":"OFF (diagnostic, events still monitored)");
}

void AudiobookActivity::loop() {
  if (!requestedBook.empty()) {
    const bool startup = session.restorePending;
    session.begin();
    session.restorePending = false;
    openSelection(requestedBook);
    requestedBook.clear();
    if (duration.load()) {
      if (startup) restoreAudioOutput();
    }
    requestUpdate();
    return;
  }
  if(session.restorePending){
    session.begin();session.restorePending=false;restoreLastBook();
    if(resumePlayback){
      resumePlayback=false;
      if(duration.load())resumeAfterWifiRestart();
    }else if(duration.load())restoreAudioOutput();
    requestUpdate();return;
  }
  if (startupFallbackNotice && !session.isRecovering() && bt::headphoneConnected()) {
    startupFallbackNotice=false;
    rememberAudioOutput(bt::audioBus().headphonePeerAddress,outputName.c_str());
  }
  if(startupFallbackNotice&&!session.isRecovering()){
    startupFallbackNotice=false;
    const bool speaker=!bt::headphoneSelected();
    auto notice=makeUniqueNoThrow<StartupAudioDialog>(renderer,mappedInput,"Headphones unavailable",
        speaker?"Switched to built-in speaker. Playback is paused.":
                "Could not switch audio output. Playback is paused.",false);
    if(notice){startActivityForResult(std::move(notice),[](const ActivityResult&){});return;}
  }
  if(mappedInput.wasReleased(MappedInputManager::Button::Back)){if(session.isRecovering())activateIndex(AudioOutput);finish();return;}
  if(mappedInput.wasReleased(MappedInputManager::Button::Confirm)){activateIndex(PlayPause);return;}
  // Use the physical side keys, independent of reader page-turn settings.
  volumeButtons.onPressAndContinuous({MappedInputManager::Button::Up}, [this] { adjustVolume(5); });
  volumeButtons.onPressAndContinuous({MappedInputManager::Button::Down}, [this] { adjustVolume(-5); });
  if(mappedInput.wasReleased(MappedInputManager::Button::Left)){activateIndex(Back30);return;}
  if(mappedInput.wasReleased(MappedInputManager::Button::Right)){activateIndex(Forward30);return;}
  const auto touch=routeTouch(mappedInput,false,true);
  if(touch&&touch.snap.touchReleased){
    if(touch.event.action==ACTION_CONTROL)activateIndex(touch.event.value);
    else if(touch.event.action==ACTION_SPEED){
      session.setSpeed(static_cast<unsigned>(touch.event.value),[this](bool wait){if(wait)requestUpdateAndWait();else requestUpdate(true);});
    }
    else if(state!=State::Loading&&touch.event.dragPermille>=0){
      const unsigned fraction=std::clamp<int>(touch.event.dragPermille,0,1000);
      if(touch.event.action==ACTION_SEEK&&duration.load())
        seekTo(static_cast<uint32_t>(uint64_t(duration.load())*fraction/1000));
      requestUpdate();
    }
  }
}

void AudiobookActivity::onExit(){closeRouting();session.checkpoint();Activity::onExit();}
#endif
