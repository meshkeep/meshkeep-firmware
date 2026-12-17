/* The access point's password and SSID (meshkeep-spec web-interface.md, AP
 * password). Randomness comes from the caller. Host-tested by
 * meshkeep/test/wifi_test.cpp. */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* ---- AP password and SSID ---- */

#define MKW_PWD_DRAWN 10 /* characters in a drawn password */
#define MKW_PWD_MIN 8    /* WPA2 limits for one set by hand */
#define MKW_PWD_MAX 63
#define MKW_SSID_LEN 13 /* "Meshkeep-XXXX" */

/* 31 characters with no 0, 1, i, l or o. */
extern const char MKW_PWD_ALPHABET[];

/* Fills `buf` with `n` random bytes. */
typedef void (*mkw_random_fn)(void *ctx, uint8_t *buf, size_t n);

/* Draws a password of MKW_PWD_DRAWN characters from MKW_PWD_ALPHABET, one
 * byte per character by rejection (bytes 248 to 255 are drawn again), so
 * every character is equally likely. */
void mkw_pwd_draw(mkw_random_fn rnd, void *ctx, char out[MKW_PWD_DRAWN + 1]);

/* 8 to 63 printable ASCII characters (0x20 to 0x7E). */
bool mkw_pwd_valid(const char *pwd);

/* "Meshkeep-" and the last 2 bytes of the access point MAC, upper-case hex. */
void mkw_ssid(const uint8_t mac[6], char out[MKW_SSID_LEN + 1]);
