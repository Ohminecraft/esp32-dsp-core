// Host test of the battery monitor (src/control/display/battery_monitor.cpp) on a fake INA226: when it switches the device off,
// and its settings by command (cells, capacity, shunt).
#include "fake_control.h"
#include "control/sys_cmd.h"

uint32_t g_ms = 1000;
static int fails = 0;
static void check(bool ok, const char* name, double value = 0) { printf("%s  battery: %s (%.4g)\n", ok ? "PASS" : "FAIL", name, value); if (!ok) fails++; }

static int g_off;
struct Monitor : BatteryMonitor {
    explicit Monitor(float volts, float milliamps = 300.0f) { measure(volts, milliamps); g_off = 0; onCritical([] { g_off++; }); begin(41, 42); }
    static void measure(float volts, float milliamps = 300.0f) { INA226::volts = volts; INA226::milliamps = milliamps; }
    // The control task calls update() every millisecond. Returns after how many seconds the device was switched off, -1 = not
    int run(int seconds) {
        const int before = g_off;
        for (int t = 0; t < seconds * 100; t++) { g_ms += 10; update(); if (g_off != before) return t / 100; }
        return -1;
    }
    bool is(BatteryState s) const { return getStatus().state == s; }
    float percent() const { return 100.0f * getStatus().soc; }
};
static bool set(uint8_t key, float v) {
    Bytes b{ key }; b.resize(5); memcpy(&b[1], &v, 4);
    for (const Frame& f : send(CMD_SYS_SET, MODULE_ID_SYSTEM, b)) if (f.cmd == CMD_ACK_RESPONSE) return f.data[0] == 0;
    return false;
}
static float reported(uint8_t cmd, uint8_t key) {
    float v = -1.0f;
    for (const Frame& f : send(cmd)) if (f.cmd == CMD_SYS_REPORT && f.data[0] == key) memcpy(&v, &f.data[1], 4);
    return v;
}

