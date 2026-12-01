#pragma once
// Touch input for the T-Display-S3-Long. Two hardware revisions exist:
//   * AXS15231B with integrated touch (I2C 0x3B)
//   * Hynitron CST3530 (I2C 0x58 / 0x5A), handled by the hyn_touch library
// Both are on Wire1 (SDA 15, SCL 10), so Arduino's default Wire stays free for WLED.
#include <Arduino.h>

namespace tp {
  enum Type : uint8_t { NONE = 0, AXS = 1, CST = 2 };

  Type begin();                         // detect and initialise; returns the detected type
  Type type();
  // Poll the controller. Returns true while a finger is down; px/py are native panel coordinates
  // (x 0..179, y 0..639).
  bool poll(int &px, int &py);
  const char *name();
}
