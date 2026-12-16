#include "AudiobookActivity.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <ArduinoJson.h>
#include <AudiobookMetadata.h>
#include <Bitmap.h>
#include <JpegToBmpConverter.h>
#include <PngToBmpConverter.h>
#include "activities/UiListActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include <FsHelpers.h>
#include <Memory.h>
#include <MetalioAudio.h>
#include <array>
#include <algorithm>
#include <cstdio>
#include "activities/home/FileBrowserActivity.h"
#include "components/UITheme.h"
#include "components/icons/listIcons.h"

namespace fui=freeink::ui;
namespace {
constexpr char PROGRESS_DIR[]="/.crosspoint/audiobooks";
constexpr char AUDIO_PREFS[]="/.crosspoint/audiobooks/audio-settings.json";
constexpr char BT_DEVICES[]="/.crosspoint/audiobooks/bluetooth-devices.json";
constexpr char LAST_BOOK[]="/.crosspoint/audiobooks/last-book.json";
// Compact row-major 1-bit transport glyphs; set bit is ink.
constexpr uint8_t PLAY_ICON[]={0x00,0x00,0x00,0x00,0x00,0x00,0x02,0x00,0x00,0x03,0x00,0x00,0x03,0xc0,0x00,0x03,0xe0,0x00,0x03,0xf8,0x00,0x03,0xfc,0x00,0x03,0xfe,0x00,0x03,0xff,0x80,0x03,0xff,0xc0,0x03,0xff,0xf0,0x03,0xff,0xf0,0x03,0xff,0xc0,0x03,0xff,0x80,0x03,0xfe,0x00,0x03,0xfc,0x00,0x03,0xf8,0x00,0x03,0xe0,0x00,0x03,0xc0,0x00,0x03,0x00,0x00,0x02,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
constexpr uint8_t PAUSE_ICON[]={0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x07,0xc3,0xe0,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
constexpr uint8_t NEXT_ICON[]={0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x06,0x00,0x00,0x07,0x00,0x38,0x07,0x80,0x38,0x07,0xc0,0x38,0x07,0xf0,0x38,0x07,0xf8,0x38,0x07,0xfc,0x38,0x07,0xfe,0x38,0x07,0xff,0xb8,0x07,0xff,0xb8,0x07,0xfe,0x38,0x07,0xfc,0x38,0x07,0xf8,0x38,0x07,0xf0,0x38,0x07,0xc0,0x38,0x07,0x80,0x38,0x07,0x00,0x38,0x06,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};
constexpr uint8_t PREV_ICON[]={0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x60,0x1c,0x00,0xe0,0x1c,0x01,0xe0,0x1c,0x03,0xe0,0x1c,0x0f,0xe0,0x1c,0x1f,0xe0,0x1c,0x3f,0xe0,0x1c,0x7f,0xe0,0x1d,0xff,0xe0,0x1d,0xff,0xe0,0x1c,0x7f,0xe0,0x1c,0x3f,0xe0,0x1c,0x1f,0xe0,0x1c,0x0f,0xe0,0x1c,0x03,0xe0,0x1c,0x01,0xe0,0x1c,0x00,0xe0,0x00,0x00,0x60,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00};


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
struct AudioPreferences {
  StartupOutput startup=StartupOutput::Ask;
  bool known=false;
  std::string address;
  std::string name;
};
AudioPreferences readAudioPreferences() {
  AudioPreferences prefs;
  std::string data;
  if(!Storage.readFileToString("AUDIO",AUDIO_PREFS,4096,data))return prefs;
  JsonDocument doc;
  if(deserializeJson(doc,data))return prefs;
  const auto mode=doc["startupOutput"]|2u;
  if(mode<=2)prefs.startup=static_cast<StartupOutput>(mode);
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
  doc["startupOutput"]=static_cast<unsigned>(prefs.startup);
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
  if(!Storage.readFileToString("AUDIO",BT_DEVICES,4096,data))return false;
  JsonDocument doc;
  if(deserializeJson(doc,data))return false;
  for(JsonObjectConst entry:doc["devices"].as<JsonArrayConst>()){
    const char* address=entry["address"]|"";
    if(!bt::validHeadphoneAddress(address))continue;
    // Migrate old builds with no route preference: offer the most recently
    // saved device, but never reconnect it automatically without consent.
    if(prefs.known&&prefs.address!=address)continue;
    prefs.address=address;
    const char* name=entry["name"]|"";
    prefs.name=std::string(*name?name:address).substr(0,63);
    return true;
  }
  return false;
}
const char* startupOutputLabel(StartupOutput mode) {
  switch(mode){
    case StartupOutput::Speaker:return "Built-in speaker";
    case StartupOutput::Reconnect:return "Reconnect last headset";
    default:return "Ask when last used Bluetooth";
  }
}

class HeadphoneActivity final : public UiListActivity {
 public:
  HeadphoneActivity(GfxRenderer& renderer, MappedInputManager& input, AudiobookActivity& player)
      : UiListActivity("BluetoothHeadphones",renderer,input),player(player) {
    loadRecent();
    startupMode=readAudioPreferences().startup;
    cooldown=bt::audioRecoveryCooldownSeconds();
    if(bt::headphoneConnected()){
      std::snprintf(connectedAddress,sizeof(connectedAddress),"%s",bt::audioBus().headphonePeerAddress);
      for(int i=0;i<recentCount;++i)if(!strcmp(recent[i].address,connectedAddress))
        std::snprintf(connectedName,sizeof(connectedName),"%s",recent[i].name);
    }
    std::snprintf(versionText,sizeof(versionText),"%s",bt::headphoneFirmwareVersion());
  }
  void loop() override {
    player.controlCenterTick();
    const auto current=output();
    const bool ready=bt::headphoneReady();
    const unsigned remaining=bt::audioRecoveryCooldownSeconds();
    if(current!=route.load()||ready!=modeReady.load()||bt::headphoneLinkReported()!=linkReported.load()||bt::headphoneUnresponsive()!=moduleUnresponsive.load()){
      refreshState();requestUpdate();
    }
    if(remaining!=cooldown.exchange(remaining)&&(page==Advanced||status==Status::InitFailed||status==Status::RestartFailed||status==Status::SpeakerFailed))requestUpdate();
    UiListActivity::loop();
  }
  bool preventAutoSleep() override { return player.preventAutoSleep(); }
  int controlCenterVolume() const override { return player.controlCenterVolume(); }
  void setControlCenterVolume(uint8_t value) override { player.setControlCenterVolume(value); }
  void controlCenterTick() override { player.controlCenterTick(); }
  void controlCenterClosed() override { player.controlCenterClosed(); }
 private:
  AudiobookActivity& player;
  static constexpr int MaxDevices=64,MaxRecent=5;
  enum Page { Main, Device, PairGuide, DisconnectGuide, ForgetConfirm, Advanced };
  enum MainRow { Enable, Speaker, Scan, Recover, FixedRows };
  static constexpr int FooterRows=2;
  enum class Status { Ready, Initializing, Restarting, Scanning, Connecting, Switching, ScanComplete,
                      InitFailed, RestartFailed, ScanFailed, ConnectFailed, SpeakerFailed, Forgotten, SaveFailed, PairNotFound, PairLinkBusy };
  std::atomic<Page> page{Main};
  std::atomic<Status> status{Status::Ready};
  std::atomic<unsigned> route{output()};
  std::atomic<bool> modeReady{bt::headphoneReady()};
  std::atomic<bool> linkReported{bt::headphoneLinkReported()};
  std::atomic<bool> moduleUnresponsive{bt::headphoneUnresponsive()};
  std::atomic<StartupOutput> startupMode{StartupOutput::Ask};
  std::atomic<unsigned> cooldown{0};
  std::array<bt::HeadphoneDevice,MaxRecent> recent{};
  int recentCount=0;
  std::array<bt::HeadphoneDevice,MaxDevices> devices{};
  int count=0;
  bt::HeadphoneDevice selected{};
  bool selectedSaved=false;
  char connectedName[64]{},connectedAddress[13]{},versionText[64]{},scanStatus[64]{};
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
      case DisconnectGuide:return "Disconnect headset";
      case ForgetConfirm:return "Forget device";
      case Advanced:return "Bluetooth advanced";
      default:return "Bluetooth Audio";
    }
  }
  int listCount() const override {
    switch(page.load()){
      case Device:return selectedSaved?4:2;
      case PairGuide:case ForgetConfirm:return 2;
      case DisconnectGuide:return 3;
      case Advanced:return 6;
      default:return FixedRows+recentCount+count+FooterRows;
    }
  }
  bool isRecent(const char* address) const {
    for(int i=0;i<recentCount;++i)if(!strcmp(recent[i].address,address))return true;
    return false;
  }
  void loadRecent() {
    std::string data;
    if(!Storage.readFileToString("AUDIO",BT_DEVICES,4096,data))return;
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
      for(int i=0;i<recentCount;++i)if(!strcmp(recent[i].address,connectedAddress))
        std::snprintf(connectedName,sizeof(connectedName),"%s",recent[i].name);
    }else connectedAddress[0]=connectedName[0]=0;
  }
  void changePage(Page next) {
    {RenderLock lock(*this);closeRouting();page=next;nav.reset();}
    app.clearTapFlash();requestUpdate();
  }
  void onBackButton() override {
    if(busy())return;
    if(page==Main)finish();
    else if(page==PairGuide||page==DisconnectGuide||page==ForgetConfirm)changePage(Device);
    else changePage(Main);
  }
  bool initialize(bool restart=false) {
    if(!restart&&bt::headphoneReady())return true;
    player.pauseForAudioRouteChange();
    status=restart?Status::Restarting:Status::Initializing;requestUpdateAndWait();
    const bool ok=bt::prepareHeadphoneMode(restart);
    refreshState();status=ok?Status::Ready:restart?Status::RestartFailed:Status::InitFailed;
    return ok;
  }
  bool speaker() {
    player.pauseForAudioRouteChange();
    status=Status::Switching;requestUpdateAndWait();
    const bool ok=bt::selectLocalSpeaker();
    refreshState();status=ok?Status::Ready:Status::SpeakerFailed;
    if(ok)rememberAudioOutput();
    return ok;
  }
  bool connectSelected(bool fresh) {
    player.pauseForAudioRouteChange();
    status=Status::Connecting;requestUpdateAndWait();
    const bool ok=bt::connectHeadphones(selected.address,selected.name,fresh);
    refreshState();
    if(!ok){status=fresh&&bt::audioBus().headphoneLinkUp?Status::PairLinkBusy:Status::ConnectFailed;requestUpdate();return false;}
    if(!saveRecent(&selected,nullptr))LOG_ERR("AUDIO","Bluetooth recent devices save failed");
    else LOG_INF("AUDIO","Saved Bluetooth device");
    rememberAudioOutput(selected.address,selected.name);
    setResult(ActivityResult(KeyboardResult{selected.name}));finish();return true;
  }
  void recoverConnection(bool useSelected=false) {
    // Reinitialize Mode 2 directly. Do not select the speaker or erase
    // saved devices. The SDK permits a rail reset only on a silent UART.
    bt::HeadphoneDevice target{};
    if(useSelected)target=selected;
    else {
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
    player.pauseForAudioRouteChange();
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
      status=Status::Ready;changePage(DisconnectGuide);return;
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
    if(pg==Main){
      auto title=theme.titleText;title.bold=true;title.maxLines=2;
      center(r==2?(connectedName[0]?connectedName:"Headphones connected"):r==0?"Built-in speaker":"Bluetooth audio",lh*2,title);
      center(moduleUnresponsive.load()?"Module not responding":r==2?"Connected (reported)":modeReady.load()?(linkReported.load()?"Link reported; select device":"On - ready to connect"):r?"On requested - recovery needed":"Bluetooth off",sh,theme.smallText);
    }else if(pg!=Advanced){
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
      row(Enable,"Bluetooth Audio",r!=0&&!modeReady.load()?"Recovery needed":nullptr);
      rows[Enable].toggle=true;rows[Enable].toggleChecked=r!=0;
      rows[Enable].icon=fui::bitmapFromIcon(icon_bluetooth_24);
      row(Speaker,r==0?"Built-in speaker (selected)":"Use built-in speaker");
      rows[Speaker].enabled=r!=0;
      row(Scan,"Scan for devices","Put headphones in pairing mode");
      rows[Scan].enabled=r!=2;
      row(Recover,"Recover Bluetooth",remaining?"Software first; power recovery cooling down":"Keep Bluetooth on; reconnect saved headset");
      rows[Recover].enabled=r!=0;
      const int footer=FixedRows+recentCount+count;
      row(footer,"Advanced settings");rows[footer].icon=fui::bitmapFromIcon(icon_settings_24);
      rows[footer].sectionHeading="OPTIONS";
      row(footer+1,"Back to player");
      for(int i=0;i<recentCount;++i){
        const int j=FixedRows+i;row(j,recent[i].name);
        rows[j].icon=fui::bitmapFromIcon(icon_bluetooth_24);
        rows[j].value=!strcmp(connectedAddress,recent[i].address)?"Connected":">";
        if(!i)rows[j].sectionHeading="SAVED DEVICES";
      }
      for(int i=0;i<count;++i){
        const int j=FixedRows+recentCount+i;row(j,devices[i].name);
        rows[j].icon=fui::bitmapFromIcon(icon_bluetooth_24);rows[j].value="Pair";
        rows[j].enabled=r!=2;
        if(!i)rows[j].sectionHeading="NEARBY DEVICES";
      }
    }else if(pg==Device){
      const bool connected=r==2&&!strcmp(connectedAddress,selected.address);
      row(0,connected?"Disconnect headset":selectedSaved?"Connect":"Pair",connected?"Keep Bluetooth enabled":nullptr);
      rows[0].enabled=r!=2||connected;
      if(selectedSaved){
        row(1,"Re-pair","Start a fresh discovery");
        row(2,"Forget","Remove from saved devices");
        row(3,"Back");
      }else row(1,"Back");
    }else if(pg==PairGuide){
      auto text=theme.bodyText;text.maxLines=4;
      center("Disconnect on the headphones and enter pairing mode. Bluetooth stays on. Then search again.",lh*4,text);
      row(0,"Search and pair");
      row(1,"Cancel");
    }else if(pg==DisconnectGuide){
      const bool ready=modeReady.load()&&!moduleUnresponsive.load();
      const bool linked=linkReported.load();
      auto text=theme.bodyText;text.maxLines=4;
      center(!ready?"Connection status unknown. Recover Bluetooth to continue.":linked?
             "Disconnect using the headset controls or power the headset off. Bluetooth will stay on.":
             "No headset link reported. Turn the headset on and reconnect from its saved entry.",lh*4,text);
      row(0,"Back to device",ready&&!linked?"Ready to reconnect":"Waiting for headset disconnect");
      rows[0].enabled=ready&&!linked;
      row(1,"Recover connection","Software first; guarded reset only if silent");
      row(2,"Cancel");
    }else if(pg==ForgetConfirm){
      auto text=theme.bodyText;text.maxLines=4;
      center("Remove this saved device from the SD card? The headphone's Bluetooth bond is not erased.",lh*4,text);
      row(0,"Forget device");
      row(1,"Cancel");
    }else{
      row(0,"Module firmware",versionText[0]?versionText:"Not reported");rows[0].enabled=false;
      row(1,"Transmitter mode",moduleUnresponsive.load()?"UART unresponsive":modeReady.load()?"Mode 2 ready":"Not initialized");rows[1].enabled=false;
      if(remaining)std::snprintf(recoveryMessage,sizeof(recoveryMessage),"Power recovery in %u s; software first",remaining);
      row(2,"Restart Bluetooth Audio",remaining?recoveryMessage:"Software first, guarded reset if silent");
      rows[2].enabled=r!=0;
      row(3,"Startup audio output",startupOutputLabel(startupMode.load()));
      const bool probes=player.playbackHealthProbesEnabled();
      row(4,"Playback health probes",probes?"Normal watchdog (default)":"Test: silent UART may go undetected");
      rows[4].toggle=true;rows[4].toggleChecked=probes;
      row(5,"Back");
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
      if(i==Enable){if(route!=0)speaker();else initialize();requestUpdate();}
      else if(i==Speaker){speaker();requestUpdate();}
      else if(i==Scan){if(route!=2)scan(false);}
      else if(i==Recover){if(route!=0)recoverConnection();}
      else if(i==FixedRows+recentCount+count){refreshState();changePage(Advanced);}
      else if(i==FixedRows+recentCount+count+1){finish();}
      else{
        const int index=i-FixedRows;
        {RenderLock lock(*this);selectedSaved=index<recentCount;
          selected=selectedSaved?recent[index]:devices[index-recentCount];status=Status::Ready;}
        changePage(Device);
      }
    }else if(pg==Device){
      if(i==0){
        if(route==2&&!strcmp(connectedAddress,selected.address)){status=Status::Ready;changePage(DisconnectGuide);}
        else if(route!=2&&initialize())connectSelected(!selectedSaved);
        else requestUpdate();
      }
      else if(selectedSaved&&i==1){
        // Keep Mode 2. The headset controls entry into pairing mode;
        // never switch to speaker just to rediscover it.
        status=Status::Ready;changePage(PairGuide);
      }else if(selectedSaved&&i==2)changePage(ForgetConfirm);
      else changePage(Main);
    }else if(pg==PairGuide){
      if(i==0)scan(true);else changePage(Device);
    }else if(pg==DisconnectGuide){
      if(i==0){if(modeReady.load()&&!moduleUnresponsive.load()&&!linkReported.load())changePage(Device);}
      else if(i==1)recoverConnection(true);
      else if(i==2)changePage(Device);
    }else if(pg==ForgetConfirm){
      if(i==0)forgetSelected();else changePage(Device);
    }else if(pg==Advanced){
      if(i==2&&route!=0){initialize(true);requestUpdate();}
      else if(i==3){
        auto prefs=readAudioPreferences();
        prefs.startup=static_cast<StartupOutput>((static_cast<unsigned>(prefs.startup)+1)%3);
        if(writeAudioPreferences(prefs)){startupMode=prefs.startup;status=Status::Ready;}
        else status=Status::SaveFailed;
        requestUpdate();
      }else if(i==4){
        player.setPlaybackHealthProbes(!player.playbackHealthProbesEnabled());
        requestUpdate();
      }else if(i==5)changePage(Main);
    }
  }
};

}

