/*
 * phonehatd - PhoneHAT resource manager for QNX 8.0
 *
 * Turns a phone into a QNX sensor device. Motion samples arrive as UDP datagrams
 * ("seq,t_phone_ms,ax,ay,az[,gx,gy,gz]", m/s^2 and deg/s) and are published as:
 *   /dev/phonehat/imu    latest sample, its age, and a stale flag
 *   /dev/phonehat/stats  delivery and timing counters (evidence)
 *   /dev/phonehat/events a read() blocks until the next drum hit, then returns one line
 *                        (the resource manager holds the client's reply until QNX decides a hit)
 *   shared memory /phonehat_imu  latest sample for i2c-phonehat (emulated MPU-6050 on /dev/i2cN)
 *
 * QNX features used:
 *   - resource manager (resmgr_attach, iofunc) so any program can `cat` or read() the phone
 *   - receive thread at an explicit SCHED_FIFO priority
 *   - 10 ms periodic timer delivered as a pulse to the resource manager's channel
 *     (staleness watchdog + timer-jitter measurement)
 *   - priority-inheriting mutex shared between the receive thread and the resmgr
 *   - hit detection on QNX: a swing above HIT_G replies "HIT ..." to the sender
 */
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/neutrino.h>
#include <sys/socket.h>
#include <sys/mman.h>
#include "phonehat_shm.h"

static int    opt_port = 5005;
static double opt_hit_g = 2.2;      /* swing threshold in g */
static double opt_stale_ms = 50.0;  /* sample older than this = stale */
static int    opt_rx_prio = 22;     /* receive thread priority */
static int    opt_tick_prio = 21;   /* watchdog pulse priority */
#define TICK_NS 10000000ULL         /* 10 ms watchdog period */
#define REFRACTORY_MS 150.0         /* one hit per 150 ms of phone time */

static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
static struct {
    int have;
    unsigned seq;
    double t_phone, ax, ay, az, g, gx, gy, gz;
    uint64_t rx_ns;
} cur;
static struct {
    uint64_t samples, missed, late50, late100, hits, stale_events, resets;
    uint64_t max_gap_ns, hit_proc_max_ns, hit_proc_sum_ns, udp_reply_max_ns, events_delivered;
    uint64_t ticks, tick_late, tick_jitter_max_ns, last_tick_ns;
    int stale;
} st;

static iofunc_attr_t imu_attr, stats_attr, events_attr;
static phonehat_shm_t *shm;   /* latest sample for other drivers (i2c-phonehat) */

/* clients blocked in read() on /dev/phonehat/events, waiting for the next hit */
#define MAX_WAITERS 16
static struct { int rcvid; size_t nbytes; } waiters[MAX_WAITERS];
static int nwaiters;
static resmgr_connect_funcs_t connect_funcs;
static resmgr_io_funcs_t io_funcs;

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int format_imu(char *b, size_t n) {
    uint64_t t = now_ns();
    pthread_mutex_lock(&mtx);
    int len;
    if (!cur.have)
        len = snprintf(b, n, "no data yet\n");
    else
        len = snprintf(b, n, "seq %u t_phone_ms %.1f age_ms %.1f ax %.3f ay %.3f az %.3f g %.2f "
                       "gx %.1f gy %.1f gz %.1f stale %d\n",
                       cur.seq, cur.t_phone, (t - cur.rx_ns) / 1e6, cur.ax, cur.ay, cur.az, cur.g,
                       cur.gx, cur.gy, cur.gz, st.stale);
    pthread_mutex_unlock(&mtx);
    return len < (int)n ? len : (int)n - 1;
}

