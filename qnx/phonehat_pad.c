/*
 * phonehat_pad - QNX Screen app: a drum pad that flashes when QNX decides a hit.
 *
 * - a hit thread does a blocking read() on /dev/phonehat/events (wakes only on a hit)
 * - the draw loop (60 fps) reads /dev/phonehat/imu for live motion and staleness
 * Layout: big pad in the middle (flashes orange on a hit), motion bar below it
 * (length = current g; turns red when data is stale), and one small tile per hit.
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sched.h>
#include <screen/screen.h>

static volatile uint64_t flash_until_ns;
static volatile unsigned hit_count;

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static void *hit_thread(void *arg) {
    (void)arg;
    for (;;) {
        int fd = open("/dev/phonehat/events", O_RDONLY);
        if (fd < 0) { sleep(1); continue; }
        char line[128];
        for (;;) {
            ssize_t n = read(fd, line, sizeof line - 1);   /* blocks until QNX decides a hit */
            if (n <= 0) break;
            line[n] = 0;
            flash_until_ns = now_ns() + 150000000ULL;
            hit_count++;
        }
        close(fd);
    }
    return NULL;
}

static int read_imu(double *g, int *stale) {
    int fd = open("/dev/phonehat/imu", O_RDONLY);
    if (fd < 0) return -1;
    char b[256];
    ssize_t n = read(fd, b, sizeof b - 1);
    close(fd);
    if (n <= 0) return -1;
    b[n] = 0;
    char *p = strstr(b, " g ");
    char *q = strstr(b, "stale ");
    if (!p || !q) return -1;
    *g = atof(p + 3);
    *stale = atoi(q + 6);
    return 0;
}

static void rect(screen_context_t ctx, screen_buffer_t buf, int x, int y, int w, int h, uint32_t argb) {
    int a[] = { SCREEN_BLIT_COLOR, (int)argb,
                SCREEN_BLIT_DESTINATION_X, x, SCREEN_BLIT_DESTINATION_Y, y,
                SCREEN_BLIT_DESTINATION_WIDTH, w, SCREEN_BLIT_DESTINATION_HEIGHT, h,
                SCREEN_BLIT_END };
    screen_fill(ctx, buf, a);
}

int main(int argc, char **argv) {
    /* -P prio: run the pad at a real-time priority so it keeps drawing under CPU load */
    int prio = 0, c;
    while ((c = getopt(argc, argv, "P:")) != -1)
        if (c == 'P') prio = atoi(optarg);
    if (prio > 0) {
        struct sched_param sp = { .sched_priority = prio };
        pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
    }
    screen_context_t ctx;
    screen_window_t win;
    if (screen_create_context(&ctx, SCREEN_APPLICATION_CONTEXT)) { perror("screen_create_context"); return 1; }
    if (screen_create_window(&win, ctx)) { perror("screen_create_window"); return 1; }
    int usage = SCREEN_USAGE_WRITE | SCREEN_USAGE_NATIVE;
    screen_set_window_property_iv(win, SCREEN_PROPERTY_USAGE, &usage);
    int fmt = SCREEN_FORMAT_RGBA8888;
    screen_set_window_property_iv(win, SCREEN_PROPERTY_FORMAT, &fmt);
    int z = 100;
    screen_set_window_property_iv(win, SCREEN_PROPERTY_ZORDER, &z);
    if (screen_create_window_buffers(win, 2)) { perror("screen_create_window_buffers"); return 1; }
    int size[2] = {0, 0};
    screen_get_window_property_iv(win, SCREEN_PROPERTY_BUFFER_SIZE, size);
    int W = size[0], H = size[1];
    printf("phonehat_pad: window %dx%d, priority %d, waiting for hits on /dev/phonehat/events\n", W, H, prio ? prio : 10);
    fflush(stdout);

    pthread_t th;
    pthread_attr_t ta;
    pthread_attr_init(&ta);
    if (prio > 0) {   /* the hit waiter gets the same real-time priority */
        struct sched_param sp = { .sched_priority = prio };
        pthread_attr_setinheritsched(&ta, PTHREAD_EXPLICIT_SCHED);
        pthread_attr_setschedpolicy(&ta, SCHED_FIFO);
        pthread_attr_setschedparam(&ta, &sp);
    }
    pthread_create(&th, &ta, hit_thread, NULL);

    for (;;) {
        double g = 0; int stale = 1;
        int ok = read_imu(&g, &stale) == 0;
        int flashing = now_ns() < flash_until_ns;

        screen_buffer_t bufs[2];
        screen_get_window_property_pv(win, SCREEN_PROPERTY_RENDER_BUFFERS, (void **)bufs);
        screen_buffer_t b = bufs[0];

        rect(ctx, b, 0, 0, W, H, 0xff0f1720);                                /* background */
        int pw = W / 2, ph = H / 2, px = (W - pw) / 2, py = H / 8;
        rect(ctx, b, px - 8, py - 8, pw + 16, ph + 16, 0xff2a3640);          /* pad rim */
        rect(ctx, b, px, py, pw, ph, flashing ? 0xffff8a1f : 0xff1d2a33);    /* pad */

        int by = py + ph + H / 16, bh = H / 24, bw = W * 3 / 4, bx = (W - bw) / 2;
        rect(ctx, b, bx, by, bw, bh, 0xff22303a);                            /* motion bar track */
        double frac = ok ? g / 4.0 : 0; if (frac > 1) frac = 1;
        rect(ctx, b, bx, by, (int)(bw * frac), bh, (!ok || stale) ? 0xffe0453a : 0xff36c493);

        int ty = by + bh + H / 24, ts = H / 40;                               /* one tile per hit */
        unsigned shown = hit_count % 40;
        for (unsigned i = 0; i < shown; i++)
            rect(ctx, b, bx + (int)i * (ts + 6), ty, ts, ts, 0xffff8a1f);

        screen_post_window(win, b, 0, NULL, 0);
        usleep(16000);
    }
}
