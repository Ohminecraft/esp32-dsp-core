// The start of WiFi beside music (wifi_manager.cpp). Each time the radio is started, its driver works for a long time in a task of its own,
// and what it stores by itself stops both cores while the flash is written: so one start, and nothing stored but what the user has set.
#include "control/wifi/wifi_manager.h"

HardwareSerial Serial;
void logPrintf(Print*, const char*, ...) {}
uint32_t g_ms = 0;
static int fails = 0;
static void check(bool ok, const char* name, int is) { printf("%s  WiFi: %s (%d)\n", ok ? "PASS" : "FAIL", name, is); if (!ok) fails++; }

int main() {
    for (const bool saved : { false, true }) {
        WiFi = WiFiStub(); g_prefs.clear();
        if (saved) { g_prefs["wifi_cfg/configured"] = "1"; g_prefs["wifi_cfg/ssid"] = "Home"; g_prefs["wifi_cfg/pass"] = "secret12"; }
        const char* how = saved ? "a saved network" : "its own access point";
        printf("-- %s\n", how);
        WiFiManager m;
        check(m.init() && WiFi.getMode() == (saved ? WIFI_MODE_STA : WIFI_MODE_AP), "starts", WiFi.getMode());
        check(WiFi.starts == 1, "the radio is started once", WiFi.starts);
        check(WiFi.stores == 0, "the driver writes nothing to the flash", WiFi.stores);
        check(saved ? WiFi.joined == "Home" : WiFi.opened == WIFI_AP_SSID, "with the right name", 0);
        m.stop();
        check(WiFi.getMode() == WIFI_MODE_NULL, "stops", WiFi.getMode());
        const bool again = m.init();
        check(again && WiFi.starts == 2 && WiFi.stores == 0, "switched on again: one more start", WiFi.starts);
    }
    {   WiFi = WiFiStub(); g_prefs.clear(); g_prefs["wifi_cfg/configured"] = "1"; g_prefs["wifi_cfg/ssid"] = "Gone";
        printf("-- a network that is not there\n");
        WiFiManager m; m.init();
        g_ms += WIFI_STA_TIMEOUT_MS + 1; m.loop();
        check(WiFi.getMode() == WIFI_MODE_AP && m.isAPMode() && m.isReady(), "its own access point after the timeout", WiFi.getMode()); }
    {   WiFi = WiFiStub(); g_prefs.clear(); WiFi.noMemory = true;
        printf("-- no memory for the driver\n");
        WiFiManager m;
        check(!m.init() && WiFi.starts == 0, "refused", WiFi.starts); }
    {
        WiFi = WiFiStub(); g_prefs.clear();
        printf("-- the name of the access point\n");
        WiFiManager m; m.init();
        check(m.getSSID() == WIFI_AP_SSID, "the first one is reported", 0);
        m.setAPMode("Living room", "secret12");
        check(m.getSSID() == "Living room", "the one of the user, too", 0);
    }
    return fails ? 1 : 0;
}
