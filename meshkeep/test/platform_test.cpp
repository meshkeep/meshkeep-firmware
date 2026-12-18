// Host test of meshkeep/common/platform.cpp: aligned allocator with realloc
// and the heap figures. Built with -DMK_PLATFORM_HOST.
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "platform.h"

static int failures;
#define CHECK(c)                                                    \
  do {                                                              \
    if (!(c)) {                                                     \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);           \
      failures++;                                                   \
    }                                                               \
  } while (0)

static void test_alloc() {
  const size_t aligns[] = {1, 4, 8, 16, 32, 64};
  for (size_t i = 0; i < sizeof aligns / sizeof aligns[0]; i++) {
    size_t a = aligns[i];
    uint8_t *p = (uint8_t *)mk_platform_alloc(NULL, 100, a);
    CHECK(p != NULL);
    CHECK(((uintptr_t)p & (a - 1)) == 0);
    for (int k = 0; k < 100; k++) p[k] = (uint8_t)(k * 3 + 1);
    // Grow, keeping the contents.
    uint8_t *q = (uint8_t *)mk_platform_realloc(NULL, p, 100, a, 200);
    CHECK(q != NULL);
    CHECK(((uintptr_t)q & (a - 1)) == 0);
    for (int k = 0; k < 100; k++) CHECK(q[k] == (uint8_t)(k * 3 + 1));
    for (int k = 100; k < 200; k++) q[k] = (uint8_t)k;
    // Shrink, keeping the contents.
    uint8_t *r = (uint8_t *)mk_platform_realloc(NULL, q, 200, a, 50);
    CHECK(r != NULL);
    CHECK(((uintptr_t)r & (a - 1)) == 0);
    for (int k = 0; k < 50; k++) CHECK(r[k] == (uint8_t)(k * 3 + 1));
    mk_platform_free(NULL, r, 50, a);
  }
  // Realloc from NULL allocates.
  uint8_t *p = (uint8_t *)mk_platform_realloc(NULL, NULL, 0, 32, 16);
  CHECK(p != NULL && ((uintptr_t)p & 31) == 0);
  mk_platform_free(NULL, p, 16, 32);
  // Free of NULL is harmless.
  mk_platform_free(NULL, NULL, 0, 1);
  mk_platform_free(NULL, NULL, 0, 64);
}

static void test_heap() {
  mk_heap h;
  mk_heap_init(&h);
  char b[96];
  mk_heap_format(&h, b, sizeof b);
  CHECK(strstr(b, "at start not checked") != NULL);
  h.start_free = 5000;
  mk_heap_note(&h, 4000, 3000);
  mk_heap_note(&h, 3500, 2000);
  mk_heap_note(&h, 3900, 2500);
  int n = mk_heap_format(&h, b, sizeof b);
  CHECK(strcmp(b, "heap free 3900, largest 2500, min 3500, at start 5000") == 0);
  CHECK(n == (int)strlen(b));
  // A platform minimum below every sample is kept; an unset one reads as the current figure.
  h.min_free = 100;
  mk_heap_format(&h, b, sizeof b);
  CHECK(strstr(b, "min 100,") != NULL);
  mk_heap_init(&h);
  h.free_now = 7;
  mk_heap_format(&h, b, sizeof b);
  CHECK(strstr(b, "free 7,") != NULL && strstr(b, "min 7,") != NULL);
  // Truncates inside the buffer.
  char s[8];
  mk_heap_format(&h, s, sizeof s);
  CHECK(strlen(s) == 7);
}

int main() {
  test_alloc();
  test_heap();
  if (failures) {
    printf("%d failed\n", failures);
    return 1;
  }
  printf("platform tests passed\n");
  return 0;
}
