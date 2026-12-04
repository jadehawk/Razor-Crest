#include <gtest/gtest.h>

// Reproduce the Arduino ESP32 macro that silently intercepted the old decoder.
static constexpr uint16_t makeWord(uint16_t value) { return value; }
#define word(...) makeWord(__VA_ARGS__)
#include "activities/plugins/DessenLaunchRecovery.h"

namespace {
constexpr uint32_t kMagic = 0x314e5344u;
constexpr uint32_t kAbi = 1;
constexpr uint8_t kUniversal[] = {
    0x44, 0x53, 0x4e, 0x31, 0x00, 0x98, 0x01, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
};
constexpr uint8_t kFull[] = {
    0x44, 0x53, 0x4e, 0x31, 0x00, 0x10, 0x02, 0x00, 0x10, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
};
}  // namespace

TEST(DessenLaunchRecovery, ArduinoWordMacroCannotInterceptValidPackageHeader) {
  EXPECT_EQ(word(4), 4u);
  EXPECT_EQ(dessenlaunch::readHeaderLe32(kUniversal, 0), kMagic);
  EXPECT_EQ(dessenlaunch::readHeaderLe32(kUniversal, 4), 104448u);
  EXPECT_EQ(dessenlaunch::readHeaderLe32(kFull, 4), 135168u);
  EXPECT_TRUE(dessenlaunch::validHeader(kUniversal, 97052, kMagic, kAbi));
  EXPECT_TRUE(dessenlaunch::validHeader(kFull, 122648, kMagic, kAbi));
}
TEST(DessenLaunchRecovery, RejectsInvalidHeadersWithoutRequestingRecovery) {
  EXPECT_FALSE(dessenlaunch::validHeader(kUniversal, 15, kMagic, kAbi));
  EXPECT_FALSE(dessenlaunch::validHeader(kUniversal, 16, kMagic, kAbi));
  EXPECT_FALSE(dessenlaunch::validHeader(kUniversal, 97052, 0, kAbi));
  EXPECT_FALSE(dessenlaunch::validHeader(kUniversal, 97052, kMagic, 2));
  uint8_t bad[16];
  for (size_t i = 0; i < sizeof(bad); ++i) bad[i] = kUniversal[i];
  bad[8] = 17;
  EXPECT_FALSE(dessenlaunch::validHeader(bad, 97052, kMagic, kAbi));
  bad[8] = 16;
  bad[4] = 1;
  EXPECT_FALSE(dessenlaunch::validHeader(bad, 97052, kMagic, kAbi));
}

TEST(DessenLaunchRecovery, OnlyFreshAllocationFailureCanRestart) {
  dessenlaunch::Recovery fresh;
  EXPECT_FALSE(fresh.tryRestart(false, false));
  EXPECT_FALSE(fresh.tryRestart(true, true));
  EXPECT_FALSE(fresh.attempted());
  EXPECT_TRUE(fresh.tryRestart(true, false));
  EXPECT_TRUE(fresh.attempted());
  EXPECT_FALSE(fresh.tryRestart(true, false));
}
TEST(DessenLaunchRecovery, RetryBootCannotRestartAgain) {
  dessenlaunch::Recovery retry(true);
  EXPECT_FALSE(retry.tryRestart(true, false));
  EXPECT_FALSE(retry.tryRestart(false, false));
}
