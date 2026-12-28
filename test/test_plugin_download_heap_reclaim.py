"""Source-contract checks for X3 plugin download heap recovery.

The firmware runtime is not built by this test. It checks that cleanup occurs
only after the download screen has replaced the browsing UI, and that both the
installed-plugin picker and catalog page can still be rebuilt afterward.
"""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CATALOG = (ROOT / "src/activities/plugins/PluginCatalogActivity.cpp").read_text(encoding="utf-8")
HTTP = (ROOT / "src/network/HttpDownloader.h").read_text(encoding="utf-8")


def function_source(name: str) -> str:
    start = CATALOG.index(f"void PluginCatalogActivity::{name}(")
    end = CATALOG.find("\nvoid PluginCatalogActivity::", start + 1)
    return CATALOG[start:end if end >= 0 else None]


class PluginDownloadHeapReclaimTests(unittest.TestCase):
    def test_reclaim_only_after_download_screen_handoff(self):
        source = function_source("downloadItem")
        handoff = source.index("requestUpdateAndWait();")
        plugins = source.index("std::vector<PluginRef>().swap(installedPlugins);")
        extensions = source.index("std::vector<InstalledExtension>().swap(installedExtensions);")
        transfer = source.index("downloadBundle(item)")
        self.assertLess(handoff, plugins)
        self.assertLess(handoff, extensions)
        self.assertLess(plugins, transfer)
        self.assertLess(extensions, transfer)

    def test_reclaim_is_logged_with_contiguous_block_measurements(self):
        source = function_source("downloadItem")
        self.assertIn("HalMemory::getInternalHeap()", source)
        self.assertIn("download picker reclaim: free=%u->%u max=%u->%u", source)
        self.assertIn("if (HalMemory::getPsramHeap().totalBytes == 0)", source)

    def test_details_drop_idle_tls_before_styled_layout(self):
        source = function_source("showItemDetails")
        self.assertIn("HalMemory::getPsramHeap().totalBytes == 0 && session", source)
        self.assertLess(source.index("session->end();"), source.index("makeUniqueNoThrow<DetailsActivity>"))
        self.assertIn("details TLS reclaim: free=%u->%u max=%u->%u", source)
        self.assertIn("#if FREEINK_DEVICE_METALIO_EINK4_PLUS", source)

    def test_cancelling_details_keeps_reusable_client(self):
        source = function_source("showItemDetails")
        self.assertIn("if (result.isCancelled || itemIndex < 0", source)
        self.assertNotIn("session.reset();", source)
        self.assertNotIn("makeUniqueNoThrow<freeink::SecureHttpClient>", source)
        self.assertIn("if (session) session->setReuse(true);", function_source("enterCatalog"))

    def test_catalog_and_picker_can_be_restored_from_sd(self):
        picker = function_source("enterPluginPicker")
        transfer = function_source("downloadItem")
        self.assertIn("PluginLocations::scanPlugins()", picker)
        self.assertIn("discoverInstalledExtensions();", picker)
        self.assertIn("if (!parseBrowseResponse()) return;", transfer)
        self.assertIn("finishDownload(result, downloadFailure);", transfer)
        self.assertIn("if (session) session->setReuse(true);", transfer)

    def test_metalio_bundle_reclaims_and_restores_metadata(self):
        start = CATALOG.index("HttpDownloader::DownloadError PluginCatalogActivity::downloadBundle(")
        end = CATALOG.index("bool PluginCatalogActivity::downloadDestination(", start)
        source = CATALOG[start:end]
        self.assertIn("canonicalPackage &&", source)
        self.assertLess(source.index("const ScopedCleanup restoreBundle"), source.index("manifest = Manifest{};"))
        self.assertLess(source.index("manifest = Manifest{};"), source.index("downloadFile("))
        self.assertIn("manifestLoaded = loadManifest();", source)
        self.assertIn("loadConfig();", source)
        self.assertIn("pluginhttp::Headers().swap(config);", source)

    def test_metalio_drops_picker_before_catalog_network(self):
        source = function_source("enterCatalog")
        self.assertIn("#if FREEINK_DEVICE_METALIO_EINK4_PLUS", source)
        self.assertLess(source.index("state = State::CHECK_WIFI;"), source.index("releaseRows();"))
        self.assertLess(source.index("releaseRows();"), source.index("std::vector<PluginRef>().swap(installedPlugins);"))
        self.assertLess(source.index("std::vector<InstalledExtension>().swap(installedExtensions);"), source.index("session.reset("))
        self.assertIn("enterPluginPicker();", function_source("exitCatalog"))

    def test_metalio_optional_details_have_bounded_wait_and_local_fallback(self):
        source = function_source("showItemDetails")
        self.assertIn("detailsTimeoutMs = 5000", source)
        self.assertIn("millis() - started >= detailsTimeoutMs", source)
        self.assertIn("canFetchDetails", source)
        self.assertIn("heap.freeBytes >= HttpDownloader::MIN_TLS_FREE_HEAP", source)
        self.assertIn("if (body.empty()) body = details.description;", source)
        self.assertLess(source.index("detailsTimeoutMs = 5000"), source.index("makeUniqueNoThrow<DetailsActivity>"))
        http = (ROOT / "src/util/PluginHttp.cpp").read_text(encoding="utf-8")
        self.assertIn("openClient(session, tmp, url, headers, shouldAbort, timeoutMs)", http)

    def test_bundle_stages_indexes_only_and_reconstructs_same_destinations(self):
        start = CATALOG.index("HttpDownloader::DownloadError PluginCatalogActivity::downloadBundle(")
        end = CATALOG.index("bool PluginCatalogActivity::downloadDestination(", start)
        source = CATALOG[start:end]
        self.assertIn("std::vector<size_t> staged;", source)
        self.assertIn("std::string dest = destinationFor(i);", source)
        self.assertLess(source.index("std::string().swap(dest);"), source.index("downloadFile(url, stagingPath)"))
        self.assertIn("staged.push_back(i);", source)
        self.assertLess(source.index("protectedpaths::isPluginPath(dest)"), source.index("staged.push_back(i);"))
        self.assertIn('Storage.remove((destinationFor(index) + ".new").c_str())', source)
        self.assertIn("const auto dest = destinationFor(staged[i]);", source)
        self.assertIn("destinationFor(staged[j])", source)
        self.assertLess(source.index("downloadFile("), source.index("staged.push_back(i);"))

    @unittest.skipUnless(shutil.which("g++"), "host C++ compiler unavailable")
    def test_staged_destination_matches_original_normalization(self):
        start = CATALOG.index("  const auto destinationFor =")
        end = CATALOG.index("\n  bool complete = false;", start)
        code = """
#include <cassert>
#include <string>
#include <vector>
int main() {
  struct { std::vector<std::string> files; } item{
    {"manifest.json", "/app.bin", "///assets/icon.bin", "", "///", "config.json"}
  };
  const std::string dir = "/plugins/example";
""" + CATALOG[start:end] + """
  for (size_t i = 0; i < item.files.size(); ++i) {
    std::string rel = item.files[i];
    while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
    assert(destinationFor(i) == dir + "/" + rel);
  }
  // Skipped config and unsuccessful files never enter the staging indexes.
  const std::vector<size_t> staged{0, 2};
  assert(destinationFor(staged[0]) == "/plugins/example/manifest.json");
  assert(destinationFor(staged[1]) == "/plugins/example/assets/icon.bin");
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "staged.cpp"
            exe = Path(tmp) / "staged"
            src.write_text(code, encoding="utf-8")
            subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(src), "-o", str(exe)],
                           check=True)
            subprocess.run([str(exe)], check=True)

    def test_metalio_rechecks_heap_without_bypassing_guard(self):
        source = (ROOT / "src/activities/CatalogActivity.cpp").read_text(encoding="utf-8")
        start = source.index("HttpDownloader::DownloadError CatalogActivity::downloadFile(")
        source = source[start:source.index("void CatalogActivity::finishDownload(", start)]
        self.assertIn("retry < 4", source)
        self.assertIn("delay(125);", source)
        self.assertLess(source.index("retry < 4"), source.index('LOG_ERR("CAT", "Low heap for download'))
        self.assertLess(source.index('LOG_ERR("CAT", "Low heap for download'), source.index("HttpDownloader::downloadToFile("))

    def test_public_static_snapshot_is_reused_only_before_network(self):
        source = function_source("fetchPage")
        reuse = source[:source.index("staticBrowseSnapshotKey.clear();\n  browseSourcePath = BROWSE_TMP_PATH;")]
        self.assertIn("!forceCacheRefresh && previousPage != newPage", reuse)
        self.assertIn("snapshotKey == staticBrowseSnapshotKey", reuse)
        self.assertIn("Storage.exists(browseSourcePath.c_str())", reuse)
        self.assertLess(reuse.index("staticBrowseSnapshotKey.clear()"), reuse.index("parseBrowseResponse()"))
        self.assertLess(reuse.index("parseBrowseResponse()"), reuse.index("staticBrowseSnapshotKey = snapshotKey"))
        self.assertNotIn("fetchBrowseResponse()", reuse)
        self.assertIn("staticBrowseSnapshotKey.clear()", function_source("resetBrowse"))
        self.assertIn("staticBrowseSnapshotKey.clear()", function_source("openList"))
        key = CATALOG.split("std::string PluginCatalogActivity::publicStaticBrowseKey() const", 1)[1].split("plugincatalogpaging::Paging PluginCatalogActivity::browsePaging", 1)[0]
        for restriction in ("searchActive", "manifest.isXmlList()", "manifest.tokenFile.empty()", "manifest.authReq.url.empty()", "manifest.cacheTokenScoped", "manifest.hasCacheSeed()", "manifest.cacheRefreshDays", "reusablePublicFeed"):
            self.assertIn(restriction, key)

    @unittest.skipUnless(shutil.which("g++"), "host C++ compiler unavailable")
    def test_static_snapshot_navigation_executes_production_fetch_page(self):
        start = CATALOG.index("void PluginCatalogActivity::fetchPage(")
        end = CATALOG.index("// Sort static, version-tracked", start)
        key_start = CATALOG.index("std::string PluginCatalogActivity::publicStaticBrowseKey() const")
        key_end = CATALOG.index("plugincatalogpaging::Paging PluginCatalogActivity::browsePaging()", key_start)
        code = r"""
