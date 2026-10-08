#include "Tita_CO5300.h"

Tita_CO5300::Tita_CO5300(Arduino_DataBus *bus, int8_t rst, uint8_t r, bool ips,
                               int16_t w, int16_t h,
                               uint8_t col_offset1, uint8_t row_offset1,
                               uint8_t col_offset2, uint8_t row_offset2)
    : Arduino_TFT(bus, rst, r, ips, w, h, col_offset1, row_offset1, col_offset2, row_offset2) {
}

bool Tita_CO5300::begin(int32_t speed) {
    return Arduino_TFT::begin(speed);
}

void Tita_CO5300::tftInit() {
    if (_rst >= 0) {
        pinMode(_rst, OUTPUT);
        digitalWrite(_rst, HIGH);
        delay(10);
        digitalWrite(_rst, LOW);
        delay(200);
        digitalWrite(_rst, HIGH);
        delay(200);
    }

    // 1:1 原廠 33-byte 初始化指令流 (位址 0x3c283ed0)
    static const uint8_t co5300_init_operations[] = {
        BEGIN_WRITE,
        WRITE_COMMAND_8, 0x11, // Sleep Out
        END_WRITE,
        DELAY, 120,

        BEGIN_WRITE,
        WRITE_C8_D8, 0xFE, 0x00, // Page 0 解鎖
        WRITE_C8_D8, 0xC4, 0x80, // 啟用 QSPI 四線模式 (無此指令無法接收四線圖像數據)
        WRITE_C8_D8, 0x3A, 0x55, // 介面像素格式 (16-bit RGB565)
        WRITE_C8_D8, 0x53, 0x20, // 顯示控制暫存器 (致能 ELVSS/ELVDD DC-DC 升壓轉換器)
        WRITE_C8_D8, 0x63, 0xFF, // 高亮度模式 (HBM Max Brightness)
        WRITE_COMMAND_8, 0x29,   // Display ON 點亮螢幕
        WRITE_C8_D8, 0x51, 0xFF, // 設定背光亮度為最大 (255 / 0xFF)
        WRITE_C8_D8, 0x58, 0x00, // 環境光自動調光關閉
        END_WRITE,
        DELAY, 10
    };
    _bus->batchOperation(co5300_init_operations, sizeof(co5300_init_operations));
}

// 1:1 復刻原廠 writeAddrWindow (位址 0x420b37cc)
void Tita_CO5300::writeAddrWindow(int16_t x, int16_t y, uint16_t w, uint16_t h) {
    if ((x != _currentX) || (w != _currentW) || (y != _currentY) || (h != _currentH)) {
        _currentX = x;
        _currentW = w;
        _currentY = y;
        _currentH = h;
        x += _xStart;
        y += _yStart;
        _bus->writeC8D16D16(0x2A, x, x + w - 1);
        _bus->writeC8D16D16(0x2B, y, y + h - 1);
    }
    _bus->writeCommand(0x2C); // RAMWR: 1:1 原廠 ELF (0x420b383b) 每次視窗配置後必傳，通知 CO5300 準備接收像素數據
}

void Tita_CO5300::setRotation(uint8_t r) {
    Arduino_TFT::setRotation(r);
    _bus->beginWrite();
    _bus->writeC8D8(0x36, 0x00); // MADCTL RGB order
    _bus->endWrite();
}

void Tita_CO5300::invertDisplay(bool i) {
    _bus->beginWrite();
    _bus->writeCommand(i ? 0x21 : 0x20);
    _bus->endWrite();
}

void Tita_CO5300::displayOn() {
    _bus->beginWrite();
    _bus->writeCommand(0x29);   // Display ON
    _bus->writeC8D8(0x51, 0xFF); // Brightness 255 (Max)
    _bus->endWrite();
}

void Tita_CO5300::displayOff() {
    _bus->beginWrite();
    _bus->writeCommand(0x28);
    _bus->endWrite();
}

void Tita_CO5300::setBrightness(uint8_t level) {
    _bus->beginWrite();
    _bus->writeC8D8(0x51, level); // CO5300 背光亮度指令
    _bus->endWrite();
}
