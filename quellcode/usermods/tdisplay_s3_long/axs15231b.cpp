#include "axs15231b.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"

// ---- pins (T-Display-S3-Long) ----
#define PIN_CS   12
#define PIN_SCK  17
#define PIN_D0   13
#define PIN_D1   18
#define PIN_D2   21
#define PIN_D3   14
#define PIN_RST  16

#define LCD_SPI_HOST   SPI3_HOST          // SPI2 stays free for WLED's SPI LED types
#define LCD_SPI_FREQ   32000000           // LilyGO: corruption at 40 MHz, 32 MHz is the safe limit
#define STAGE_PIXELS   14400              // 28800 bytes per DMA chunk (LilyGO SEND_BUF_SIZE)

static spi_device_handle_t g_spi = nullptr;
static uint16_t *g_stage = nullptr;        // DMA-capable staging buffer (one SPI chunk)
static uint16_t *g_fb = nullptr;           // full portrait frame (180x640, byte-swapped pixels), PSRAM
static uint8_t g_rot = 0;

static inline void csLow()  { digitalWrite(PIN_CS, LOW); }
static inline void csHigh() { digitalWrite(PIN_CS, HIGH); }

static void sendCmd(uint8_t cmd, const uint8_t *data, size_t len)
{
  spi_transaction_t t;
  memset(&t, 0, sizeof(t));
  t.cmd = 0x02;                       // "write command" opcode of the QSPI protocol
  t.addr = (uint32_t)cmd << 8;
  t.tx_buffer = len ? data : nullptr;
  t.length = len * 8;
  csLow();
  spi_device_polling_transmit(g_spi, &t);
  csHigh();
}

