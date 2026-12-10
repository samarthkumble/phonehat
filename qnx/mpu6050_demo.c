/*
 * mpu6050_demo - an ordinary QNX MPU-6050 reader. Nothing in it knows about phones:
 * it uses only <hw/i2c.h> devctls on an I2C bus device, exactly as it would on a
 * board with a real MPU-6050 wired to /dev/i2c1.
 *
 *   mpu6050_demo [/dev/i2cN] [samples]
 */
#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <hw/i2c.h>

#define MPU 0x68

static int fd;

static int reg_write(uint8_t reg, uint8_t val) {
    struct { i2c_send_t hdr; uint8_t buf[2]; } m;
    memset(&m, 0, sizeof m);
    m.hdr.slave.addr = MPU;
    m.hdr.slave.fmt = I2C_ADDRFMT_7BIT;
    m.hdr.len = 2;
    m.hdr.stop = 1;
    m.buf[0] = reg;
    m.buf[1] = val;
    return devctl(fd, DCMD_I2C_SEND, &m, sizeof m, NULL);
}

static int reg_read(uint8_t reg, uint8_t *out, unsigned n) {
    struct { i2c_sendrecv_t hdr; uint8_t buf[32]; } m;
    if (n > sizeof m.buf) return EINVAL;
    memset(&m, 0, sizeof m);
    m.hdr.slave.addr = MPU;
    m.hdr.slave.fmt = I2C_ADDRFMT_7BIT;
    m.hdr.send_len = 1;
    m.hdr.recv_len = n;
    m.hdr.stop = 1;
    m.buf[0] = reg;
    int e = devctl(fd, DCMD_I2C_SENDRECV, &m, sizeof m.hdr + (n > 1 ? n : 1), NULL);
    if (e == EOK) memcpy(out, m.buf, n);
    return e;
}

static int16_t s16(const uint8_t *p) { return (int16_t)((p[0] << 8) | p[1]); }

int main(int argc, char **argv) {
    const char *dev = argc > 1 ? argv[1] : "/dev/i2c1";
    int samples = argc > 2 ? atoi(argv[2]) : 20;
    fd = open(dev, O_RDWR);
    if (fd < 0) { perror(dev); return 1; }

    i2c_driver_info_t info;
    if (devctl(fd, DCMD_I2C_DRIVER_INFO, &info, sizeof info, NULL) == EOK)
        printf("%s: speed modes 0x%x, address modes 0x%x\n", dev, info.speed_mode, info.addr_mode);

    uint8_t who = 0;
    int e = reg_read(0x75, &who, 1);
    if (e != EOK) { fprintf(stderr, "WHO_AM_I read failed: %s\n", strerror(e)); return 1; }
    printf("WHO_AM_I = 0x%02x %s\n", who, who == 0x68 ? "(MPU-6050)" : "(unexpected)");

    reg_write(0x6B, 0x00);   /* PWR_MGMT_1: wake up */
    reg_write(0x1C, 0x08);   /* ACCEL_CONFIG: +/-4 g  (8192 LSB/g) */
    reg_write(0x1B, 0x08);   /* GYRO_CONFIG: +/-500 deg/s (65.5 LSB per deg/s) */

    for (int i = 0; i < samples; i++) {
        uint8_t d[14];
        if ((e = reg_read(0x3B, d, sizeof d)) != EOK) { fprintf(stderr, "read: %s\n", strerror(e)); return 1; }
        printf("accel g  x %+6.2f y %+6.2f z %+6.2f | gyro deg/s x %+7.1f y %+7.1f z %+7.1f | temp %.1f C\n",
               s16(d) / 8192.0, s16(d + 2) / 8192.0, s16(d + 4) / 8192.0,
               s16(d + 8) / 65.5, s16(d + 10) / 65.5, s16(d + 12) / 65.5,
               s16(d + 6) / 340.0 + 36.53);
        usleep(100000);
    }
    close(fd);
    return 0;
}
