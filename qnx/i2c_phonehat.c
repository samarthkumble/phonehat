/*
 * i2c-phonehat - a QNX I2C bus driver whose only device is an emulated
 * InvenSense MPU-6050 (6-axis accelerometer + gyroscope) at address 0x68,
 * fed live by the phone through phonehatd's shared memory.
 *
 * Built on QNX's own I2C framework: this file is the "hardware interface"
 * (i2c_master_getfuncs + function table, <hw/i2c.h>); libi2c-master provides
 * main(), the resource manager and the /dev/i2cN devctl interface.
 * So any QNX program that talks to a real MPU-6050 over /dev/i2cN with the
 * standard DCMD_I2C_* devctls reads the phone instead, unchanged.
 *
 * Emulated registers (MPU-6050 register map rev 4.2):
 *   0x19 SMPLRT_DIV, 0x1A CONFIG, 0x1B GYRO_CONFIG (FS_SEL bits 4:3),
 *   0x1C ACCEL_CONFIG (AFS_SEL bits 4:3), 0x3A INT_STATUS (bit0 DATA_RDY),
 *   0x3B..0x48 ACCEL_XOUT..GYRO_ZOUT (big-endian int16), 0x6B PWR_MGMT_1
 *   (resets to 0x40: SLEEP, data reads as 0 until woken), 0x75 WHO_AM_I = 0x68.
 * Other registers read back what was written. Any other slave address NACKs.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <hw/i2c.h>
#include "phonehat_shm.h"

#define MPU_ADDR      0x68
#define R_GYRO_CONFIG 0x1B
#define R_ACCEL_CONFIG 0x1C
#define R_INT_STATUS  0x3A
#define R_ACCEL_XOUT_H 0x3B
#define R_GYRO_ZOUT_L 0x48
#define R_PWR_MGMT_1  0x6B
#define R_WHO_AM_I    0x75

typedef struct {
    unsigned slave;          /* current target address */
    unsigned speed;
    uint8_t reg[128];        /* register file */
    uint8_t ptr;             /* register pointer, auto-increments */
    uint32_t last_seq;       /* last phone sample latched into the data registers */
    const phonehat_shm_t *shm;
    unsigned long xfers, nacks;
} phat_t;

static const double G = 9.80665;

static void reset_regs(phat_t *h) {
    memset(h->reg, 0, sizeof h->reg);
    h->reg[R_PWR_MGMT_1] = 0x40;    /* powers up asleep, like the real part */
    h->reg[R_WHO_AM_I] = MPU_ADDR;
    h->ptr = 0;
}

static void put16(uint8_t *p, double v) {
    long x = (long)(v >= 0 ? v + 0.5 : v - 0.5);
    if (x > 32767) x = 32767;
    if (x < -32768) x = -32768;
    p[0] = (uint8_t)((x >> 8) & 0xff);
    p[1] = (uint8_t)(x & 0xff);
}

