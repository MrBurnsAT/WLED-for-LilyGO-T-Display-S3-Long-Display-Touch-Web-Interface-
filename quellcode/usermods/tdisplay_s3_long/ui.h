#pragma once
// LVGL touch interface for WLED on the 640x180 landscape view.
#include <Arduino.h>
#include <vector>

namespace ui {

  struct Callbacks {
    void (*power)();                          // toggle on/off
    void (*brightness)(uint8_t v);            // 1..255
    void (*speed)(uint8_t v);
    void (*intensity)(uint8_t v);
    void (*effect)(uint8_t id);
    void (*palette)(uint8_t id);
    void (*color)(uint8_t slot, uint32_t rgb);
    void (*preset)(uint8_t id);
    void (*backlight)(uint8_t level);
  };

  struct State {            // snapshot of the WLED state shown by the widgets
    bool on;
    uint8_t bri, speed, intensity, fx, pal;
    uint32_t col[3];        // 0xRRGGBB
  };

  struct PresetItem { uint8_t id; String name; };

  bool begin(const Callbacks &cb, uint8_t backlight);
  void setEffects(const std::vector<uint8_t> &ids, const String &namesJoined);
  void setPalettes(const std::vector<uint8_t> &ids, const String &namesJoined);
  void setPresets(const std::vector<PresetItem> &items);
  void applyState(const State &s);
  void setInfo(const String &text, const String &qrText);
  void setBacklightSlider(uint8_t level);

  // touch feed (landscape coordinates); call every few ms
  void feedTouch(bool down, int lx, int ly);
  // run LVGL; returns true if something was drawn
  void tick();
  void invalidateAll();
}
