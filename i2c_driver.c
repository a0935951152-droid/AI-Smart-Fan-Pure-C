/*
 * MLX90640 I2C Driver — 純 C 版本
 * 提供 MLX90640_API.c 需要的底層 I2C 讀寫函式
 */
#include <stdio.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <unistd.h>
#include <stdint.h>

static int i2c_fd = -1;

void MLX90640_I2CInit(void)
{
    if (i2c_fd >= 0) return;
    i2c_fd = open("/dev/i2c-1", O_RDWR);
    if (i2c_fd < 0)
        perror("[I2C] open /dev/i2c-1 failed");
}

int MLX90640_I2CRead(uint8_t slaveAddr, uint16_t startAddress,
                     uint16_t nMemAddressRead, uint16_t *data)
{
    if (i2c_fd < 0) MLX90640_I2CInit();

    uint8_t cmd[2] = { (uint8_t)(startAddress >> 8),
                       (uint8_t)(startAddress & 0xFF) };
    uint8_t buf[1664];

    struct i2c_msg msgs[2];
    msgs[0].addr  = slaveAddr;
    msgs[0].flags = 0;
    msgs[0].len   = 2;
    msgs[0].buf   = cmd;

    msgs[1].addr  = slaveAddr;
    msgs[1].flags = I2C_M_RD;
    msgs[1].len   = nMemAddressRead * 2;
    msgs[1].buf   = buf;

    struct i2c_rdwr_ioctl_data rdwr = { .msgs = msgs, .nmsgs = 2 };

    if (ioctl(i2c_fd, I2C_RDWR, &rdwr) < 0)
        return -1;

    for (int i = 0; i < nMemAddressRead; i++)
        data[i] = (uint16_t)((buf[i * 2] << 8) | buf[i * 2 + 1]);

    return 0;
}

int MLX90640_I2CWrite(uint8_t slaveAddr, uint16_t writeAddress, uint16_t data)
{
    if (i2c_fd < 0) MLX90640_I2CInit();

    uint8_t cmd[4] = {
        (uint8_t)(writeAddress >> 8), (uint8_t)(writeAddress & 0xFF),
        (uint8_t)(data >> 8),         (uint8_t)(data & 0xFF)
    };

    struct i2c_msg msg = {
        .addr  = slaveAddr,
        .flags = 0,
        .len   = 4,
        .buf   = cmd
    };
    struct i2c_rdwr_ioctl_data rdwr = { .msgs = &msg, .nmsgs = 1 };

    if (ioctl(i2c_fd, I2C_RDWR, &rdwr) < 0)
        return -1;
    return 0;
}

int MLX90640_I2CGeneralReset(void)
{
    if (i2c_fd < 0) MLX90640_I2CInit();

    uint8_t cmd[2] = { 0x00, 0x06 };
    struct i2c_msg msg = {
        .addr  = 0x00,
        .flags = 0,
        .len   = 2,
        .buf   = cmd
    };
    struct i2c_rdwr_ioctl_data rdwr = { .msgs = &msg, .nmsgs = 1 };
    ioctl(i2c_fd, I2C_RDWR, &rdwr);
    return 0;
}

void MLX90640_I2CFreqSet(int freq)
{
    (void)freq; /* 樹莓派 I2C 頻率由 dtoverlay 設定 */
}
