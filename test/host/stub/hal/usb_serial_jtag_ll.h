// Host stub: does the computer see the USB port of the chip, and the packet that waits in it
#pragma once
#include <stdint.h>
#include <string.h>
#include <algorithm>
#include <string>
struct usb_serial_jtag_pull_override_vals_t { bool dp_pu, dm_pu, dp_pd, dm_pd; };
inline bool g_usbSeen = true;
inline void usb_serial_jtag_ll_phy_enable_pull_override(const usb_serial_jtag_pull_override_vals_t* v) { g_usbSeen = v->dp_pu; }
inline void usb_serial_jtag_ll_phy_disable_pull_override() { g_usbSeen = true; }
inline std::string g_usbFifo;               // the chip takes the next packet only when this one has been read
inline uint32_t usb_serial_jtag_ll_read_rxfifo(uint8_t* d, uint32_t n) { n = std::min<uint32_t>(n, g_usbFifo.size()); memcpy(d, g_usbFifo.data(), n); g_usbFifo.erase(0, n); return n; }
