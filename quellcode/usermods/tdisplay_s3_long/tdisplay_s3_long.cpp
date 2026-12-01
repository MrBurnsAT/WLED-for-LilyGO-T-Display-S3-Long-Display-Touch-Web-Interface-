// WLED usermod: touch display UI for the LilyGO T-Display-S3-Long (AXS15231B 180x640, QSPI).
// The web interface keeps working unchanged; this adds a local LVGL interface (power, brightness,
// speed, intensity, effects, palettes, colours, presets, network info).
#include "wled.h"
#include <algorithm>
#include <vector>
#include "axs15231b.h"
#include "touch.h"
#include "ui.h"

#define TD_BL_PIN 1

// ---------------------------------------------------------------- WLED actions triggered by the touch UI
template <typename F> static void forSelectedSegments(F f)
{
  bool any = false;
  for (size_t i = 0; i < strip.getSegmentsNum(); i++) {
    Segment &s = strip.getSegment(i);
    if (s.isActive() && s.isSelected()) { f(s); any = true; }
  }
  if (!any) f(strip.getMainSegment());
}

static void actPower()              { toggleOnOff(); stateUpdated(CALL_MODE_DIRECT_CHANGE); }
static void actBrightness(uint8_t v){ bri = v; stateUpdated(CALL_MODE_DIRECT_CHANGE); }
static void actSpeed(uint8_t v)     { forSelectedSegments([v](Segment &s) { s.speed = v; }); stateChanged = true; stateUpdated(CALL_MODE_DIRECT_CHANGE); }
static void actIntensity(uint8_t v) { forSelectedSegments([v](Segment &s) { s.intensity = v; }); stateChanged = true; stateUpdated(CALL_MODE_DIRECT_CHANGE); }
static void actEffect(uint8_t id)   { forSelectedSegments([id](Segment &s) { s.setMode(id); }); stateChanged = true; stateUpdated(CALL_MODE_DIRECT_CHANGE); }
static void actPalette(uint8_t id)  { forSelectedSegments([id](Segment &s) { s.setPalette(id); }); stateChanged = true; stateUpdated(CALL_MODE_DIRECT_CHANGE); }
static void actColor(uint8_t slot, uint32_t rgb)
{
  if (slot > 2) return;
  forSelectedSegments([slot, rgb](Segment &s) { s.setColor(slot, (s.colors[slot] & 0xFF000000) | (rgb & 0xFFFFFF)); });
  stateChanged = true;
  stateUpdated(CALL_MODE_DIRECT_CHANGE);
}
static void actPreset(uint8_t id)   { applyPreset(id, CALL_MODE_BUTTON_PRESET); }

class UsermodTDisplayS3Long;
static UsermodTDisplayS3Long *self = nullptr;
static void actBacklight(uint8_t level);

class UsermodTDisplayS3Long : public Usermod {
  private:
    static const char _name[];

    // --- settings (cfg.json)
    bool enabled = true;
    uint8_t rotation = 0;          // 0..3, see axs15231b.cpp
    uint8_t backlight = 200;
    uint16_t timeoutS = 0;         // 0 = display stays on
    bool flipTouchX = false;
    bool flipTouchY = false;
    bool bootButton = true;        // BOOT key (GPIO0): short press = display on/off, long press = LEDs on/off

    // --- runtime
    bool ready = false;
    bool cfgDirty = false;
    bool stateDirty = true;
    bool listsBuilt = false;
    bool backlightOn = false;
    bool asleep = false;
    bool ignoreUntilRelease = false;
    bool manualOff = false;        // display switched off with the key: only the key switches it on again
    bool keyDown = false, keyLong = false;
    unsigned long keyDownAt = 0;
    int16_t blChannel = -1;
    uint8_t blLevel = 0;
    uint8_t modeCount = 0;
    unsigned long readyAt = 0, lastActivity = 0;
    unsigned long tTouch = 0, tTick = 0, tSync = 0, tInfo = 0, tScan = 0;
    int rawX = 0, rawY = 0;

    // preset discovery
    std::vector<ui::PresetItem> presets;
    uint8_t scanId = 0;
    bool scanning = false;
    unsigned long seenPresetsTime = 0;