void AudiobookActivity::onEnter() {
  Activity::onEnter();
  resetUi();
  app.setScreen(&AudiobookActivity::screenFn,this);
  requestUpdate();
}

void AudiobookActivity::restoreLastBook() {
  std::string data;
  if(!Storage.readFileToString("AUDIO",LAST_BOOK,4096,data))return;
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
}
void AudiobookActivity::restoreAudioOutput() {
  auto prefs=readAudioPreferences();
  if(prefs.startup==StartupOutput::Speaker)return;
  if(prefs.known&&prefs.address.empty())return;
  if(!findSavedHeadphone(prefs))return;
  // Legacy saved-device lists are not proof of last output. Ask once rather
  // than automatically routing sound to a historical peer.
  if(prefs.known&&prefs.startup==StartupOutput::Reconnect){
    connectStartupHeadphones(prefs.address,prefs.name);return;
  }
  auto prompt=makeUniqueNoThrow<ConfirmationActivity>(renderer,mappedInput,"Reconnect headphones?",
      std::string("Last saved headset: ")+prefs.name,"Use speaker","Connect headphones",true);
  if(!prompt)return;
  startActivityForResult(std::move(prompt),[this,prefs](const ActivityResult& result){
    if(result.isCancelled){
      bt::selectLocalSpeaker(false);updateAudioOutput();return;
    }
    connectStartupHeadphones(prefs.address,prefs.name);
  });
}
void AudiobookActivity::connectStartupHeadphones(const std::string& address,const std::string& name) {
  const State previous=state.load();
  state=State::Loading;requestUpdateAndWait();
  const bool ok=bt::prepareHeadphoneMode()&&bt::connectHeadphones(address.c_str(),name.c_str());
  if(ok){
    {RenderLock lock(*this);outputName=name;}
    rememberAudioOutput(address.c_str(),name.c_str());
    LOG_INF("AUDIO","Startup headset reconnected");
  }else LOG_INF("AUDIO","Startup headset unavailable; playback remains paused");
  state=previous;
  updateAudioOutput();
  requestUpdate();
}

