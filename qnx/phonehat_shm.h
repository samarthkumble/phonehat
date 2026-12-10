/*
 * phonehat_shm.h - latest phone sample shared between phonehatd (writer) and
 * i2c-phonehat (reader) through POSIX shared memory, protected by a seqlock
 * (the writer never blocks; a reader retries if it raced a write).
 */
#ifndef PHONEHAT_SHM_H
#define PHONEHAT_SHM_H
#include <stdint.h>

#define PHONEHAT_SHM_NAME "/phonehat_imu"

typedef struct {
    volatile uint32_t lock;      /* odd while the writer is updating */
    uint32_t have;               /* 1 once a sample has arrived */
    uint32_t seq;                /* phone sample sequence number */
    uint32_t pad;
    double   ax, ay, az;         /* m/s^2, device axes */
    double   gx, gy, gz;         /* deg/s around x, y, z */
    uint64_t rx_ns;              /* CLOCK_MONOTONIC when phonehatd received it */
} phonehat_shm_t;

static inline void phonehat_shm_write_begin(phonehat_shm_t *s) {
    s->lock++;
    __atomic_thread_fence(__ATOMIC_RELEASE);
}
static inline void phonehat_shm_write_end(phonehat_shm_t *s) {
    __atomic_thread_fence(__ATOMIC_RELEASE);
    s->lock++;
}
/* copy a consistent snapshot; returns 0 on success */
static inline int phonehat_shm_read(const phonehat_shm_t *s, phonehat_shm_t *out) {
    for (int tries = 0; tries < 100; tries++) {
        uint32_t a = s->lock;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (a & 1) continue;
        *out = *s;
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        if (s->lock == a) return 0;
    }
    return -1;
}
#endif
