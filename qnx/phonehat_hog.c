/*
 * phonehat_hog - load generator for the real-time test.
 * Starts one busy-looping thread per CPU at a chosen SCHED_FIFO priority for a fixed time.
 *   phonehat_hog -p 15 -t 30      # hog every CPU at priority 15 for 30 s
 * Anything at a higher priority (phonehatd's receive thread runs at 22) keeps running;
 * anything at or below it (shells, the Screen app at 10) is starved until the hog ends.
 */
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/syspage.h>

static volatile int stop_flag;
static double end_s;

static double now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void *spin(void *arg) {
    (void)arg;
    volatile unsigned long x = 0;
    while (now_s() < end_s) x++;
    return NULL;
}

int main(int argc, char **argv) {
    int prio = 15, secs = 30, n = _syspage_ptr->num_cpu, c;
    while ((c = getopt(argc, argv, "p:t:n:")) != -1) {
        if (c == 'p') prio = atoi(optarg);
        else if (c == 't') secs = atoi(optarg);
        else if (c == 'n') n = atoi(optarg);
        else { fprintf(stderr, "usage: %s [-p prio] [-t seconds] [-n threads]\n", argv[0]); return 2; }
    }
    printf("phonehat_hog: %d threads, SCHED_FIFO priority %d, %d s\n", n, prio, secs);
    fflush(stdout);
    end_s = now_s() + secs;
    pthread_t th[64];
    if (n > 64) n = 64;
    for (int i = 0; i < n; i++) {
        pthread_attr_t a;
        pthread_attr_init(&a);
        pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
        pthread_attr_setschedpolicy(&a, SCHED_FIFO);
        struct sched_param sp = { .sched_priority = prio };
        pthread_attr_setschedparam(&a, &sp);
        int e = pthread_create(&th[i], &a, spin, NULL);
        if (e) { fprintf(stderr, "pthread_create: %s\n", strerror(e)); return 1; }
    }
    for (int i = 0; i < n; i++) pthread_join(th[i], NULL);
    printf("phonehat_hog: done\n");
    return 0;
}
