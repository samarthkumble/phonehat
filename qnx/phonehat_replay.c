/*
 * phonehat_replay - repeatable test input for phonehatd, run on the QNX target.
 * Replays a recorded phone session (a CSV from evidence/) to phonehatd over UDP with the
 * original 60 Hz timing, and measures, for every hit, the time from sending the sample
 * that caused it to receiving phonehatd's HIT reply (decision latency inside QNX).
 *
 *   phonehat_replay [-a 127.0.0.1] [-p 5005] [-P prio] [-l loops] file.csv
 * CSV columns: laptop_time_s, seq, phone_time_ms, ax, ay, az [, gx, gy, gz]
 */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define MAXS 200000
static double pt[MAXS], ax[MAXS], ay[MAXS], az[MAXS], gx[MAXS], gy[MAXS], gz[MAXS];
static uint64_t sent_ns[MAXS];
static double lat_us[MAXS];
static volatile int nlat, sock;
static volatile int done;
static int nsamp;

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void *rx(void *arg) {
    (void)arg;
    char b[128];
    while (!done) {
        ssize_t n = recv(sock, b, sizeof b - 1, 0);
        uint64_t t = now_ns();
        if (n <= 0) continue;
        b[n] = 0;
        unsigned seq;
        if (sscanf(b, "HIT %u", &seq) == 1 && seq < MAXS && sent_ns[seq] && nlat < MAXS)
            lat_us[nlat++] = (t - sent_ns[seq]) / 1e3;
    }
    return NULL;
}

static int cmp(const void *a, const void *b) {
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

int main(int argc, char **argv) {
    const char *addr = "127.0.0.1";
    int port = 5005, prio = 0, loops = 1, c;
    while ((c = getopt(argc, argv, "a:p:P:l:")) != -1) {
        if (c == 'a') addr = optarg;
        else if (c == 'p') port = atoi(optarg);
        else if (c == 'P') prio = atoi(optarg);
        else if (c == 'l') loops = atoi(optarg);
        else goto usage;
    }
    if (optind >= argc) goto usage;
    FILE *f = fopen(argv[optind], "r");
    if (!f) { perror(argv[optind]); return 1; }
    char line[512];
    double last = -1e9;
    while (fgets(line, sizeof line, f) && nsamp < MAXS) {
        double lt, sq, t, x, y, z, a = 0, b2 = 0, g = 0;
        int k = sscanf(line, "%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf,%lf", &lt, &sq, &t, &x, &y, &z, &a, &b2, &g);
        if (k < 6 || t - last <= 3.0) continue;          /* skip duplicates of the same sensor tick */
        last = t;
        pt[nsamp] = t; ax[nsamp] = x; ay[nsamp] = y; az[nsamp] = z;
        gx[nsamp] = a; gy[nsamp] = b2; gz[nsamp] = g; nsamp++;
    }
    fclose(f);
    if (nsamp < 2) { fprintf(stderr, "no samples\n"); return 1; }
    if (prio > 0) {
        struct sched_param sp = { .sched_priority = prio };
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    }
    sock = socket(AF_INET, SOCK_DGRAM, 0);
    struct timeval tv = { 0, 200000 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    struct sockaddr_in to;
    memset(&to, 0, sizeof to);
    to.sin_family = AF_INET;
    to.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, addr, &to.sin_addr);
    pthread_t th;
    pthread_create(&th, NULL, rx, NULL);

    printf("phonehat_replay: %d samples x %d loop(s) -> %s:%d\n", nsamp, loops, addr, port);
    fflush(stdout);
    unsigned seq = 0;
    double phone_off = 0;
    uint64_t t0 = now_ns();
    for (int l = 0; l < loops; l++) {
        for (int i = 0; i < nsamp && seq < MAXS; i++, seq++) {
            /* send each sample at its original phone time, relative to the start */
            double rel_ms = phone_off + (pt[i] - pt[0]);
            uint64_t due = t0 + (uint64_t)(rel_ms * 1e6);
            struct timespec ts = { (time_t)(due / 1000000000ULL), (long)(due % 1000000000ULL) };
            clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
            char b[160];
            int n = snprintf(b, sizeof b, "%u,%.2f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f",
                             seq, rel_ms, ax[i], ay[i], az[i], gx[i], gy[i], gz[i]);
            sent_ns[seq] = now_ns();
            sendto(sock, b, (size_t)n, 0, (struct sockaddr *)&to, sizeof to);
        }
        phone_off += pt[nsamp - 1] - pt[0] + 16.7;
    }
    sleep(1);
    done = 1;
    pthread_join(th, NULL);
    int n = nlat;
    qsort(lat_us, (size_t)n, sizeof(double), cmp);
    printf("samples_sent %u\nhits %d\n", seq, n);
    if (n) printf("hit_latency_us p50 %.1f p90 %.1f p99 %.1f max %.1f\n",
                  lat_us[n / 2], lat_us[(int)(n * 0.9)], lat_us[(int)(n * 0.99)], lat_us[n - 1]);
    return 0;
usage:
    fprintf(stderr, "usage: %s [-a addr] [-p port] [-P prio] [-l loops] file.csv\n", argv[0]);
    return 2;
}
