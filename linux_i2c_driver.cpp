#include <iostream>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <unistd.h>
#include <stdint.h>

int i2c_fd = -1;

// 告訴編譯器這些是 C 語言介面，以便讓 MLX90640_API.c 能夠呼叫
extern "C" {

void MLX90640_I2CInit() {
    if (i2c_fd >= 0) return;
    // 樹莓派預設的 I2C 總線是 1
    i2c_fd = open("/dev/i2c-1", O_RDWR);
    if (i2c_fd < 0) {
        std::cerr << "[I2C] 無法開啟 /dev/i2c-1，請確認 I2C 是否已啟用！" << std::endl;
    }
}

int MLX90640_I2CRead(uint8_t slaveAddr, uint16_t startAddress, uint16_t nMemAddressRead, uint16_t *data) {
    if (i2c_fd < 0) MLX90640_I2CInit();

    uint8_t cmd[2] = { (uint8_t)(startAddress >> 8), (uint8_t)(startAddress & 0xFF) };
    uint8_t buf[1664]; // MLX90640 最大讀取量為 832 words (1664 bytes)
    
    struct i2c_msg msgs[2];
    msgs[0].addr = slaveAddr;
    msgs[0].flags = 0;
    msgs[0].len = 2;
    msgs[0].buf = cmd;

    msgs[1].addr = slaveAddr;
    msgs[1].flags = I2C_M_RD;
    msgs[1].len = nMemAddressRead * 2;
    msgs[1].buf = buf;

    struct i2c_rdwr_ioctl_data rdwr;
    rdwr.msgs = msgs;
    rdwr.nmsgs = 2;

    if (ioctl(i2c_fd, I2C_RDWR, &rdwr) < 0) {
        return -1;
    }

    for (int i = 0; i < nMemAddressRead; i++) {
        data[i] = (buf[i * 2] << 8) | buf[i * 2 + 1];
    }
    return 0;
}

int MLX90640_I2CWrite(uint8_t slaveAddr, uint16_t writeAddress, uint16_t data) {
    if (i2c_fd < 0) MLX90640_I2CInit();

    uint8_t cmd[4] = {
        (uint8_t)(writeAddress >> 8), (uint8_t)(writeAddress & 0xFF),
        (uint8_t)(data >> 8), (uint8_t)(data & 0xFF)
    };

    struct i2c_msg msg;
    msg.addr = slaveAddr;
    msg.flags = 0;
    msg.len = 4;
    msg.buf = cmd;

    struct i2c_rdwr_ioctl_data rdwr;
    rdwr.msgs = &msg;
    rdwr.nmsgs = 1;

    if (ioctl(i2c_fd, I2C_RDWR, &rdwr) < 0) {
        return -1;
    }
    return 0;
}

int MLX90640_I2CGeneralReset(void) {
    if (i2c_fd < 0) MLX90640_I2CInit();
    uint8_t cmd[2] = {0x00, 0x06};
    
    struct i2c_msg msg;
    msg.addr = 0x00; 
    msg.flags = 0;
    msg.len = 2;
    msg.buf = cmd;

    struct i2c_rdwr_ioctl_data rdwr;
    rdwr.msgs = &msg;
    rdwr.nmsgs = 1;

    ioctl(i2c_fd, I2C_RDWR, &rdwr); 
    return 0;
}

} // end extern "C"