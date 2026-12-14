#pragma once

#include <BoardConfig.h>

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <ArduinoJson.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <Logging.h>
#include <cstdio>

namespace vcomtrial {
inline constexpr char PATH[] = "/.crosspoint/vcom-trial.json";
inline constexpr char TEMP[] = "/.crosspoint/vcom-trial.json.tmp";

inline bool load(int& active, int& measured, int& eligible, uint32_t& check) {
  if (!Storage.ready() || !Storage.exists(PATH)) return false;
  std::string json;
  if (!Storage.readFileToString("VCOM", PATH, 256, json)) return false;
  JsonDocument doc;
  if (deserializeJson(doc, json) || !doc.is<JsonObject>() || doc.size() != 5 ||
      !doc["version"].is<int>() || doc["version"].as<int>() != 1 ||
      !doc["active_mv"].is<int>() || !doc["measured_mv"].is<int>() ||
      !doc["eligible"].is<int>() || !doc["check"].is<uint32_t>()) return false;
  active = doc["active_mv"].as<int>();
  measured = doc["measured_mv"].as<int>();
  eligible = doc["eligible"].as<int>();
  check = doc["check"].as<uint32_t>();
  return true;
}

inline bool save(int active, int measured, int eligible, uint32_t check) {
  if (!Storage.ready()) return false;
  // Never resurrect an old applied voltage from a backup. An interrupted
  // replacement may leave no record, which safely selects the default.
  if (Storage.exists(PATH) && !Storage.remove(PATH)) return false;
  if (Storage.exists(TEMP) && !Storage.remove(TEMP)) return false;
  if (!Storage.ensureDirectoryExists("/.crosspoint")) return false;
  char json[160];
  const int len = snprintf(json, sizeof(json),
      "{\"version\":1,\"active_mv\":%d,\"measured_mv\":%d,\"eligible\":%d,\"check\":%lu}",
      active, measured, eligible, static_cast<unsigned long>(check));
  if (len <= 0 || static_cast<size_t>(len) >= sizeof(json)) return false;
  HalFile file;
  if (!Storage.openFileForWrite("VCOM", TEMP, file)) return false;
  const bool written = file.write(json, static_cast<size_t>(len)) == static_cast<size_t>(len);
  const bool closed = file.close();
  if (!written || !closed || !Storage.rename(TEMP, PATH)) {
    Storage.remove(TEMP);
    return false;
  }
  int a, m, e;
  uint32_t c;
  if (!load(a, m, e, c) || a != active || m != measured || e != eligible || c != check) {
    Storage.remove(PATH);
    return false;
  }
  LOG_INF("VCOM", "SD trial saved: active %d mV, measured %d mV", active, measured);
  return true;
}

inline void configure() { display.configureVcomTrialStorage(load, save); }
}
#endif
