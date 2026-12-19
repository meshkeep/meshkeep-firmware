// Bench images (meshkeep-spec#281): the depot boots on the bench radio
// settings set by build flags, whatever prefs are stored on the board, with
// repeat on (as a real depot repeats), no adverts and no location in them. Nothing here is
// compiled without MESHKEEP_BENCH.
#pragma once

#if defined(MESHKEEP_BENCH) && defined(MESHKEEP_RELEASE)
#error "bench images are never released: drop MESHKEEP_RELEASE or use a mk_depot_ or mk_companion_ env"
#endif

#if defined(MESHKEEP_BENCH)

#if !defined(LORA_FREQ) || !defined(LORA_BW) || !defined(LORA_SF) || !defined(LORA_CR) || !defined(LORA_TX_POWER)
#error "a bench image sets LORA_FREQ, LORA_BW, LORA_SF, LORA_CR and LORA_TX_POWER (see [meshkeep_bench])"
#endif

// Two lines so a reordered build_flags cannot bring back the boot advert or full power.
#if defined(ENABLE_ADVERT_ON_BOOT) && ENABLE_ADVERT_ON_BOOT
#error "a bench image sends no boot advert: ENABLE_ADVERT_ON_BOOT must be 0 (see [meshkeep_bench])"
#endif
#if LORA_TX_POWER != -9
#error "a bench image runs at -9 dBm: LORA_TX_POWER must be -9 (see [meshkeep_bench])"
#endif

#define MK_BENCH_STR2(x) #x
#define MK_BENCH_STR(x) MK_BENCH_STR2(x)

// In the image, so a build can be checked for its frequency without a radio.
static const char mk_bench_banner[] = "meshkeep: bench radio " MK_BENCH_STR(LORA_FREQ) " MHz, bw " MK_BENCH_STR(
  LORA_BW) ", sf " MK_BENCH_STR(LORA_SF) ", cr 4/" MK_BENCH_STR(LORA_CR) ", tx " MK_BENCH_STR(
  LORA_TX_POWER) " dBm, repeat on, no adverts";
static const char mk_bench_banner_companion[] = "meshkeep: bench radio " MK_BENCH_STR(LORA_FREQ) " MHz, bw " MK_BENCH_STR(
  LORA_BW) ", sf " MK_BENCH_STR(LORA_SF) ", cr 4/" MK_BENCH_STR(LORA_CR) ", tx " MK_BENCH_STR(
  LORA_TX_POWER) " dBm, repeat off, no adverts";

// Overwrites the radio, repeat and advert prefs of a NodePrefs.
template <class P> void mk_bench_force(P &p) {
  p.freq = LORA_FREQ;
  p.bw = LORA_BW;
  p.sf = LORA_SF;
  p.cr = LORA_CR;
  p.tx_power_dbm = LORA_TX_POWER;
  p.advert_loc_policy = 0;  // ADVERT_LOC_NONE: no location block, as the stock repeater bench build
  p.disable_fwd = 0;  // repeat on: relays and traces run, as on a real depot
  p.advert_interval = 0;
  p.flood_advert_interval = 0;
}

// The companion NodePrefs has the radio and location settings and the
// repeat switch under `repeat`, and no periodic advert timers. A companion
// bench image repeats off: a client companion does not repeat and upstream
// refuses client repeat at the bench frequency.
template <class P> void mk_bench_force_companion(P &p) {
  p.freq = LORA_FREQ;
  p.bw = LORA_BW;
  p.sf = LORA_SF;
  p.cr = LORA_CR;
  p.tx_power_dbm = LORA_TX_POWER;
  p.advert_loc_policy = 0;  // ADVERT_LOC_NONE
  p.setRepeatEn(false);      // repeat off for companion bench images
}

// CLI lines a bench image refuses, on serial and over remote admin: they move
// the radio off the bench settings or raise power at once. `set radio`,
// `set freq` and the like only apply after a reboot, and the reboot restores the
// bench settings, so they are harmless and not refused. `set repeat` is
// refused in both directions, so a bench image keeps repeating.
#include <string.h>
#include <strings.h>
inline bool mk_bench_refuses(const char *line) {
  // Upstream's MyMesh::handleCommand skips leading spaces, then drops a
  // 3-byte "NN|" prefix when the line is longer than 4 bytes. Skip the same
  // (and tabs, and spaces after the prefix, and match without case) so no
  // form upstream accepts gets through; a few more are refused, which is safe.
  static const char *const words[] = {"tempradio", "set tx", "set repeat"};
  for (int pass = 0; pass < 2; pass++) {
    while (*line == ' ' || *line == '\t') line++;
    if (pass == 0 && strlen(line) > 4 && line[2] == '|') line += 3;
  }
  for (const char *w : words) {
    size_t n = strlen(w);
    if (strncasecmp(line, w, n) == 0 && (line[n] == 0 || line[n] == ' ' || line[n] == '\t')) return true;
  }
  return false;
}
#define MK_BENCH_REFUSED "ERR: refused on a bench image"

#endif
