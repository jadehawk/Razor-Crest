#include <cassert>
#include <fstream>
#include <iterator>
#include <string>

#include "../src/activities/plugins/DessenPermissions.h"
#include "../src/activities/plugins/DessenKosyncPolicy.h"

int main(int argc, char** argv) {
  using Access = DessenPermissions::Access;
  const std::string manifest = R"({
    "permissions": {
      "filesystem": {
        "app_directory":["read","write","delete","list"],
        "read":["/.crosspoint/reading-stats/**","/Books/**"],
        "write":["/exports/report.txt"],
        "delete":["/exports/old.txt"],
        "list":["/Books"]
      },
      "credentials":{"shared":["/.crosspoint/shared-token.json"]},
      "network":{"origins":["https://example.com"],"handoff":true}
    }
  })";
  DessenPermissions p;
  assert(p.parse(R"({"permissions":{}})", "/.crosspoint/plugins/first"));
  assert(p.parse(R"({"permissions":{"filesystem":{"app_directory":["read","write","delete","list"]}}})",
                 "/.crosspoint/plugins/first"));
  assert(p.parse(manifest, "/.crosspoint/plugins/first"));
  assert(!p.allows("/.crosspoint/plugins/first/cache", Access::Read));
  assert(!p.allowsUrl("https://example.com/"));
  p.authorize();
  assert(p.ready());
  assert(p.allows("/.CROSSPOINT/PLUGINS/FIRST/cache", Access::Write));
  assert(p.allows("/Books/Book.epub", Access::Read));
  assert(!p.allows("/Books/Book.epub", Access::Write));
  assert(p.allows("/exports/report.txt", Access::Write));
  assert(!p.allows("/exports/report.txt", Access::Delete));
  assert(p.allows("/exports/old.txt", Access::Delete));
  assert(!p.allows("/exports/old.txt", Access::Write));
  assert(p.allows("/Books", Access::List));
  assert(!p.allows("/Books", Access::Write));
  assert(p.isSharedCredential("/.CROSSPOINT/shared-token.json"));
  assert(!p.isSharedCredential("/Books/a"));
  assert(p.allows("/.crosspoint/shared-token.json", Access::Read));
  assert(p.allows("/.crosspoint/shared-token.json", Access::Delete));
  assert(!p.allows("/.crosspoint/shared-token.json.bak", Access::Read));
  assert(!p.allows("/.crosspoint/plugins/second/cache", Access::Read));
  for (auto file : {"app.bin", "manifest.json", "device.json"}) {
    assert(!p.allows(std::string("/.crosspoint/plugins/first/") + file, Access::Write));
    assert(!p.allows(std::string("/.crosspoint/plugins/first/") + file, Access::Delete));
  }
  for (auto path : {"/Books/../.crosspoint/wifi.json", "/Books//file", "/Books/./file", "/Books/file.", "/Books/ file",
                    "/Books/file ", "/BOOKS~1/file", "/Books/file/", "/Books/file:stream", "/Books/a\\file",
                    "/Books/a?file", "/.crosspoint/wifi.json", "/.crosspoint/opds_tokens.json",
                    "/.crosspoint/lcp_passphrases.json", "/.crosspoint/dsn-state/file"}) {
    assert(!p.allows(path, Access::Read));
  }
  assert(p.allowsUrl("https://example.com/a?b=c"));
  assert(!p.allowsDeviceIdentity("https://example.com/a"));
  DessenPermissions identity;
  assert(identity.parse(R"({"permissions":{"network":{"origins":["https://example.com"],"device_identity":true}}})",
                        "/plugins/reader"));
  assert(!identity.allowsDeviceIdentity("https://example.com/a"));
  identity.authorize();
  assert(identity.allowsDeviceIdentity("https://example.com/a"));
  assert(!identity.allowsDeviceIdentity("https://example.com.evil/a"));
  assert(!identity.allowsDeviceIdentity("http://example.com/a"));
  assert(!identity.allowsDeviceIdentity("https://example.com:444/a"));
  DessenPermissions optionalIdentity;
  assert(optionalIdentity.parse(
      R"({"permissions":{"network":{"origins":["https://example.com"],"handoff":true}},"optional_permissions":{"device_identity":true,"future_capability":true}})",
      "/plugins/reader"));
  assert(!optionalIdentity.allowsDeviceIdentity("https://example.com/a"));
  optionalIdentity.authorize();
  assert(optionalIdentity.allowsDeviceIdentity("https://example.com/a"));
  assert(!optionalIdentity.allowsDeviceIdentity("https://other.example/a"));
  assert(!optionalIdentity.allowsDeviceIdentity("http://example.com/a"));
  assert(!optionalIdentity.allowsDeviceIdentity("https://example.com:444/a"));
  assert(optionalIdentity.parse(
      R"({"permissions":{"network":{"origins":["https://example.com"]}},"optional_permissions":{"device_identity":false}})",
      "/plugins/reader"));
  optionalIdentity.authorize();
  assert(!optionalIdentity.allowsDeviceIdentity("https://example.com/a"));
  DessenPermissions localHistory;
  assert(localHistory.parse(
      R"({"permissions":{"filesystem":{"read":["/.crosspoint/reading_sessions.jsonl"]}},"optional_permissions":{"history_identity":true}})",
      "/plugins/reader"));
  assert(!localHistory.allowsHistoryIdentity());
  localHistory.authorize();
  assert(localHistory.allowsHistoryIdentity() && !localHistory.allowsNetwork());
  assert(!localHistory.allows("/.crosspoint/reading_sessions.jsonl", Access::Write));
  assert(
      localHistory.parse(R"({"permissions":{},"optional_permissions":{"history_identity":false}})", "/plugins/reader"));
  localHistory.authorize();
  assert(!localHistory.allowsHistoryIdentity());
  DessenPermissions importer;
  assert(importer.parse(R"({"permissions":{},"optional_permissions":{"history_import":true}})", "/plugins/reader"));
  assert(!importer.allowsHistoryImport());
  importer.authorize();
  assert(importer.allowsHistoryImport());
  assert(!importer.allows("/.crosspoint/reading_sessions.jsonl", Access::Write));
  assert(importer.parse(R"({"permissions":{}})", "/plugins/reader"));
  importer.authorize();
  assert(!importer.allowsHistoryImport());
  assert(!importer.parse(R"({"permissions":{},"optional_permissions":{"history_import":"true"}})", "/plugins/reader"));
  DessenPermissions sync;
  assert(sync.parse(R"({"permissions":{"network":{"origins":[],"handoff":true}},"optional_permissions":{"kosync_read":true}})", "/plugins/reader"));
  assert(!sync.allowsKosyncRead());
  sync.authorize();
  assert(sync.allowsKosyncRead() && sync.allowsHandoff());
  assert(!sync.allowsUrl("https://any.example/a"));
  assert(!sync.allows("/.crosspoint/koreader.json", Access::Read));
  assert(!sync.allowsDeviceIdentity("https://any.example/a"));
  assert(sync.parse(R"({"permissions":{}})", "/plugins/reader"));
  sync.authorize();
  assert(!sync.allowsKosyncRead());
  assert(!sync.parse(R"({"permissions":{},"optional_permissions":{"kosync_read":"true"}})", "/plugins/reader"));
  assert(DessenPermissions::validKosyncBase("https://sync.example:8443/kosync"));
  assert(DessenPermissions::validKosyncBase("http://sync.example:8080/kosync"));
  assert(DessenPermissions::validKosyncBase("http://192.168.1.2:8080"));
  for (auto url : {"ftp://sync.example", "https://sync.example?u=x", "https://sync.example#x",
                   "https://user@sync.example", "https://sync.example/../a", "https://sync.example/%2f"}) {
    assert(!DessenPermissions::validKosyncBase(url));
  }
  for (auto request : {"GET kosync:account", "GET kosync:server", "GET kosync:/api/v1/stats/overview?tz=-300&days=365",
                       "GET kosync:/api/v1/stats/summary", "GET kosync:/api/v1/stats/books/abcdef123456"}) {
    assert(dessenKosync::requestAllowed(request, 0));
    assert(!dessenKosync::requestAllowed(request, 1));
  }
  for (auto request : {"POST kosync:/api/v1/stats/overview", "GET kosync://evil.example/a",
                       "GET kosync:https://evil.example/a", "GET kosync:/api/v1/account",
                       "GET kosync:/api/v1/stats/overview/../account", "GET kosync:/api/v1/stats/overview%2f",
                       "GET kosync:/api/v1/stats/overview?tz=0&tz=1",
                       "GET kosync:/api/v1/stats/overview?days=0&",
                       "GET kosync:/api/v1/stats/overview?url=https://evil.example",
                       "GET kosync:/api/v1/stats/overview\nHost: evil.example",
                       "GET kosync:/api/v1/stats/books/abc/extra"}) {
    assert(!dessenKosync::requestAllowed(request, 0));
  }
  assert(p.allowsUrl("https://EXAMPLE.COM:443/a"));
  for (auto url :
       {"http://example.com/", "https://example.com.evil/", "https://example.com@evil/", "https://evil@example.com/",
        "https://example.com:444/", "https://example.com./", "https://example.com\\@evil/",
        "https://example.com/#token", "https://example.com/\nInjected: value", "//example.com/"})
    assert(!p.allowsUrl(url));
  const auto bad = [&](const std::string& body) {
    DessenPermissions other;
    assert(!other.parse(body, "/.crosspoint/plugins/second"));
    other.authorize();
    assert(!other.ready());
    assert(!other.allows("/Books/a", Access::Read));
  };
  bad("{}");
  bad(R"({"permissions":{"unknown":true}})");
  bad(R"({"permissions":{"filesystem":{"read":["/.crosspoint/plugins/first/**"]}}})");
  bad(R"({"permissions":{"filesystem":{"read":["/.crosspoint/**"]}}})");
  bad(R"({"permissions":{"filesystem":{"read":["/.crosspoint/wifi.json"]}}})");
  bad(R"({"permissions":{"credentials":{"shared":["/.crosspoint/opds_tokens.json"]}}})");
  bad(R"({"permissions":{"filesystem":{"read":["/.crosspoint/shared-token.json"]}}})");
  bad(R"({"permissions":{"filesystem":{"read":["/.crosspoint/shared-token.json.bak"]}}})");
  bad(R"({"permissions":{"credentials":{"shared":["/exports/token.json"]}}})");
  bad(R"({"permissions":{"network":{"origins":["https://*.example.com"]}}})");
  bad(R"({"permissions":{"network":{"origins":["http://example.com"],"device_identity":true}}})");
  bad(R"({"permissions":{"network":{"origins":["https://example.com"],"device_identity":"yes"}}})");
  bad(R"({"permissions":{"network":{"origins":[],"device_identity":true}}})");
  bad(R"({"permissions":{},"optional_permissions":{"device_identity":true}})");
  bad(R"({"permissions":{"network":{"origins":["http://example.com"]}},"optional_permissions":{"device_identity":true}})");
  bad(R"({"permissions":{"network":{"origins":["https://example.com","http://other.example"]}},"optional_permissions":{"device_identity":true}})");
  bad(R"({"permissions":{"network":{"origins":["https://example.com"]}},"optional_permissions":{"device_identity":"yes"}})");
  bad(R"({"permissions":{"network":{"origins":["https://example.com"]}},"optional_permissions":{"device_identity":null}})");
  bad(R"({"permissions":{},"optional_permissions":[]})");
  bad(R"({"permissions":{},"optional_permissions":{"history_identity":"yes"}})");
  bad(R"({"permissions":{},"optional_permissions":{"history_identity":null}})");
  bad(R"({"permissions":{"network":{"origins":["https://example.com"],"device_identity":true}},"optional_permissions":{"device_identity":false}})");
  bad(R"({"permissions":{"network":{"origins":["https://example.com"],"handoff":"yes"}}})");
  bad(std::string(4097, ' '));
  bad(std::string("{\"permissions\":") + std::string(100, '[') + "0" + std::string(100, ']') + "}");
  assert(p.parse(R"({"permissions":{}})", "/.crosspoint/plugins/first"));
  p.authorize();
  assert(!p.allows("/Books/a", Access::Read));
  assert(!p.allowsUrl("https://example.com/"));
  assert(!p.allowsLibrary());
  assert(!p.allowsBook("/private/novel.epub"));
  assert(p.parse(R"({"permissions":{"library":true}})", "/plugins/reader"));
  p.authorize();
  assert(p.allowsLibrary());
  DessenPermissions local;
  assert(local.parse(R"({"permissions":{"network":{"origins":["http://192.168.1.2:8080"]}}})", "/plugins/local"));
  local.authorize();
  assert(local.allowsUrl("http://192.168.1.2:8080/files"));
  assert(!local.allowsUrl("https://192.168.1.2:8080/files"));
  assert(!local.allowsUrl("http://192.168.1.2:8081/files"));
  assert(p.allowsBook("/private/novel.epub"));
  assert(!p.allowsBook("/.crosspoint/wifi.json"));
  assert(!p.allowsBook("/.crosspoint/plugins/other/secret.epub"));
  assert(!p.allows("/private/novel.epub", Access::Read));
  // Sixteen unique exact scopes fit even when each has three operations.
  std::string paths;
  for (unsigned i = 0; i < 16; ++i) {
    if (i) paths += ",";
    paths += "\"/rs-test-" + std::to_string(i) + "\"";
  }
  DessenPermissions merged;
  assert(merged.parse("{\"permissions\":{\"filesystem\":{\"read\":[" + paths +
                         "],\"write\":[" + paths + "],\"delete\":[" + paths + "]}}}",
                      "/plugins/reader"));
  merged.authorize();
  for (unsigned i = 0; i < 16; ++i) {
    auto name = "/rs-test-" + std::to_string(i);
    for (auto access : {Access::Read, Access::Write, Access::Delete}) assert(merged.allows(name, access));
    assert(!merged.allows(name + "/child", Access::Write));
  }
  assert(!merged.parse("{\"permissions\":{\"filesystem\":{\"read\":[" + paths +
                          "],\"write\":[\"/one-more\"]}}}", "/plugins/reader"));
  assert(merged.parse(R"({"permissions":{"filesystem":{"read":["/example/**"],"write":["/example"]}}})",
                      "/plugins/reader"));
  merged.authorize();
  assert(merged.allows("/example/child", Access::Read));
  assert(!merged.allows("/example/child", Access::Write));
  assert(merged.allows("/example", Access::Write));
  if (argc > 1) {
    std::ifstream file(argv[1]);
    assert(file.good());
    std::string manifest((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    DessenPermissions installed;
    assert(installed.parse(manifest, "/.crosspoint/plugins/reading-statistics"));
    installed.authorize();
    assert(installed.allows("/.crosspoint/reading_sessions.jsonl", Access::Read));
    assert(!installed.allows("/.crosspoint/reading_sessions.jsonl", Access::Write));
    assert(installed.allows("/.crosspoint/reading-statistics-token.json", Access::Delete));
    assert(installed.allowsUrl("https://sync.techy-notes.com/api/device/code"));
    assert(!installed.allowsUrl("http://sync.techy-notes.com/api/device/code"));
    assert(installed.allowsLibrary() && installed.allowsHandoff());
    assert(installed.allowsDeviceIdentity("https://sync.techy-notes.com/api/device/code"));
    assert(installed.allowsHistoryIdentity());
    for (const char* path : {"/sleep.bmp", "/rs-sleep-backup.bmp", "/rs-sleep-owner"}) {
      assert(installed.allows(path, Access::Read));
      assert(installed.allows(path, Access::Write));
      assert(installed.allows(path, Access::Delete));
    }
    assert(installed.allows("/sleep-backup.bmp", Access::Read));
    assert(installed.allows("/sleep-backup.bmp", Access::Delete));
    assert(!installed.allows("/sleep-backup.bmp", Access::Write));
    assert(!installed.allows("/other.bmp", Access::Write));
    assert(!installed.allows("/Books/novel.epub", Access::Delete));
    assert(!installed.allowsDeviceIdentity("https://other.example/api/device/code"));
  }
}