static void shm_attach(phat_t *h) {
    if (h->shm) return;
    int fd = shm_open(PHONEHAT_SHM_NAME, O_RDONLY, 0);
    if (fd == -1) return;
    void *p = mmap(NULL, sizeof(phonehat_shm_t), PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (p != MAP_FAILED) h->shm = p;
}

/* refresh ACCEL/TEMP/GYRO registers from the latest phone sample */
static void latch(phat_t *h) {
    uint8_t *r = h->reg;
    if (r[R_PWR_MGMT_1] & 0x40) {               /* asleep: data registers hold 0 */
        memset(&r[R_ACCEL_XOUT_H], 0, 14);
        return;
    }
    shm_attach(h);
    phonehat_shm_t s;
    if (!h->shm || phonehat_shm_read(h->shm, &s) != 0 || !s.have) return;
    static const double accel_lsb[4] = { 16384, 8192, 4096, 2048 };   /* LSB per g */
    static const double gyro_lsb[4] = { 131, 65.5, 32.8, 16.4 };      /* LSB per deg/s */
    double al = accel_lsb[(r[R_ACCEL_CONFIG] >> 3) & 3];
    double gl = gyro_lsb[(r[R_GYRO_CONFIG] >> 3) & 3];
    put16(&r[0x3B], s.ax / G * al);
    put16(&r[0x3D], s.ay / G * al);
    put16(&r[0x3F], s.az / G * al);
    put16(&r[0x41], (25.0 - 36.53) * 340.0);    /* 25 degC; phones do not report temperature */
    put16(&r[0x43], s.gx * gl);
    put16(&r[0x45], s.gy * gl);
    put16(&r[0x47], s.gz * gl);
    if (s.seq != h->last_seq) { r[R_INT_STATUS] |= 0x01; h->last_seq = s.seq; }
}

static int phat_version_info(i2c_libversion_t *v) {
    v->major = I2CLIB_VERSION_MAJOR;
    v->minor = I2CLIB_VERSION_MINOR;
    v->revision = I2CLIB_REVISION;
    return 0;
}

static void *phat_init(int argc, char *argv[]) {
    (void)argc; (void)argv;
    phat_t *h = calloc(1, sizeof *h);
    if (!h) return NULL;
    h->speed = 400000;
    reset_regs(h);
    shm_attach(h);
    return h;
}

static void phat_fini(void *hdl) { free(hdl); }

static i2c_status_t nack(phat_t *h) {
    h->nacks++;
    return I2C_STATUS_DONE | I2C_STATUS_NACK | I2C_STATUS_ADDR_NACK;
}

/* write: first byte sets the register pointer, the rest are written in order */
static i2c_status_t phat_send(void *hdl, void *buf, unsigned int len, unsigned int stop) {
    phat_t *h = hdl;
    (void)stop;
    h->xfers++;
    if (h->slave != MPU_ADDR) return nack(h);
    const uint8_t *b = buf;
    if (len == 0) return I2C_STATUS_DONE;
    h->ptr = b[0] & 0x7f;
    for (unsigned i = 1; i < len; i++) {
        uint8_t reg = h->ptr;
        if (reg == R_PWR_MGMT_1 && (b[i] & 0x80)) reset_regs(h);      /* DEVICE_RESET */
        else if (reg != R_WHO_AM_I && !(reg >= R_INT_STATUS && reg <= R_GYRO_ZOUT_L)) h->reg[reg] = b[i];
        h->ptr = (h->ptr + 1) & 0x7f;
    }
    return I2C_STATUS_DONE;
}

/* read: from the register pointer, auto-incrementing */
static i2c_status_t phat_recv(void *hdl, void *buf, unsigned int len, unsigned int stop) {
    phat_t *h = hdl;
    (void)stop;
    h->xfers++;
    if (h->slave != MPU_ADDR) return nack(h);
    if (h->ptr <= R_GYRO_ZOUT_L && h->ptr + len > R_INT_STATUS) latch(h);
    uint8_t *b = buf;
    for (unsigned i = 0; i < len; i++) {
        b[i] = h->reg[h->ptr];
        if (h->ptr == R_INT_STATUS) h->reg[R_INT_STATUS] &= (uint8_t)~0x01;   /* cleared on read */
        h->ptr = (h->ptr + 1) & 0x7f;
    }
    return I2C_STATUS_DONE;
}

static i2c_status_t phat_xfer(void *const hdl, void *const sbuf, const uint32_t slen,
                              void *const rbuf, const uint32_t rlen) {
    i2c_status_t st = I2C_STATUS_DONE;
    if (slen) st = phat_send(hdl, sbuf, slen, rlen == 0);
    if (st == I2C_STATUS_DONE && rlen) st = phat_recv(hdl, rbuf, rlen, 1);
    return st;
}

static int phat_abort(void *hdl, int rcvid) { (void)hdl; (void)rcvid; return 0; }

static int phat_set_slave_addr(void *hdl, unsigned int addr, i2c_addrfmt_t fmt) {
    phat_t *h = hdl;
    if (fmt != I2C_ADDRFMT_7BIT) { errno = EINVAL; return -1; }
    h->slave = addr;
    return 0;
}

static int phat_set_bus_speed(void *hdl, unsigned int speed, unsigned int *ospeed) {
    phat_t *h = hdl;
    if (speed == 0 || speed > 400000) { errno = EINVAL; return -1; }
    h->speed = speed;
    if (ospeed) *ospeed = speed;
    return 0;
}

static int phat_driver_info(void *hdl, i2c_driver_info_t *info) {
    (void)hdl;
    info->speed_mode = I2C_SPEED_STANDARD | I2C_SPEED_FAST;
    info->addr_mode = I2C_ADDRFMT_7BIT;
    info->verbosity = 0;
    info->caps = 0;
    return 0;
}

static int phat_ctl(void *hdl, int cmd, void *msg, int msglen, int *nbytes, int *info) {
    (void)hdl; (void)cmd; (void)msg; (void)msglen; (void)nbytes; (void)info;
    return ENOTSUP;
}

static int phat_bus_reset(void *hdl) { (void)hdl; return EOK; }

int i2c_master_getfuncs(i2c_master_funcs_t *funcs, int tabsize) {
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, version_info, phat_version_info, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, init, phat_init, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, fini, phat_fini, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, send, phat_send, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, recv, phat_recv, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, abort, phat_abort, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, set_slave_addr, phat_set_slave_addr, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, set_bus_speed, phat_set_bus_speed, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, driver_info, phat_driver_info, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, ctl, phat_ctl, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, bus_reset, phat_bus_reset, tabsize);
    I2C_ADD_FUNC(i2c_master_funcs_t, funcs, xfer, phat_xfer, tabsize);
    return 0;
}
