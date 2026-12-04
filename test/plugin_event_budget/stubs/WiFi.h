#pragma once
constexpr int WIFI_MODE_NULL=0, WL_CONNECTED=3;
struct TestWiFi { int getMode() const { return 1; } int status() const { return WL_CONNECTED; } };
inline TestWiFi WiFi;