    // ------------------------------------------------------------ backlight (PWM through WLED's LEDC allocator)
    void initBacklight()
    {
      byte ch = PinManager::allocateLedc(1);
      if (ch != 255) {
        blChannel = ch;
        ledcAttachChannel(TD_BL_PIN, 5000, 8, ch);
      } else {
        pinMode(TD_BL_PIN, OUTPUT);
      }
    }

  public:
    void setBacklight(uint8_t v)
    {
      blLevel = v;
      if (blChannel >= 0) ledcWrite(TD_BL_PIN, v);
      else digitalWrite(TD_BL_PIN, v > 0 ? HIGH : LOW);
    }

  private:
    // ------------------------------------------------------------ list building
    void buildLists()
    {
      struct E { uint8_t id; String name; };
      std::vector<E> fx;
      char buf[64];
      modeCount = strip.getModeCount();
      for (unsigned i = 0; i < modeCount; i++) {
        extractModeName(i, JSON_mode_names, buf, sizeof(buf) - 1);
        if (!buf[0] || buf[0] == '-' || strncmp(buf, "RSVD", 4) == 0) continue;
        fx.push_back({(uint8_t)i, String(buf)});
      }
      std::sort(fx.begin(), fx.end(), [](const E &a, const E &b) {
        if (a.id == 0) return b.id != 0;      // "Solid" stays first
        if (b.id == 0) return false;
        return strcasecmp(a.name.c_str(), b.name.c_str()) < 0;
      });
      std::vector<uint8_t> ids;
      String names;
      names.reserve(fx.size() * 16);
      for (size_t i = 0; i < fx.size(); i++) {
        ids.push_back(fx[i].id);
        if (i) names += '\n';
        names += fx[i].name;
      }
      ui::setEffects(ids, names);

      std::vector<uint8_t> pids;
      String pnames;
      for (unsigned i = 0; i < FIXED_PALETTE_COUNT; i++) {
        extractModeName(i, JSON_palette_names, buf, 32);
        if (!buf[0]) continue;
        if (pids.size()) pnames += '\n';
        pnames += buf;
        pids.push_back((uint8_t)i);
      }
      ui::setPalettes(pids, pnames);
      listsBuilt = true;
      stateDirty = true;
    }

    // ------------------------------------------------------------ WLED -> UI
    void syncState()
    {
      Segment &s = strip.getMainSegment();
      ui::State st;
      st.on = bri > 0;
      st.bri = bri;
      st.speed = s.speed;
      st.intensity = s.intensity;
      st.fx = s.mode;
      st.pal = s.palette;
      for (int i = 0; i < 3; i++) st.col[i] = s.colors[i] & 0xFFFFFF;
      ui::applyState(st);
    }

    String urlForQr()
    {
      if (WLED_CONNECTED) return String("http://") + WLEDNetwork.localIP().toString();
      if (apActive) return String("http://") + WiFi.softAPIP().toString();
      return String();
    }

    void updateInfo()
    {
      String t;
      if (WLED_CONNECTED) {
        t += "IP: " + WLEDNetwork.localIP().toString();
        if (WiFi.status() == WL_CONNECTED) t += "\nWLAN: " + WiFi.SSID() + "  (" + String(WiFi.RSSI()) + " dBm)";
        else t += "\nVerbindung: Ethernet";
      } else if (apActive) {
        t += "Access Point: " + String(apSSID) + "\nPasswort: " + String(apPass) + "\nIP: " + WiFi.softAPIP().toString();
      } else {
        t += "Kein Netzwerk verbunden";
      }
      t += "\n" + String(serverDescription) + "   (Build " + String(VERSION) + ")";
      t += "\nFrei: " + String(ESP.getFreeHeap() / 1024) + " KB RAM, " + String(ESP.getFreePsram() / 1024) + " KB PSRAM";
      unsigned long up = millis() / 1000;
      t += "\nLaufzeit: " + String(up / 86400) + " d " + String((up / 3600) % 24) + " h " + String((up / 60) % 60) + " min";
      t += "\nTouch: " + String(tp::name()) + "  roh " + String(rawX) + "," + String(rawY);
      ui::setInfo(t, urlForQr());
    }

