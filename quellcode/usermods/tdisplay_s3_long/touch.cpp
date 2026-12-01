#include "touch.h"
#include <Wire.h>
extern "C" {
#include "hyn_core.h"
}

#define TP_SDA 15
#define TP_SCL 10
#define TP_IRQ 11
#define TP_RST_CST 2          // reset line of the CST3530 variant

#define ADDR_AXS    0x3B
#define ADDR_CST_A  0x58
#define ADDR_CST_B  0x5A

static tp::Type g_type = tp::NONE;
static uint8_t g_missed = 2;      // 2 = no finger (see poll())

static bool probe(uint8_t addr)
{
  Wire1.beginTransmission(addr);
  return Wire1.endTransmission(true) == 0;
}

tp::Type tp::begin()
{
  Wire1.begin(TP_SDA, TP_SCL, (uint32_t)400000);
  Wire1.setTimeOut(50);

  for (int attempt = 0; attempt < 2 && g_type == NONE; attempt++) {
    if (probe(ADDR_AXS)) {
      g_type = AXS;
    } else if (probe(ADDR_CST_A) || probe(ADDR_CST_B)) {
      g_type = CST;
    } else if (attempt == 0) {
      // nothing answered: pulse the CST reset line once and look again
      pinMode(TP_RST_CST, OUTPUT);
      digitalWrite(TP_RST_CST, LOW);  delay(20);
      digitalWrite(TP_RST_CST, HIGH); delay(120);
    }
  }

  if (g_type == CST) {
    touch_init(TP_SDA, TP_SCL, TP_IRQ, TP_RST_CST);   // starts its own interrupt task
  } else if (g_type == AXS) {
    pinMode(TP_IRQ, INPUT_PULLUP);
  }
  return g_type;
}

tp::Type tp::type() { return g_type; }

const char *tp::name()
{
  switch (g_type) {
    case AXS: return "AXS15231B";
    case CST: return "CST3530";
    default:  return "keiner";
  }
}

static bool pollAxs(int &px, int &py)
{
  static const uint8_t cmd[11] = {0xB5, 0xAB, 0xA5, 0x5A, 0x00, 0x00, 0x00, 0x08, 0x00, 0x00, 0x00};
  Wire1.beginTransmission(ADDR_AXS);
  Wire1.write(cmd, sizeof(cmd));
  if (Wire1.endTransmission(true) != 0) return false;
  if (Wire1.requestFrom((uint16_t)ADDR_AXS, (size_t)8, true) != 8) return false;
  uint8_t b[8];
  for (int i = 0; i < 8; i++) b[i] = Wire1.read();

  const uint8_t fingers = b[1];
  const uint8_t event = b[2] >> 4;
  if (fingers >= 1 && event == 0x08) {              // same condition as LilyGO's example
    px = ((uint16_t)(b[4] & 0x0F) << 8) | b[5];
    int yraw = ((uint16_t)(b[2] & 0x0F) << 8) | b[3];
    py = 640 - yraw;                                // the controller counts Y from the other end
    return true;
  }
  return false;
}

static bool pollCst(int &px, int &py)
{
  struct hyn_ts_data *d = get_touch_data();
  if (!d) return false;
  if (d->rp_buf.rep_num > 0) {
    px = d->rp_buf.pos_info[0].pos_x;
    py = d->rp_buf.pos_info[0].pos_y;
    return true;
  }
  return false;
}

bool tp::poll(int &px, int &py)
{
  bool down = false;
  if (g_type == AXS)      down = pollAxs(px, py);
  else if (g_type == CST) down = pollCst(px, py);

  // a single missed sample must not look like a release (AXS reports are not continuous)
  if (down) { g_missed = 0; return true; }
  if (g_type == AXS && g_missed < 2) { g_missed++; return true; }
  return false;
}
