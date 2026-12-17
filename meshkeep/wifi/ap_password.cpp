// See ap_password.h.
#include "ap_password.h"

#include <stdio.h>
#include <string.h>

const char MKW_PWD_ALPHABET[] = "23456789abcdefghjkmnpqrstuvwxyz";

static const unsigned ALPHABET_LEN = sizeof MKW_PWD_ALPHABET - 1;   // 31
static const unsigned ACCEPT_BELOW = 256 / ALPHABET_LEN * ALPHABET_LEN;  // 248

void mkw_pwd_draw(mkw_random_fn rnd, void *ctx, char out[MKW_PWD_DRAWN + 1]) {
  int n = 0;
  while (n < MKW_PWD_DRAWN) {
    uint8_t b;
    rnd(ctx, &b, 1);
    if (b >= ACCEPT_BELOW) continue;
    out[n++] = MKW_PWD_ALPHABET[b % ALPHABET_LEN];
  }
  out[n] = 0;
}

bool mkw_pwd_valid(const char *pwd) {
  if (pwd == NULL) return false;
  size_t n = strlen(pwd);
  if (n < MKW_PWD_MIN || n > MKW_PWD_MAX) return false;
  for (size_t i = 0; i < n; i++) {
    unsigned char c = (unsigned char)pwd[i];
    if (c < 0x20 || c > 0x7E) return false;
  }
  return true;
}

void mkw_ssid(const uint8_t mac[6], char out[MKW_SSID_LEN + 1]) {
  snprintf(out, MKW_SSID_LEN + 1, "Meshkeep-%02X%02X", mac[4], mac[5]);
}