void AudiobookActivity::rememberLastBook() {
  JsonDocument doc;doc["path"]=path;
  if(!writeAudioJson(LAST_BOOK,doc))LOG_ERR("AUDIO","Last audiobook save failed");
}

void AudiobookActivity::loadBookMedia(CompressedAudio::Format format) {
  HalFile src;
  if(!Storage.openFileForRead("AUDIO",path,src))return;
  auto metadata=AudiobookMetadata::read(format,src.fileSize64(),[&](uint64_t at,uint8_t* dst,size_t n){
    return src.seek64(at)?src.read(dst,n):-1;
  });
  LOG_INF("AUDIO","Embedded cover: bytes=%u format=%u",static_cast<unsigned>(metadata.coverBytes),static_cast<unsigned>(metadata.cover));
  HalMemory::PsramBuffer pixels, grayPixels;
  uint16_t width=0,height=0;
  // Decode only when opening a book, never on the playback or render task.
  // Stream embedded art through the existing bounded image converters.
  constexpr char imagePath[]="/.crosspoint/audiobooks/.cover-source.tmp";
  constexpr char bmpPath[]="/.crosspoint/audiobooks/.cover-bitmap.tmp";
  if(metadata.coverBytes&&Storage.ensureDirectoryExists(PROGRESS_DIR)){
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
    HalFile input,output;
    bool converted=false;
    if(copied&&Storage.openFileForRead("AUDIO",imagePath,input)&&Storage.openFileForWrite("AUDIO",bmpPath,output)){
      constexpr int coverSize=400;
      converted=metadata.cover==AudiobookMetadata::Cover::Jpeg
          ?JpegToBmpConverter::jpegFileToGray8BmpStreamLowMemory(input,output,coverSize,coverSize)
          :PngToBmpConverter::pngFileTo1BitBmpStreamWithSize(input,output,coverSize,coverSize,false);
      output.flush();converted=output.close()&&converted;
    }
    if(input)input.close();
    if(output)output.close();
    LOG_INF("AUDIO","Cover extraction copied=%d converted=%d",copied,converted);
    if(converted){
      HalFile file;
      if(Storage.openFileForRead("AUDIO",bmpPath,file)){
        Bitmap bmp(file);
        if(bmp.parseHeaders()==BmpReaderError::Ok&&bmp.getWidth()>0&&bmp.getWidth()<=400&&
           bmp.getHeight()>0&&bmp.getHeight()<=400&&bmp.getRowBytes()>0&&bmp.getRowBytes()<=2048){
          width=bmp.getWidth();height=bmp.getHeight();
          const size_t stride=(width+7)/8;
          pixels=HalMemory::allocatePsram(stride*height);
          const size_t grayStride=(width+1)/2;
          if(bmp.getBpp()>=8) grayPixels=HalMemory::allocatePsram(grayStride*height);
          if(grayPixels) memset(grayPixels.get(),0,grayStride*height);
          auto row=HalMemory::allocatePsram(width+bmp.getRowBytes());
          if(pixels&&row){
            memset(pixels.get(),0,stride*height);
            for(int y=0;y<height;++y){
              if(bmp.readRowGray(y,row.get(),row.get()+width)!=BmpReaderError::Ok){pixels.reset();break;}
              for(int x=0;x<width;++x){
                if(row[x]<128)pixels[y*stride+x/8]|=0x80>>(x&7);
                if(grayPixels) grayPixels[y*grayStride+x/2]|=((255-row[x]+8)/17)<<((x&1)?0:4);
              }
            }
          }else pixels.reset();
        }
      }
    }
    Storage.remove(imagePath);Storage.remove(bmpPath);
  }
  if(src)src.close();
  {
    RenderLock lock(*this);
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
    props.radius=primary?static_cast<uint8_t>(std::min<int>(32,r.height/2)):theme.controlRadius;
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


  control(slot(library,1,2),outputUnresponsive.load()?"Bluetooth unresponsive - Recover":out==2?(outputName.empty()?"Bluetooth connected":outputName.c_str()):out==1?"Bluetooth disconnected":"Built-in speaker",AudioOutput,idle,false,nullptr,true);
  auto bar=[&](fui::Rect hit,unsigned fraction,fui::ActionId action,bool enabled){
    if(hit.empty())return;
    fui::Rect track{hit.x,static_cast<int16_t>(hit.y+hit.height/2-3),hit.width,6};
    screen.target().fill(track,fui::Paint::dither(fui::Color::LightGray),3);
    const int16_t filled=static_cast<int16_t>(int32_t(track.width)*fraction/1000);
    if(filled)screen.target().fill({track.x,track.y,filled,track.height},fui::Paint::solid(fui::Color::Black),3);
    if(enabled)screen.frame().hit(hit,action,0,fui::InputTouch|fui::InputDrag);
  };
  const auto speeds=screen.takeBottom(rowH+6,gap+6);
  const char* speedLabels[]={"1.0x","1.25x","1.5x","2.0x"};
  for(int i=0;i<4;++i){
    const auto r=slot(speeds,i,4,3);
    screen.target().fill(r,fui::Paint::solid(i==0?fui::Color::Black:fui::Color::White),3);
    screen.target().stroke(r,fui::Paint::solid(fui::Color::Black),2,3);
    auto style=theme.smallText;style.color=i==0?fui::Color::White:fui::Color::Black;
    centered(r,speedLabels[i],style);
  }
  const auto transport=screen.takeBottom(static_cast<int16_t>(rowH+14),gap+6);
  control(slot(transport,0,5),nullptr,PrevChapter,ready&&nch&&pos>0,false,PREV_ICON,true);
  control(slot(transport,1,5),"-30s",Back30,ready&&pos>0,false,nullptr,true);
  control(slot(transport,2,5),nullptr,PlayPause,ready&&out!=1,true,st==State::Playing?PAUSE_ICON:PLAY_ICON);
  control(slot(transport,3,5),"+30s",Forward30,ready&&pos<end,false,nullptr,true);
  control(slot(transport,4,5),nullptr,NextChapter,ready&&ch<nch,false,NEXT_ICON,true);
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
      if(coverGrayPixels) renderer.drawGrayPhoto(coverGrayPixels.get(),coverWidth,coverHeight,rect.x,rect.y,rect.width,rect.height);
#endif
    }else{
      GUI.drawCoverPlaceholder(renderer,Rect{rect.x,rect.y,rect.width,rect.height});
    }
  }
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
  const bool unresponsive=bt::headphoneUnresponsive();
  const unsigned next=!bt::headphoneSelected()?0:bt::headphoneConnected()?2:1;
  if(next!=outputState.load()||unresponsive!=outputUnresponsive.load()){
    outputUnresponsive=unresponsive;
    outputState=next;
    if(next==1&&state==State::Playing)pause();
    requestUpdate();
  }
}

