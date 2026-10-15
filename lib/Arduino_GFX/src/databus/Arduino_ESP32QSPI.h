#pragma once

#include "Arduino_DataBus.h"

#if defined(ESP32)
#include <driver/spi_master.h>

#ifndef ESP32QSPI_MAX_PIXELS_AT_ONCE
#define ESP32QSPI_MAX_PIXELS_AT_ONCE 1024
#endif
// ↑ TITA 口徑：本專案**保持 1024**（改大要同步計 RAM：兩塊 DMA buffer =
//   2 × MAX_PIXELS × 2 B，全部食 `MALLOC_CAP_DMA` 內部 DRAM ⇒ 2048 就係 +4 KB，
//   而本專案內部 DRAM 被 `LV_MEM_SIZE 160 KB` 壓到只剩 ~36 KB）。
//   交易頭開銷（~25 µs/筆）由 213 筆降到 107 筆先唔使講，但**先至要收乒乓嘅益**：
//   乒乓之後每筆嘅 CPU 交换已同 DMA 重疊，塊越大只代表「交易頭更少」，
//   唔再代表「交换更少」⇒ 邊個益大要用實數判，唔准一次改兩條變數。
//   正确順序：本批只改乒乓（`HUD_QSPI_PINGPONG=1`）→ 同行程對帳 `t_max=`／`t_sum=`
//   → 通過後先單獨試 `-DESP32QSPI_MAX_PIXELS_AT_ONCE=2048`。
// TITA §優化#1（2026-10-14 Batch 1）：`writePixels()` 嘅 **CPU 位元組交換 × DMA 傳輸
// 乒乓重疊**。0 = 上游原樣（逐塊「填 buffer → 阻塞等推完」，兩段重疊 = 0）；
// 1 = 照本檔 `writeYCbCrPixels()` 已經用咗嘅 `POLL_END → 填另一塊 → POLL_START`
// 語意，用 `_2nd_buffer` 做備用 DMA 塊 ⇒ 填塊 k+1 同推塊 k 重疊。
//   ⚠ 呢度唔使額外 RAM：`_2nd_buffer` 喺 `begin()` 本来就 malloc（舊路徑從冇用過）。
//   ⚠ 回退方式：`-DHUD_QSPI_PINGPONG=0` 重編，一行旗標、唔使改代碼。
//   時序风险（實測判詞）：`queue_size=1` 之下任何時刻只准有一筆 in-flight，
//   本實現嚴格遵守（填塊期間唔碰 `_spi_tran` 欄位，改欄位一律喺 POLL_END 之後）。
//   若實機出現黑凹口／花屏 ⇒ 即刻改 0 並用 `[FLUSH_STAT] t_max=` 對帳。
#ifndef HUD_QSPI_PINGPONG
#define HUD_QSPI_PINGPONG 1
#endif
#ifndef ESP32QSPI_FREQUENCY
#define ESP32QSPI_FREQUENCY 80000000
#endif
#ifndef ESP32QSPI_SPI_MODE
#define ESP32QSPI_SPI_MODE SPI_MODE0
#endif
#ifndef ESP32QSPI_SPI_HOST
#define ESP32QSPI_SPI_HOST SPI2_HOST
#endif
#ifndef ESP32QSPI_DMA_CHANNEL
#define ESP32QSPI_DMA_CHANNEL SPI_DMA_CH_AUTO
#endif

class Arduino_ESP32QSPI : public Arduino_DataBus
{
public:
  Arduino_ESP32QSPI(
    int8_t cs, int8_t sck, int8_t mosi, int8_t miso, int8_t quadwp, int8_t quadhd, bool is_shared_interface = false); // Constructor

  bool begin(int32_t speed = GFX_NOT_DEFINED, int8_t dataMode = GFX_NOT_DEFINED) override;
  void beginWrite() override;
  void endWrite() override;
  void writeCommand(uint8_t) override;
  void writeCommand16(uint16_t) override;
  void writeCommandBytes(uint8_t *data, uint32_t len) override;
  void write(uint8_t) override;
  void write16(uint16_t) override;

  void writeC8D8(uint8_t c, uint8_t d) override;
  void writeC8D16(uint8_t c, uint16_t d) override;
  void writeC8D16D16(uint8_t c, uint16_t d1, uint16_t d2) override;
  void writeC8D16D16Split(uint8_t c, uint16_t d1, uint16_t d2) override;

  void writeC8Bytes(uint8_t c, uint8_t *data, uint32_t len);

  void writeRepeat(uint16_t p, uint32_t len) override;
  void writePixels(uint16_t *data, uint32_t len) override;
  void write16bitBeRGBBitmapR1(uint16_t *bitmap, int16_t w, int16_t h) override;

  void batchOperation(const uint8_t *operations, size_t len) override;
  void writeBytes(uint8_t *data, uint32_t len) override;

  void writeIndexedPixels(uint8_t *data, uint16_t *idx, uint32_t len) override;
  void writeIndexedPixelsDouble(uint8_t *data, uint16_t *idx, uint32_t len) override;
  void writeYCbCrPixels(uint8_t *yData, uint8_t *cbData, uint8_t *crData, uint16_t w, uint16_t h) override;

  // TITA §106f patch: DCS read via configurable QSPI header (e.g. 0x33 for 4-4-4 read).
  // addr24 carries the panel-side header payload (DCS placement framing varies per
  // controller — caller decides). len must be 1..4 (rx_data, no DMA buf).
  bool readDcs4line(uint8_t hdr_cmd, uint32_t addr24, uint8_t *out, uint8_t len, uint8_t dummy_bits);

protected:
private:
  GFX_INLINE void CS_HIGH(void);
  GFX_INLINE void CS_LOW(void);
  GFX_INLINE void POLL_START();
  GFX_INLINE void POLL_END();

  int8_t _cs, _sck, _mosi, _miso, _quadwp, _quadhd;
  bool _is_shared_interface;

  PORTreg_t _csPortSet; ///< PORT register for chip select SET
  PORTreg_t _csPortClr; ///< PORT register for chip select CLEAR
  uint32_t _csPinMask;  ///< Bitmask for chip select

  spi_device_handle_t _handle;
  spi_transaction_ext_t _spi_tran_ext;
  spi_transaction_t *_spi_tran;

  union
  {
    uint8_t* _buffer;
    uint16_t* _buffer16;
    uint32_t* _buffer32;
  };
  union
  {
    uint8_t *_2nd_buffer;
    uint16_t *_2nd_buffer16;
    uint32_t *_2nd_buffer32;
  };
};

#endif // #if defined(ESP32)
