#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include "openspeedy.h"

static struct speed_state *shm = NULL;

static void shm_cleanup(void)
{
    if (shm && shm != MAP_FAILED)
        munmap(shm, SHM_SIZE);
    shm = NULL;
}

/* Open the shared memory segment. When create == 0, only attach to an
 * existing segment (used by "status" so it has no side effects). */
static int shm_init(int create)
{
    int flags = create ? (O_CREAT | O_RDWR) : O_RDONLY;
    int fd = shm_open(SHM_NAME, flags, 0666);
    if (fd == -1) {
        if (!create && errno == ENOENT)
            return 1; /* Not created yet. */
        perror("shm_open");
        return -1;
    }

    struct stat st;
    if (fstat(fd, &st) == -1) {
        perror("fstat");
        close(fd);
        return -1;
    }
    if (create && st.st_size < SHM_SIZE) {
        if (ftruncate(fd, SHM_SIZE) == -1) {
            perror("ftruncate");
            close(fd);
            return -1;
        }
    }

    int prot = create ? (PROT_READ | PROT_WRITE) : PROT_READ;
    shm = mmap(NULL, SHM_SIZE, prot, MAP_SHARED, fd, 0);
    close(fd);
    if (shm == MAP_FAILED) {
        shm = NULL;
        perror("mmap");
        return -1;
    }

    if (create) {
        /* Upgrade / initialize the protocol to version 2. */
        uint32_t ver = __atomic_load_n(&shm->version, __ATOMIC_ACQUIRE);
        if (ver != SPEEDY_PROTOCOL_VERSION) {
            double one = 1.0;
            __atomic_store(&shm->multiplier, &one, __ATOMIC_RELAXED);
            __atomic_store_n(&shm->enabled, 0, __ATOMIC_RELAXED);
            __atomic_store_n(&shm->cmd_seq, 0ULL, __ATOMIC_RELAXED);
            __atomic_store_n(&shm->controller_pid, getpid(), __ATOMIC_RELAXED);
            __atomic_store_n(&shm->version, SPEEDY_PROTOCOL_VERSION,
                             __ATOMIC_RELEASE);
        }
    } else if (st.st_size < (off_t)sizeof(struct speed_state)) {
        munmap(shm, SHM_SIZE);
        shm = NULL;
        return 1;
    }
    return 0;
}

/* Seqlock write: odd seq while updating, then the next even value. */
static void send_cmd(double multiplier, int enabled)
{
    uint64_t seq = __atomic_load_n(&shm->cmd_seq, __ATOMIC_RELAXED) & ~1ULL;
    __atomic_store_n(&shm->cmd_seq, seq | 1ULL, __ATOMIC_RELEASE);
    __atomic_store(&shm->multiplier, &multiplier, __ATOMIC_RELAXED);
    __atomic_store_n(&shm->enabled, enabled, __ATOMIC_RELAXED);
    __atomic_store_n(&shm->controller_pid, getpid(), __ATOMIC_RELAXED);
    __atomic_store_n(&shm->cmd_seq, seq + 2ULL, __ATOMIC_RELEASE);
}

static void read_snapshot(double *mult, int *enabled, uint64_t *seq)
{
    uint32_t ver = __atomic_load_n(&shm->version, __ATOMIC_ACQUIRE);
    for (int i = 0; i < 64; i++) {
        uint64_t s1 = __atomic_load_n(&shm->cmd_seq, __ATOMIC_ACQUIRE);
        if (ver >= SPEEDY_PROTOCOL_VERSION && (s1 & 1ULL))
            continue;
        int en = __atomic_load_n(&shm->enabled, __ATOMIC_RELAXED);
        double m;
        __atomic_load(&shm->multiplier, &m, __ATOMIC_RELAXED);
        uint64_t s2 = __atomic_load_n(&shm->cmd_seq, __ATOMIC_ACQUIRE);
        if (s1 == s2 && (ver < SPEEDY_PROTOCOL_VERSION || !(s2 & 1ULL))) {
            *mult = m;
            *enabled = en;
            *seq = s2;
            return;
        }
    }
    __atomic_load(&shm->multiplier, mult, __ATOMIC_RELAXED);
    *enabled = __atomic_load_n(&shm->enabled, __ATOMIC_RELAXED);
    *seq = __atomic_load_n(&shm->cmd_seq, __ATOMIC_RELAXED);
}

static void cmd_status(void)
{
    int ret = shm_init(0);
    if (ret == 1) {
        printf("No shared memory (speed modifier not initialized)\n");
        return;
    }
    if (ret != 0)
        return;

    double mult;
    int enabled;
    uint64_t seq;
    read_snapshot(&mult, &enabled, &seq);

    printf("Multiplier: %.2fx\n", mult);
    printf("Status:     %s\n", enabled ? "ACTIVE" : "inactive");
    printf("CmdSeq:     %lu\n", (unsigned long)(seq / 2));
    shm_cleanup();
}

