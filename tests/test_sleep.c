#define _POSIX_C_SOURCE 199309L
#include <stdio.h>
#include <unistd.h>
#include <time.h>

int main(void)
{
    struct timespec start, end, rstart, rend;
    double elapsed, real_elapsed;

    clock_gettime(CLOCK_MONOTONIC, &start);
    clock_gettime(CLOCK_REALTIME, &rstart);

    printf("Sleeping for 2 seconds...\n");
    sleep(2);

    clock_gettime(CLOCK_MONOTONIC, &end);
    clock_gettime(CLOCK_REALTIME, &rend);

    elapsed = (end.tv_sec - start.tv_sec) +
              (end.tv_nsec - start.tv_nsec) / 1e9;
    real_elapsed = (rend.tv_sec - rstart.tv_sec) +
                   (rend.tv_nsec - rstart.tv_nsec) / 1e9;

    printf("Elapsed (virtual): %.3f seconds\n", elapsed);
    printf("Elapsed (real):    %.3f seconds\n", real_elapsed);
    printf("Without speed both are ~2s; at 2x real is ~1s and virtual ~2s\n");

    return 0;
}
