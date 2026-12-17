#pragma once
#include <BoardConfig.h>

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
namespace MetalioWifiDiagnostics {
// Conservative floors measured before the S31 driver allocates its internal RX buffers.
// Successful native retries had ~78 KB free and a 25 KB largest block;
// failed playback-time initialization had only ~40 KB free. Leave margin
// without rejecting the demonstrated native picker recovery path.
constexpr unsigned MIN_INIT_FREE = 64 * 1024;
constexpr unsigned MIN_INIT_BLOCK = 20 * 1024;
constexpr unsigned WORKER_RESERVE = 12 * 1024;
bool canInitialize(unsigned reserve = 0);
bool initializationNeedsRestart();
bool initializedThisBoot();
const char* initializationFailureMessage();
void snapshot(const char* stage);
}
#endif
