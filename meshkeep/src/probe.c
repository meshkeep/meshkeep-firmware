/* See probe.h. The invite and depot provisioning are the C ABI test's
 * fixtures from meshkeep-core: test material, never a real channel. */
#include "probe.h"

/* The probe joins a test channel whose secret is public. Never in a release. */
#if defined(MESHKEEP_RELEASE)
#error "the Meshkeep boot probe must not be in a release build"
#endif
#if !MESHKEEP_PROBE
#error "the Meshkeep boot probe is built only in mk_probe_ envs"
#endif

#include <stdio.h>
#include <string.h>

#include "fixtures.h"

static void say(mk_probe_print print, const char *what, int32_t r) {
    char line[96];
    snprintf(line, sizeof line, "meshkeep: %s failed %ld", what, (long)r);
    print(line);
}

/* Acknowledges every persist without writing it: the probe keeps nothing. */
static int32_t drain(mk_core *c, mk_now n, unsigned *persists, unsigned *events) {
    static uint8_t buf[MK_RECORD_MAX];
    uint8_t kind, key[MK_KEY_LEN];
    size_t len;
    for (;;) {
        int32_t r = mk_poll_output(c, &kind, key, buf, sizeof buf, &len);
        if (r <= 0) return r;
        if (kind == MK_OUT_PERSIST) {
            (*persists)++;
            r = mk_persist_done(c, n, true);
            if (r != MK_OK) return r;
        } else {
            (*events)++;
        }
    }
}

int32_t mk_probe_run(const mk_platform *p, int depot, uint64_t mono_ms, mk_probe_print print) {
    char line[128];
    uint32_t v = mk_abi_version();
    snprintf(line, sizeof line, "meshkeep: abi %lu.%lu, heap budget %lu",
             (unsigned long)(v >> 16), (unsigned long)(v & 0xffff),
             (unsigned long)p->heap_budget);
    print(line);

    /* A depot's log is in RAM until the flash store lands (spec #70): only
     * the geometry is read, and the core clamps it to a quarter of the
     * budget. */
    static mk_storage_ops ram_log;
    memset(&ram_log, 0, sizeof ram_log);
    ram_log.block_size = 4096;
    ram_log.block_count = 5;
    ram_log.prog_size = 4;
    mk_platform plat = *p;
    plat.store = depot ? &ram_log : NULL;

    mk_core *c = NULL;
    int32_t r = mk_init(MK_ABI_MAJOR, MK_ABI_MINOR, &plat, &c);
    if (r != MK_OK) { say(print, "init", r); return r; }

    mk_now n = { mono_ms, 0 };
    if (depot) {
        r = mk_configure(c, n, MK_CFG_DEPOT_CHANNEL, FIX_DEPOT_PROVISIONING,
                         sizeof FIX_DEPOT_PROVISIONING);
    } else {
        r = mk_configure(c, n, MK_CFG_INVITE, (const uint8_t *)FIX_INVITE, strlen(FIX_INVITE));
    }
    if (r != MK_OK) { say(print, depot ? "depot channel" : "invite", r); return r; }

    r = mk_start(c, n);
    if (r != MK_OK) { say(print, "start", r); return r; }

    unsigned persists = 0, events = 0;
    r = drain(c, n, &persists, &events);
    if (r < 0) { say(print, "drain", r); return r; }

    mk_status st;
    memset(&st, 0, sizeof st);
    st.size = sizeof st;
    r = mk_status_read(c, &st);
    if (r != MK_OK) { say(print, "status", r); return r; }
    snprintf(line, sizeof line,
             "meshkeep: roles %u, caps %lu, %u persists, %u events, heap %lu used, %lu peak",
             (unsigned)st.roles, (unsigned long)st.capabilities, persists, events,
             (unsigned long)st.heap_used, (unsigned long)st.heap_peak);
    print(line);
    return MK_OK;
}