#include <algorithm>
#include <atomic>
#include <cassert>
#include <string>
#include <vector>
#include "PluginCatalogPaging.h"
#define FREEINK_DEVICE_METALIO_EINK4_PLUS 1
template<typename... T> void log(T&&...) {}
#define LOG_INF(...) log(__VA_ARGS__)
constexpr char BROWSE_TMP_PATH[] = "/.pcat_tmp.json";
enum StrId { STR_PLUGIN_AUTH_FAILED, STR_FETCH_FEED_FAILED };
const char* tr(StrId) {return "failed";}
std::string md5Hex(const std::string& s) {return s;} // compare identity, not hash implementation
struct StorageStub {
  bool present = false;
  bool exists(const char*) {return present;}
} Storage;
namespace fui {struct ListItem {};}
struct HalMemory {
  struct Heap {unsigned freeBytes=50000, largestBlockBytes=25000;};
  static Heap getInternalHeap(){return {};}
};
struct RenderLock {template<class T> explicit RenderLock(T&) {}};
struct PluginCatalogActivity {
  enum class State { LOADING, BROWSING, NO_TOKEN, ERROR };
  struct Item {};
  struct Manifest {
    bool xml=false, cacheTokenScoped=false, cacheEnabled=false, cacheStaleFallback=true;
    int cacheRefreshDays=7;
    std::string tokenFile;
    struct Req {std::string url, method="GET", body; std::vector<std::pair<std::string,std::string>> headers;};
    Req authReq, browseReq;
    bool isXmlList() const { return xml; }
    bool hasCacheSeed() const { return seed; }
    bool hasDeviceCode() const { return false; }
    bool seed=false, tokenPersistent=true;
    std::vector<int> tabs;
  } manifest;
  std::atomic<int> browseRequestedTop{0}, browseViewportTop{0}, browseViewportItems{0};
  int page=1,currentList=0,pendingNetworkPage=0,requests=0,parses=0;
  bool forceCacheRefresh=false,browseLoadedFromCache=false,searchActive=false,hasMore=false,manifestLoaded=true;
  bool connected=true, fetched=true, valid=true, cancel=false;
  std::string errorMessage,browseSourcePath,staticBrowseSnapshotKey,manifestPath="/hub/device.json";
  std::string url="https://raw.githubusercontent.com/x/community-catalog.json";
  State state=State::LOADING;
  std::vector<Item> items;
  std::vector<fui::ListItem> rowItems;
  struct Nav {void reset(int) {}} nav;
  std::string publicStaticBrowseKey() const;
  std::string activeBrowseUrl() const {return url;}
  std::string activeBrowseBody() const {return manifest.browseReq.body;}
  void fetchPage(int);
  void clearPreviews() {}
  void requestUpdate() {}
  void requestUpdateAndWait() {}
  bool preparePreviews(bool=true) {return true;}
  bool parseBrowseResponse() {++parses; return valid && Storage.present;}
  bool nativeFooterActive() {return false;}
  int contentSelectionOffset() {return 0;}
  Nav& activeNav() {return nav;}
  bool cacheUsable() {return false;}
  bool tryLoadCachedPage(int,bool){return false;}
  bool storeFetchedPage(int){return false;}
  void loadToken(){}
  bool wifiConnected(){return connected;}
  void launchWifiSelection(){}
  void beginBrowseNetwork(){state=State::LOADING;}
  void releaseRows(){}
  bool fetchBrowseResponse(){++requests; Storage.present=fetched; return fetched;}
  bool finishBrowseCancellation(){return cancel;}
  bool clearEphemeralToken(){return true;}
  void fail(StrId){state=State::ERROR;}
  void startDeviceAuth(){}
  void enforceCacheLimit(){}
  void noteCacheRefresh(){}
};
""" + CATALOG[key_start:key_end] + CATALOG[start:end] + r"""
int main(){
  using plugincatalogpaging::reusablePublicFeed;
  using Headers=std::vector<std::pair<std::string,std::string>>;
  const Headers none;
  assert(reusablePublicFeed("https://x/all.json", "GET", "", none));
  assert(reusablePublicFeed("https://x/all.json", "GET", "", Headers{{"Accept","application/json"}}));
  assert(!reusablePublicFeed("https://x/{page}.json", "GET", "", none));
  assert(!reusablePublicFeed("https://x/{cfg.feed}", "GET", "", none));
  assert(!reusablePublicFeed("https://x/all.json?token=secret", "GET", "", none));
  assert(!reusablePublicFeed("https://user@x/all.json", "GET", "", none));
  assert(!reusablePublicFeed("https://x/all.json", "POST", "", none));
  assert(!reusablePublicFeed("https://x/all.json", "GET", "body", none));
  assert(!reusablePublicFeed("https://x/all.json", "GET", "", Headers{{"Authorization","Bearer secret"}}));
  assert(!reusablePublicFeed("https://x/all.json", "GET", "", Headers{{"Cookie","session=x"}}));
  assert(!reusablePublicFeed("https://x/all.json", "GET", "", Headers{{"Accept","{cfg.format}"}}));
  PluginCatalogActivity hub;
  hub.fetchPage(1);
  assert(hub.requests==1 && hub.parses==1 && !hub.staticBrowseSnapshotKey.empty());
  hub.connected=false;
  hub.fetchPage(2); hub.fetchPage(3); hub.fetchPage(1);
  assert(hub.requests==1 && hub.parses==4 && hub.page==1);
  hub.connected=true; hub.forceCacheRefresh=true; hub.fetchPage(2);
  assert(hub.requests==2 && hub.page==2);
  hub.currentList=1; hub.fetchPage(3);
  assert(hub.requests==3);
  hub.url="https://example.com/other.json"; hub.fetchPage(4);
  assert(hub.requests==4);
  Storage.present=false; hub.fetchPage(5);
  assert(hub.requests==5);
  hub.valid=false; hub.fetchPage(6);
  assert(hub.requests==5 && hub.staticBrowseSnapshotKey.empty());
  hub.valid=true; hub.fetchPage(7); assert(hub.requests==6);
  hub.manifest.browseReq.headers={{"Authorization","Bearer private"}};
  hub.fetchPage(8); hub.fetchPage(9);
  assert(hub.requests==8 && hub.staticBrowseSnapshotKey.empty());
  hub.manifest.browseReq.headers.clear();
  hub.url="https://example.com/page-{page}.json";
  hub.fetchPage(10); hub.fetchPage(11);
  assert(hub.requests==10 && hub.staticBrowseSnapshotKey.empty());
  hub.url="https://example.com/catalog.json";
  hub.fetched=false; hub.fetchPage(12);
  assert(hub.requests==11 && hub.staticBrowseSnapshotKey.empty());
  hub.fetched=true; hub.fetchPage(13);
  assert(hub.requests==12 && !hub.staticBrowseSnapshotKey.empty());
}
"""
        with tempfile.TemporaryDirectory() as tmp:
            cpp = Path(tmp) / "snapshot.cpp"
            exe = Path(tmp) / "snapshot"
            cpp.write_text(code, encoding="utf-8")
            subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                            "-I", str(ROOT / "src/activities/plugins"), str(cpp), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_metalio_browse_reclaims_rows_after_loading_handoff(self):
        source = function_source("fetchPage")
        transfer = source.index("const bool fetched = fetchBrowseResponse()")
        handoff = source.index("beginBrowseNetwork();")
        self.assertLess(handoff, source.index("reclaimBrowseRows();", handoff))
        self.assertLess(source.index("reclaimBrowseRows();", handoff), transfer)
        helper = source.split("const auto reclaimBrowseRows =", 1)[1].split("#endif", 1)[0]
        self.assertIn("std::vector<Item>().swap(items);", helper)
        self.assertIn("std::vector<fui::ListItem>().swap(rowItems);", helper)
        self.assertNotIn("manifest = Manifest{}", helper)
        self.assertIn("requestUpdateAndWait();  // LOADING must replace the old rows before release.", source)
        self.assertIn("publicStaticBrowseKey().empty() ? 10000 : catalogrequest::Budget::kTimeoutMs", CATALOG)

    def test_tls_guard_is_not_relaxed(self):
        self.assertIn("MIN_TLS_FREE_HEAP = 48 * 1024", HTTP)
        self.assertIn("MIN_TLS_MAX_ALLOC = 32 * 1024", HTTP)
        self.assertIn("session.reset();", CATALOG)


if __name__ == "__main__":
    unittest.main(verbosity=2)
