#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "openspeedy.h"

/* ── Function pointer types for intercepted functions ────────── */

typedef int (*clock_gettime_fn)(clockid_t clk_id, struct timespec *tp);
typedef int (*clock_nanosleep_fn)(clockid_t clockid, int flags,
                                  const struct timespec *request,
                                  struct timespec *remain);
typedef unsigned int (*sleep_fn)(unsigned int seconds);
typedef int (*usleep_fn)(useconds_t usec);
typedef int (*nanosleep_fn)(const struct timespec *req, struct timespec *rem);
typedef int (*poll_fn)(struct pollfd *fds, nfds_t nfds, int timeout);
typedef int (*ppoll_fn)(struct pollfd *fds, nfds_t nfds,
                        const struct timespec *tmo_p, const sigset_t *sigmask);
typedef int (*select_fn)(int nfds, fd_set *readfds, fd_set *writefds,
                         fd_set *exceptfds, struct timeval *timeout);
typedef int (*epoll_wait_fn)(int epfd, struct epoll_event *events,
                             int maxevents, int timeout);
typedef int (*epoll_pwait_fn)(int epfd, struct epoll_event *events,
                              int maxevents, int timeout,
                              const sigset_t *sigmask);
typedef int (*epoll_pwait2_fn)(int epfd, struct epoll_event *events,
                               int maxevents, const struct timespec *timeout,
                               const sigset_t *sigmask);

/* ── Original function pointers ──────────────────────────────── */

static clock_gettime_fn   real_clock_gettime;
static clock_nanosleep_fn real_clock_nanosleep;
static sleep_fn           real_sleep;
static usleep_fn          real_usleep;
static nanosleep_fn       real_nanosleep;
static poll_fn            real_poll;
static ppoll_fn           real_ppoll;
static select_fn          real_select;
static epoll_wait_fn      real_epoll_wait;
static epoll_pwait_fn     real_epoll_pwait;
static epoll_pwait2_fn    real_epoll_pwait2;

/* ── Initialization ──────────────────────────────────────────── */

static int init_done;
static int init_lock;

static void resolve_symbols(void)
{
    real_clock_gettime   = (clock_gettime_fn)dlsym(RTLD_NEXT, "clock_gettime");
    real_clock_nanosleep = (clock_nanosleep_fn)dlsym(RTLD_NEXT, "clock_nanosleep");
    real_sleep           = (sleep_fn)dlsym(RTLD_NEXT, "sleep");
    real_usleep          = (usleep_fn)dlsym(RTLD_NEXT, "usleep");
    real_nanosleep       = (nanosleep_fn)dlsym(RTLD_NEXT, "nanosleep");
    real_poll            = (poll_fn)dlsym(RTLD_NEXT, "poll");
    real_ppoll           = (ppoll_fn)dlsym(RTLD_NEXT, "ppoll");
    real_select          = (select_fn)dlsym(RTLD_NEXT, "select");
    real_epoll_wait      = (epoll_wait_fn)dlsym(RTLD_NEXT, "epoll_wait");
    real_epoll_pwait     = (epoll_pwait_fn)dlsym(RTLD_NEXT, "epoll_pwait");
    real_epoll_pwait2    = (epoll_pwait2_fn)dlsym(RTLD_NEXT, "epoll_pwait2");
}

