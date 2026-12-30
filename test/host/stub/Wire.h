#pragma once
#include <map>
#include <stdint.h>
#include <vector>
/** The bus with the chips that a test puts on it. There is one, whatever object stands for it. */
struct TwoWire {
    struct Chip { bool wide = false, asleep = false; std::map<uint16_t, uint8_t> reg; uint16_t at = 0; int errors = 0; };     // wide: registers have 16 bits
    static inline std::map<int, Chip> chips;
    static inline int  to = 0, ghosts = 0;                  // ghosts: so many answers come from noise on open wires, they read as 0xFF
    static inline bool pulled = true;                       // there are pull-up resistors
    // As the driver of ESP-IDF 6.1.1 does it: a reading that failed is not forgotten, and what is sent next on the same bus
    // makes it write to an address that is no longer valid
    static inline bool open = false, failed = false;
    static inline int  sent = 0, wild = 0, opened = 0;
    static inline std::vector<uint8_t> tx, rx;

    explicit TwoWire(uint8_t = 0) {}
    virtual ~TwoWire() {}
    bool   begin(int a, int b, uint32_t = 0) { if (open) return true; sda = (int8_t)a; scl = (int8_t)b; open = true; failed = false; opened++; return true; }
    virtual bool end() { open = false; return true; }
    void   beginTransmission(int a) { to = a; tx.clear(); }
    size_t write(uint8_t b) { tx.push_back(b); return 1; }
    int    endTransmission(bool stop = true) {
        auto it = chips.find(to);
        if (stop) { sent++; if (failed) wild++; }
        if (it == chips.end() && ghosts > 0 && stop) { ghosts--; return 0; }
        if (it == chips.end() || it->second.asleep) { if (it != chips.end() && tx.size()) it->second.errors++; return stop ? 2 : 0; }     // without a stop it is only sent with the reading
        Chip& c = it->second;
        const size_t head = c.wide ? 2 : 1;
        if (tx.size() < head) return 0;
        c.at = c.wide ? (uint16_t)(tx[0] << 8 | tx[1]) : tx[0];
        for (size_t i = head; i < tx.size(); i++) c.reg[c.at++] = tx[i];
        return 0;
    }
    virtual size_t requestFrom(uint8_t a, size_t n, bool) {
        sent++;
        rx.clear();
        failed = false;
        auto it = chips.find(a);
        if (it == chips.end() && ghosts > 0) { ghosts--; rx.assign(n, 0xFF); return n; }
        if (it == chips.end() || it->second.asleep) { failed = true; return 0; }
        for (size_t i = 0; i < n; i++) rx.push_back(it->second.reg[it->second.at++]);
        return n;
    }
    virtual size_t requestFrom(uint8_t a, size_t n) { return requestFrom(a, n, true); }
    int    read() { if (rx.empty()) return -1; const int b = rx[0]; rx.erase(rx.begin()); return b; }
protected:
    int8_t sda = -1, scl = -1;
};
inline TwoWire Wire;
