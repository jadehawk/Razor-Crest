"""Compile and link production diagnostic wrappers against a fake ESP-IDF."""
import subprocess
import tempfile
from pathlib import Path
root=Path(__file__).resolve().parents[1]
src=root/"src/network/MetalioWifiDiagnostics.cpp"
stub=r"""
#pragma once
#include <cstdint>
#include <cassert>
#include <cstdio>
#include <mutex>
#define FREEINK_DEVICE_METALIO_EINK4_PLUS 1
#define LOG_LEVEL 1
#ifdef ENABLE_SERIAL_LOG
#define LOG_INF(origin, ...) do {std::printf(__VA_ARGS__);std::puts("");}while(0)
#define LOG_ERR(origin, ...) LOG_INF(origin, __VA_ARGS__)
#else
#define LOG_INF(...) ((void)0)
#define LOG_ERR(...) ((void)0)
#endif
namespace BoardConfig { inline constexpr struct {int wifiMaxTxPower=60;} ACTIVE; }
constexpr int ESP_OK=0, ESP_ERR_NO_MEM=257;
constexpr uint8_t WIFI_PROTOCOL_11B=1,WIFI_PROTOCOL_11G=2,WIFI_PROTOCOL_11N=4;
using esp_err_t=int;
using esp_event_base_t=const char*;
using esp_event_handler_instance_t=void*;
using handler=void(*)(void*,esp_event_base_t,int32_t,void*);
inline const char WIFI_EVENT[]="wifi",IP_EVENT[]="ip";
constexpr int ESP_EVENT_ANY_ID=-1,IP_EVENT_STA_GOT_IP=0,IP_EVENT_STA_LOST_IP=1;
enum {WIFI_EVENT_STA_START,WIFI_EVENT_STA_STOP,WIFI_EVENT_SCAN_DONE,WIFI_EVENT_STA_CONNECTED,WIFI_EVENT_STA_DISCONNECTED};
enum wifi_mode_t{WIFI_MODE_NULL,WIFI_MODE_STA,WIFI_MODE_AP,WIFI_MODE_APSTA};
enum wifi_ps_type_t{WIFI_PS_NONE,WIFI_PS_MIN_MODEM};
enum wifi_interface_t{WIFI_IF_STA};
struct wifi_init_config_t{};struct wifi_config_t{char password[64];};
struct wifi_ap_record_t{int rssi;};
struct wifi_event_sta_connected_t{uint8_t channel;int authmode;};
struct wifi_event_sta_disconnected_t{uint8_t reason;};
inline handler wifiHandler=nullptr,ipHandler=nullptr;
inline int registers=0;
inline esp_err_t esp_event_handler_instance_register(esp_event_base_t b,int,handler h,void*,esp_event_handler_instance_t* i){++registers; (b==WIFI_EVENT?wifiHandler:ipHandler)=h;*i=&registers;return 0;}
inline const char* esp_err_to_name(int){return "fake";}
inline wifi_mode_t currentMode=WIFI_MODE_NULL;
inline uint8_t protocol=15;
inline wifi_ps_type_t ps=WIFI_PS_MIN_MODEM;
inline int8_t power=84;
inline int protocolWrites=0,powerWrites=0,psWrites=0;
inline bool started=false,joining=false,failProtocol=false,failMode=false,failStart=false,failInit=false,oomInit=false;
struct HalMemory {
  struct Stats {unsigned freeBytes,largestBlockBytes;};
  inline static Stats heap{96000,59380};
  static Stats getInternalHeap(){return heap;}
};
inline int esp_wifi_get_mode(wifi_mode_t* m){*m=currentMode;return 0;}
inline int esp_wifi_get_protocol(wifi_interface_t,uint8_t* p){*p=protocol;return 0;}
inline int esp_wifi_set_protocol(wifi_interface_t,uint8_t p){
  assert(!joining);++protocolWrites;
  if(failProtocol)return 106;
  protocol=p;return 0;
}
inline int esp_wifi_get_ps(wifi_ps_type_t* p){*p=ps;return 0;}
inline int esp_wifi_set_ps(wifi_ps_type_t p){assert(started);++psWrites;ps=p;return 0;}
inline int esp_wifi_get_max_tx_power(int8_t* p){*p=power;return 0;}
inline int esp_wifi_set_max_tx_power(int8_t p){assert(started);++powerWrites;power=p;return 0;}
inline int esp_wifi_sta_get_ap_info(wifi_ap_record_t*){return 0;}
struct FakeWiFi {int status(){return 6;}}; inline FakeWiFi WiFi;
namespace freeink::metalioplus{
inline std::mutex& outputMutex(){static std::mutex m;return m;}
inline uint16_t& outputLatch(){static uint16_t l=4096;return l;}
inline bool& audioRailUncertain(){static bool u=false;return u;}
constexpr int AUDIO_RAIL=4096,PIN_AMP_ENABLE=4;
}
struct AudiobookSession{
static AudiobookSession& instance(){static AudiobookSession a;return a;}
bool featureEnabled(){return true;}bool hasBook(){return false;}
bool playing=false;bool isPlaying(){return playing;}bool isRecovering(){return false;}bool hasPendingResume(){return false;}
};
extern "C" {int esp_wifi_init(const wifi_init_config_t*);int esp_wifi_set_mode(wifi_mode_t);int esp_wifi_start();int esp_wifi_set_config(wifi_interface_t,wifi_config_t*);int esp_wifi_connect();}
"""
driver=r"""
#include "stub.h"
#include <cassert>
int calls[5]={};
extern "C" {
int esp_wifi_init(const wifi_init_config_t* p){assert(p);++calls[0];return oomInit?ESP_ERR_NO_MEM:failInit?101:0;}
int esp_wifi_set_mode(wifi_mode_t mode){++calls[1];if(failMode)return 102;currentMode=mode;return 0;}
int esp_wifi_start(){++calls[2];if(failStart)return 103;if(currentMode!=WIFI_MODE_AP&&!failProtocol)assert(protocol==7);started=true;return 0;}
int esp_wifi_set_config(wifi_interface_t,wifi_config_t* p){assert(p);++calls[3];return 104;}
int esp_wifi_connect(){assert(started&&power==60&&ps==WIFI_PS_NONE);++calls[4];joining=true;return 105;}
}
"""
main=r"""
#include "stub.h"
#include "MetalioWifiDiagnostics.h"
#include <cassert>
#include <cstring>
extern int calls[5];
int main(){
wifi_init_config_t i{};wifi_config_t c{};std::strcpy(c.password,"secret-never-log");
// Known playback-time heap cannot call the real initializer.
HalMemory::heap={40688,25588};AudiobookSession::instance().playing=true;
assert(!MetalioWifiDiagnostics::canInitialize());
assert(std::strstr(MetalioWifiDiagnostics::initializationFailureMessage(),"Pause audiobook"));
assert(esp_wifi_init(&i)==ESP_ERR_NO_MEM&&calls[0]==0);
assert(!MetalioWifiDiagnostics::initializationNeedsRestart());
assert(!MetalioWifiDiagnostics::initializedThisBoot());
// Manual picker retry heap from log 14 remains permitted.
HalMemory::heap={77920,25588};assert(MetalioWifiDiagnostics::canInitialize());
HalMemory::heap={77000,25588};assert(!MetalioWifiDiagnostics::canInitialize(MetalioWifiDiagnostics::WORKER_RESERVE));
HalMemory::heap={96000,59380};AudiobookSession::instance().playing=false;
failInit=true;assert(esp_wifi_init(&i)==101);failInit=false;
assert(!MetalioWifiDiagnostics::initializedThisBoot());
assert(esp_wifi_init(&i)==0);
assert(MetalioWifiDiagnostics::initializedThisBoot());
failMode=true;assert(esp_wifi_set_mode(WIFI_MODE_STA)==102);assert(protocolWrites==0);failMode=false;
assert(esp_wifi_set_mode(WIFI_MODE_STA)==0);
assert(protocolWrites==1&&protocol==7&&!started);
failStart=true;assert(esp_wifi_start()==103);assert(!started&&powerWrites==0&&psWrites==0);failStart=false;
assert(esp_wifi_start()==0);
assert(protocolWrites==1&&powerWrites==1&&psWrites==1&&started);
assert(esp_wifi_set_config(WIFI_IF_STA,&c)==104);assert(esp_wifi_connect()==105);
assert(protocolWrites==1&&powerWrites==1&&psWrites==1);
assert(calls[0]==2&&calls[1]==2&&calls[2]==2&&calls[3]==1&&calls[4]==1);
// An AP-only startup still sets the cap but must not change STA protocol/PS.
joining=false;started=false;protocol=15;ps=WIFI_PS_MIN_MODEM;power=84;
assert(esp_wifi_set_mode(WIFI_MODE_AP)==0);assert(esp_wifi_start()==0);
assert(protocolWrites==1&&powerWrites==2&&psWrites==1&&protocol==15);
assert(esp_wifi_set_mode(WIFI_MODE_APSTA)==0);assert(protocolWrites==2&&protocol==7);
assert(esp_wifi_connect()==105);assert(psWrites==2);
// If pre-start protocol configuration is rejected, preserve driver results
// and report the mismatch; never try to reconfigure it inside connect().
joining=false;started=false;protocol=15;failProtocol=true;
assert(esp_wifi_set_mode(WIFI_MODE_STA)==0);assert(esp_wifi_start()==0);
assert(protocolWrites==4&&protocol==15);
assert(esp_wifi_connect()==105);assert(protocolWrites==4);
#ifdef ENABLE_SERIAL_LOG
assert(registers==2&&wifiHandler&&ipHandler);
wifi_event_sta_disconnected_t d{34};wifiHandler(nullptr,WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,&d);
ipHandler(nullptr,IP_EVENT,IP_EVENT_STA_GOT_IP,nullptr);
#else
assert(registers==0);
#endif
MetalioWifiDiagnostics::snapshot("test");
// If the actual driver fails allocation even with healthy heap, refuse any
// future initialization in this boot rather than leaking more driver memory.
oomInit=true;assert(esp_wifi_init(&i)==ESP_ERR_NO_MEM);assert(calls[0]==3);
oomInit=false;assert(MetalioWifiDiagnostics::initializationNeedsRestart());
assert(esp_wifi_init(&i)==ESP_ERR_NO_MEM&&calls[0]==3);
assert(std::strstr(MetalioWifiDiagnostics::initializationFailureMessage(),"Restart device"));

}
"""
with tempfile.TemporaryDirectory() as td:
    t=Path(td)
    (t/"stub.h").write_text(stub)
    for h in ("BoardConfig.h","Logging.h","HalMemory.h","MetalioEInk4PlusBoard.h","WiFi.h","esp_event.h","esp_wifi.h","activities/settings/AudiobookSession.h"):
        p=t/h;p.parent.mkdir(parents=True,exist_ok=True);p.write_text('#include "stub.h"\n')
    (t/"driver.cpp").write_text(driver);(t/"main.cpp").write_text(main)
    for logging in (True,False):
        exe=t/"test"
        cmd=["g++","-std=c++17","-Wall","-Wextra","-Werror","-pthread","-I",str(t),"-I",str(src.parent)]
        if logging:cmd+=["-DENABLE_SERIAL_LOG"]
        cmd += [str(src),str(t/"driver.cpp"),str(t/"main.cpp"),*["-Wl,--wrap=esp_wifi_"+s for s in ("init","set_mode","start","set_config","connect")],"-o",str(exe)]
        subprocess.run(cmd,check=True)
        out=subprocess.check_output([str(exe)],text=True)
        assert "secret-never-log" not in out
        if logging: assert "STA_DISCONNECTED reason=34" in out and "STA_GOT_IP" in out and "esp_wifi_connect -> fake (105)" in out and "protocol not 11b/g/n before join" in out
        else: assert not out
print("S31 Wi-Fi: synchronous protocol, power policy, AP/APSTA, error forwarding, diagnostics and silent mode passed")

# Asynchronous station callbacks must never mutate the Metalio radio protocol.
main_source=(root/"src/main.cpp").read_text(encoding="utf-8")
assert "esp_wifi_set_protocol(" not in main_source
