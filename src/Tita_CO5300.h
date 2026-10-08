#pragma once

#include <Arduino_GFX.h>
#include <Arduino_TFT.h>

#define CO5300_TFTWIDTH 466
#define CO5300_TFTHEIGHT 466

#define CO5300_RST_DELAY 120
#define CO5300_SLPOUT_DELAY 120

class Tita_CO5300 : public Arduino_TFT {
public:
    Tita_CO5300(Arduino_DataBus *bus, int8_t rst = -1, uint8_t r = 0, bool ips = false,
                   int16_t w = CO5300_TFTWIDTH, int16_t h = CO5300_TFTHEIGHT,
                   uint8_t col_offset1 = 6, uint8_t row_offset1 = 0,
                   uint8_t col_offset2 = 0, uint8_t row_offset2 = 0);

    bool begin(int32_t speed = GFX_NOT_DEFINED) override;
    void writeAddrWindow(int16_t x, int16_t y, uint16_t w, uint16_t h) override;
    void setRotation(uint8_t r) override;
    void invertDisplay(bool i) override;
    void displayOn() override;
    void displayOff() override;

    // 背光亮度控制 (0x51 指令, 0–255)
    // 原廠初始化設 0xFF (最大)，本版開機預設 50% (0x80) 並可隨車機亮度同步
    void setBrightness(uint8_t level);

protected:
    void tftInit() override;
};