bool axs::begin()
{
  pinMode(PIN_CS, OUTPUT);
  pinMode(PIN_RST, OUTPUT);
  csHigh();

  // hardware reset (same timing as LilyGO's example)
  digitalWrite(PIN_RST, HIGH); delay(130);
  digitalWrite(PIN_RST, LOW);  delay(130);
  digitalWrite(PIN_RST, HIGH); delay(300);

  g_stage = (uint16_t *)heap_caps_malloc(STAGE_PIXELS * 2, MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
  if (!g_stage) return false;
  g_fb = (uint16_t *)heap_caps_malloc((size_t)PANEL_W * PANEL_H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!g_fb) return false;
  memset(g_fb, 0, (size_t)PANEL_W * PANEL_H * 2);

  spi_bus_config_t bus;
  memset(&bus, 0, sizeof(bus));
  bus.data0_io_num = PIN_D0;
  bus.data1_io_num = PIN_D1;
  bus.sclk_io_num  = PIN_SCK;
  bus.data2_io_num = PIN_D2;
  bus.data3_io_num = PIN_D3;
  bus.max_transfer_sz = STAGE_PIXELS * 2 + 16;
  bus.flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_GPIO_PINS | SPICOMMON_BUSFLAG_QUAD;

  spi_device_interface_config_t dev;
  memset(&dev, 0, sizeof(dev));
  dev.command_bits = 8;
  dev.address_bits = 24;
  dev.mode = 0;
  dev.clock_speed_hz = LCD_SPI_FREQ;
  dev.spics_io_num = -1;               // CS is driven manually: it must stay low for a whole frame
  dev.flags = SPI_DEVICE_HALFDUPLEX;
  dev.queue_size = 2;

  if (spi_bus_initialize(LCD_SPI_HOST, &bus, SPI_DMA_CH_AUTO) != ESP_OK) return false;
  if (spi_bus_add_device(LCD_SPI_HOST, &dev, &g_spi) != ESP_OK) return false;

  // init sequence from LilyGO factory example (axs15231b_qspi_init)
  uint8_t zeros[32] = {0};
  sendCmd(0x28, nullptr, 0);  delay(20);   // display off
  sendCmd(0x10, zeros, 32);                // sleep in (the reference code sends 32 zero bytes here)
  sendCmd(0x11, nullptr, 0);  delay(200);  // sleep out
  sendCmd(0x29, nullptr, 0);               // display on
  return true;
}

// Rotation 0..3 -> mapping logical landscape (lx,ly) to native panel (px,py):
//   0: px = 179-ly, py = lx          1: px = ly,     py = 639-lx   (0 turned by 180 deg)
//   2: px = ly,     py = lx          3: px = 179-ly, py = 639-lx   (2 / 3 are mirrored variants)
void axs::setRotation(uint8_t r) { g_rot = r & 3; }
uint8_t axs::rotation() { return g_rot; }

static inline bool pxInverted() { return g_rot == 0 || g_rot == 3; }
static inline bool pyInverted() { return g_rot == 1 || g_rot == 3; }

void axs::panelToLandscape(int px, int py, int &lx, int &ly)
{
  if (px < 0) px = 0; if (px > PANEL_W - 1) px = PANEL_W - 1;
  if (py < 0) py = 0; if (py > PANEL_H - 1) py = PANEL_H - 1;
  ly = pxInverted() ? (PANEL_W - 1 - px) : px;
  lx = pyInverted() ? (PANEL_H - 1 - py) : py;
}

// Transposes a landscape rectangle into the portrait frame buffer (no SPI traffic here).
void axs::pushLandscape(int x1, int y1, int x2, int y2, const uint16_t *src)
{
  if (!g_fb) return;
  const int wl = x2 - x1 + 1;
  const int hl = y2 - y1 + 1;
  const bool pxInv = pxInverted();
  const bool pyInv = pyInverted();

  for (int ix = 0; ix < wl; ix++) {
    const int lx = x1 + ix;                                   // landscape column -> panel row
    const int py = pyInv ? (PANEL_H - 1 - lx) : lx;
    uint16_t *row = g_fb + (size_t)py * PANEL_W;
    const uint16_t *col = src + ix;
    if (pxInv) {
      uint16_t *d = row + (PANEL_W - 1 - y1);                 // landscape row y1 -> panel column 179-y1, then downwards
      for (int iy = 0; iy < hl; iy++) d[-iy] = __builtin_bswap16(col[(size_t)iy * wl]);
    } else {
      uint16_t *d = row + y1;
      for (int iy = 0; iy < hl; iy++) d[iy] = __builtin_bswap16(col[(size_t)iy * wl]);
    }
  }
}

// Sends the whole frame buffer to the panel in one CS-low sequence (like LilyGO's full refresh).
void axs::present()
{
  if (!g_spi || !g_stage || !g_fb) return;

  uint8_t a[4] = {0, 0, (uint8_t)((PANEL_W - 1) >> 8), (uint8_t)((PANEL_W - 1) & 0xFF)};
  sendCmd(0x2A, a, 4);
  a[2] = (PANEL_H - 1) >> 8; a[3] = (PANEL_H - 1) & 0xFF;
  sendCmd(0x2B, a, 4);

  const size_t total = (size_t)PANEL_W * PANEL_H;
  size_t done = 0;
  bool first = true;
  csLow();
  while (done < total) {
    size_t n = total - done;
    if (n > STAGE_PIXELS) n = STAGE_PIXELS;
    memcpy(g_stage, g_fb + done, n * 2);

    spi_transaction_ext_t t;
    memset(&t, 0, sizeof(t));
    if (first) {
      t.base.flags = SPI_TRANS_MODE_QIO;
      t.base.cmd = 0x32;                // quad write
      t.base.addr = 0x002C00;           // memory write (0x2C)
      first = false;
    } else {                            // continuation: raw data only, CS stays low
      t.base.flags = SPI_TRANS_MODE_QIO | SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR | SPI_TRANS_VARIABLE_DUMMY;
      t.command_bits = 0;
      t.address_bits = 0;
      t.dummy_bits = 0;
    }
    t.base.tx_buffer = g_stage;
    t.base.length = n * 16;
    spi_device_polling_transmit(g_spi, (spi_transaction_t *)&t);
    done += n;
  }
  csHigh();
}