static void init_slow(void)
{
    int expected = 0;
    if (__atomic_compare_exchange_n(&init_lock, &expected, 1, 0,
                                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        resolve_symbols();
        __atomic_store_n(&init_done, 1, __ATOMIC_RELEASE);
        __atomic_store_n(&init_lock, 0, __ATOMIC_RELEASE);
    } else {
        while (!__atomic_load_n(&init_done, __ATOMIC_ACQUIRE)) {
            /* Another thread is resolving the symbols. */
        }
    }
}

static inline void ensure_init(void)
{
    if (__builtin_expect(!__atomic_load_n(&init_done, __ATOMIC_ACQUIRE), 0))
        init_slow();
}

/* ── Tiny lock helpers (non-recursive, never held across syscalls) ─ */

static inline int trylock(int *lock)
{
    int expected = 0;
    return __atomic_compare_exchange_n(lock, &expected, 1, 0,
                                       __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

static inline void unlock(int *lock)
{
    __atomic_store_n(lock, 0, __ATOMIC_RELEASE);
}

/* Bounded spin acquire for the short anchor-update critical section.
 * Bounded so a signal handler re-entering a hook can never deadlock. */
static inline int trylock_spin(int *lock)
{
    for (int i = 0; i < 200; i++) {
        if (trylock(lock))
            return 1;
        for (int j = 0; j < 32; j++)
            __asm__ __volatile__("pause");
    }
    return 0;
}

/* ── Shared memory mapping (persistent, read-only) ───────────── */

static struct speed_state *shm_map;
static uint64_t map_epoch;
static dev_t shm_dev;
static ino_t shm_ino;
static int remap_lock;
static int64_t last_maintenance_ns;

static struct speed_state *map_shm_file(dev_t *dev_out, ino_t *ino_out)
{
    int fd = shm_open(SHM_NAME, O_RDONLY, 0);
    if (fd < 0)
        return NULL;

    struct stat st;
    /* Guard against the race where the creator has not ftruncate()'d yet;
     * mapping a smaller file would raise SIGBUS on access. */
    if (fstat(fd, &st) != 0 || st.st_size < (off_t)sizeof(struct speed_state)) {
        close(fd);
        return NULL;
    }

    void *p = mmap(NULL, sizeof(struct speed_state), PROT_READ,
                   MAP_SHARED, fd, 0);
    close(fd);
    if (p == MAP_FAILED)
        return NULL;

    if (dev_out) *dev_out = st.st_dev;
    if (ino_out) *ino_out = st.st_ino;
    return (struct speed_state *)p;
}

/* ── Speed state anchor ─────────────────────────────────────────
 *
 * The virtual monotonic clock is piecewise linear:
 *   virtual = base_virt + (real - base_real) * mult
 * Anchor updates happen only when speedctl/GUI posts a new command, so
 * readers are lock-free (published via a ring of immutable slots).
 */
struct anchor {
    uint64_t shm_seq;
    uint64_t epoch;
    int      initialized;  /* 0: virtual == real (passthrough) */
    double   mult;
    int64_t  base_real_ns;
    int64_t  base_virt_ns;
};

#define ANCHOR_SLOTS 8
#define SENTINEL_SEQ UINT64_MAX
#define NS_PER_SEC 1000000000LL
#define MIN_MAP_RETRY_NS 250000000LL
#define VALIDATE_INTERVAL_NS 1000000000LL

static struct anchor anchors[ANCHOR_SLOTS];
static int cur_anchor;
static int update_lock;

static void read_anchor(struct anchor *a)
{
    int idx = __atomic_load_n(&cur_anchor, __ATOMIC_ACQUIRE);
    struct anchor *s = &anchors[idx];
    a->shm_seq      = __atomic_load_n(&s->shm_seq, __ATOMIC_RELAXED);
    a->epoch        = __atomic_load_n(&s->epoch, __ATOMIC_RELAXED);
    a->initialized  = __atomic_load_n(&s->initialized, __ATOMIC_RELAXED);
    __atomic_load(&s->mult, &a->mult, __ATOMIC_RELAXED);
    a->base_real_ns = __atomic_load_n(&s->base_real_ns, __ATOMIC_RELAXED);
    a->base_virt_ns = __atomic_load_n(&s->base_virt_ns, __ATOMIC_RELAXED);
}

static void publish_anchor(uint64_t shm_seq, uint64_t epoch, int initialized,
                           double mult, int64_t base_real_ns,
                           int64_t base_virt_ns)
{
    int cur = __atomic_load_n(&cur_anchor, __ATOMIC_RELAXED);
    int next = (cur + 1) & (ANCHOR_SLOTS - 1);
    struct anchor *s = &anchors[next];

    __atomic_store_n(&s->shm_seq, shm_seq, __ATOMIC_RELAXED);
    __atomic_store_n(&s->epoch, epoch, __ATOMIC_RELAXED);
    __atomic_store_n(&s->initialized, initialized, __ATOMIC_RELAXED);
    __atomic_store(&s->mult, &mult, __ATOMIC_RELAXED);
    __atomic_store_n(&s->base_real_ns, base_real_ns, __ATOMIC_RELAXED);
    __atomic_store_n(&s->base_virt_ns, base_virt_ns, __ATOMIC_RELAXED);
    __atomic_store_n(&cur_anchor, next, __ATOMIC_RELEASE);
}

/* ── Time helpers ─────────────────────────────────────────────── */

static inline int64_t ts_to_ns(const struct timespec *ts)
{
    if (ts->tv_sec > 9000000000LL)
        return INT64_MAX;
    if (ts->tv_sec < -9000000000LL)
        return INT64_MIN;
    return (int64_t)ts->tv_sec * NS_PER_SEC + ts->tv_nsec;
}

static inline void ns_to_ts(int64_t ns, struct timespec *ts)
{
    ts->tv_sec = (time_t)(ns / NS_PER_SEC);
    ts->tv_nsec = (long)(ns % NS_PER_SEC);
    if (ts->tv_nsec < 0) {
        ts->tv_sec--;
        ts->tv_nsec += NS_PER_SEC;
    }
}

static inline int64_t ldouble_to_i64(long double v)
{
    if (!(v == v)) /* NaN */
        return 0;
    if (v >= (long double)INT64_MAX)
        return INT64_MAX;
    if (v <= (long double)INT64_MIN)
        return INT64_MIN;
    return (int64_t)v;
}

/* Scale a positive duration by "divide by mult". */
static inline int64_t scale_duration_ns(int64_t ns, double mult)
{
    if (ns <= 0 || !(mult > 0.0))
        return 0;
    long double v = (long double)ns / (long double)mult;
    if (v >= (long double)INT64_MAX)
        return INT64_MAX;
    if (v > 0.0L && v < 0.5L)
        return 1; /* never collapse a positive wait into a busy spin */
    return ldouble_to_i64(v + 0.5L);
}

/* Scale a remaining (scaled) duration back to virtual time. */
static inline int64_t unscale_duration_ns(int64_t ns, double mult)
{
    if (ns <= 0 || !(mult > 0.0))
        return 0;
    long double v = (long double)ns * (long double)mult;
    if (v >= (long double)INT64_MAX)
        return INT64_MAX;
    return ldouble_to_i64(v + 0.5L);
}

static inline int64_t anchor_virtual_ns(const struct anchor *a, int64_t real_ns)
{
    long double delta = (long double)(real_ns - a->base_real_ns) *
                        (long double)a->mult;
    return ldouble_to_i64((long double)a->base_virt_ns + delta);
}

static inline int64_t anchor_real_ns_from_virtual(const struct anchor *a,
                                                  int64_t virt_ns)
{
    long double delta = ((long double)virt_ns -
                         (long double)a->base_virt_ns) /
                        (long double)a->mult;
    return ldouble_to_i64((long double)a->base_real_ns + delta);
}

static int64_t real_monotonic_ns(void)
{
    struct timespec ts;
    if (!real_clock_gettime || real_clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return ts_to_ns(&ts);
}

/* Fresh real timestamp used as the base of a newly published anchor. Using
 * a timestamp captured earlier by a preempted caller could place the switch
 * point in the past and make concurrent readers see the timeline dip. */
static inline int64_t anchor_update_now(int have_now, int64_t now_hint)
{
    int64_t now = real_monotonic_ns();
    if (now > 0)
        return now;
    return have_now ? now_hint : 0;
}

static inline int is_monotonic_clock(clockid_t clk_id)
{
    return clk_id == CLOCK_MONOTONIC ||
           clk_id == CLOCK_MONOTONIC_RAW ||
           clk_id == CLOCK_MONOTONIC_COARSE;
}

/* ── Shared memory state reader (seqlock) ────────────────────── */

static int read_shm_state(struct speed_state *shm, double *mult,
                          int *enabled, uint64_t *seq)
{
    uint32_t ver = __atomic_load_n(&shm->version, __ATOMIC_ACQUIRE);

    for (int i = 0; i < 32; i++) {
        uint64_t s1 = __atomic_load_n(&shm->cmd_seq, __ATOMIC_ACQUIRE);
        if (ver >= SPEEDY_PROTOCOL_VERSION && (s1 & 1ULL))
            continue;
        int en = __atomic_load_n(&shm->enabled, __ATOMIC_RELAXED);
        double m;
        __atomic_load(&shm->multiplier, &m, __ATOMIC_RELAXED);
        uint64_t s2 = __atomic_load_n(&shm->cmd_seq, __ATOMIC_ACQUIRE);
        if (s1 == s2 &&
            (ver < SPEEDY_PROTOCOL_VERSION || !(s2 & 1ULL))) {
            *mult = m;
            *enabled = en;
            *seq = s2;
            return 1;
        }
    }
    return 0;
}

/* ── Periodic mapping validation / lazy attach ───────────────── */

static void maybe_maintenance(int have_now, int64_t now_hint)
{
    struct speed_state *cur = __atomic_load_n(&shm_map, __ATOMIC_ACQUIRE);
    int64_t interval = cur ? VALIDATE_INTERVAL_NS : MIN_MAP_RETRY_NS;
    int64_t now = have_now ? now_hint : real_monotonic_ns();
    int64_t last = __atomic_load_n(&last_maintenance_ns, __ATOMIC_RELAXED);

    if (last != 0 && now >= last && now - last < interval)
        return;
    if (!trylock(&remap_lock))
        return;

    cur = __atomic_load_n(&shm_map, __ATOMIC_ACQUIRE);
    interval = cur ? VALIDATE_INTERVAL_NS : MIN_MAP_RETRY_NS;
    last = __atomic_load_n(&last_maintenance_ns, __ATOMIC_RELAXED);
    if (last != 0 && now >= last && now - last < interval) {
        unlock(&remap_lock);
        return;
    }
    __atomic_store_n(&last_maintenance_ns, now, __ATOMIC_RELEASE);

    if (cur) {
        struct stat st;
        if (stat(SHM_PATH, &st) == 0 &&
            st.st_dev == shm_dev && st.st_ino == shm_ino) {
            unlock(&remap_lock);
            return;
        }
        /* Replaced or removed; never munmap the old mapping because other
         * threads may still hold a pointer to it. */
        dev_t d = 0;
        ino_t i = 0;
        struct speed_state *nm = map_shm_file(&d, &i);
        if (nm) {
            shm_dev = d;
            shm_ino = i;
            __atomic_store_n(&shm_map, nm, __ATOMIC_RELEASE);
        } else {
            __atomic_store_n(&shm_map, NULL, __ATOMIC_RELEASE);
        }
        __atomic_add_fetch(&map_epoch, 1, __ATOMIC_ACQ_REL);
    } else {
        dev_t d = 0;
        ino_t i = 0;
        struct speed_state *nm = map_shm_file(&d, &i);
        if (nm) {
            shm_dev = d;
            shm_ino = i;
            __atomic_store_n(&shm_map, nm, __ATOMIC_RELEASE);
            __atomic_add_fetch(&map_epoch, 1, __ATOMIC_ACQ_REL);
        }
    }
    unlock(&remap_lock);
}

/* ── Sync process-local anchor with shared memory ────────────── */

static void sync_state(int have_now, int64_t now_hint)
{
    struct speed_state *shm = __atomic_load_n(&shm_map, __ATOMIC_ACQUIRE);

    /* maybe_maintenance() is cheap on the hot path: it only does a couple
     * of atomic loads and compares timestamps; stat()/mmap() are rate-limited
     * to 1 Hz (validation) or 250 ms (lazy attach). */
    maybe_maintenance(have_now, now_hint);
    shm = __atomic_load_n(&shm_map, __ATOMIC_ACQUIRE);

    uint64_t epoch = __atomic_load_n(&map_epoch, __ATOMIC_ACQUIRE);

    if (!shm) {
        struct anchor a;
        read_anchor(&a);
        if (a.epoch == epoch)
            return;
        if (!trylock_spin(&update_lock))
            return;
        read_anchor(&a);
        uint64_t e2 = __atomic_load_n(&map_epoch, __ATOMIC_ACQUIRE);
        if (a.epoch == e2) {
            unlock(&update_lock);
            return;
        }
        if (a.initialized) {
            int64_t now = anchor_update_now(have_now, now_hint);
            int64_t virt = anchor_virtual_ns(&a, now);
            publish_anchor(SENTINEL_SEQ, e2, 1, 1.0, now, virt);
        } else {
            publish_anchor(SENTINEL_SEQ, e2, 0, 1.0, 0, 0);
        }
        unlock(&update_lock);
        return;
    }

    double mult;
    int enabled;
    uint64_t seq;
    if (!read_shm_state(shm, &mult, &enabled, &seq))
        return;

    struct anchor a;
    read_anchor(&a);
    if (a.epoch == epoch && a.shm_seq == seq)
        return;

    if (!trylock_spin(&update_lock))
        return;

    /* Make sure the mapping did not change while we were reading it. */
    if (__atomic_load_n(&shm_map, __ATOMIC_ACQUIRE) != shm ||
        __atomic_load_n(&map_epoch, __ATOMIC_ACQUIRE) != epoch) {
        unlock(&update_lock);
        return;
    }

    read_anchor(&a);
    if (a.epoch == epoch && a.shm_seq == seq) {
        unlock(&update_lock);
        return;
    }

    int64_t now = anchor_update_now(have_now, now_hint);
    int64_t virt_now = a.initialized ? anchor_virtual_ns(&a, now) : now;

    int want_scale = (enabled != 0);
    if (!isfinite(mult) || mult <= 0.0) {
        want_scale = 0;
        mult = 1.0;
    }
    if (mult < SPEEDY_MIN_MULTIPLIER)
        mult = SPEEDY_MIN_MULTIPLIER;
    if (mult > SPEEDY_MAX_MULTIPLIER)
        mult = SPEEDY_MAX_MULTIPLIER;

    if (want_scale && mult != 1.0) {
        publish_anchor(seq, epoch, 1, mult, now, virt_now);
    } else if (a.initialized) {
        /* Keep the virtual timeline continuous (advance at 1x instead of
         * jumping back to the raw monotonic clock). */
        publish_anchor(seq, epoch, 1, 1.0, now, virt_now);
    } else {
        publish_anchor(seq, epoch, 0, 1.0, 0, 0);
    }
    unlock(&update_lock);
}

/* Current scaling multiplier for duration-based hooks (1.0 = passthrough). */
static double effective_multiplier(void)
{
    sync_state(0, 0);
    struct anchor a;
    read_anchor(&a);
    if (!a.initialized)
        return 1.0;
    double m = a.mult;
    if (!isfinite(m) || m <= 0.0)
        return 1.0;
    return m;
}

/* ── clock_gettime ───────────────────────────────────────────── */

int clock_gettime(clockid_t clk_id, struct timespec *tp)
{
    ensure_init();
    if (!real_clock_gettime) {
        errno = ENOSYS;
        return -1;
    }

    int ret = real_clock_gettime(clk_id, tp);
    if (ret != 0 || !is_monotonic_clock(clk_id))
        return ret;

    int64_t now = ts_to_ns(tp);
    sync_state(1, now);

    struct anchor a;
    read_anchor(&a);
    if (a.initialized) {
        /* Clamp to the anchor base to stay monotonic if a concurrent anchor
         * update landed between sync_state() and read_anchor(). */
        int64_t eval_now = now < a.base_real_ns ? a.base_real_ns : now;
        int64_t virt = anchor_virtual_ns(&a, eval_now);
        /* Per-thread monotonic floor protects against the tiny window where
         * another thread publishes a new anchor concurrently. */
        static __thread int64_t last_virtual_ns;
        static __thread int last_virtual_valid;
        if (last_virtual_valid && virt < last_virtual_ns)
            virt = last_virtual_ns;
        last_virtual_ns = virt;
        last_virtual_valid = 1;
        ns_to_ts(virt, tp);
    }
    return ret;
}

/* ── sleep family ────────────────────────────────────────────── */

unsigned int sleep(unsigned int seconds)
{
    ensure_init();
    if (!real_sleep && !real_nanosleep)
        return seconds;

    double mult = effective_multiplier();

    if (mult == 1.0) {
        if (real_sleep)
            return real_sleep(seconds);
        struct timespec req = { .tv_sec = (time_t)seconds, .tv_nsec = 0 };
        return real_nanosleep(&req, NULL) == 0 ? 0 : seconds;
    }

    if (seconds == 0)
        return 0;
    if (!real_nanosleep)
        return real_sleep ? real_sleep((unsigned int)((double)seconds / mult))
                          : seconds;

    int64_t total = (int64_t)seconds * NS_PER_SEC;
    int64_t scaled = scale_duration_ns(total, mult);
    struct timespec req;
    struct timespec rem = { 0, 0 };
    ns_to_ts(scaled, &req);

    if (real_nanosleep(&req, &rem) == 0)
        return 0;
    if (errno == EINTR) {
        int64_t rem_ns = unscale_duration_ns(ts_to_ns(&rem), mult);
        uint64_t secs = ((uint64_t)rem_ns + NS_PER_SEC - 1) / NS_PER_SEC;
        return secs > UINT_MAX ? UINT_MAX : (unsigned int)secs;
    }
    return seconds;
}

int usleep(useconds_t usec)
{
    ensure_init();
    if (!real_usleep) {
        errno = ENOSYS;
        return -1;
    }

    double mult = effective_multiplier();
    if (mult == 1.0)
        return real_usleep(usec);

    long double scaled = (long double)usec / (long double)mult;
    if (scaled >= (long double)UINT_MAX)
        return real_usleep(UINT_MAX);
    useconds_t out = (useconds_t)ldouble_to_i64(scaled + 0.5L);
    return real_usleep(out);
}

int nanosleep(const struct timespec *req, struct timespec *rem)
{
    ensure_init();
    if (!real_nanosleep) {
        errno = ENOSYS;
        return -1;
    }
    if (!req)
        return real_nanosleep(req, rem);

    double mult = effective_multiplier();
    if (mult == 1.0)
        return real_nanosleep(req, rem);

    if (req->tv_sec < 0 || req->tv_nsec < 0 || req->tv_nsec >= NS_PER_SEC)
        return real_nanosleep(req, rem);

    int64_t scaled = scale_duration_ns(ts_to_ns(req), mult);
    struct timespec ts;
    ns_to_ts(scaled, &ts);

    int ret = real_nanosleep(&ts, rem);
    if (ret == -1 && errno == EINTR && rem) {
        int64_t rem_ns = unscale_duration_ns(ts_to_ns(rem), mult);
        ns_to_ts(rem_ns, rem);
    }
    return ret;
}

int clock_nanosleep(clockid_t clockid, int flags,
                    const struct timespec *request, struct timespec *remain)
{
    ensure_init();
    if (!real_clock_nanosleep)
        return ENOSYS;
    if (!request)
        return real_clock_nanosleep(clockid, flags, request, remain);

    int is_abs = (flags & TIMER_ABSTIME) != 0;

    if (is_abs) {
        /* Only the monotonic clock has a virtual counterpart. */
        if (clockid != CLOCK_MONOTONIC)
            return real_clock_nanosleep(clockid, flags, request, remain);
        if (request->tv_sec < 0 || request->tv_nsec < 0 ||
            request->tv_nsec >= NS_PER_SEC)
            return real_clock_nanosleep(clockid, flags, request, remain);

        sync_state(0, 0);
        struct anchor a;
        read_anchor(&a);
        if (!a.initialized)
            return real_clock_nanosleep(clockid, flags, request, remain);

        int64_t real_ns = anchor_real_ns_from_virtual(&a, ts_to_ns(request));
        if (real_ns < 0)
            real_ns = 0;
        struct timespec treq;
        ns_to_ts(real_ns, &treq);
        return real_clock_nanosleep(clockid, flags, &treq, remain);
    }

    /* Relative durations only make sense for the clocks the kernel accepts. */
    if (clockid != CLOCK_REALTIME && clockid != CLOCK_MONOTONIC &&
        clockid != CLOCK_BOOTTIME)
        return real_clock_nanosleep(clockid, flags, request, remain);

    double mult = effective_multiplier();
    if (mult == 1.0)
        return real_clock_nanosleep(clockid, flags, request, remain);
    if (request->tv_sec < 0 || request->tv_nsec < 0 ||
        request->tv_nsec >= NS_PER_SEC)
        return real_clock_nanosleep(clockid, flags, request, remain);

    int64_t scaled = scale_duration_ns(ts_to_ns(request), mult);
    struct timespec ts;
    ns_to_ts(scaled, &ts);

    int err = real_clock_nanosleep(clockid, flags, &ts, remain);
    if (err == EINTR && remain) {
        int64_t rem_ns = unscale_duration_ns(ts_to_ns(remain), mult);
        ns_to_ts(rem_ns, remain);
    }
    return err;
}

/* ── poll / ppoll / epoll_wait ───────────────────────────────── */

static int scale_timeout_ms(int timeout, double mult)
{
    long double v = (long double)timeout / (long double)mult;
    if (v < 1.0L)
        return 1; /* keep 0 as non-blocking only when the caller asked for it */
    if (v > (long double)INT_MAX)
        return INT_MAX;
    return (int)(v + 0.5L);
}

int poll(struct pollfd *fds, nfds_t nfds, int timeout)
{
    ensure_init();
    if (!real_poll) {
        errno = ENOSYS;
        return -1;
    }
    if (timeout <= 0)
        return real_poll(fds, nfds, timeout);

    double mult = effective_multiplier();
    if (mult == 1.0)
        return real_poll(fds, nfds, timeout);
    return real_poll(fds, nfds, scale_timeout_ms(timeout, mult));
}

int ppoll(struct pollfd *fds, nfds_t nfds, const struct timespec *tmo_p,
          const sigset_t *sigmask)
{
    ensure_init();
    if (!real_ppoll) {
        errno = ENOSYS;
        return -1;
    }
    if (!tmo_p)
        return real_ppoll(fds, nfds, tmo_p, sigmask);

    double mult = effective_multiplier();
    if (mult == 1.0)
        return real_ppoll(fds, nfds, tmo_p, sigmask);
    if (tmo_p->tv_sec < 0 || tmo_p->tv_nsec < 0 ||
        tmo_p->tv_nsec >= NS_PER_SEC)
        return real_ppoll(fds, nfds, tmo_p, sigmask);

    int64_t scaled = scale_duration_ns(ts_to_ns(tmo_p), mult);
    struct timespec ts;
    ns_to_ts(scaled, &ts);
    return real_ppoll(fds, nfds, &ts, sigmask);
}

int epoll_wait(int epfd, struct epoll_event *events, int maxevents,
               int timeout)
{
    ensure_init();
    if (!real_epoll_wait) {
        errno = ENOSYS;
        return -1;
    }
    if (timeout <= 0)
        return real_epoll_wait(epfd, events, maxevents, timeout);

    double mult = effective_multiplier();
    if (mult == 1.0)
        return real_epoll_wait(epfd, events, maxevents, timeout);
    return real_epoll_wait(epfd, events, maxevents,
                           scale_timeout_ms(timeout, mult));
}

int epoll_pwait(int epfd, struct epoll_event *events, int maxevents,
                int timeout, const sigset_t *sigmask)
{
    ensure_init();
    if (!real_epoll_pwait) {
        errno = ENOSYS;
        return -1;
    }
    if (timeout <= 0)
        return real_epoll_pwait(epfd, events, maxevents, timeout, sigmask);

    double mult = effective_multiplier();
    if (mult == 1.0)
        return real_epoll_pwait(epfd, events, maxevents, timeout, sigmask);
    return real_epoll_pwait(epfd, events, maxevents,
                            scale_timeout_ms(timeout, mult), sigmask);
}

int epoll_pwait2(int epfd, struct epoll_event *events, int maxevents,
                 const struct timespec *timeout, const sigset_t *sigmask)
{
    ensure_init();
    if (!real_epoll_pwait2) {
        errno = ENOSYS;
        return -1;
    }
    if (!timeout)
        return real_epoll_pwait2(epfd, events, maxevents, timeout, sigmask);

    double mult = effective_multiplier();
    if (mult == 1.0)
        return real_epoll_pwait2(epfd, events, maxevents, timeout, sigmask);
    if (timeout->tv_sec < 0 || timeout->tv_nsec < 0 ||
        timeout->tv_nsec >= NS_PER_SEC)
        return real_epoll_pwait2(epfd, events, maxevents, timeout, sigmask);

    int64_t scaled = scale_duration_ns(ts_to_ns(timeout), mult);
    struct timespec ts;
    ns_to_ts(scaled, &ts);
    return real_epoll_pwait2(epfd, events, maxevents, &ts, sigmask);
}

/* ── select ──────────────────────────────────────────────────── */

int select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
           struct timeval *timeout)
{
    ensure_init();
    if (!real_select) {
        errno = ENOSYS;
        return -1;
    }
    if (!timeout)
        return real_select(nfds, readfds, writefds, exceptfds, timeout);

    double mult = effective_multiplier();
    if (mult == 1.0)
        return real_select(nfds, readfds, writefds, exceptfds, timeout);
    if (timeout->tv_sec < 0 || timeout->tv_usec < 0 ||
        timeout->tv_usec >= 1000000)
        return real_select(nfds, readfds, writefds, exceptfds, timeout);

    long double total_us = (long double)timeout->tv_sec * 1000000.0L +
                           (long double)timeout->tv_usec;
    long double scaled_us = total_us / (long double)mult;
    if (total_us > 0.0L && scaled_us < 1.0L)
        scaled_us = 1.0L;

    struct timeval scaled;
    if (scaled_us > (long double)LONG_MAX * 1000000.0L) {
        scaled.tv_sec = LONG_MAX;
        scaled.tv_usec = 999999;
    } else {
        int64_t us = (int64_t)(scaled_us + 0.5L);
        scaled.tv_sec = (time_t)(us / 1000000);
        scaled.tv_usec = (suseconds_t)(us % 1000000);
    }

    int ret = real_select(nfds, readfds, writefds, exceptfds, &scaled);
    int saved_errno = errno;

    /* Linux select() writes the remaining time back into timeout; mirror
     * that in virtual time units. */
    if ((ret >= 0 || (ret < 0 && saved_errno == EINTR)) &&
        scaled.tv_sec >= 0 && scaled.tv_usec >= 0 &&
        scaled.tv_usec < 1000000) {
        int64_t rem_us = (int64_t)scaled.tv_sec * 1000000 + scaled.tv_usec;
        long double virt_us = (long double)rem_us * (long double)mult;
        if (virt_us > (long double)INT64_MAX)
            virt_us = (long double)INT64_MAX;
        int64_t vus = (int64_t)(virt_us + 0.5L);
        timeout->tv_sec = (time_t)(vus / 1000000);
        timeout->tv_usec = (suseconds_t)(vus % 1000000);
    }
    errno = saved_errno;
    return ret;
}

/* ── Library constructor ─────────────────────────────────────── */

__attribute__((constructor))
static void openspeedy_constructor(void)
{
    resolve_symbols();

    /* Initialize slot 0 as an inactive passthrough anchor. */
    anchors[0].shm_seq = SENTINEL_SEQ;
    anchors[0].epoch = 0;
    anchors[0].initialized = 0;
    anchors[0].mult = 1.0;

    dev_t d = 0;
    ino_t i = 0;
    struct speed_state *m = map_shm_file(&d, &i);
    if (m) {
        shm_dev = d;
        shm_ino = i;
        __atomic_store_n(&shm_map, m, __ATOMIC_RELEASE);
        __atomic_store_n(&map_epoch, 1, __ATOMIC_RELEASE);
    }

    __atomic_store_n(&init_done, 1, __ATOMIC_RELEASE);
}