namespace {
// Only the audiobook picker needs to service an active media session.
class AudioLibraryPicker final : public FileBrowserActivity {
 public:
  AudioLibraryPicker(GfxRenderer& renderer,MappedInputManager& input,AudiobookActivity& player)
      :FileBrowserActivity(renderer,input,"/",Mode::PickAudio),player(player){}
  void loop() override {
    player.controlCenterTick();
    FileBrowserActivity::loop();
  }
  bool preventAutoSleep() override { return player.preventAutoSleep(); }
  int controlCenterVolume() const override { return player.controlCenterVolume(); }
  void setControlCenterVolume(uint8_t value) override { player.setControlCenterVolume(value); }
  void controlCenterTick() override { player.controlCenterTick(); }
  void controlCenterClosed() override { player.controlCenterClosed(); }
 private:
  AudiobookActivity& player;
};

class AudioChapterPicker final : public UiListActivity {
 public:
  AudioChapterPicker(GfxRenderer& renderer,MappedInputManager& input,AudiobookActivity& player,
                     const HalAudio& audio,unsigned current)
      :UiListActivity("AudioChapters",renderer,input),player(player),audio(audio),page(current?(current-1)/PageSize:0){}
  // This list is part of the player session. The activity stack keeps the
  // parent alive; service its control task even when its screen is hidden.
  void loop() override {
    player.controlCenterTick();
    UiListActivity::loop();
  }
  bool preventAutoSleep() override { return player.preventAutoSleep(); }
  int controlCenterVolume() const override { return player.controlCenterVolume(); }
  void setControlCenterVolume(uint8_t value) override { player.setControlCenterVolume(value); }
  void controlCenterTick() override { player.controlCenterTick(); }
  void controlCenterClosed() override { player.controlCenterClosed(); }
 private:
  static constexpr unsigned PageSize=12;
  AudiobookActivity& player;
  const HalAudio& audio;
  unsigned page=0;
  fui::ListItem items[PageSize+2]{};
  char labels[PageSize][24]{},times[PageSize][24]{};
  const char* headerTitle() const override{return "Audiobook chapters";}
  unsigned visible() const{return std::min<unsigned>(PageSize,static_cast<unsigned>(audio.chapterCount())-page*PageSize);}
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
  servicePlayback(false);
  updateChapter();
  auto picker=makeUniqueNoThrow<AudioChapterPicker>(renderer,mappedInput,*this,audio,chapter.load());
  if(!picker)return;
  startActivityForResult(std::move(picker),[this](const ActivityResult& result){
    // The stream may have advanced or failed while the list was open.
    // Dismissing the list never restarts a session or clears a failure.
    servicePlayback(false);
    updateChapter();
    if(!result.isCancelled)if(const auto* chosen=std::get_if<IntervalResult>(&result.data)){
      const unsigned current=chapter.load();
      if(!current||chosen->value!=audio.chapterMs(current-1))seekTo(chosen->value);
    }
  });
}

void AudiobookActivity::chooseAudioOutput() {
  servicePlayback(false);
  auto picker=makeUniqueNoThrow<HeadphoneActivity>(renderer,mappedInput,*this);
  if(!picker)return;
  startActivityForResult(std::move(picker),[this](const ActivityResult& result){
    {
      RenderLock lock(*this);
      if(auto* name=std::get_if<KeyboardResult>(&result.data))outputName=name->text;
      else if(!bt::headphoneSelected())outputName.clear();
    }
    servicePlayback(false);
  });
}

void AudiobookActivity::browse() {
  servicePlayback(false);
  auto picker=makeUniqueNoThrow<AudioLibraryPicker>(renderer,mappedInput,*this);
  if(!picker)return;
  startActivityForResult(std::move(picker),[this](const ActivityResult& result){
    servicePlayback(false);
    if(result.isCancelled)return;
    if(auto* selected=std::get_if<FilePathResult>(&result.data)){
      if(selected->path!=path||!duration.load())openBook(selected->path);
    }
  });
}

void AudiobookActivity::openBook(const std::string& selected) {
  pause();
  audio.stop();
  {
    RenderLock lock(*this);
    path=selected;
    title=path.substr(path.find_last_of('/')+1);
    const auto dot=title.find_last_of('.');if(dot!=std::string::npos)title.resize(dot);
    author.clear();narrator.clear();coverPixels.reset();coverGrayPixels.reset();coverWidth=coverHeight=0;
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
  loadBookMedia(format);
  duration=audio.bookDurationMs();chapters=audio.chapterCount();
  loadProgress();updateChapter();rememberLastBook();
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
    if(bt::headphoneConnected()){
      LOG_INF("AUDIO","Bluetooth playback health probes: %s",playbackHealthProbesEnabled()?"ON":"OFF (diagnostic)");
      rememberAudioOutput(bt::audioBus().headphonePeerAddress,outputName.c_str());
    }
    else if(!bt::headphoneSelected())rememberAudioOutput();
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
  app.clearTapFlash();
  if(i==ChapterPicker){chooseChapter();return;}
  if(i==Library){browse();return;}
  if(i==AudioOutput){chooseAudioOutput();return;}
  if(duration.load()){
    if(state==State::Playing)position=audio.bookPositionMs();
    const auto pos=position.load();
    switch(i){
      case PlayPause: if(state==State::Playing)pause();else play();break;
      case Back30: seekTo(pos>30000?pos-30000:0);break;
      case Forward30: seekTo(static_cast<uint32_t>(std::min<uint64_t>(duration.load(),uint64_t(pos)+30000)));break;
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

void AudiobookActivity::setControlCenterVolume(uint8_t value) {
  volume=std::min<uint8_t>(100,value);
  audio.setVolume(volume.load());
}
void AudiobookActivity::controlCenterTick() { servicePlayback(false); }
void AudiobookActivity::controlCenterClosed() {
  if(state==State::Playing)position=audio.bookPositionMs();
  LOG_INF("AUDIO","Control center volume=%u%%",static_cast<unsigned>(volume.load()));
  saveProgress();
}
void AudiobookActivity::setPlaybackHealthProbes(bool enabled) {
  playbackHealthProbes=enabled;
  LOG_INF("AUDIO","Bluetooth playback health probes: %s",enabled?"ON":"OFF (diagnostic, events still monitored)");
}
void AudiobookActivity::servicePlayback(bool redraw) {
  bt::serviceHeadphoneHealth(state!=State::Playing||playbackHealthProbesEnabled());
  updateAudioOutput();
  if(state==State::Playing){
    const auto now=millis();
    if(!audio.isPlaying()){
      bool ok=audio.playbackSucceeded();position=audio.pauseBook();
      if(ok)position=duration.load();
      state=ok?State::Finished:State::Failed;updateChapter();saveProgress();requestUpdate();
    }else{
      position=audio.bookPositionMs();
      if(now-lastUpdate>=5000){lastUpdate=now;updateChapter();if(redraw)requestUpdate();}
      if(now-lastSave>=30000){lastSave=now;saveProgress();}
    }
  }
}

void AudiobookActivity::loop() {
  if(restorePending){restorePending=false;restoreLastBook();if(duration.load())restoreAudioOutput();return;}
  servicePlayback(true);
  if(mappedInput.wasReleased(MappedInputManager::Button::Back)){finish();return;}
  if(mappedInput.wasReleased(MappedInputManager::Button::Confirm)){activateIndex(PlayPause);return;}
  if(mappedInput.wasReleased(MappedInputManager::Button::Left)){activateIndex(Back30);return;}
  if(mappedInput.wasReleased(MappedInputManager::Button::Right)){activateIndex(Forward30);return;}
  const auto touch=routeTouch(mappedInput,false,true);
  if(touch&&touch.snap.touchReleased){
    if(touch.event.action==ACTION_CONTROL)activateIndex(touch.event.value);
    else if(state!=State::Loading&&touch.event.dragPermille>=0){
      const unsigned fraction=std::clamp<int>(touch.event.dragPermille,0,1000);
      if(touch.event.action==ACTION_SEEK&&duration.load())
        seekTo(static_cast<uint32_t>(uint64_t(duration.load())*fraction/1000));
      requestUpdate();
    }
  }
}

void AudiobookActivity::prepareForSleep(){pause();audio.stop();bt::selectLocalSpeaker(false);}
void AudiobookActivity::onExit(){closeRouting();pause();audio.stop();bt::selectLocalSpeaker(false);Activity::onExit();}
#endif