static void cmd_set(const char *arg)
{
    char *end = NULL;
    errno = 0;
    double mult = strtod(arg, &end);
    if (end == arg || *end != '\0' || errno == ERANGE || !isfinite(mult)) {
        fprintf(stderr, "Invalid multiplier: %s\n", arg);
        exit(1);
    }
    if (mult < SPEEDY_MIN_MULTIPLIER || mult > SPEEDY_MAX_MULTIPLIER) {
        fprintf(stderr,
                "Multiplier out of range: %s (allowed %.3g .. %.3g)\n",
                arg, SPEEDY_MIN_MULTIPLIER, SPEEDY_MAX_MULTIPLIER);
        exit(1);
    }
    if (shm_init(1) != 0)
        exit(1);
    send_cmd(mult, (mult != 1.0) ? 1 : 0);
    printf("Speed set to %.2fx\n", mult);
    shm_cleanup();
}

static void cmd_reset(void)
{
    if (shm_init(1) != 0)
        exit(1);
    send_cmd(1.0, 0);
    printf("Speed reset to 1.0x\n");
    shm_cleanup();
}

static void cmd_off(void)
{
    if (shm_init(1) != 0)
        exit(1);
    double mult;
    int enabled;
    uint64_t seq;
    read_snapshot(&mult, &enabled, &seq);
    send_cmd(mult, 0);
    printf("Speed modifier disabled (multiplier kept at %.2fx)\n", mult);
    shm_cleanup();
}

static int find_library(char *out, size_t out_size)
{
    const char *env = getenv("OPENSPEEDY_LIB");
    if (env && *env) {
        if (access(env, R_OK) == 0) {
            snprintf(out, out_size, "%s", env);
            return 0;
        }
        fprintf(stderr, "OPENSPEEDY_LIB is set but not readable: %s\n", env);
        return -1;
    }

    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) {
        exe[n] = '\0';
        char *slash = strrchr(exe, '/');
        if (slash) {
            *slash = '\0';
            const char *suffixes[] = {
                "/libopenspeedy.so",
                "/../lib/libopenspeedy.so",
            };
            for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
                char candidate[PATH_MAX];
                int len = snprintf(candidate, sizeof(candidate), "%s%s",
                                   exe, suffixes[i]);
                if (len > 0 && (size_t)len < sizeof(candidate) &&
                    access(candidate, R_OK) == 0) {
                    snprintf(out, out_size, "%s", candidate);
                    return 0;
                }
            }
        }
    }

    const char *fallbacks[] = {
        "/usr/local/lib/libopenspeedy.so",
        "/usr/lib/libopenspeedy.so",
        "/usr/lib64/libopenspeedy.so",
        "build/libopenspeedy.so",
    };
    for (size_t i = 0; i < sizeof(fallbacks) / sizeof(fallbacks[0]); i++) {
        if (access(fallbacks[i], R_OK) == 0) {
            snprintf(out, out_size, "%s", fallbacks[i]);
            return 0;
        }
    }

    fprintf(stderr, "libopenspeedy.so not found (run 'make' or set OPENSPEEDY_LIB)\n");
    return -1;
}

static void cmd_run(char *argv[])
{
    char lib_path[PATH_MAX];
    if (find_library(lib_path, sizeof(lib_path)) != 0)
        exit(1);

    const char *old = getenv("LD_PRELOAD");
    if (old && *old) {
        char combined[PATH_MAX * 2];
        int len = snprintf(combined, sizeof(combined), "%s %s", lib_path, old);
        if (len > 0 && (size_t)len < sizeof(combined))
            setenv("LD_PRELOAD", combined, 1);
        else
            setenv("LD_PRELOAD", lib_path, 1);
    } else {
        setenv("LD_PRELOAD", lib_path, 1);
    }

    execvp(argv[0], argv);
    perror("execvp");
    exit(127);
}

static void print_usage(void)
{
    printf(
        "OpenSpeedy Linux — Game speed modifier\n"
        "\n"
        "Usage: speedctl <command> [args]\n"
        "\n"
        "Commands:\n"
        "  status         Show current speed multiplier and status\n"
        "  set <N>        Set speed multiplier (%.3g .. %.3g, e.g. 2.0 = 2x)\n"
        "  reset          Reset to 1.0x normal speed\n"
        "  off            Disable speed modifier\n"
        "  run <cmd...>   Run command with LD_PRELOAD set for speed mod\n"
        "\n"
        "Examples:\n"
        "  speedctl set 3.0              # Set 3x speed\n"
        "  speedctl run ./my_game        # Run game with speed mod\n"
        "  speedctl status               # Check current state\n",
        SPEEDY_MIN_MULTIPLIER, SPEEDY_MAX_MULTIPLIER);
}

int main(int argc, char *argv[])
{
    if (argc < 2) {
        print_usage();
        return 1;
    }

    if (strcmp(argv[1], "status") == 0) {
        cmd_status();
    } else if (strcmp(argv[1], "set") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: speedctl set <multiplier>\n");
            return 1;
        }
        cmd_set(argv[2]);
    } else if (strcmp(argv[1], "reset") == 0) {
        cmd_reset();
    } else if (strcmp(argv[1], "off") == 0) {
        cmd_off();
    } else if (strcmp(argv[1], "run") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: speedctl run <program> [args...]\n");
            return 1;
        }
        cmd_run(&argv[2]);
    } else if (strcmp(argv[1], "help") == 0 || strcmp(argv[1], "--help") == 0
               || strcmp(argv[1], "-h") == 0) {
        print_usage();
    } else {
        fprintf(stderr, "Unknown command: %s\n", argv[1]);
        print_usage();
        return 1;
    }

    return 0;
}
