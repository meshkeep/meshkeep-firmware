/* Link proof for the Meshkeep core: drives the C ABI once at boot and
 * reports on serial. Not depot or companion behaviour. */
#pragma once

#include <stdint.h>

#include "meshkeep.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Prints one plain-ASCII line, no newline. */
typedef void (*mk_probe_print)(const char *line);

/* Creates the node with `p`, provisions a depot channel (depot != 0) or
 * joins with an invite, starts it and prints the status. `p->store` is
 * replaced: a depot gets a RAM log of five 4 KB blocks, the smallest the
 * core accepts, so its budget must be at least 80 KB. The node stays
 * allocated. Returns MK_OK or the first error. */
int32_t mk_probe_run(const mk_platform *p, int depot, uint64_t mono_ms, mk_probe_print print);

#ifdef __cplusplus
}
#endif
