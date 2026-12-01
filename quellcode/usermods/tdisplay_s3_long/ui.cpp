#include "ui.h"
#include <lvgl.h>
#include "esp_heap_caps.h"
#include "axs15231b.h"

namespace ui {

// ---------------------------------------------------------------- state
static Callbacks g_cb;
static lv_disp_draw_buf_t g_drawBuf;
static lv_disp_drv_t g_dispDrv;
static lv_indev_drv_t g_indevDrv;
static lv_color_t *g_buf = nullptr;

static volatile bool g_down = false;
static int g_tx = 0, g_ty = 0;

static State g_last = {};
static uint8_t g_slot = 0;
static std::vector<uint8_t> g_fxIds, g_palIds;
static String g_infoText, g_qrText;

static constexpr int NAV_W = 132;                         // 2 x 3 grid of big navigation buttons on the left
static constexpr int PAGE_W = axs::LAND_W - NAV_W;        // 508 px wide content area
static constexpr int NAV_COUNT = 6;
static lv_obj_t *content, *navBtn[NAV_COUNT], *pages[NAV_COUNT];
static lv_obj_t *btnPower, *slBri, *slSpd, *slInt, *lblBri, *lblSpd, *lblInt;
static lv_obj_t *rollFx, *rollPal;
static lv_obj_t *cw, *slotBtn[3], *slotLbl[3];
static lv_obj_t *presetCont;
static lv_obj_t *lblInfo, *qr, *slBl, *infoTab;

// ---------------------------------------------------------------- display / input glue
static void flushCb(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *c)
{
  axs::pushLandscape(a->x1, a->y1, a->x2, a->y2, (const uint16_t *)c);
  if (lv_disp_flush_is_last(drv)) axs::present();          // the panel needs complete frames
  lv_disp_flush_ready(drv);
}

static void readCb(lv_indev_drv_t *, lv_indev_data_t *d)
{
  d->point.x = g_tx;
  d->point.y = g_ty;
  d->state = g_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

void feedTouch(bool down, int lx, int ly)
{
  if (down) { g_tx = lx; g_ty = ly; }
  g_down = down;
}

void tick() { lv_timer_handler(); }
void invalidateAll() { lv_obj_invalidate(lv_scr_act()); }

// ---------------------------------------------------------------- helpers
static bool busy(lv_obj_t *o)
{
  return lv_obj_has_state(o, LV_STATE_PRESSED) || lv_obj_is_scrolling(o);
}

static void setText(lv_obj_t *l, const char *txt)
{
  if (l && strcmp(lv_label_get_text(l), txt) != 0) lv_label_set_text(l, txt);
}

static void setValue(lv_obj_t *l, const char *fmt, int v)
{
  char b[24];
  snprintf(b, sizeof(b), fmt, v);
  setText(l, b);
}

static void showPage(int idx)
{
  for (int i = 0; i < NAV_COUNT; i++) {
    if (!pages[i] || !navBtn[i]) continue;
    if (i == idx) { lv_obj_clear_flag(pages[i], LV_OBJ_FLAG_HIDDEN); lv_obj_add_state(navBtn[i], LV_STATE_CHECKED); }
    else          { lv_obj_add_flag(pages[i], LV_OBJ_FLAG_HIDDEN);   lv_obj_clear_state(navBtn[i], LV_STATE_CHECKED); }
  }
}

static void evNav(lv_event_t *e) { showPage((int)(intptr_t)lv_event_get_user_data(e)); }

static void setBtnColor(lv_obj_t *btn, uint32_t rgb)
{
  lv_color_t c = lv_color_hex(rgb);
  const lv_style_selector_t sel[] = {
    LV_PART_MAIN | LV_STATE_DEFAULT, LV_PART_MAIN | LV_STATE_CHECKED,
    LV_PART_MAIN | LV_STATE_PRESSED, LV_PART_MAIN | LV_STATE_CHECKED | LV_STATE_PRESSED};
  for (auto s : sel) lv_obj_set_style_bg_color(btn, c, s);
}

static lv_obj_t *makePage(int idx)
{
  lv_obj_t *p = lv_obj_create(content);
  lv_obj_remove_style_all(p);
  lv_obj_set_size(p, PAGE_W, axs::LAND_H);
  lv_obj_set_pos(p, 0, 0);
  lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
  pages[idx] = p;
  return p;
}

static void syncRoller(lv_obj_t *r, const std::vector<uint8_t> &ids, uint8_t id)
{
  if (!r || ids.empty() || busy(r)) return;
  for (size_t i = 0; i < ids.size(); i++) {
    if (ids[i] == id) {
      if (lv_roller_get_selected(r) != i) lv_roller_set_selected(r, i, LV_ANIM_OFF);
      return;
    }
  }
}

static void setWheelFromRgb(uint32_t rgb)
{
  lv_color_hsv_t hsv = lv_color_rgb_to_hsv((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
  if (hsv.s > 20 && hsv.v > 20) {          // grey/white has no meaningful hue
    hsv.s = 100; hsv.v = 100;
    lv_colorwheel_set_hsv(cw, hsv);
  }
}

// ---------------------------------------------------------------- event handlers
static void evPower(lv_event_t *) { if (g_cb.power) g_cb.power(); }

static void evSlider(lv_event_t *e)
{
  static uint32_t last[4] = {0, 0, 0, 0};
  lv_obj_t *sl = lv_event_get_target(e);
  int id = (int)(intptr_t)lv_event_get_user_data(e);
  int v = lv_slider_get_value(sl);
  lv_event_code_t code = lv_event_get_code(e);

  if (id == 0) setValue(lblBri, "%d %%", v * 100 / 255);
  else if (id == 1) setValue(lblSpd, "%d", v);
  else if (id == 2) setValue(lblInt, "%d", v);

  if (code == LV_EVENT_VALUE_CHANGED) {            // rate-limit while dragging
    uint32_t now = millis();
    if (now - last[id] < 40) return;
    last[id] = now;
  }
  switch (id) {
    case 0: if (g_cb.brightness) g_cb.brightness((uint8_t)v); break;
    case 1: if (g_cb.speed)      g_cb.speed((uint8_t)v);      break;
    case 2: if (g_cb.intensity)  g_cb.intensity((uint8_t)v);  break;
    case 3: if (g_cb.backlight)  g_cb.backlight((uint8_t)v);  break;
  }
}

static void evRoller(lv_event_t *e)
{
  lv_obj_t *r = lv_event_get_target(e);
  int id = (int)(intptr_t)lv_event_get_user_data(e);
  uint16_t sel = lv_roller_get_selected(r);
  if (id == 0) { if (sel < g_fxIds.size() && g_cb.effect) g_cb.effect(g_fxIds[sel]); }
  else         { if (sel < g_palIds.size() && g_cb.palette) g_cb.palette(g_palIds[sel]); }
}

static void refreshSlotButtons()
{
  for (int i = 0; i < 3; i++) {
    setBtnColor(slotBtn[i], g_last.col[i]);
    lv_color_t c = lv_color_hex(g_last.col[i]);
    lv_obj_set_style_text_color(slotLbl[i], lv_color_brightness(c) > 140 ? lv_color_black() : lv_color_white(), 0);
    if (i == g_slot) lv_obj_add_state(slotBtn[i], LV_STATE_CHECKED);
    else lv_obj_clear_state(slotBtn[i], LV_STATE_CHECKED);
  }
}

static void evSlot(lv_event_t *e)
{
  g_slot = (uint8_t)(intptr_t)lv_event_get_user_data(e);
  refreshSlotButtons();
  setWheelFromRgb(g_last.col[g_slot]);
}

static void evWheel(lv_event_t *e)
{
  static uint32_t last = 0;
  if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED) {
    uint32_t now = millis();
    if (now - last < 40) return;
    last = now;
  }
  lv_color_hsv_t hsv = lv_colorwheel_get_hsv(cw);
  uint32_t rgb = lv_color_to32(lv_color_hsv_to_rgb(hsv.h, 100, 100)) & 0xFFFFFF;
  g_last.col[g_slot] = rgb;
  setBtnColor(slotBtn[g_slot], rgb);
  if (g_cb.color) g_cb.color(g_slot, rgb);
}

static void evSwatch(lv_event_t *e)
{
  uint32_t rgb = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
  g_last.col[g_slot] = rgb;
  refreshSlotButtons();
  setWheelFromRgb(rgb);
  if (g_cb.color) g_cb.color(g_slot, rgb);
}

static void evPreset(lv_event_t *e)
{
  uint8_t id = (uint8_t)(uintptr_t)lv_event_get_user_data(e);
  if (g_cb.preset) g_cb.preset(id);
}

// ---------------------------------------------------------------- page builders
static lv_obj_t *makeSlider(lv_obj_t *page, const char *title, int y, int minV, int maxV, int id, lv_obj_t **valueLabel)
{
  lv_obj_t *t = lv_label_create(page);
  lv_label_set_text(t, title);
  lv_obj_set_style_text_font(t, &lv_font_montserrat_14, 0);
  lv_obj_set_pos(t, 130, y);

  if (valueLabel) {
    *valueLabel = lv_label_create(page);
    lv_label_set_text(*valueLabel, "0");
    lv_obj_set_style_text_font(*valueLabel, &lv_font_montserrat_14, 0);
    lv_obj_set_pos(*valueLabel, 426, y + 22);
  }
  lv_obj_t *sl = lv_slider_create(page);
  lv_obj_set_size(sl, 280, 14);
  lv_obj_set_pos(sl, 136, y + 26);
  lv_obj_set_style_pad_all(sl, 8, LV_PART_KNOB);   // larger touch target
  lv_slider_set_range(sl, minV, maxV);
  lv_obj_add_event_cb(sl, evSlider, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)id);
  lv_obj_add_event_cb(sl, evSlider, LV_EVENT_RELEASED, (void *)(intptr_t)id);
  return sl;
}

static void buildLightPage()
{
  lv_obj_t *p = makePage(0);
  btnPower = lv_btn_create(p);
  lv_obj_set_size(btnPower, 100, 100);
  lv_obj_set_pos(btnPower, 10, 40);
  lv_obj_add_flag(btnPower, LV_OBJ_FLAG_CHECKABLE);
  lv_obj_set_style_radius(btnPower, 50, 0);
  lv_obj_add_event_cb(btnPower, evPower, LV_EVENT_CLICKED, nullptr);
  lv_obj_t *l = lv_label_create(btnPower);
  lv_label_set_text(l, LV_SYMBOL_POWER);
  lv_obj_set_style_text_font(l, &lv_font_montserrat_24, 0);
  lv_obj_center(l);

  slBri = makeSlider(p, "Helligkeit", 12, 1, 255, 0, &lblBri);
  slSpd = makeSlider(p, "Tempo", 66, 0, 255, 1, &lblSpd);
  slInt = makeSlider(p, "Intensitaet", 120, 0, 255, 2, &lblInt);
}

static lv_obj_t *makeRoller(lv_obj_t *page, int id)
{
  lv_obj_t *r = lv_roller_create(page);
  lv_roller_set_options(r, "-", LV_ROLLER_MODE_NORMAL);
  lv_obj_set_style_text_font(r, &lv_font_montserrat_20, 0);
  lv_obj_set_style_text_line_space(r, 10, 0);
  lv_roller_set_visible_row_count(r, 4);
  lv_obj_set_width(r, 470);
  lv_obj_align(r, LV_ALIGN_CENTER, 0, 0);
  lv_obj_add_event_cb(r, evRoller, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)id);
  return r;
}

static void buildColorPage()
{
  lv_obj_t *p = makePage(3);
  cw = lv_colorwheel_create(p, true);
  lv_obj_set_size(cw, 160, 160);
  lv_obj_set_pos(cw, 6, 10);
  lv_colorwheel_set_mode(cw, LV_COLORWHEEL_MODE_HUE);
  lv_colorwheel_set_mode_fixed(cw, true);
  lv_obj_add_event_cb(cw, evWheel, LV_EVENT_VALUE_CHANGED, nullptr);
  lv_obj_add_event_cb(cw, evWheel, LV_EVENT_RELEASED, nullptr);

  static const char *slotNames[3] = {"Farbe 1", "Farbe 2", "Farbe 3"};
  for (int i = 0; i < 3; i++) {
    slotBtn[i] = lv_btn_create(p);
    lv_obj_set_size(slotBtn[i], 98, 40);
    lv_obj_set_pos(slotBtn[i], 178 + i * 104, 10);
    lv_obj_add_flag(slotBtn[i], LV_OBJ_FLAG_CHECKABLE);
    lv_obj_set_style_border_width(slotBtn[i], 4, LV_STATE_CHECKED);
    lv_obj_set_style_border_color(slotBtn[i], lv_color_white(), LV_STATE_CHECKED);
    lv_obj_add_event_cb(slotBtn[i], evSlot, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    slotLbl[i] = lv_label_create(slotBtn[i]);
    lv_label_set_text(slotLbl[i], slotNames[i]);
    lv_obj_center(slotLbl[i]);
  }

  static const uint32_t sw[10] = {0xFFFFFF, 0xFFB46B, 0xFF0000, 0xFF7800, 0xFFFF00,
                                  0x00FF00, 0x00FFFF, 0x0000FF, 0xB400FF, 0xFF00B4};
  for (int i = 0; i < 10; i++) {
    lv_obj_t *b = lv_btn_create(p);
    lv_obj_set_size(b, 60, 44);
    lv_obj_set_pos(b, 178 + (i % 5) * 65, 70 + (i / 5) * 54);
    setBtnColor(b, sw[i]);
    lv_obj_add_event_cb(b, evSwatch, LV_EVENT_CLICKED, (void *)(uintptr_t)sw[i]);
  }
}

static void buildPresetPage()
{
  lv_obj_t *p = makePage(4);
  presetCont = lv_obj_create(p);
  lv_obj_set_size(presetCont, 500, 176);
  lv_obj_set_pos(presetCont, 2, 2);
  lv_obj_set_style_bg_opa(presetCont, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(presetCont, 0, 0);
  lv_obj_set_style_pad_all(presetCont, 4, 0);
  lv_obj_set_style_pad_gap(presetCont, 8, 0);
  lv_obj_set_flex_flow(presetCont, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_t *l = lv_label_create(presetCont);
  lv_label_set_text(l, "Presets werden geladen ...");
}

static void buildInfoPage()
{
  infoTab = makePage(5);
  lblInfo = lv_label_create(infoTab);
  lv_obj_set_style_text_font(lblInfo, &lv_font_montserrat_14, 0);
  lv_obj_set_width(lblInfo, 350);
  lv_obj_set_pos(lblInfo, 10, 6);
  lv_label_set_text(lblInfo, "...");

  lv_obj_t *t = lv_label_create(infoTab);
  lv_label_set_text(t, "Display-Helligkeit");
  lv_obj_set_style_text_font(t, &lv_font_montserrat_14, 0);
  lv_obj_set_pos(t, 10, 122);
  slBl = lv_slider_create(infoTab);
  lv_obj_set_size(slBl, 320, 14);
  lv_obj_set_pos(slBl, 14, 152);
  lv_obj_set_style_pad_all(slBl, 8, LV_PART_KNOB);
  lv_slider_set_range(slBl, 5, 255);
  lv_obj_add_event_cb(slBl, evSlider, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)3);
  lv_obj_add_event_cb(slBl, evSlider, LV_EVENT_RELEASED, (void *)(intptr_t)3);
}

// ---------------------------------------------------------------- public API
bool begin(const Callbacks &cb, uint8_t backlight)
{
  g_cb = cb;
  lv_init();

  const size_t bufPx = (size_t)axs::LAND_W * 36;
  g_buf = (lv_color_t *)heap_caps_malloc(bufPx * sizeof(lv_color_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!g_buf) g_buf = (lv_color_t *)heap_caps_malloc(bufPx * sizeof(lv_color_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!g_buf) return false;
  lv_disp_draw_buf_init(&g_drawBuf, g_buf, nullptr, bufPx);

  lv_disp_drv_init(&g_dispDrv);
  g_dispDrv.hor_res = axs::LAND_W;
  g_dispDrv.ver_res = axs::LAND_H;
  g_dispDrv.flush_cb = flushCb;
  g_dispDrv.draw_buf = &g_drawBuf;
  lv_disp_t *disp = lv_disp_drv_register(&g_dispDrv);

  lv_indev_drv_init(&g_indevDrv);
  g_indevDrv.type = LV_INDEV_TYPE_POINTER;
  g_indevDrv.read_cb = readCb;
  lv_indev_drv_register(&g_indevDrv);

  lv_theme_t *th = lv_theme_default_init(disp, lv_palette_main(LV_PALETTE_ORANGE), lv_palette_main(LV_PALETTE_BLUE),
                                         true, &lv_font_montserrat_16);
  lv_disp_set_theme(disp, th);

  lv_obj_t *scr = lv_scr_act();
  lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
  lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

  content = lv_obj_create(scr);
  lv_obj_remove_style_all(content);
  lv_obj_set_size(content, PAGE_W, axs::LAND_H);
  lv_obj_set_pos(content, NAV_W, 0);
  lv_obj_clear_flag(content, LV_OBJ_FLAG_SCROLLABLE);

  buildLightPage();
  lv_obj_t *pf = makePage(1);
  rollFx = makeRoller(pf, 0);
  lv_obj_t *pp = makePage(2);
  rollPal = makeRoller(pp, 1);
  buildColorPage();
  buildPresetPage();
  buildInfoPage();

  static const char *navNames[NAV_COUNT] = {"Licht", "Effekte", "Paletten", "Farbe", "Presets", "Info"};
  for (int i = 0; i < NAV_COUNT; i++) {                // 2 columns x 3 rows, 62x56 px (about 8 mm) each
    navBtn[i] = lv_btn_create(scr);
    lv_obj_set_size(navBtn[i], 62, 56);
    lv_obj_set_pos(navBtn[i], 2 + (i % 2) * 66, 2 + (i / 2) * 60);
    lv_obj_set_style_pad_all(navBtn[i], 0, 0);
    lv_obj_add_event_cb(navBtn[i], evNav, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    lv_obj_t *l = lv_label_create(navBtn[i]);
    lv_label_set_text(l, navNames[i]);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_14, 0);
    lv_obj_center(l);
  }
  showPage(0);

  lv_slider_set_value(slBl, backlight < 5 ? 5 : backlight, LV_ANIM_OFF);
  return true;
}

void setEffects(const std::vector<uint8_t> &ids, const String &names)
{
  g_fxIds = ids;
  lv_roller_set_options(rollFx, names.c_str(), LV_ROLLER_MODE_NORMAL);
  syncRoller(rollFx, g_fxIds, g_last.fx);
}

void setPalettes(const std::vector<uint8_t> &ids, const String &names)
{
  g_palIds = ids;
  lv_roller_set_options(rollPal, names.c_str(), LV_ROLLER_MODE_NORMAL);
  syncRoller(rollPal, g_palIds, g_last.pal);
}

void setPresets(const std::vector<PresetItem> &items)
{
  lv_obj_clean(presetCont);
  if (items.empty()) {
    lv_obj_t *l = lv_label_create(presetCont);
    lv_label_set_text(l, "Keine Presets gespeichert.\nLege sie im Web-Interface an.");
    return;
  }
  for (const auto &it : items) {
    lv_obj_t *b = lv_btn_create(presetCont);
    lv_obj_set_size(b, 112, 44);
    lv_obj_add_event_cb(b, evPreset, LV_EVENT_CLICKED, (void *)(uintptr_t)it.id);
    lv_obj_t *l = lv_label_create(b);
    lv_obj_set_width(l, 100);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, it.name.c_str());
    lv_obj_center(l);
  }
}

void applyState(const State &s)
{
  const State prev = g_last;
  g_last = s;
  if (s.on) lv_obj_add_state(btnPower, LV_STATE_CHECKED); else lv_obj_clear_state(btnPower, LV_STATE_CHECKED);

  if (!busy(slBri)) { lv_slider_set_value(slBri, s.bri ? s.bri : 1, LV_ANIM_OFF); setValue(lblBri, "%d %%", s.bri * 100 / 255); }
  if (!busy(slSpd)) { lv_slider_set_value(slSpd, s.speed, LV_ANIM_OFF);           setValue(lblSpd, "%d", s.speed); }
  if (!busy(slInt)) { lv_slider_set_value(slInt, s.intensity, LV_ANIM_OFF);       setValue(lblInt, "%d", s.intensity); }

  syncRoller(rollFx, g_fxIds, s.fx);
  syncRoller(rollPal, g_palIds, s.pal);

  if (!busy(cw)) {
    static bool first = true;
    const bool colChanged = first || memcmp(prev.col, s.col, sizeof(s.col)) != 0;
    if (colChanged) {                                 // repaint the colour widgets only when a colour really changed
      refreshSlotButtons();
      setWheelFromRgb(s.col[g_slot]);                 // follows changes made elsewhere (web UI)
    }
    first = false;
  }
}

void setInfo(const String &text, const String &qrText)
{
  if (text != g_infoText) { g_infoText = text; lv_label_set_text(lblInfo, text.c_str()); }
  if (qrText != g_qrText) {
    g_qrText = qrText;
    if (qr) { lv_obj_del(qr); qr = nullptr; }
    if (qrText.length()) {
      qr = lv_qrcode_create(infoTab, 124, lv_color_black(), lv_color_white());
      lv_obj_set_pos(qr, 368, 12);
      lv_obj_set_style_border_color(qr, lv_color_white(), 0);
      lv_obj_set_style_border_width(qr, 5, 0);
      lv_qrcode_update(qr, qrText.c_str(), qrText.length());
    }
  }
}

void setBacklightSlider(uint8_t level)
{
  if (slBl && !busy(slBl)) lv_slider_set_value(slBl, level < 5 ? 5 : level, LV_ANIM_OFF);
}

}  // namespace ui
