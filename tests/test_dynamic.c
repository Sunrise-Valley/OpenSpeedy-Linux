#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static double mono_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static double real_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* Wait in real time, bypassing the preloaded hooks. */
static void wait_real(double seconds)
{
    struct timespec req = {
        .tv_sec = (time_t)seconds,
        .tv_nsec = (long)((seconds - (double)(time_t)seconds) * 1e9),
    };
    while (syscall(SYS_nanosleep, &req, &req) == -1 && errno == EINTR)
        ;
}

static int run_speedctl(const char *ctl, const char *cmd, const char *arg)
{
    pid_t pid = fork();
    if (pid == 0) {
        unsetenv("LD_PRELOAD");
        if (arg)
            execl(ctl, ctl, cmd, arg, (char *)NULL);
        else
            execl(ctl, ctl, cmd, (char *)NULL);
        _exit(127);
    }
    if (pid < 0)
        return -1;
    int status = 0;
    if (waitpid(pid, &status, 0) != pid)
        return -1;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static int failures;

static void measure_rate(const char *label, double expected, double wait_s)
{
    double v0 = mono_now();
    double r0 = real_now();
    wait_real(wait_s);
    double v1 = mono_now();
    double r1 = real_now();

    double rate = (v1 - v0) / (r1 - r0);
    double tol = 0.12 * expected + 0.05;
    int ok = fabs(rate - expected) <= tol;
    printf("%s rate %-14s expected=%.2fx got=%.2fx\n",
           ok ? "PASS" : "FAIL", label, expected, rate);
    if (!ok)
        failures++;
}

static void check_transition(const char *ctl, const char *label,
                             const char *cmd, const char *arg,
                             double old_mult, double new_mult)
{
    double v0 = mono_now();
    double r0 = real_now();
    int rc = run_speedctl(ctl, cmd, arg);
    double r1 = real_now();
    double v1 = mono_now();

    double dv = v1 - v0;
    double dr = r1 - r0;
    double lo = fmin(old_mult, new_mult);
    double hi = fmax(old_mult, new_mult);
    int ok = rc == 0 &&
             dv >= dr * lo - 0.03 &&
             dv <= dr * hi + 0.03;
    printf("%s transition %-18s rc=%d dv=%.4fs dr=%.4fs (allowed %.4f..%.4f)\n",
           ok ? "PASS" : "FAIL", label, rc, dv, dr,
           dr * lo - 0.03, dr * hi + 0.03);
    if (!ok)
        failures++;
}

int main(int argc, char **argv)
{
    const char *ctl = (argc > 1) ? argv[1] : "./build/speedctl";

    if (run_speedctl(ctl, "reset", NULL) != 0) {
        fprintf(stderr, "cannot run speedctl: %s\n", ctl);
        return 1;
    }

    measure_rate("1.0x", 1.0, 0.3);

    check_transition(ctl, "set 2.0", "set", "2.0", 1.0, 2.0);
    measure_rate("2.0x", 2.0, 0.4);

    check_transition(ctl, "off", "off", NULL, 2.0, 1.0);
    measure_rate("off (1.0x)", 1.0, 0.3);

    check_transition(ctl, "set 2.0 again", "set", "2.0", 1.0, 2.0);
    measure_rate("2.0x again", 2.0, 0.3);

    check_transition(ctl, "set 0.5", "set", "0.5", 2.0, 0.5);
    measure_rate("0.5x", 0.5, 0.6);

    check_transition(ctl, "reset", "reset", NULL, 0.5, 1.0);
    measure_rate("reset (1.0x)", 1.0, 0.3);

    if (failures) {
        printf("test_dynamic: %d failure(s)\n", failures);
        return 1;
    }
    printf("test_dynamic: all passed\n");
    return 0;
}
