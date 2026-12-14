#ifndef OPENSPEEDY_H
#define OPENSPEEDY_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

/* ── Shared Memory Protocol ─────────────────────────────────── */

#define SHM_NAME "/openspeedy_shm"
#define SHM_PATH "/dev/shm/openspeedy_shm"
#define SHM_SIZE 4096

/* Protocol version 2 uses cmd_seq as a seqlock:
 *   writers post an odd value while updating, then the next even value.
 * Readers of version 1 shared memory keep working (no seqlock checks). */
#define SPEEDY_PROTOCOL_VERSION 2

/* Supported multiplier range (shared by library, CLI and GUI). */
#define SPEEDY_MIN_MULTIPLIER 0.001
#define SPEEDY_MAX_MULTIPLIER 1000.0

struct speed_state {
    double   multiplier;      /* Speed multiplier: 1.0 = normal */
    int      enabled;         /* 1 = active, 0 = bypass */
    uint64_t cmd_seq;         /* Even = stable, incremented by 2 per command */
    uint32_t version;         /* Protocol version */
    pid_t    controller_pid;  /* PID of the controlling process */
};

/* Keep the on-wire layout in sync with gui/openspeedy-gui (ctypes). */
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(struct speed_state) == 32, "speed_state layout changed");
_Static_assert(offsetof(struct speed_state, multiplier) == 0, "layout changed");
_Static_assert(offsetof(struct speed_state, enabled) == 8, "layout changed");
_Static_assert(offsetof(struct speed_state, cmd_seq) == 16, "layout changed");
_Static_assert(offsetof(struct speed_state, version) == 24, "layout changed");
_Static_assert(offsetof(struct speed_state, controller_pid) == 28, "layout changed");
#endif

#endif /* OPENSPEEDY_H */
