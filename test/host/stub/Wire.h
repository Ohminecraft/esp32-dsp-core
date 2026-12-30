#pragma once
#include <map>
#include <stdint.h>
#include <vector>
/** The bus with the chips that a test puts on it. */
struct TwoWire {
    struct Chip { bool wide = false, asleep = false; std::map<uint16_t, uint8_t> reg; uint16_t at = 0; int errors = 0; };     // wide: registers have 16 bits
    std::map<int, Chip> chips;
    int to = 0;
    std::vector<uint8_t> tx, rx;
    void   begin(int, int) {}
    void   beginTransmission(int a) { to = a; tx.clear(); }
    size_t write(uint8_t b) { tx.push_back(b); return 1; }
    int    endTransmission(bool = true) {
        auto it = chips.find(to);
        if (it == chips.end() || it->second.asleep) { if (it != chips.end() && tx.size()) it->second.errors++; return 2; }
        Chip& c = it->second;
        const size_t head = c.wide ? 2 : 1;
        if (tx.size() < head) return 0;
        c.at = c.wide ? (uint16_t)(tx[0] << 8 | tx[1]) : tx[0];
        for (size_t i = head; i < tx.size(); i++) c.reg[c.at++] = tx[i];
        return 0;
    }
    size_t requestFrom(int a, size_t n) { rx.clear(); auto it = chips.find(a); if (it == chips.end() || it->second.asleep) return 0; for (size_t i = 0; i < n; i++) rx.push_back(it->second.reg[it->second.at++]); return n; }
    int    read() { if (rx.empty()) return -1; const int b = rx[0]; rx.erase(rx.begin()); return b; }
};
inline TwoWire Wire;
