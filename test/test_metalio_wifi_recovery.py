"""Compile the production Metalio join checkpoint and restart decision on the host."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
NET = (ROOT / "src/activities/plugins/CrosspointServices.cpp").read_text()
APP = (ROOT / "src/activities/plugins/DessenAppActivity.cpp").read_text()

def block(source, start, end):
    return source[source.index(start):source.index(end, source.index(start))]

methods = block(NET, "bool CrosspointServices::wifiJoinPending()", "\n#endif\n\nint CrosspointServices::kosyncAccount")
methods += block(NET, "bool CrosspointServices::exportNetworkRequest(", "void CrosspointServices::releaseNetworkRadio()")
methods += block(NET, "void CrosspointServices::completeSuspendedNetwork()", "void CrosspointServices::cancelSuspendedNetwork()")
methods += block(APP, "bool DessenAppActivity::recoverWifiJoin(", "\n#endif\n#else")

code = r"""
#include <cassert>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <cstdio>
#define FREEINK_DEVICE_METALIO_EINK4_PLUS 1
#define LOG_INF(...) ((void)0)
template<class T> std::unique_ptr<T> makeUniqueNoThrow(size_t n) { return std::make_unique<T>(n); }
constexpr int WL_CONNECTED=3, DSN_ERR_IO=-2;
struct { int state=0; int status(){return state;} } WiFi;
struct CrosspointServices {
  enum class Op { None, WifiStart, WifiConnecting, Net, NetBatch, Fetch };
  enum class WifiPhase { Idle, Connecting };
  Op pending_=Op::None;
  WifiPhase wifiPhase_=WifiPhase::Idle;
  bool done_=false, networkDetached_=false, interactiveWifi_=false, radioOwned_=true;
  std::atomic<bool> networkCancelled_{false};
  struct { bool allow=true; bool allowsHandoff() const{return allow;} } permissions_;
  static constexpr uint32_t MAX_NETWORK_REQUEST=1024+8192+256+24;
  std::unique_ptr<uint8_t[]> detachedBody_;
  const uint8_t* body_=nullptr;
  uint8_t* out_=nullptr;
  int result_=0, releases=0;
  bool wifiJoinPending() const;
  bool connectedHttpWork() const;
  bool prepareWifiRestart(bool);
  void claimWifiPickerRadio();
  bool exportNetworkRequest(std::unique_ptr<uint8_t[]>&, uint32_t&) const;
  bool importNetworkRequest(const uint8_t*,uint32_t,uint32_t);
  void releaseNetworkRadio(){++releases;radioOwned_=false;}
  void completeSuspendedNetwork();
};
struct AudiobookSession {
  bool playing=false,recovering=false,pending=false;
  static AudiobookSession& instance(){static AudiobookSession s;return s;}
  bool isPlaying(){return playing;}
  bool isRecovering(){return recovering;}
  bool hasPendingResume(){return pending;}
  void prepareForNetwork(){}
};
struct HalMemory {
  struct Stats{unsigned freeBytes,largestBlockBytes;};
  inline static Stats heap{110000,65000};
  static Stats getInternalHeap(){return heap;}
};
struct DessenAppActivity {
  bool suspended=false,memory=true;
  CrosspointServices* services=nullptr;
  unsigned restarts=0;
  bool recoverWifiJoin(bool);
  bool suspendNetwork(){++restarts;suspended=true;return true;}
};
""" + methods + r"""
int main(){
  using Op=CrosspointServices::Op;
  CrosspointServices s;
  s.pending_=Op::WifiStart;
  std::unique_ptr<uint8_t[]> bytes;uint32_t len=0;
  assert(!s.exportNetworkRequest(bytes,len)); // not detached
  s.networkDetached_=true;s.interactiveWifi_=true;
  assert(s.exportNetworkRequest(bytes,len)&&len==20);
  CrosspointServices resumed;
  assert(resumed.importNetworkRequest(bytes.get(),len,1024));
  assert(resumed.networkDetached_&&resumed.pending_==Op::WifiStart&&resumed.interactiveWifi_);
  assert(!resumed.prepareWifiRestart(true)); // no repeated recovery on the retry boot
  resumed.permissions_.allow=false;
  assert(!resumed.importNetworkRequest(bytes.get(),len,1024));
  resumed.permissions_.allow=true;
  assert(!resumed.importNetworkRequest(bytes.get(),len-1,1024));
  uint32_t invalid=1;
  memcpy(bytes.get()+4,&invalid,4);
  assert(!resumed.importNetworkRequest(bytes.get(),len,1024));
  s.pending_=Op::Net;assert(!s.exportNetworkRequest(bytes,len)); // no HTTP replay
  WiFi.state=WL_CONNECTED;resumed.result_=0;resumed.completeSuspendedNetwork();
  assert(resumed.done_&&resumed.radioOwned_&&resumed.releases==0);
  resumed.result_=DSN_ERR_IO;resumed.completeSuspendedNetwork();
  assert(resumed.releases==1&&!resumed.radioOwned_);

  CrosspointServices live;
  WiFi.state=WL_CONNECTED;
  live.pending_=Op::Net;assert(live.connectedHttpWork());
  live.pending_=Op::NetBatch;assert(live.connectedHttpWork());
  live.networkDetached_=true;assert(!live.connectedHttpWork());live.networkDetached_=false;
  live.done_=true;assert(!live.connectedHttpWork());live.done_=false;
  live.wifiPhase_=CrosspointServices::WifiPhase::Connecting;assert(!live.connectedHttpWork());
  live.wifiPhase_=CrosspointServices::WifiPhase::Idle;
  WiFi.state=0;assert(!live.connectedHttpWork());WiFi.state=WL_CONNECTED;
  live.pending_=Op::Fetch;assert(!live.connectedHttpWork());
  live.pending_=Op::WifiStart;assert(!live.connectedHttpWork());
  // Existing connection is not a new join, even under pressure.
  WiFi.state=WL_CONNECTED;live.radioOwned_=false;
  assert(!live.wifiJoinPending()&&!live.prepareWifiRestart(false));
  live.claimWifiPickerRadio();assert(!live.radioOwned_);
  WiFi.state=0;live.claimWifiPickerRadio();assert(live.radioOwned_);
  DessenAppActivity activity;activity.services=&live;
  assert(!activity.recoverWifiJoin(false)); // healthy first attempt
  auto& audio=AudiobookSession::instance();audio.playing=true;
  assert(!activity.recoverWifiJoin(true));
  audio.playing=false;audio.recovering=true;assert(!activity.recoverWifiJoin(true));
  audio.recovering=false;audio.pending=true;assert(!activity.recoverWifiJoin(true));audio.pending=false;
  live.permissions_.allow=false;assert(!activity.recoverWifiJoin(true));live.permissions_.allow=true;
  assert(activity.recoverWifiJoin(true)); // failed first join, despite healthy heap
  assert(!activity.recoverWifiJoin(true)&&activity.restarts==1);
  DessenAppActivity low;low.services=&live;HalMemory::heap={61816,25588};
  assert(low.recoverWifiJoin(false)&&low.restarts==1);
  std::puts("Metalio join checkpoint, permission, active audio, one-shot retry and radio retention passed");
}
"""

# Ensure the restored connection stays owned until plugin exit.
restore = block(APP, "bool DessenAppActivity::restoreWifiContinuation()", "bool DessenAppActivity::recoverWifiJoin(")
assert "restoreContinuation()" in restore and "retainRestoredWifi" not in restore
assert "if (services) services->releaseNetworkRadio();" in APP
assert "if (WiFi.status() == WL_CONNECTED) return 0;" in NET
assert "silentRestart" not in restore
assert "if (recoverWifiJoin(true))" in APP
work = block(APP, "bool DessenAppActivity::startNetworkWork()", "bool DessenAppActivity::loadApp()")
assert work.index("services->standaloneWifiWork()") < work.index("xTaskCreate(")
assert "networkOnLoop = true;" in work
assert work.index("services->connectedHttpWork()") < work.index("xTaskCreate(")
assert "HttpDownloader::MIN_TLS_FREE_HEAP + MetalioWifiDiagnostics::WORKER_RESERVE" in work
assert "HttpDownloader::MIN_TLS_MAX_ALLOC_PSRAM + MetalioWifiDiagnostics::WORKER_RESERVE" in work
loop = block(APP, "void DessenAppActivity::loop()", "void DessenAppActivity::render(")
assert "networkOnLoop && !networkDone.load" in loop and "services->serviceAsyncWork()" in loop
assert "networkOnLoop = false;" in loop
assert "mappedInput.update(true)" in loop and "services->serviceAsyncWork(pollAbort)" in loop
assert "executeNetBatch(shouldAbort)" in NET and "onData, &networkCancelled_, abort" in NET
jpeg = (ROOT / "lib/JpegToBmpConverter/JpegToBmpConverter.cpp").read_text()
thumbnail = jpeg.split("bool JpegToBmpConverter::jpegFileToGray8BmpStreamWithSize", 1)[1]
assert "#if FREEINK_DEVICE_METALIO_EINK4_PLUS" in thumbnail
assert "ESP.getFreeHeap() < MIN_FREE_HEAP" in thumbnail
assert "false, true, false, true, true" in thumbnail and "false, true, false, false, true" in thumbnail
stop = block(APP, "void DessenAppActivity::stopNetworkWork()", "void DessenAppActivity::runNetworkWork(")
assert stop.index("services->cancelNetwork()") < stop.index("services->serviceAsyncWork()") < stop.index("while (!networkDone.load")
hdr = (ROOT / "src/activities/plugins/CrosspointServices.h").read_text()
standalone = block(hdr, "bool standaloneWifiWork() const", "bool wifiJoinPending() const")
assert "Op::WifiStart" in standalone and "Op::WifiConnecting" in standalone and "Op::Net" not in standalone
picker = (ROOT / "src/activities/network/WifiSelectionActivity.cpp").read_text()
check = block(picker, "void WifiSelectionActivity::checkConnectionStatus()", "void WifiSelectionActivity::loop()")
assert check.index("millis() - connectionStartTime < noApGrace") < check.index("status == WL_CONNECT_FAILED || status == WL_NO_SSID_AVAIL")
assert "shortAutoAttempt ? AUTO_CONNECTION_TIMEOUT_MS : CONNECTION_TIMEOUT_MS" in check

# Check the complete source lexically, including code outside the extracted methods.
for source in ("src/activities/plugins/DessenAppActivity.cpp", "src/activities/plugins/CrosspointServices.cpp"):
    subprocess.run(["g++", "-x", "c++", "-fpreprocessed", "-E", "-Werror",
                    str(ROOT / source), "-o", "/dev/null"], check=True)

with tempfile.TemporaryDirectory() as directory:
    cpp = Path(directory) / "test.cpp"
    exe = Path(directory) / "test"
    cpp.write_text(code)
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)