static int format_stats(char *b, size_t n) {
    pthread_mutex_lock(&mtx);
    double avg_us = st.hits ? st.hit_proc_sum_ns / 1e3 / st.hits : 0;
    int len = snprintf(b, n,
        "samples %llu\nmissed %llu\nstream_resets %llu\ngaps_over_50ms %llu\ngaps_over_100ms %llu\n"
        "max_gap_ms %.1f\nstale_now %d\nstale_events %llu\nhits %llu\n"
        "hit_processing_us avg %.1f max %.1f\n"
        "events_delivered %llu\nevent_waiters_now %d\nudp_reply_us_max %.1f\n"
        "watchdog_ticks %llu\nwatchdog_late_over_1ms %llu\nwatchdog_jitter_max_us %.1f\n",
        (unsigned long long)st.samples, (unsigned long long)st.missed, (unsigned long long)st.resets,
        (unsigned long long)st.late50, (unsigned long long)st.late100, st.max_gap_ns / 1e6,
        st.stale, (unsigned long long)st.stale_events, (unsigned long long)st.hits,
        avg_us, st.hit_proc_max_ns / 1e3,
        (unsigned long long)st.events_delivered, nwaiters, st.udp_reply_max_ns / 1e3,
        (unsigned long long)st.ticks, (unsigned long long)st.tick_late, st.tick_jitter_max_ns / 1e3);
    pthread_mutex_unlock(&mtx);
    return len < (int)n ? len : (int)n - 1;
}

/* read(): each open() sees one snapshot; reopen (or lseek to 0) for a fresh one */
static int io_read(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *vocb) {
    iofunc_ocb_t *ocb = (iofunc_ocb_t *)vocb;   /* default OCB type */
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK) return status;
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) return ENOSYS;

    if (ocb->attr == &events_attr) {
        /* block the client: no reply now; the receive thread replies on the next hit */
        if (ocb->ioflag & O_NONBLOCK) return EAGAIN;
        pthread_mutex_lock(&mtx);
        if (nwaiters == MAX_WAITERS) { pthread_mutex_unlock(&mtx); return EBUSY; }
        waiters[nwaiters].rcvid = ctp->rcvid;
        waiters[nwaiters].nbytes = msg->i.nbytes;
        nwaiters++;
        pthread_mutex_unlock(&mtx);
        return _RESMGR_NOREPLY;
    }

    char buf[768];
    int len = (ocb->attr == &stats_attr) ? format_stats(buf, sizeof buf) : format_imu(buf, sizeof buf);
    off_t off = ocb->offset;
    size_t nbytes = 0;
    if (off < len) {
        nbytes = (size_t)(len - off);
        if (nbytes > msg->i.nbytes) nbytes = msg->i.nbytes;
    }
    ocb->offset += nbytes;
    MsgReply(ctp->rcvid, (long)nbytes, buf + off, nbytes);
    return _RESMGR_NOREPLY;
}

/* a blocked reader was interrupted (e.g. Ctrl+C): release it */
static int io_unblock(resmgr_context_t *ctp, io_pulse_t *msg, RESMGR_OCB_T *vocb) {
    pthread_mutex_lock(&mtx);
    for (int i = 0; i < nwaiters; i++) {
        if (waiters[i].rcvid == ctp->rcvid) {
            MsgError(ctp->rcvid, EINTR);
            waiters[i] = waiters[--nwaiters];
            pthread_mutex_unlock(&mtx);
            return _RESMGR_NOREPLY;
        }
    }
    pthread_mutex_unlock(&mtx);
    return iofunc_unblock_default(ctp, msg, (iofunc_ocb_t *)vocb);
}

/* called by the receive thread with mtx held: wake every client waiting on /dev/phonehat/events */
static void deliver_hit(const char *line, size_t len) {
    for (int i = 0; i < nwaiters; i++) {
        size_t n = len < waiters[i].nbytes ? len : waiters[i].nbytes;
        if (MsgReply(waiters[i].rcvid, (long)n, line, n) != -1) st.events_delivered++;
    }
    nwaiters = 0;
}

/* 10 ms watchdog pulse: marks data stale and measures how on-time QNX delivers the tick */
static int tick_handler(message_context_t *ctp, int code, unsigned flags, void *handle) {
    (void)ctp; (void)code; (void)flags; (void)handle;
    uint64_t t = now_ns();
    pthread_mutex_lock(&mtx);
    if (st.last_tick_ns) {
        uint64_t dt = t - st.last_tick_ns;
        uint64_t dev = dt > TICK_NS ? dt - TICK_NS : TICK_NS - dt;
        if (dev > st.tick_jitter_max_ns) st.tick_jitter_max_ns = dev;
        if (dev > 1000000ULL) st.tick_late++;
    }
    st.last_tick_ns = t;
    st.ticks++;
    if (cur.have) {
        int stale = (t - cur.rx_ns) / 1e6 > opt_stale_ms;
        if (stale && !st.stale) st.stale_events++;
        st.stale = stale;
    }
    pthread_mutex_unlock(&mtx);
    return 0;
}

