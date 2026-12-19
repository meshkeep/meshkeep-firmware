// Host test of meshkeep/depot/bench.h. run.sh builds it with the flags read
// from [meshkeep_bench] in platformio.ini, so the test and the images agree.
#include <stdio.h>
#include <string.h>

#include "bench.h"

struct FakePrefs {
  float freq = 869.618f, bw = 62.5f;
  unsigned char sf = 8, cr = 5;
  signed char tx_power_dbm = 22;
  unsigned char advert_loc_policy = 1, disable_fwd = 1, advert_interval = 1, flood_advert_interval = 47;
};

struct FakeCompanionPrefs {
  float freq = 869.618f, bw = 62.5f;
  unsigned char sf = 8, cr = 5;
  signed char tx_power_dbm = 22;
  unsigned char advert_loc_policy = 1;
  bool repeat_on = true;
  void setRepeatEn(bool en) { repeat_on = en; }
};

static int failures;
#define CHECK(c)                                          \
  do {                                                    \
    if (!(c)) {                                           \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
      failures++;                                         \
    }                                                     \
  } while (0)

int main() {
  FakePrefs p;
  mk_bench_force(p);
  CHECK(p.freq == 869.462f);
  CHECK(p.bw == 62.5f && p.sf == 8 && p.cr == 8);
  CHECK(p.tx_power_dbm == -9);
  CHECK(p.advert_loc_policy == 0);
  CHECK(p.disable_fwd == 0 && p.advert_interval == 0 && p.flood_advert_interval == 0);
  FakeCompanionPrefs cp;
  mk_bench_force_companion(cp);
  CHECK(cp.freq == 869.462f);
  CHECK(cp.bw == 62.5f && cp.sf == 8 && cp.cr == 8);
  CHECK(cp.tx_power_dbm == -9);
  CHECK(cp.advert_loc_policy == 0);
  CHECK(!cp.repeat_on);
  CHECK(strstr(mk_bench_banner, "869.462 MHz") != nullptr);
  CHECK(strstr(mk_bench_banner, "869.618") == nullptr);
  CHECK(strstr(mk_bench_banner, "cr 4/8") != nullptr && strstr(mk_bench_banner, "tx -9 dBm") != nullptr);
  CHECK(strstr(mk_bench_banner, "repeat on") != nullptr);
  CHECK(strstr(mk_bench_banner_companion, "869.462 MHz") != nullptr);
  CHECK(strstr(mk_bench_banner_companion, "869.618") == nullptr);
  CHECK(strstr(mk_bench_banner_companion, "repeat off") != nullptr && strstr(mk_bench_banner_companion, "repeat on") == nullptr);
  CHECK(mk_bench_refuses("tempradio 869.6 62.5 8 8 10"));
  CHECK(mk_bench_refuses("set tx 22") && mk_bench_refuses("set tx"));
  // Forms upstream's handler accepts: leading spaces, an "NN|" prefix, both.
  CHECK(mk_bench_refuses(" set tx 22") && mk_bench_refuses("   tempradio 869.6 62.5 8 8 1"));
  CHECK(mk_bench_refuses("01|tempradio 869.6 62.5 8 8 10") && mk_bench_refuses("01|set tx 22"));
  CHECK(mk_bench_refuses("  01|set tx 22") && mk_bench_refuses("01| set tx 22") && mk_bench_refuses("ab|set tx 1"));
  CHECK(mk_bench_refuses("\tset tx 22") && mk_bench_refuses("SET TX 22") && mk_bench_refuses("Tempradio 1"));
  CHECK(mk_bench_refuses("set tx\t22") && mk_bench_refuses("tempradio\t1"));
  CHECK(mk_bench_refuses("set repeat on") && mk_bench_refuses("01|set repeat on") && mk_bench_refuses("SET REPEAT ON"));
  CHECK(mk_bench_refuses("set repeat off") && mk_bench_refuses("  01| set repeat on") && mk_bench_refuses("set repeat"));
  CHECK(!mk_bench_refuses("get repeat") && !mk_bench_refuses("set repeatx on"));
  CHECK(!mk_bench_refuses("01|get tx") && !mk_bench_refuses("01|set txdelay 1"));
  CHECK(!mk_bench_refuses("set txdelay 1") && !mk_bench_refuses("set radio 869.5,62.5,8,8"));
  CHECK(!mk_bench_refuses("get tx") && !mk_bench_refuses("meshkeep status") && !mk_bench_refuses(""));
  if (failures) return 1;
  printf("bench tests passed\n");
  return 0;
}
