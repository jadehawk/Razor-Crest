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

    def test_tls_guard_is_not_relaxed(self):
        self.assertIn("MIN_TLS_FREE_HEAP = 48 * 1024", HTTP)
        self.assertIn("MIN_TLS_MAX_ALLOC = 32 * 1024", HTTP)
        self.assertIn("session.reset();", CATALOG)


if __name__ == "__main__":
    unittest.main(verbosity=2)