static void *rx_thread(void *arg) {
    (void)arg;
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) { perror("socket"); exit(1); }
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)opt_port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (struct sockaddr *)&a, sizeof a) < 0) { perror("bind"); exit(1); }

    double last_hit_phone = -1e9;
    char buf[256];
    for (;;) {
        struct sockaddr_in from;
        socklen_t fl = sizeof from;
        ssize_t n = recvfrom(s, buf, sizeof buf - 1, 0, (struct sockaddr *)&from, &fl);
        if (n <= 0) continue;
        uint64_t t_rx = now_ns();
        buf[n] = 0;
        unsigned seq;
        double tph, ax, ay, az, gx = 0, gy = 0, gz = 0;
        int nf = sscanf(buf, "%u,%lf,%lf,%lf,%lf,%lf,%lf,%lf", &seq, &tph, &ax, &ay, &az, &gx, &gy, &gz);
        if (nf != 5 && nf != 8) continue;
        double g = sqrt(ax * ax + ay * ay + az * az) / 9.81;

        pthread_mutex_lock(&mtx);
        if (cur.have) {
            if (seq > cur.seq + 1) st.missed += seq - cur.seq - 1;
            else if (seq <= cur.seq) { st.resets++; last_hit_phone = -1e9; }
            uint64_t gap = t_rx - cur.rx_ns;
            if (gap > st.max_gap_ns) st.max_gap_ns = gap;
            if (gap > 50000000ULL) st.late50++;
            if (gap > 100000000ULL) st.late100++;
        }
        cur.have = 1; cur.seq = seq; cur.t_phone = tph;
        cur.ax = ax; cur.ay = ay; cur.az = az; cur.g = g; cur.rx_ns = t_rx;
        cur.gx = gx; cur.gy = gy; cur.gz = gz;
        if (shm) {
            phonehat_shm_write_begin(shm);
            shm->have = 1; shm->seq = seq; shm->rx_ns = t_rx;
            shm->ax = ax; shm->ay = ay; shm->az = az; shm->gx = gx; shm->gy = gy; shm->gz = gz;
            phonehat_shm_write_end(shm);
        }
        st.samples++;
        st.stale = 0;
        pthread_mutex_unlock(&mtx);

        if (g > opt_hit_g && tph - last_hit_phone > REFRACTORY_MS) {
            last_hit_phone = tph;
            /* 1) local consumers first: wake readers of /dev/phonehat/events */
            char ev[96];
            pthread_mutex_lock(&mtx);
            st.hits++;
            int el = snprintf(ev, sizeof ev, "hit %llu seq %u g %.2f\n", (unsigned long long)st.hits, seq, g);
            deliver_hit(ev, (size_t)el);
            uint64_t proc = now_ns() - t_rx;
            st.hit_proc_sum_ns += proc;
            if (proc > st.hit_proc_max_ns) st.hit_proc_max_ns = proc;
            pthread_mutex_unlock(&mtx);
            /* 2) then tell the phone (via the bridge) to play the sound */
            char r[96];
            int rl = snprintf(r, sizeof r, "HIT %u %.2f\n", seq, g);
            sendto(s, r, (size_t)rl, 0, (struct sockaddr *)&from, fl);
            uint64_t udp = now_ns() - t_rx;
            pthread_mutex_lock(&mtx);
            if (udp > st.udp_reply_max_ns) st.udp_reply_max_ns = udp;
            pthread_mutex_unlock(&mtx);
        }
    }
    return NULL;
}

static void usage(const char *p) {
    fprintf(stderr, "usage: %s [-p udp_port] [-g hit_g] [-s stale_ms] [-P rx_priority]\n", p);
    exit(2);
}