    // ------------------------------------------------------------ preset discovery (one lookup per call)
    void scanPresetsStep()
    {
      if (!scanning) return;
      scanId++;
      if (scanId > 64) {
        scanning = false;
        ui::setPresets(presets);
        return;
      }
      String name;
      if (getPresetName(scanId, name)) presets.push_back({scanId, name});
    }

    void wake()
    {
      lastActivity = millis();
      if (asleep) { asleep = false; setBacklight(backlight); }
    }

    // BOOT key: short press switches the display on/off (a timeout-dimmed display is just woken up)
    void toggleDisplay()
    {
      if (manualOff || asleep) {
        manualOff = false;
        asleep = false;
        lastActivity = millis();
        ignoreUntilRelease = true;
        cfgDirty = true;                 // redraw everything, re-apply backlight and any settings changed meanwhile
        stateDirty = true;
        setBacklight(backlight);
      } else {
        manualOff = true;
        setBacklight(0);
      }
    }

    void pollTouch(unsigned long now)
    {
      int px = 0, py = 0;
      bool down = tp::poll(px, py);
      if (down) {
        rawX = px; rawY = py;
        if (flipTouchX) px = axs::PANEL_W - 1 - px;
        if (flipTouchY) py = axs::PANEL_H - 1 - py;
        int lx, ly;
        axs::panelToLandscape(px, py, lx, ly);
        lastActivity = now;
        if (asleep) { wake(); ignoreUntilRelease = true; }     // the waking touch must not press a button
        if (ignoreUntilRelease) ui::feedTouch(false, 0, 0);
        else ui::feedTouch(true, lx, ly);
      } else {
        ignoreUntilRelease = false;
        ui::feedTouch(false, 0, 0);
      }
    }

  public:
    void setup() override
    {
      self = this;
      if (!enabled) return;

      // display: CS 12, D0 13, D3 14, RST 16, SCK 17, D1 18, D2 21, backlight 1 -- touch: SDA 15, SCL 10, INT 11, RST 2
      static const managed_pin_type pins[] = {
        {12, true}, {13, true}, {14, true}, {16, true}, {17, true}, {18, true}, {21, true}, {TD_BL_PIN, true},
        {15, true}, {10, true}, {11, false}, {2, true}};
      if (!PinManager::allocateMultiplePins(pins, sizeof(pins) / sizeof(pins[0]), PinOwner::UM_Unspecified)) {
        DEBUG_PRINTLN(F("TDisplayS3Long: pins already in use, display disabled"));
        enabled = false;
        return;
      }

      initBacklight();
      setBacklight(0);
      axs::setRotation(rotation);
      if (!axs::begin()) {
        DEBUG_PRINTLN(F("TDisplayS3Long: display init failed"));
        enabled = false;
        return;
      }
      tp::begin();

      ui::Callbacks cb = {};
      cb.power = actPower;
      cb.brightness = actBrightness;
      cb.speed = actSpeed;
      cb.intensity = actIntensity;
      cb.effect = actEffect;
      cb.palette = actPalette;
      cb.color = actColor;
      cb.preset = actPreset;
      cb.backlight = actBacklight;
      if (!ui::begin(cb, backlight)) {
        DEBUG_PRINTLN(F("TDisplayS3Long: UI init failed (out of memory?)"));
        enabled = false;
        return;
      }
      ready = true;
      readyAt = lastActivity = millis();
    }

    void loop() override
    {
      if (!enabled || !ready) return;
      const unsigned long now = millis();

      if (manualOff) return;               // display off: no drawing, no touch, no polling until the key is pressed

      if (cfgDirty) {
        cfgDirty = false;
        axs::setRotation(rotation);
        ui::invalidateAll();
        ui::setBacklightSlider(backlight);
        if (backlightOn && !asleep) setBacklight(backlight);
      }

      if (!listsBuilt || modeCount != strip.getModeCount()) buildLists();

      if (now - tTouch >= 12) { tTouch = now; pollTouch(now); }

      if (stateDirty || now - tSync >= 250) { tSync = now; stateDirty = false; syncState(); }
      if (now - tInfo >= 1000) { tInfo = now; updateInfo(); }

      // discover presets 4 s after boot, again whenever presets.json changed
      if (!scanning && (presetsModifiedTime != seenPresetsTime || (seenPresetsTime == 0 && now > 4000 && presets.empty() && scanId == 0))) {
        seenPresetsTime = presetsModifiedTime;
        presets.clear();
        scanId = 0;
        scanning = true;
      }
      if (scanning && now - tScan >= 25) { tScan = now; scanPresetsStep(); }

      if (now - tTick >= 5) { tTick = now; ui::tick(); }

      // switch the backlight on only after the first frame has been drawn (avoids showing garbage)
      if (!backlightOn && now - readyAt > 400) { backlightOn = true; setBacklight(backlight); }

      if (timeoutS && backlightOn && !asleep && now - lastActivity > (unsigned long)timeoutS * 1000UL) {
        asleep = true;
        setBacklight(0);
      }
    }

