#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/select.h>
#include <sys/syscall.h>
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

static int failures;

static void check_times(const char *name, double req, double mult,
                        double v0, double r0, double v1, double r1)
{
    double dv = v1 - v0;
    double dr = r1 - r0;
    double exp_v = req;
    double exp_r = req / mult;
    double tol_v = 0.08 + 0.05 * exp_v;
    double tol_r = 0.08 + 0.05 * exp_r;
    int ok = fabs(dv - exp_v) <= tol_v && fabs(dr - exp_r) <= tol_r;

    printf("%s %-18s req=%.2fs virtual=%.3fs (exp %.3f) real=%.3fs (exp %.3f)\n",
           ok ? "PASS" : "FAIL", name, req, dv, exp_v, dr, exp_r);
    if (!ok)
        failures++;
}

int main(int argc, char **argv)
{
    double mult = (argc > 1) ? atof(argv[1]) : 1.0;
    if (mult <= 0.0)
        mult = 1.0;

    double v0, r0, v1, r1;

    /* sleep(1) */
    v0 = mono_now(); r0 = real_now();
    sleep(1);
    v1 = mono_now(); r1 = real_now();
    check_times("sleep", 1.0, mult, v0, r0, v1, r1);

    /* nanosleep(0.5s) */
    struct timespec req = { 0, 500000000L };
    v0 = mono_now(); r0 = real_now();
    nanosleep(&req, NULL);
    v1 = mono_now(); r1 = real_now();
    check_times("nanosleep", 0.5, mult, v0, r0, v1, r1);

    /* usleep(500ms) */
    v0 = mono_now(); r0 = real_now();
    usleep(500000);
    v1 = mono_now(); r1 = real_now();
    check_times("usleep", 0.5, mult, v0, r0, v1, r1);

    /* poll(500ms) */
    v0 = mono_now(); r0 = real_now();
    poll(NULL, 0, 500);
    v1 = mono_now(); r1 = real_now();
    check_times("poll", 0.5, mult, v0, r0, v1, r1);

    /* ppoll(0.5s) */
    struct timespec tmo = { 0, 500000000L };
    v0 = mono_now(); r0 = real_now();
    ppoll(NULL, 0, &tmo, NULL);
    v1 = mono_now(); r1 = real_now();
    check_times("ppoll", 0.5, mult, v0, r0, v1, r1);

    /* select(0.5s) */
    struct timeval tv = { 0, 500000 };
    v0 = mono_now(); r0 = real_now();
    select(0, NULL, NULL, NULL, &tv);
    v1 = mono_now(); r1 = real_now();
    check_times("select", 0.5, mult, v0, r0, v1, r1);

    /* clock_nanosleep relative (0.5s) */
    struct timespec cn = { 0, 500000000L };
    v0 = mono_now(); r0 = real_now();
    clock_nanosleep(CLOCK_MONOTONIC, 0, &cn, NULL);
    v1 = mono_now(); r1 = real_now();
    check_times("clock_nanosleep", 0.5, mult, v0, r0, v1, r1);

    /* clock_nanosleep absolute monotonic (+0.5s virtual) */
    v0 = mono_now(); r0 = real_now();
    struct timespec deadline;
    {
        struct timespec now_ts;
        clock_gettime(CLOCK_MONOTONIC, &now_ts);
        deadline = now_ts;
        deadline.tv_nsec += 500000000L;
        if (deadline.tv_nsec >= 1000000000L) {
            deadline.tv_sec++;
            deadline.tv_nsec -= 1000000000L;
        }
    }
    int cn_rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, NULL);
    v1 = mono_now(); r1 = real_now();
    char label[32];
    snprintf(label, sizeof(label), "clock_nanosleep%s",
             cn_rc == 0 ? "_abs" : "_abs_err");
    check_times(label, 0.5, mult, v0, r0, v1, r1);

    /* epoll_wait(500ms) on an empty epoll set */
    int epfd = epoll_create1(0);
    if (epfd >= 0) {
        struct epoll_event ev;
        v0 = mono_now(); r0 = real_now();
        epoll_wait(epfd, &ev, 1, 500);
        v1 = mono_now(); r1 = real_now();
        check_times("epoll_wait", 0.5, mult, v0, r0, v1, r1);

        v0 = mono_now(); r0 = real_now();
        epoll_pwait(epfd, &ev, 1, 500, NULL);
        v1 = mono_now(); r1 = real_now();
        check_times("epoll_pwait", 0.5, mult, v0, r0, v1, r1);

        close(epfd);
    }

    /* monotonic clock still advances at the expected rate while busy */
    v0 = mono_now(); r0 = real_now();
    {
        struct timespec ts = { 0, 200000000L };
        syscall(SYS_nanosleep, &ts, NULL); /* real (unhooked) wait */
    }
    v1 = mono_now(); r1 = real_now();
    check_times("clock_rate", 0.2 * mult, mult, v0, r0, v1, r1);

    if (failures) {
        printf("test_hooks: %d failure(s) at multiplier %.2fx\n", failures, mult);
        return 1;
    }
    printf("test_hooks: all passed at multiplier %.2fx\n", mult);
    return 0;
}
