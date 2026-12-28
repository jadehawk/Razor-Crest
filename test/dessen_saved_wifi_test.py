"""Host-side regression test of the Dessen saved-network state machine.

No ESP firmware is built. Compile the production methods against a small fake
Arduino Wi-Fi and credential-store interface, and drive the clock explicitly.
Run: python test/dessen_saved_wifi_test.py
"""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "src/activities/plugins/CrosspointServices.cpp"
HEADER = SOURCE.with_suffix(".h")

FAKES = r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <iostream>
using std::string;
constexpr int WL_CONNECTED=3, WL_NO_SSID_AVAIL=1, WL_CONNECT_FAILED=4, WL_DISCONNECTED=6;
constexpr int WIFI_STA=1, WIFI_MODE_STA=1, WIFI_OFF=0, WIFI_ALL_CHANNEL_SCAN=1, WIFI_CONNECT_AP_BY_SIGNAL=1;
constexpr int WIFI_SCAN_RUNNING=-1, WIFI_SCAN_FAILED=-2;
constexpr int DSN_ERR_IO=-2, DSN_ERR_UNAVAILABLE=-4, ESP_OK=0;
namespace dessen { constexpr int kPending=0x7fffffff; }
#define LOG_INF(...) ((void)0)
#define LOG_ERR(...) ((void)0)
unsigned long clockMs=0;
unsigned long millis(){return clockMs;}
void delay(unsigned long ms){clockMs+=ms;}
struct Credential {string ssid,password;};
struct Store {
  std::vector<Credential> saved;
  string last;
  void loadFromFile(){}
  size_t getCredentialCount(){return saved.size();}
  std::optional<Credential> findCredential(const string& s){
    for(const auto& c:saved) if(c.ssid==s) return c;
    return {};
  }
  bool hasSavedCredential(const string& s){return findCredential(s).has_value();}
  string getLastConnectedSsid(){return last;}
  void setLastConnectedSsid(const string& s){last=s;}
  std::optional<string> getSsidAt(size_t i){if(i<saved.size())return saved[i].ssid;return {};}
} WIFI_STORE;
struct FakeWifi {
  int state=WL_DISCONNECTED, radio=WIFI_OFF, scanResult=WIFI_SCAN_RUNNING;
  bool automatic=true, scanning=false, resetBeforeBegin=true;
  int scanCount=0, deleteCount=0, disconnectCount=0;
  string current;
  std::vector<string> attempts;
  std::vector<std::pair<string,int>> visible;
  int status(){return state;}
  void persistent(bool){}
  bool getAutoReconnect(){return automatic;}
  void setAutoReconnect(bool v){automatic=v;}
  int getMode(){return radio;}
  bool mode(int m){radio=m; if(!m){state=WL_DISCONNECTED;resetBeforeBegin=true;}return true;}
  void disconnect(bool off=false,bool erase=false){
    assert(radio!=WIFI_OFF);
    ++disconnectCount;
    if(off){radio=WIFI_OFF;resetBeforeBegin=true;}
    state=WL_DISCONNECTED;
  }
  void setScanMethod(int){}
  void setSortMethod(int){}
  int begin(const char* s,const char*){
    assert(resetBeforeBegin && radio==WIFI_STA && !automatic);
    resetBeforeBegin=false;current=s;attempts.emplace_back(s);state=WL_DISCONNECTED;return state;
  }
  int scanNetworks(bool async){assert(async&&!automatic);scanning=true;++scanCount;return WIFI_SCAN_RUNNING;}
  int scanComplete(){return scanResult;}
  void scanDelete(){++deleteCount;scanning=false;}
  string SSID(){return current;}
  string SSID(int i){return visible.at(i).first;}
  int32_t RSSI(int i){return visible.at(i).second;}
} WiFi;
int reconnectCount=0;
int esp_wifi_connect(){++reconnectCount; WiFi.state=WL_DISCONNECTED; return ESP_OK;}
void esp_wifi_scan_stop(){WiFi.scanning=false;}
namespace MetalioWifiDiagnostics { void snapshot(const char*){} }
'''

TESTS = r'''
void reset(){
  WiFi=FakeWifi{};
  WIFI_STORE=Store{};
  WIFI_STORE.saved={{"old","x"},{"weak","y"},{"strong","z"}};
  WIFI_STORE.last="old";
  clockMs=0;
  reconnectCount=0;
}
void scanAfterFailure(CrosspointServices& s){
  assert(s.startSavedWifi()==dessen::kPending);
  assert(WiFi.attempts==std::vector<string>{"old"});
  WiFi.state=WL_NO_SSID_AVAIL;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  assert(s.pollSavedWifi()==dessen::kPending && !WiFi.scanning && reconnectCount==1);
  WiFi.state=WL_NO_SSID_AVAIL;
  assert(s.pollSavedWifi()==dessen::kPending && !WiFi.scanning);
  clockMs+=SAVED_WIFI_ATTEMPT_MS;
#endif
  assert(s.pollSavedWifi()==dessen::kPending && WiFi.scanning);
}
int main(){
  reset();
  { CrosspointServices s; WiFi.state=WL_CONNECTED;
    assert(s.startSavedWifi()==0 && WiFi.attempts.empty()); }
  reset();
  { CrosspointServices s; assert(s.startSavedWifi()==dessen::kPending);
    WiFi.state=WL_CONNECTED; assert(s.pollSavedWifi()==0);
    assert(WIFI_STORE.last=="old" && WiFi.automatic && WiFi.scanCount==0 && WiFi.disconnectCount==0); }
  reset();
  { CrosspointServices s; WiFi.radio=WIFI_STA; WiFi.resetBeforeBegin=false;
    assert(s.startSavedWifi()==dessen::kPending && WiFi.disconnectCount==1);
    WiFi.state=WL_CONNECTED; assert(s.pollSavedWifi()==0); }
  reset();
  { CrosspointServices s; scanAfterFailure(s);
    WiFi.visible={{"weak",-80},{"unsaved",-5},{"strong",-50},{"strong",-30},{"old",-10}};
    WiFi.scanResult=5;
    assert(s.pollSavedWifi()==dessen::kPending && !WiFi.scanning);
    assert(WiFi.attempts.back()=="strong");
    WiFi.state=WL_CONNECT_FAILED;
    assert(s.pollSavedWifi()==dessen::kPending && WiFi.attempts.back()=="weak");
    WiFi.state=WL_CONNECTED;
    assert(s.pollSavedWifi()==0 && WIFI_STORE.last=="weak" && WiFi.automatic);
    assert(WiFi.attempts.size()==3 && WiFi.scanCount==1); }
  reset();
  { CrosspointServices s; scanAfterFailure(s);
    WiFi.visible={{"unsaved",-1},{"old",-10}}; WiFi.scanResult=2;
    assert(s.pollSavedWifi()==DSN_ERR_IO && WiFi.radio==WIFI_OFF && !WiFi.scanning);
    assert(WIFI_STORE.last=="old" && WiFi.automatic);
    assert(s.startSavedWifi()==dessen::kPending && WiFi.attempts.size()==2);
    s.finishSavedWifi(false); assert(WiFi.radio==WIFI_OFF); }
  reset();
  { CrosspointServices s; assert(s.startSavedWifi()==dessen::kPending);
    clockMs+=SAVED_WIFI_ATTEMPT_MS; assert(s.pollSavedWifi()==dessen::kPending);
    clockMs+=SAVED_WIFI_SCAN_MS; assert(s.pollSavedWifi()==DSN_ERR_IO);
    assert(WiFi.radio==WIFI_OFF && !WiFi.scanning && WiFi.automatic); }
  reset();
  { CrosspointServices s; scanAfterFailure(s);
    s.finishSavedWifi(false); assert(!WiFi.scanning && WiFi.radio==WIFI_OFF && WiFi.automatic); }
  reset();
  { CrosspointServices s; scanAfterFailure(s);
    clockMs+=SAVED_WIFI_TOTAL_MS;
    assert(s.pollSavedWifi()==DSN_ERR_IO && WiFi.radio==WIFI_OFF && !WiFi.scanning); }
  reset();
  { CrosspointServices s; WIFI_STORE.saved.clear();
    assert(s.startSavedWifi()==DSN_ERR_UNAVAILABLE && WiFi.attempts.empty()); }
  reset();
  { CrosspointServices s;
    assert(!s.requestWifiPicker());
    s.interactiveWifi_=true;
    assert(s.requestWifiPicker() && s.takeWifiPickerRequest());
    assert(!s.requestWifiPicker() && !s.takeWifiPickerRequest());
    WiFi.state=WL_CONNECTED;
    assert(!s.wifiPickerFinished(true) && s.done_ && s.result_==0); }
  reset();
  { CrosspointServices s; s.interactiveWifi_=true;
    s.networkCancelled_=true;
    assert(!s.requestWifiPicker() && !s.takeWifiPickerRequest()); }
  reset();
  { CrosspointServices s; s.interactiveWifi_=true;
    assert(s.requestWifiPicker() && s.takeWifiPickerRequest());
    assert(!s.wifiPickerFinished(false) && s.done_ && s.result_==DSN_ERR_IO); }
#if !defined(BOARD_HAS_PSRAM) || FREEINK_DEVICE_METALIO_EINK4_PLUS
  reset();
  { CrosspointServices s; s.interactiveWifi_=true; s.networkDetached_=true;
    assert(s.requestWifiPicker() && s.takeWifiPickerRequest());
    WiFi.state=WL_CONNECTED;
    assert(s.wifiPickerFinished(true) && !s.done_ && s.radioOwned_ && !s.interactiveWifi_); }
  reset();
  { CrosspointServices s; s.interactiveWifi_=true; s.networkDetached_=true;
    assert(s.requestWifiPicker() && s.takeWifiPickerRequest());
    assert(!s.wifiPickerFinished(false) && s.done_ && !s.radioOwned_ && s.result_==DSN_ERR_IO); }
#endif
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  reset();
  { CrosspointServices s;
    assert(s.startSavedWifi()==dessen::kPending);
    WiFi.state=WL_NO_SSID_AVAIL;
    assert(s.pollSavedWifi()==dessen::kPending && reconnectCount==1);
    WiFi.state=WL_CONNECTED;
    assert(s.pollSavedWifi()==0 && !WiFi.scanning && reconnectCount==1);
  }
  reset();
  { CrosspointServices s;
    assert(!s.prepareWifiRestart(false));
    s.pending_=CrosspointServices::Op::Net;assert(!s.prepareWifiRestart(true));
    s.pending_=CrosspointServices::Op::WifiStart;
    s.permissions_.allowed=false;assert(!s.prepareWifiRestart(false));
    s.permissions_.allowed=true;s.networkCancelled_=true;assert(!s.prepareWifiRestart(false));
    s.networkCancelled_=false;s.wifiPhase_=CrosspointServices::WifiPhase::Connecting;
    assert(!s.prepareWifiRestart(true));
    s.wifiPhase_=CrosspointServices::WifiPhase::Idle;
    WiFi.state=WL_CONNECTED;assert(!s.prepareWifiRestart(false));
    WiFi.state=WL_DISCONNECTED;
    assert(s.prepareWifiRestart(false)&&!s.interactiveWifi_);
    s.pending_=CrosspointServices::Op::WifiConnecting;
    assert(s.prepareWifiRestart(true)&&s.interactiveWifi_&&s.pending_==CrosspointServices::Op::WifiStart);
    s.networkDetached_=true;assert(!s.prepareWifiRestart(true)); }
#endif
  std::cout<<"Saved Wi-Fi and interactive picker regression scenarios passed\n";
}
'''

def main():
    src = SOURCE.read_text(encoding="utf-8")
    hdr = HEADER.read_text(encoding="utf-8")
    methods = src.split("// One nonblocking connection state machine", 1)[1]
    methods = "namespace {" + methods.split("namespace {", 1)[1].split("#if !defined(BOARD_HAS_PSRAM) || FREEINK_DEVICE_METALIO_EINK4_PLUS", 1)[0]
    fields = hdr.split("  enum class WifiPhase", 1)[1].split("#if !defined(BOARD_HAS_PSRAM) || FREEINK_DEVICE_METALIO_EINK4_PLUS", 1)[0]
    declaration = "struct CrosspointServices {\n  enum class WifiPhase" + fields + r"""
    std::atomic<bool> networkCancelled_{false};
    bool done_=false,networkDetached_=false,radioOwned_=false;
    enum class Op { None, WifiStart, WifiConnecting, Net };
    Op pending_=Op::None;
    struct Perm { bool allowed=true; bool allowsHandoff() const{return allowed;} } permissions_;
    bool wifiJoinPending() const;
    bool prepareWifiRestart(bool retryFromPicker);
    void claimWifiPickerRadio();
    int result_=0;
    bool takeWifiPickerRequest();
    bool wifiPickerFinished(bool connected);
    void releaseNetworkRadio(){radioOwned_=false;}
    void completeSuspendedNetwork(){releaseNetworkRadio();done_=true;}
    void failNetwork(){result_=DSN_ERR_IO;done_=true;}
    };
    """
    picker=src.split("bool CrosspointServices::requestWifiPicker()",1)[1].split("int CrosspointServices::kosyncAccount",1)[0]
    methods += "bool CrosspointServices::requestWifiPicker()" + picker
    with tempfile.TemporaryDirectory() as tmp:
        cpp = Path(tmp) / "saved_wifi.cpp"
        exe = Path(tmp) / ("saved_wifi.exe" if os.name == "nt" else "saved_wifi")
        cpp.write_text(FAKES + declaration + methods + TESTS, encoding="utf-8")
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O0", str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O0", "-DBOARD_HAS_PSRAM", str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O0", "-DBOARD_HAS_PSRAM",
                        "-DFREEINK_DEVICE_METALIO_EINK4_PLUS=1", str(cpp), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)

if __name__ == "__main__":
    main()