    // WLED calls this for every configured button. The BOOT key (GPIO0) is taken over here:
    // short press = display on/off, long press (1 s) = LEDs on/off (the previous default action of this key).
    bool handleButton(uint8_t b) override
    {
      if (!enabled || !ready || !bootButton) return false;
      if (b >= buttons.size() || buttons[b].pin != 0) return false;

      const unsigned long now = millis();
      const bool pressed = isButtonPressed(b);
      if (pressed) {
        if (!keyDown) { keyDown = true; keyLong = false; keyDownAt = now; }
        else if (!keyLong && now - keyDownAt >= 1000) {
          keyLong = true;
          toggleOnOff();
          stateUpdated(CALL_MODE_BUTTON);
        }
      } else if (keyDown) {
        keyDown = false;
        if (!keyLong && now - keyDownAt >= 40) toggleDisplay();   // 40 ms debounce
      }
      return true;
    }

    void onStateChange(uint8_t) override { stateDirty = true; }

    void addToConfig(JsonObject &root) override
    {
      JsonObject top = root.createNestedObject(FPSTR(_name));
      top[F("enabled")] = enabled;
      top[F("rotation")] = rotation;
      top[F("backlight")] = backlight;
      top[F("timeoutS")] = timeoutS;
      top[F("touchFlipX")] = flipTouchX;
      top[F("touchFlipY")] = flipTouchY;
      top[F("bootButton")] = bootButton;
    }

    bool readFromConfig(JsonObject &root) override
    {
      JsonObject top = root[FPSTR(_name)];
      if (top.isNull()) return false;
      enabled = top[F("enabled")] | enabled;
      rotation = (top[F("rotation")] | (int)rotation) & 3;
      int bl = top[F("backlight")] | (int)backlight;
      backlight = bl < 5 ? 5 : (bl > 255 ? 255 : bl);
      timeoutS = top[F("timeoutS")] | (int)timeoutS;
      flipTouchX = top[F("touchFlipX")] | flipTouchX;
      flipTouchY = top[F("touchFlipY")] | flipTouchY;
      bootButton = top[F("bootButton")] | bootButton;
      if (ready) cfgDirty = true;           // apply rotation / brightness / touch flips live
      return true;
    }

    void appendConfigData(Print &s) override
    {
      s.print(F("dd=addDropdown('TDisplayS3Long','rotation');"));
      s.print(F("addOption(dd,'Normal',0);addOption(dd,'180 Grad gedreht',1);"
                "addOption(dd,'Gespiegelt (oben/unten)',2);addOption(dd,'Gespiegelt (links/rechts)',3);"));
      s.print(F("addInfo('TDisplayS3Long:enabled',1,'Aenderung erst nach Neustart');"));
      s.print(F("addInfo('TDisplayS3Long:timeoutS',1,'s, 0 = Display bleibt an');"));
      s.print(F("addInfo('TDisplayS3Long:bootButton',1,'BOOT-Taste: kurz = Display an/aus, 1 s lang = LEDs an/aus');"));
    }

    uint16_t getId() override { return USERMOD_ID_UNSPECIFIED; }
};

const char UsermodTDisplayS3Long::_name[] PROGMEM = "TDisplayS3Long";

static UsermodTDisplayS3Long tdisplayS3Long;
REGISTER_USERMOD(tdisplayS3Long);

static void actBacklight(uint8_t level) { if (self) self->setBacklight(level); }
