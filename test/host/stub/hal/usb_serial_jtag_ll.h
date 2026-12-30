// Host stub: does the computer see the USB port of the chip?
#pragma once
struct usb_serial_jtag_pull_override_vals_t { bool dp_pu, dm_pu, dp_pd, dm_pd; };
inline bool g_usbSeen = true;
inline void usb_serial_jtag_ll_phy_enable_pull_override(const usb_serial_jtag_pull_override_vals_t* v) { g_usbSeen = v->dp_pu; }
inline void usb_serial_jtag_ll_phy_disable_pull_override() { g_usbSeen = true; }
