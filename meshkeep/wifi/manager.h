// The ESP32 WiFi manager (meshkeep-spec#77): the access point and its
// password, when it is on, its CLI and the display screen while it is on
// (web-interface.md, WiFi). The station is upstream's, on companions only;
// ESP-NOW is not touched here. Everything runs in the loop task.
//
// On boards without WiFi every call is a stub, so shared code needs no
// guards.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "ap_password.h"
#include "policy.h"

class DisplayDriver;

#if defined(ESP32)

// At boot. `role` is MKW_DEPOT or MKW_COMPANION; `enabled` is upstream's
// wifi.enabled (companions). `channel` gives the ESP-NOW channel, read at
// each start of the access point and polled while it is on: a change
// restarts it. NULL means 1. The access point starts only while it would
// leave `reserve` bytes of internal heap free. Draws and saves the AP
// password at first boot.
void mkw_begin(uint8_t role, bool enabled, uint8_t (*channel)(), size_t reserve);

// Every pass of the loop: the button, users, and the on-demand rule.
void mkw_loop();

// `get wifi.ap.pwd`, `set wifi.ap.pwd [password]`, `wifi on [minutes]`,
// `wifi off`, and the refusal of every wifi secret over an untrusted
// `link` (MKW_LINK_*). Writes the reply and returns true if the line was
// ours; false passes it on.
bool mkw_command(const char *line, uint8_t link, char *reply, size_t cap);

// The web server's open WebSockets (meshkeep-spec#197): they hold a depot's
// access point on past its window, as associated stations do.
void mkw_set_websockets(unsigned n);

// The access point is up.
bool mkw_ap_on();

// The WiFi radio is running, so esp_fill_random is a true RNG without the
// bootloader entropy source (which must not be turned on while it runs).
bool mkw_rf_on();

// Which netif a connected socket's local address is on: MKW_NETIF_AP,
// MKW_NETIF_STA or MKW_NETIF_NONE (meshkeep-spec#197 picks the transport).
uint8_t mkw_sock_netif(int fd);

// While the access point is on, owns the display and returns true; the
// caller then leaves it alone. Shows the SSID, password and address at each
// start and short press, and blanks after upstream's timeout. A long press
// of the button hands the display back until the next short press or start.
bool mkw_display(DisplayDriver *d);

#else

inline void mkw_begin(uint8_t, bool, uint8_t (*)(), size_t) {}
inline void mkw_loop() {}
inline bool mkw_command(const char *, uint8_t, char *, size_t) { return false; }
inline bool mkw_display(DisplayDriver *) { return false; }

#endif
