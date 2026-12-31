#pragma once
#include <Arduino.h>
#define WIFI_SCAN_RUNNING (-1)
#define WIFI_SCAN_FAILED  (-2)
#ifdef REAL_WIFI            // test_wifi.cpp: as WiFiGeneric.cpp, STA.cpp and AP.cpp of the Arduino core 4.0.0 do it
#include <IPAddress.h>
enum { WIFI_MODE_NULL, WIFI_MODE_STA, WIFI_MODE_AP, WIFI_MODE_APSTA };
#define WIFI_OFF    WIFI_MODE_NULL
#define WIFI_STA    WIFI_MODE_STA
#define WIFI_AP     WIFI_MODE_AP
#define WIFI_AP_STA WIFI_MODE_APSTA
enum { WL_DISCONNECTED, WL_CONNECTED };
enum { WIFI_AUTH_OPEN, WIFI_POWER_20dBm };
struct WiFiStub {
    int  now = 0, starts = 0, stores = 0;
    bool keeps = true, noMemory = false;        // keeps: the driver stores mode and names in the flash, unless persistent(false)
    std::string joined, opened;
    void store() { if (keeps) stores++; }
    void persistent(bool on) { keeps = on; }
    int  getMode() const { return now; }
    bool mode(int m) {
        if (m == now) return true;
        if (!now) { if (noMemory) return false; starts++; }
        if (m) store();
        now = m;
        return true;
    }
    bool disconnect(bool off = false, bool = false) { return !off || mode(now & ~WIFI_MODE_STA); }
    bool softAPdisconnect(bool off = false) { return !off || mode(now & ~WIFI_MODE_AP); }
    int  begin(const char* ssid, const char*) { if (mode(now | WIFI_MODE_STA)) { joined = ssid; store(); } return WL_DISCONNECTED; }
    bool softAP(const char* ssid, const char*) { if (!mode(now | WIFI_MODE_AP)) return false; opened = ssid; store(); return true; }
    bool softAPConfig(IPAddress, IPAddress, IPAddress) { return true; }
    bool config(IPAddress, IPAddress, IPAddress) { return true; }
    bool setTxPower(int) { return true; }
    int  status() const { return WL_DISCONNECTED; }
    IPAddress localIP() const { return IPAddress(); }
    IPAddress softAPIP() const { return IPAddress(192, 168, 4, 1); }
    String SSID(int = 0) const { return String(joined); }
    int  RSSI(int = 0) const { return 0; }
    int  encryptionType(int) const { return WIFI_AUTH_OPEN; }
    int  scanComplete() const { return WIFI_SCAN_FAILED; }
    int  scanNetworks(bool, bool) { return WIFI_SCAN_RUNNING; }
    void scanDelete() {}
};
inline WiFiStub WiFi;
#else
struct WiFiStub { int scanComplete() { return WIFI_SCAN_FAILED; } void scanDelete() {} };
static WiFiStub WiFi;
#endif