int main() {
    INA226::present = true;
    { Monitor m(17.0f); check(dynamic_cast<I2cBus*>(INA226::bus) && Wire.open, "on the bus that survives a reading that fails"); }
    {   // 5 cells, the setting of a new device
        Monitor m(17.0f);
        const int t = m.run(300);
        check(t >= 59 && t <= 62, "empty: switched off after a minute, s", t);
        m.run(300);
        check(g_off == 1, "and only once", g_off);
    }
    {
        Monitor m(17.0f);
        m.run(50); m.measure(18.4f); m.run(2); m.measure(17.0f);
        check(m.run(50) == -1, "a voltage that recovers in between does not switch off");
        check(m.is(BatteryState::WARNING), "it warns meanwhile");
        m.measure(17.0f, -500.0f);
        check(m.run(300) == -1 && m.is(BatteryState::CHARGING), "never while charging");
    }
    g_nvs.clear();
    {   // A pack of 2 cells on a device that expects 5
        startDevice();
        Monitor m(7.7f);
        pc.setBatteryMonitor(&m);
        m.run(20);
        check(m.percent() == 0.0f, "wrong number of cells: 0 %", m.percent());
        check(reported(CMD_SYS_GET, SYS_KEY_BATT_CELLS) == 5 && reported(CMD_SYS_GET, SYS_KEY_BATT_MAH) == 3000 && reported(CMD_SYS_GET, SYS_KEY_BATT_SHUNT) == 100, "settings are reported");
        check(set(SYS_KEY_BATT_CELLS, 2), "number of cells by command");
        check(reported(CMD_SYS_GET, SYS_KEY_BATT_CELLS) == 2, "reported at once");
        check(set(SYS_KEY_BATT_MAH, 2000) && set(SYS_KEY_BATT_SHUNT, 10), "capacity and shunt by command");
        check(m.run(300) == -1 && m.is(BatteryState::NORMAL), "then the device stays on");
        check(fabsf(m.percent() - 63.0f) < 5.0f, "percentage from the voltage, not from the time before, %", m.percent());
        check(m.getConfig().cellS == 2 && m.getConfig().cellMah == 2000 && m.getConfig().shuntMOhm == 10, "all three in use");
        check(reported(CMD_GET_ALL_STATE, SYS_KEY_BATT_MAH) == 2000, "and part of the state dump");
        bool refused = true;
        for (auto [key, v] : { std::pair<uint8_t, float>{ SYS_KEY_BATT_CELLS, 0.0f }, { SYS_KEY_BATT_CELLS, 7.0f }, { SYS_KEY_BATT_MAH, 99.0f }, { SYS_KEY_BATT_MAH, 20001.0f },
                               { SYS_KEY_BATT_SHUNT, 0.0f }, { SYS_KEY_BATT_SHUNT, 1001.0f }, { SYS_KEY_BATT_CELLS, NAN } }) refused &= !set(key, v);
        check(refused, "values out of range are refused");
    }
    {
        Monitor m(7.7f);
        check(m.getConfig().cellS == 2 && m.getConfig().cellMah == 2000 && m.getConfig().shuntMOhm == 10, "kept over a restart", m.getConfig().cellS);
    }
    {   // How weak it is for the limiters: from sys.batt_limit_v down to 3.6 V per cell. Down in seconds, up again in minutes
        Monitor m(8.0f);
        static float told; told = -1;
        m.onLimit([](float part) { told = part; });
        pc.setBatteryMonitor(&m);
        check(reported(CMD_SYS_GET, SYS_KEY_BATT_LIMIT_V) == 3.8f && reported(CMD_SYS_GET, SYS_KEY_BATT_LIMIT) == 0, "limiters: from 3.8 V on, the factory value", reported(CMD_SYS_GET, SYS_KEY_BATT_LIMIT_V));
        m.run(30);
        check(told == 0, "limiters: full, nothing happens", told);
        m.measure(7.4f); m.run(14); const float soon = told; m.run(60);
        check(soon > 0.0f && soon < 0.4f && fabsf(told - 0.5f) < 0.02f, "limiters: half of the way at 3.7 V", told);
        check(fabsf(reported(CMD_SYS_GET, SYS_KEY_BATT_LIMIT) - 100 * told) < 0.6f, "limiters: reported in percent", reported(CMD_SYS_GET, SYS_KEY_BATT_LIMIT));
        m.measure(7.44f); m.run(120);
        check(fabsf(told - 0.5f) < 0.02f, "limiters: a little more voltage does not bring it back at once", told);
        m.measure(8.0f); m.run(10); const float still = told; m.run(120);
        check(still > 0.3f && told == 0, "limiters: back slowly when it has been charged", still);
        m.measure(7.2f); m.run(1); const float sag = told; m.measure(8.0f); m.run(30);
        check(sag < 0.15f && told < 0.15f, "limiters: one loud note does next to nothing", sag);
        check(set(SYS_KEY_BATT_LIMIT_V, 4.0f) && !set(SYS_KEY_BATT_LIMIT_V, 3.5f) && !set(SYS_KEY_BATT_LIMIT_V, 4.3f) && !set(SYS_KEY_BATT_LIMIT_V, NAN), "limiters: where it begins, by command");
        m.measure(7.8f); m.run(90);
        check(fabsf(told - 0.25f) < 0.02f && fabsf(reported(CMD_SYS_GET, SYS_KEY_BATT_LIMIT_V) - 4.0f) < 1e-6f, "limiters: used at once", told);
        set(SYS_KEY_BATT_LIMIT_V, 3.6f); m.measure(7.3f); m.run(200);
        check(told == 0, "limiters: 3.6 V switches it off", told);
        set(SYS_KEY_BATT_LIMIT_V, 3.9f); m.run(2);
    }
    {
        Monitor m(7.5f);
        static float told; told = -1; m.onLimit([](float part) { told = part; }); m.run(2);
        check(fabsf(m.config().limitV() - 3.9f) < 1e-6f && fabsf(told - 0.5f) < 0.02f, "limiters: kept over a restart, and there from the first reading on", told);
    }
    INA226::present = false;
    {
        Monitor m(0.0f);
        pc.setBatteryMonitor(&m);
        check(m.run(100) == -1, "no INA226: nothing happens");
        check(reported(CMD_SYS_GET, SYS_KEY_BATT_CELLS) == -1 && !set(SYS_KEY_BATT_CELLS, 3), "no INA226: no settings");
    }
    return fails ? 1 : 0;
}
