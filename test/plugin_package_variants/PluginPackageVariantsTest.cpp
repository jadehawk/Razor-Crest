#include <cassert>
#include <cstring>
#include <iostream>

#include "util/PluginPackageVariants.h"

using namespace pluginvariants;

static const std::string name = "example";
static const std::string version = "1.2.0";
static const std::string prefix = "https://raw.githubusercontent.com/owner/example.crosspoint-plugin/v1.2.0/";
static const std::string base = prefix + "example.crosspoint-plugin/";
static const std::vector<std::string> files = {"manifest.json", "app.bin", "plugin.js"};

static std::string variant(const std::string& id, unsigned priority, const std::string& requirements) {
  return "{\"id\":\"" + id + "\",\"priority\":" + std::to_string(priority) + ",\"asset\":\"example-" + id +
         "-1.2.0.crosspoint-plugin.zip\",\"base\":\"" + prefix + "variants/" + id +
         "/example.crosspoint-plugin/\",\"files\":[\"manifest.json\",\"app.bin\",\"plugin.js\"]" +
         ",\"bytes\":1000,\"sha256\":\"" + std::string(64, 'a') + "\"," + requirements + "}";
}

static std::string row(const std::string& variants, const std::string& id = name) {
  // Metadata may precede identity in real generated or custom catalogs.
  return "{\"variants\":" + variants + ",\"name\":\"" + id + "\",\"version\":\"" + version + "\",\"base\":\"" + base +
         "\",\"files\":[\"manifest.json\",\"app.bin\",\"plugin.js\"]}";
}

struct File {
  std::string data;
  size_t position = 0;
  int read(void* out, size_t size) {
    const auto n = std::min(size, data.size() - position);
    memcpy(out, data.data() + position, n);
    position += n;
    return static_cast<int>(n);
  }
  bool seekSet(size_t offset) {
    if (offset > data.size()) return false;
    position = offset;
    return true;
  }
};

static Selection choose(const std::string& items, size_t psram, std::string_view model = "picco",
                        std::string_view caps = "feature.v1") {
  File file{"{\"plugins\":[" + items + "],\"schema_version\":1}"};
  return fromCatalog(file, name, version, base, files, psram, model, caps);
}

int main() {
  const size_t MiB = 1024 * 1024;
  const auto full = variant("full", 100, "\"min_psram_mb\":2,\"requires\":[\"feature.v1\"]");
  const auto medium = variant("medium", 50, "\"min_psram_mb\":1");
  const auto both = row("[" + medium + "," + full + "]");
  assert(choose(both, 0, "x4").id.empty());
  assert(choose(both, 8 * MiB).id == "full");
  assert(choose(both, 8 * MiB, "picco", "").id == "medium");
  assert(choose(both, MiB).id == "medium");
  assert(choose(row("[" + full + "]", "different") + "," + both, 8 * MiB).id == "full");
  assert(choose(both + "," + both, 8 * MiB).id.empty());
  const auto modelOnly = variant("model", 10, "\"devices\":[\"x4\"]");
  assert(choose(row("[" + modelOnly + "]"), 0, "x4").id == "model");
  assert(choose(row("[" + modelOnly + "]"), 0, "").id.empty());
  for (const auto& bad :
       {variant("full", 100, "\"min_psram_mb\":\"2\""), variant("full", 100, "\"min_psram_mb\":true"),
        variant("full", 100, "\"min_psram_mb\":2.5"), variant("full", 100, "\"min_psram_mb\":2,\"devices\":[]"),
        variant("full", 100, "\"min_psram_mb\":2,\"requires\":\"feature.v1\""),
        variant("full", 100, "\"min_psram_mb\":2,\"requires\":[\"feature.v1\",\"feature.v1\"]"),
        variant("full", 100, "\"min_psram_mb\":2,\"unknown\":true"), variant("full", 50, "\"min_psram_mb\":2")}) {
    assert(choose(row("[" + medium + "," + bad + "]"), 8 * MiB).id.empty());
  }
  auto redirected = full;
  redirected.replace(redirected.find(prefix), prefix.size(), "https://example.test/");
  assert(choose(row("[" + medium + "," + redirected + "]"), 8 * MiB).id.empty());
  auto different = full;
  different.replace(different.find("app.bin"), 7, "other.bin");
  assert(choose(row("[" + medium + "," + different + "]"), 8 * MiB).id.empty());
  assert(choose(row("[]"), 8 * MiB).id.empty());
  assert(choose(row("null"), 8 * MiB).id.empty());
  assert(choose(row("[" + full + "," + full + "]"), 8 * MiB).id.empty());
  assert(choose(row("[" + full + "]") + ",{\"name\":\"unrelated\",\"other\":[1,2]}", 8 * MiB).base ==
         prefix + "variants/full/example.crosspoint-plugin/");
  File truncated{"{\"plugins\":[" + both};
  assert(fromCatalog(truncated, name, version, base, files, 8 * MiB, "picco", "feature.v1").id.empty());
  assert(
      prefixFor("https://raw.githubusercontent.com/owner/repo/main/example.crosspoint-plugin/", name, version).empty());
  std::cout << "Native package variant tests passed\n";
}