int main(int argc, char **argv) {
    int c;
    while ((c = getopt(argc, argv, "p:g:s:P:")) != -1) {
        switch (c) {
        case 'p': opt_port = atoi(optarg); break;
        case 'g': opt_hit_g = atof(optarg); break;
        case 's': opt_stale_ms = atof(optarg); break;
        case 'P': opt_rx_prio = atoi(optarg); break;
        default: usage(argv[0]);
        }
    }

    dispatch_t *dpp = dispatch_create();
    if (!dpp) { perror("dispatch_create"); return 1; }

    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof rattr);
    rattr.nparts_max = 1;
    rattr.msg_max_size = 2048;
    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs, _RESMGR_IO_NFUNCS, &io_funcs);
    io_funcs.read = io_read;
    io_funcs.unblock = io_unblock;

    iofunc_attr_init(&imu_attr, S_IFCHR | 0444, NULL, NULL);
    iofunc_attr_init(&stats_attr, S_IFCHR | 0444, NULL, NULL);
    iofunc_attr_init(&events_attr, S_IFCHR | 0444, NULL, NULL);
    if (resmgr_attach(dpp, &rattr, "/dev/phonehat/imu", _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &imu_attr) == -1 ||
        resmgr_attach(dpp, &rattr, "/dev/phonehat/stats", _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &stats_attr) == -1 ||
        resmgr_attach(dpp, &rattr, "/dev/phonehat/events", _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &events_attr) == -1) {
        perror("resmgr_attach (run as root)");
        return 1;
    }

    /* shared memory for i2c-phonehat; optional, phonehatd works without it */
    int sfd = shm_open(PHONEHAT_SHM_NAME, O_CREAT | O_RDWR, 0644);
    if (sfd != -1 && ftruncate(sfd, sizeof(phonehat_shm_t)) == 0) {
        shm = mmap(NULL, sizeof(phonehat_shm_t), PROT_READ | PROT_WRITE, MAP_SHARED, sfd, 0);
        if (shm == MAP_FAILED) shm = NULL;
        else memset(shm, 0, sizeof *shm);
    }
    if (sfd != -1) close(sfd);
    if (!shm) fprintf(stderr, "phonehatd: shared memory unavailable, i2c-phonehat will see no data\n");

    /* watchdog: a 10 ms timer that sends a pulse to our own channel */
    int code = pulse_attach(dpp, MSG_FLAG_ALLOC_PULSE, 0, tick_handler, NULL);
    int coid = message_connect(dpp, MSG_FLAG_SIDE_CHANNEL);
    if (code == -1 || coid == -1) { perror("pulse_attach/message_connect"); return 1; }
    struct sigevent ev;
    SIGEV_PULSE_INIT(&ev, coid, opt_tick_prio, code, 0);
    timer_t tid;
    if (timer_create(CLOCK_MONOTONIC, &ev, &tid) == -1) { perror("timer_create"); return 1; }
    struct itimerspec its = { {0, (long)TICK_NS}, {0, (long)TICK_NS} };
    timer_settime(tid, 0, &its, NULL);

    /* receive thread at an explicit real-time priority */
    pthread_attr_t pa;
    pthread_attr_init(&pa);
    pthread_attr_setinheritsched(&pa, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&pa, SCHED_FIFO);
    struct sched_param sp = { .sched_priority = opt_rx_prio };
    pthread_attr_setschedparam(&pa, &sp);
    pthread_t th;
    int e = pthread_create(&th, &pa, rx_thread, NULL);
    if (e) { fprintf(stderr, "pthread_create: %s\n", strerror(e)); return 1; }

    printf("phonehatd: UDP %d -> /dev/phonehat/imu, /stats, /events (hit %.1f g, stale %.0f ms, rx prio %d)\n",
           opt_port, opt_hit_g, opt_stale_ms, opt_rx_prio);
    fflush(stdout);

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    for (;;) {
        if ((ctp = dispatch_block(ctp)) == NULL) { perror("dispatch_block"); return 1; }
        dispatch_handler(ctp);
    }
}
