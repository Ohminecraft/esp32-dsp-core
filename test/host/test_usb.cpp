// The serial protocol on the USB port of the ESP32-S3 after a restart that the port has not noticed: ESP.restart(), a crash.
// Its registers go on, so a packet that the computer sent meanwhile waits in it, and the chip refuses all others until that one is read.
// HWCDC::begin() of the Arduino core 4.0.0 clears the interrupt that tells of it (arduino-esp32 issue 13137).
#include <Arduino.h>
#include <deque>
#include <hal/usb_serial_jtag_ll.h>
#include "control/uart_protocol.h"

HardwareSerial Serial, Serial0, Serial2;
uint32_t g_ms = 0;
static int fails = 0;
static void check(bool ok, const char* name) { printf("%s  USB: %s\n", ok ? "PASS" : "FAIL", name); if (!ok) fails++; }

static struct {
    std::deque<std::string> computer;       // packets that the chip has not taken yet
    bool flag = false, enabled = false, coreFixed = false;
    void run() {
        for (;;) {
            if (g_usbFifo.empty() && !computer.empty()) { g_usbFifo = computer.front(); computer.pop_front(); flag = true; }
            if (!enabled || !flag) return;
            flag = false;                   // the interrupt of the driver
            Serial.in += g_usbFifo;
            g_usbFifo.clear();
        }
    }
    void send(const std::string& s) { computer.push_back(s); run(); }
    void restart(bool fixed) { enabled = false; coreFixed = fixed; Serial.in.clear(); }
} usb;

static std::string frame(uint8_t cmd) {
    const uint8_t b[] = { 0xAA, 0x55, cmd, 0xF0, 0, 0, (uint8_t)(cmd ^ 0xF0) };
    return std::string((const char*)b, sizeof b);
}
static std::string received(UartProtocol& p) {
    std::string got;
    usb.run();
    while (p.poll()) got += (char)p.getCommand().cmd;
    return got;
}

int main() {
    Serial.onBegin = [] { if (!usb.coreFixed) usb.flag = false; usb.enabled = true; usb.run(); };
    {
        UartProtocol p; p.init();
        usb.send(frame(0x0A));
        check(received(p) == "\x0A", "a frame arrives");
    }
    usb.restart(false);
    usb.send(frame(0x11)); usb.send(frame(0x12)); usb.send(frame(0x13));     // the app goes on asking while the device starts
    {
        UartProtocol p; p.init();
        const std::string got = received(p);
        check(got.size() >= 2 && got.substr(got.size() - 2) == "\x12\x13", "what the computer sent during a restart does not stop the port");
        usb.send(frame(0x14));
        check(received(p) == "\x14" && usb.computer.empty(), "and the device goes on hearing");
    }
    usb.restart(false);
    {
        UartProtocol p; p.init();
        usb.send(frame(0x15));
        check(received(p) == "\x15", "a restart while nobody sends");
    }
    usb.restart(true);
    usb.send(frame(0x16)); usb.send(frame(0x17));
    {
        UartProtocol p; p.init();
        check(received(p) == "\x16\x17", "with a core that keeps the interrupt nothing is lost");
    }
    printf(fails ? "%d FAILED\n" : "all passed\n", fails);
    return fails ? 1 : 0;
}
