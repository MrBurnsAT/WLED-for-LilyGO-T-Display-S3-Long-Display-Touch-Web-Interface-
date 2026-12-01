#pragma once
// QSPI driver for the AXS15231B panel (180x640) on the LilyGO T-Display-S3-Long.
// Based on LilyGO's factory example. The panel only renders correctly when it receives complete frames
// (LilyGO: "full_refresh must be 1"), so partial LVGL updates are collected in a portrait frame buffer
// (PSRAM) and the whole frame is pushed with present().
// The UI is rendered in landscape (640x180); this driver transposes into the panel's native portrait order.
#include <Arduino.h>

namespace axs {
  constexpr int PANEL_W = 180;
  constexpr int PANEL_H = 640;
  constexpr int LAND_W  = 640;   // logical landscape size used by LVGL
  constexpr int LAND_H  = 180;

  bool begin();                                   // init SPI bus and panel; false on failure
  void setRotation(uint8_t r);                    // 0..3, see axs15231b.cpp
  uint8_t rotation();
  // copy RGB565 pixels (host byte order) of a landscape rectangle into the frame buffer; coordinates inclusive
  void pushLandscape(int x1, int y1, int x2, int y2, const uint16_t *px);
  // send the complete frame buffer to the panel
  void present();
  // convert native panel coordinates (e.g. from the touch controller) to landscape coordinates
  void panelToLandscape(int px, int py, int &lx, int &ly);
}
