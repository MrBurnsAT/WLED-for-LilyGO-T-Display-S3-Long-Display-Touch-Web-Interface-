// I2C glue for the Hynitron touch driver, implemented on top of Arduino's Wire1.
// The original LilyGO port used the legacy ESP-IDF i2c driver, which must not be linked
// together with the new driver that Arduino-ESP32 3.x's Wire uses (the firmware would abort at boot).
#include <Arduino.h>
#include <Wire.h>
extern "C" {
#include "hyn_core.h"
}

#define HYN_I2C_FREQ_HZ 400000

extern "C" esp_err_t hyn_i2c_init(u8 pin_sda, u8 pin_scl)
{
    // Wire1 may already have been started by the usermod for touch detection; begin() with the same
    // pins is harmless and just re-applies the clock.
    Wire1.begin((int)pin_sda, (int)pin_scl, (uint32_t)HYN_I2C_FREQ_HZ);
    Wire1.setTimeOut(50);
    return ESP_OK;
}

extern "C" int hyn_write_data(struct hyn_ts_data *ts_data, u8 *buf, u8 reg_len, u16 len)
{
    (void)reg_len;
    Wire1.beginTransmission(ts_data->salve_addr);
    Wire1.write(buf, len);
    return Wire1.endTransmission(true) == 0 ? 0 : -1;
}

extern "C" int hyn_read_data(struct hyn_ts_data *ts_data, u8 *buf, u16 len)
{
    size_t got = Wire1.requestFrom((uint16_t)ts_data->salve_addr, (size_t)len, true);
    if (got != len) return -1;
    for (u16 i = 0; i < len; i++) buf[i] = Wire1.read();
    return 0;
}

extern "C" int hyn_wr_reg(struct hyn_ts_data *ts_data, u32 reg_addr, u8 reg_len, u8 *rbuf, u16 rlen)
{
    u8 wbuf[4] = {0, 0, 0, 0};
    reg_len &= 0x0F;
    if (reg_len > 4) reg_len = 4;
    u8 i = reg_len;
    while (i) { i--; wbuf[i] = (u8)reg_addr; reg_addr >>= 8; }   // MSB first: 0xD0070000 -> D0 07 00 00

    Wire1.beginTransmission(ts_data->salve_addr);
    Wire1.write(wbuf, reg_len);
    int err = Wire1.endTransmission(true);
    if (rlen && rbuf) {
        size_t got = Wire1.requestFrom((uint16_t)ts_data->salve_addr, (size_t)rlen, true);
        if (got != rlen) return -1;
        for (u16 k = 0; k < rlen; k++) rbuf[k] = Wire1.read();
    }
    return err == 0 ? 0 : -1;
}
