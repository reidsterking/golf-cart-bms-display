#include "ui.h"
#include <lvgl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define DEG "\xC2\xB0"

namespace {

// Palette
const uint32_t BG = 0x0B0F14, CARD = 0x151C24, LINE = 0x26323F, TXT = 0xE6EDF3, MUTED = 0x7D8B99;
const uint32_t ACCENT = 0x2DD4BF, GOOD = 0x34D399, WARN = 0xFBBF24, CRIT = 0xF87171, CHG = 0x60A5FA;
const uint32_t TINT_CRIT = 0x3A1A1D, TINT_WARN = 0x33290F, TINT_INFO = 0x0F2F33;

const int W = 320, H = 240;
const int BAR_H = 28, DOT_H = 24, PAGE_Y = BAR_H, PAGE_H = H - BAR_H - DOT_H;
const int HIST = 150;
const int MAX_ALERT_ROWS = 6;
const int MAX_IDS = ALERT_IDS;
const int NPAGES = 4;

// Charging detection runs on the 2 s update rate: 3 updates in to switch to the
// charging screen, 8 updates out to leave it.
const float CHARGE_IN_A = 2.0f, CHARGE_OUT_A = 0.7f;
const int CHARGE_IN_N = 3, CHARGE_OUT_N = 8;
const float EMA_ALPHA = 0.15f;       // smooths power for the time estimates (about 13 s)
const float MIN_ESTIMATE_W = 250.0f;  // below this the estimate would be meaningless

const lv_font_t *F_XS = &lv_font_montserrat_12;
const lv_font_t *F_SM = &lv_font_montserrat_14;
const lv_font_t *F_MD = &lv_font_montserrat_16;
const lv_font_t *F_LG = &lv_font_montserrat_20;
const lv_font_t *F_XL = &lv_font_montserrat_28;
const lv_font_t *F_HUGE = &lv_font_montserrat_48;

inline lv_color_t C(uint32_t h) { return lv_color_hex(h); }

// Glance screen (also called page 0 when not charging)
struct Glance {
  lv_obj_t *root, *soc, *pct, *est;
  lv_obj_t *barTitle[2], *barPct[2], *bar[2];
  lv_obj_t *kw, *amps, *volts, *temp;
} gl;

// Charging screen (page 0 while charging)
struct Charging {
  lv_obj_t *root, *amps, *unit, *fullIn, *fullCap;
  lv_obj_t *barTitle[2], *barPct[2], *bar[2];
  lv_obj_t *onCharger, *volts, *kw;
} ch;

// Drive page: summary of the drive in progress, or the last one
struct DrivePage {
  lv_obj_t *content, *empty, *emptySub;
  lv_obj_t *title, *dur, *wh, *soc;
  lv_obj_t *peak, *hard, *sag, *sagSub, *temp;
} dr;

lv_obj_t *pages[NPAGES], *pageDot[NPAGES];
lv_obj_t *titleLbl, *bleIcon, *bleText, *chip, *chipLabel;
lv_obj_t *chart, *pwrBig, *pwrSub, *pwrCap;
int preloadLeft = 0;  // updates until the preloaded history has scrolled off the graph
lv_chart_series_t *series;
lv_obj_t *alertRow[MAX_ALERT_ROWS], *alertStripe[MAX_ALERT_ROWS], *alertText[MAX_ALERT_ROWS], *alertCode[MAX_ALERT_ROWS];
lv_obj_t *alertEmpty;
int16_t hist[HIST];
int histCount = 0;
int currentPage = 0;

// Charging state and smoothed power (positive = discharging)
bool chargingMode = false;
int chgCount = 0, idleCount = 0;
uint32_t chargeStartTick = 0;
float emaW = 0;
bool emaInit = false;

// Alert state
struct Shown {
  uint8_t id;
  int8_t sev;
};
Shown shown[MAX_ALERT_ROWS];
int shownCount = 0;
int prevAlertCount = 0;
int8_t prevSev[MAX_IDS];  // severity last seen per alert id, -1 = not active
int8_t ackSev[MAX_IDS];   // severity the user silenced, -1 = not silenced
bool flashOn = false;
bool demoMode = false;

uint32_t sevColor(int sev) { return sev >= SEV_CRIT ? CRIT : (sev == SEV_WARN ? WARN : ACCENT); }
uint32_t sevTint(int sev) { return sev >= SEV_CRIT ? TINT_CRIT : (sev == SEV_WARN ? TINT_WARN : TINT_INFO); }

lv_obj_t *box(lv_obj_t *p, int x, int y, int w, int h, uint32_t bg, int radius) {
  lv_obj_t *o = lv_obj_create(p);
  lv_obj_remove_style_all(o);
  lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_pos(o, x, y);
  lv_obj_set_size(o, w, h);
  lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
  lv_obj_set_style_bg_color(o, C(bg), 0);
  lv_obj_set_style_radius(o, radius, 0);
  lv_obj_add_flag(o, LV_OBJ_FLAG_GESTURE_BUBBLE);
  return o;
}

lv_obj_t *lbl(lv_obj_t *p, int x, int y, const lv_font_t *f, uint32_t col, const char *t) {
  lv_obj_t *l = lv_label_create(p);
  lv_label_set_text(l, t);
  lv_obj_set_style_text_font(l, f, 0);
  lv_obj_set_style_text_color(l, C(col), 0);
  lv_obj_set_pos(l, x, y);
  return l;
}

// A label of fixed width whose text is centered or right aligned inside it.
lv_obj_t *lblBox(lv_obj_t *p, int x, int y, int w, lv_text_align_t al, const lv_font_t *f, uint32_t col, const char *t) {
  lv_obj_t *l = lbl(p, x, y, f, col, t);
  lv_obj_set_width(l, w);
  lv_obj_set_style_text_align(l, al, 0);
  return l;
}

void setColor(lv_obj_t *l, uint32_t col) { lv_obj_set_style_text_color(l, C(col), 0); }

lv_obj_t *makeBar(lv_obj_t *p, int x, int y, int w) {
  lv_obj_t *b = lv_bar_create(p);
  lv_obj_set_pos(b, x, y);
  lv_obj_set_size(b, w, 10);
  lv_bar_set_range(b, 0, 100);
  lv_bar_set_value(b, 0, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(b, C(LINE), LV_PART_MAIN);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
  lv_obj_set_style_radius(b, 5, LV_PART_MAIN);
  lv_obj_set_style_bg_color(b, C(GOOD), LV_PART_INDICATOR);
  lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_INDICATOR);
  lv_obj_set_style_radius(b, 5, LV_PART_INDICATOR);
  lv_obj_add_flag(b, LV_OBJ_FLAG_GESTURE_BUBBLE);
  return b;
}

uint32_t socColor(float soc) { return soc < 20 ? CRIT : (soc < 40 ? WARN : GOOD); }
uint32_t tempColor(float c) { return c > 55 ? CRIT : (c > 45 ? WARN : TXT); }

bool unacked(int row) { return shown[row].sev > ackSev[shown[row].id]; }

// "2 h 10 m", "45 min". Returns false when the value is not worth showing.
bool fmtDuration(float hours, char *out, size_t n) {
  if (!(hours >= 0) || hours > 48) return false;
  int mins = (int)lroundf(hours * 60.0f);
  if (mins < 60) snprintf(out, n, "%d min", mins < 1 ? 1 : mins);
  else snprintf(out, n, "%d h %02d m", mins / 60, mins % 60);
  return true;
}

// Drives everything that flashes or depends on acknowledgement state.
void applyFlash() {
  bool anyUnacked = false;
  int worstUnacked = -1, worstAll = -1;
  for (int r = 0; r < shownCount; r++) {
    if (shown[r].sev > worstAll) worstAll = shown[r].sev;
    bool un = unacked(r);
    if (un) {
      anyUnacked = true;
      if (shown[r].sev > worstUnacked) worstUnacked = shown[r].sev;
    }
    lv_obj_set_style_bg_color(alertRow[r], C(un && flashOn ? sevTint(shown[r].sev) : CARD), 0);
  }

  // Status pill: flashes while anything is unacknowledged, steady tint otherwise
  uint32_t chipBg = CARD;
  if (anyUnacked) chipBg = flashOn ? sevTint(worstUnacked) : CARD;
  else if (worstAll >= 0) chipBg = sevTint(worstAll);
  lv_obj_set_style_bg_color(chip, C(chipBg), 0);

  // Title doubles as a hint while alerts are flashing on the alerts page
  if (anyUnacked && currentPage == PAGE_ALERTS) {
    lv_label_set_text(titleLbl, "TAP TO MUTE");
    setColor(titleLbl, TXT);
  } else if (demoMode) {
    lv_label_set_text(titleLbl, "DEMO DATA");
    setColor(titleLbl, WARN);
  } else if (chargingMode) {
    lv_label_set_text(titleLbl, "CHARGING");
    setColor(titleLbl, CHG);
  } else {
    lv_label_set_text(titleLbl, "EPOCH 48V");
    setColor(titleLbl, MUTED);
  }

  // Page dots. The alerts dot blinks when there are unacknowledged alerts on another page.
  for (int i = 0; i < NPAGES; i++) {
    uint32_t col = i == currentPage ? ACCENT : LINE;
    if (i == PAGE_ALERTS && anyUnacked && currentPage != PAGE_ALERTS) col = flashOn ? sevColor(worstUnacked) : TXT;
    lv_obj_set_style_bg_color(pageDot[i], C(col), 0);
  }
}

void showPage(int p) {
  currentPage = p;
  for (int i = 0; i < NPAGES; i++) {
    if (i == p) lv_obj_clear_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(pages[i], LV_OBJ_FLAG_HIDDEN);
  }
  applyFlash();
}

void showMode() {
  if (chargingMode) {
    lv_obj_add_flag(gl.root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(ch.root, LV_OBJ_FLAG_HIDDEN);
  } else {
    lv_obj_clear_flag(gl.root, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(ch.root, LV_OBJ_FLAG_HIDDEN);
  }
}

void stepPage(int d) { showPage((currentPage + d + NPAGES) % NPAGES); }

void onDots(lv_event_t *) {
  lv_indev_t *in = lv_indev_get_act();
  if (!in) return;
  lv_point_t p;
  lv_indev_get_point(in, &p);
  stepPage(p.x < W / 2 ? -1 : 1);
}
void onGesture(lv_event_t *) {
  lv_indev_t *in = lv_indev_get_act();
  if (!in) return;
  lv_dir_t d = lv_indev_get_gesture_dir(in);
  if (d == LV_DIR_LEFT) stepPage(1);
  else if (d == LV_DIR_RIGHT) stepPage(-1);
}
void onAlertTap(lv_event_t *e) { ui_ack_row((int)(intptr_t)lv_event_get_user_data(e)); }
void onFlashTimer(lv_timer_t *) {
  flashOn = !flashOn;
  applyFlash();
}

void buildStatusBar(lv_obj_t *scr) {
  titleLbl = lbl(scr, 10, 7, F_SM, MUTED, "EPOCH 48V");
  chip = box(scr, 120, 4, 100, 20, CARD, 10);
  chipLabel = lbl(chip, 0, 0, F_XS, GOOD, "ALL CLEAR");
  lv_obj_center(chipLabel);
  bleIcon = lbl(scr, 232, 6, F_SM, MUTED, LV_SYMBOL_BLUETOOTH);
  bleText = lbl(scr, 250, 8, F_XS, MUTED, "NO LINK");
}

// Shared by both screens: a labeled slim bar for one battery.
void buildBar(lv_obj_t *page, int i, int y, lv_obj_t **title, lv_obj_t **pct, lv_obj_t **bar) {
  char t[24];
  snprintf(t, sizeof t, "BAT %d", i + 1);
  *title = lbl(page, 18, y, F_XS, MUTED, t);
  *pct = lblBox(page, 202, y, 100, LV_TEXT_ALIGN_RIGHT, F_XS, TXT, "--");
  *bar = makeBar(page, 18, y + 16, 284);
}

void buildGlance(lv_obj_t *page) {
  gl.root = box(page, 0, 0, W, PAGE_H, BG, 0);

  lv_obj_t *row = lv_obj_create(gl.root);
  lv_obj_remove_style_all(row);
  lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_pos(row, 0, 0);
  lv_obj_set_size(row, W, 58);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
  gl.soc = lbl(row, 0, 0, F_HUGE, TXT, "--");
  gl.pct = lbl(row, 0, 0, F_XL, MUTED, "%");

  gl.est = lblBox(gl.root, 0, 60, W, LV_TEXT_ALIGN_CENTER, F_SM, ACCENT, "");

  buildBar(gl.root, 0, 84, &gl.barTitle[0], &gl.barPct[0], &gl.bar[0]);
  buildBar(gl.root, 1, 116, &gl.barTitle[1], &gl.barPct[1], &gl.bar[1]);

  const int cw = 80;
  gl.kw = lblBox(gl.root, 0 * cw, 148, cw, LV_TEXT_ALIGN_CENTER, F_LG, TXT, "--");
  gl.amps = lblBox(gl.root, 1 * cw, 148, cw, LV_TEXT_ALIGN_CENTER, F_LG, TXT, "--");
  gl.volts = lblBox(gl.root, 2 * cw, 148, cw, LV_TEXT_ALIGN_CENTER, F_LG, TXT, "--");
  gl.temp = lblBox(gl.root, 3 * cw, 148, cw, LV_TEXT_ALIGN_CENTER, F_LG, TXT, "--");
  const char *caps[4] = {"POWER", "CURRENT", "PACK", "TEMP"};
  for (int i = 0; i < 4; i++) lblBox(gl.root, i * cw, 171, cw, LV_TEXT_ALIGN_CENTER, F_XS, MUTED, caps[i]);
}

void buildCharging(lv_obj_t *page) {
  ch.root = box(page, 0, 0, W, PAGE_H, BG, 0);

  lv_obj_t *row = lv_obj_create(ch.root);
  lv_obj_remove_style_all(row);
  lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_pos(row, 14, 0);
  lv_obj_set_size(row, 180, 58);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER);
  ch.amps = lbl(row, 0, 0, F_HUGE, CHG, "--");
  ch.unit = lbl(row, 0, 0, F_LG, MUTED, " A");

  lblBox(ch.root, 196, 6, 112, LV_TEXT_ALIGN_RIGHT, F_XS, MUTED, "FULL IN");
  ch.fullIn = lblBox(ch.root, 176, 22, 132, LV_TEXT_ALIGN_RIGHT, F_LG, TXT, "--");
  ch.fullCap = lblBox(ch.root, 176, 46, 132, LV_TEXT_ALIGN_RIGHT, F_XS, MUTED, "AT THIS RATE");

  buildBar(ch.root, 0, 70, &ch.barTitle[0], &ch.barPct[0], &ch.bar[0]);
  buildBar(ch.root, 1, 102, &ch.barTitle[1], &ch.barPct[1], &ch.bar[1]);
  for (int i = 0; i < 2; i++) lv_obj_set_style_bg_color(ch.bar[i], C(CHG), LV_PART_INDICATOR);

  lv_obj_t *strip = box(ch.root, 6, 138, 308, 46, CARD, 10);
  lbl(strip, 14, 5, F_XS, MUTED, "ON CHARGER");
  ch.onCharger = lbl(strip, 14, 21, F_MD, TXT, "--");
  lbl(strip, 130, 5, F_XS, MUTED, "PACK");
  ch.volts = lbl(strip, 130, 21, F_MD, TXT, "--");
  lbl(strip, 218, 5, F_XS, MUTED, "POWER");
  ch.kw = lbl(strip, 218, 21, F_MD, TXT, "--");
}

void buildPower(lv_obj_t *page) {
  pwrBig = lbl(page, 12, 6, F_XL, TXT, "--");
  pwrSub = lbl(page, 12, 40, F_XS, MUTED, "");
  pwrCap = lbl(page, 0, 0, F_XS, MUTED, "LAST 5 MIN");
  lv_obj_set_style_text_align(pwrCap, LV_TEXT_ALIGN_RIGHT, 0);
  lv_obj_align(pwrCap, LV_ALIGN_TOP_RIGHT, -12, 10);

  chart = lv_chart_create(page);
  lv_obj_set_pos(chart, 6, 58);
  lv_obj_set_size(chart, 308, 120);
  lv_obj_set_style_bg_color(chart, C(CARD), 0);
  lv_obj_set_style_bg_opa(chart, LV_OPA_COVER, 0);
  lv_obj_set_style_border_width(chart, 0, 0);
  lv_obj_set_style_radius(chart, 10, 0);
  lv_obj_set_style_pad_all(chart, 8, 0);
  lv_obj_set_style_line_color(chart, C(LINE), LV_PART_MAIN);
  lv_chart_set_type(chart, LV_CHART_TYPE_LINE);
  lv_chart_set_point_count(chart, HIST);
  lv_chart_set_range(chart, LV_CHART_AXIS_PRIMARY_Y, -20, 60);  // tenths of kW
  lv_chart_set_update_mode(chart, LV_CHART_UPDATE_MODE_SHIFT);
  lv_chart_set_div_line_count(chart, 4, 0);
  lv_obj_set_style_size(chart, 0, LV_PART_INDICATOR);
  lv_obj_set_style_line_width(chart, 2, LV_PART_ITEMS);
  series = lv_chart_add_series(chart, C(ACCENT), LV_CHART_AXIS_PRIMARY_Y);
  lv_chart_set_all_value(chart, series, LV_CHART_POINT_NONE);
  lv_obj_add_flag(chart, LV_OBJ_FLAG_GESTURE_BUBBLE);
  // Scale labels: the chart spans -2..6 kW, so zero sits three quarters of the way down.
  lbl(page, 12, 62, F_XS, MUTED, "6 kW");
  lbl(page, 12, 130, F_XS, MUTED, "0");
}

// A small card with a caption, a value and an optional note on the right.
lv_obj_t *statCard(lv_obj_t *p, int x, int y, const char *cap, lv_obj_t **val, lv_obj_t **note) {
  lv_obj_t *c = box(p, x, y, 151, 52, CARD, 10);
  lbl(c, 10, 5, F_XS, MUTED, cap);
  *val = lbl(c, 10, 21, F_LG, TXT, "--");
  if (note) *note = lblBox(c, 72, 27, 72, LV_TEXT_ALIGN_RIGHT, F_XS, MUTED, "");
  return c;
}

void buildDrive(lv_obj_t *page) {
  dr.content = box(page, 0, 0, W, PAGE_H, BG, 0);
  dr.title = lbl(dr.content, 12, 5, F_XS, MUTED, "LAST DRIVE");
  dr.dur = lblBox(dr.content, 160, 5, 148, LV_TEXT_ALIGN_RIGHT, F_XS, MUTED, "");
  dr.wh = lbl(dr.content, 12, 20, F_XL, TXT, "--");
  dr.soc = lblBox(dr.content, 140, 24, 168, LV_TEXT_ALIGN_RIGHT, F_LG, TXT, "--");
  lbl(dr.content, 12, 50, F_XS, MUTED, "energy used");
  lblBox(dr.content, 140, 50, 168, LV_TEXT_ALIGN_RIGHT, F_XS, MUTED, "battery charge");
  statCard(dr.content, 6, 68, "PEAK POWER", &dr.peak, nullptr);
  statCard(dr.content, 163, 68, "ENERGY ABOVE 3 KW", &dr.hard, nullptr);
  statCard(dr.content, 6, 124, "VOLTAGE SAG", &dr.sag, &dr.sagSub);
  statCard(dr.content, 163, 124, "HOTTEST BATTERY", &dr.temp, nullptr);

  dr.empty = lbl(page, 0, 0, F_MD, MUTED, "No drive recorded yet");
  lv_obj_align(dr.empty, LV_ALIGN_CENTER, 0, -14);
  dr.emptySub = lbl(page, 0, 0, F_SM, MUTED, "");
  lv_obj_set_style_text_align(dr.emptySub, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_set_width(dr.emptySub, 280);
  lv_obj_align(dr.emptySub, LV_ALIGN_CENTER, 0, 14);
}

void buildAlerts(lv_obj_t *page) {
  for (int i = 0; i < MAX_ALERT_ROWS; i++) {
    alertRow[i] = box(page, 6, 4 + i * 30, 308, 27, CARD, 8);
    lv_obj_add_flag(alertRow[i], LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(alertRow[i], onAlertTap, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    alertStripe[i] = box(alertRow[i], 0, 0, 5, 27, WARN, 2);
    alertCode[i] = lbl(alertRow[i], 11, 5, F_SM, MUTED, "");
    alertText[i] = lbl(alertRow[i], 44, 5, F_SM, TXT, "");
    lv_obj_add_flag(alertRow[i], LV_OBJ_FLAG_HIDDEN);
  }
  alertEmpty = lbl(page, 0, 0, F_MD, GOOD, LV_SYMBOL_OK "  All systems normal");
  lv_obj_align(alertEmpty, LV_ALIGN_CENTER, 0, -8);
}

// Three dots show the page. Tapping the left or right half of this strip steps pages;
// swiping anywhere does the same.
void buildDots(lv_obj_t *scr) {
  lv_obj_t *strip = box(scr, 0, H - DOT_H, W, DOT_H, BG, 0);
  lv_obj_add_flag(strip, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_add_event_cb(strip, onDots, LV_EVENT_CLICKED, NULL);
  int x0 = W / 2 - (NPAGES * 8 + (NPAGES - 1) * 12) / 2;
  for (int i = 0; i < NPAGES; i++) {
    pageDot[i] = box(strip, x0 + i * 20, 8, 8, 8, LINE, 4);
    lv_obj_clear_flag(pageDot[i], LV_OBJ_FLAG_CLICKABLE);
  }
}

void last4(const char *serial, char *out, size_t n) {
  size_t len = strlen(serial);
  snprintf(out, n, "%s", len > 4 ? serial + len - 4 : serial);
}

void setBar(lv_obj_t *title, lv_obj_t *pct, lv_obj_t *bar, int i, const Battery &b, bool linked, bool charging) {
  char buf[40];
  if (b.serial[0]) {
    char tail[8];
    last4(b.serial, tail, sizeof tail);
    snprintf(buf, sizeof buf, "BAT %d   #%s", i + 1, tail);
  } else {
    snprintf(buf, sizeof buf, "BAT %d", i + 1);
  }
  lv_label_set_text(title, buf);
  (void)linked;
  if (!b.valid) {
    lv_label_set_text(pct, "--");
    setColor(pct, MUTED);
    lv_bar_set_value(bar, 0, LV_ANIM_OFF);
    return;
  }
  snprintf(buf, sizeof buf, "%d%%", (int)lroundf(b.soc));
  lv_label_set_text(pct, buf);
  setColor(pct, TXT);
  lv_bar_set_value(bar, (int)lroundf(b.soc), LV_ANIM_OFF);
  lv_obj_set_style_bg_color(bar, C(charging ? CHG : socColor(b.soc)), LV_PART_INDICATOR);
}

}  // namespace

void ui_init() {
  for (int i = 0; i < MAX_IDS; i++) prevSev[i] = ackSev[i] = -1;
  lv_obj_t *scr = lv_scr_act();
  lv_obj_set_style_bg_color(scr, C(BG), 0);
  lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
  lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(scr, onGesture, LV_EVENT_GESTURE, NULL);

  buildStatusBar(scr);
  for (int i = 0; i < NPAGES; i++) pages[i] = box(scr, 0, PAGE_Y, W, PAGE_H, BG, 0);
  buildGlance(pages[PAGE_OVERVIEW]);
  buildCharging(pages[PAGE_OVERVIEW]);
  buildPower(pages[PAGE_POWER]);
  buildDrive(pages[PAGE_DRIVE]);
  buildAlerts(pages[PAGE_ALERTS]);
  buildDots(scr);
  showMode();
  showPage(PAGE_OVERVIEW);
  lv_timer_create(onFlashTimer, 500, NULL);
}

void ui_preload(const int16_t *tenthsKw, int n) {
  const int16_t NONE = -32768;
  const int GAP = 3;  // a visible break between the old drive and now
  if (n <= 0 || n > HIST - GAP) return;
  lv_chart_set_all_value(chart, series, LV_CHART_POINT_NONE);
  histCount = 0;
  for (int k = 0; k < HIST; k++) {
    int16_t v = NONE;
    if (k >= HIST - GAP - n && k < HIST - GAP) v = tenthsKw[k - (HIST - GAP - n)];
    hist[histCount++] = v;
    lv_chart_set_next_value(chart, series, v == NONE ? LV_CHART_POINT_NONE : v);
  }
  preloadLeft = HIST;
  lv_label_set_text(pwrCap, "LAST 5 MIN\nGAP = POWER OFF");
}

void ui_goto(int page) { showPage(page); }
int ui_page() { return currentPage; }
bool ui_charging() { return chargingMode; }

void ui_ack_row(int row) {
  if (row < 0 || row >= shownCount) return;
  ackSev[shown[row].id] = shown[row].sev;
  applyFlash();
}

void ui_update(const Snapshot &s, const Alerts &al) {
  float totA = 0, totW = 0, capWh = 0, remWh = 0, sumV = 0, maxT = -100;
  int validN = 0, onlyIdx = 0;
  char buf[64], buf2[32];
  demoMode = s.demo;

  for (int i = 0; i < 2; i++) {
    const Battery &b = s.b[i];
    if (!b.valid) continue;
    validN++;
    onlyIdx = i;
    totA += b.amps;
    totW += b.volts * b.amps;
    capWh += b.capacityAh * b.volts;
    remWh += b.remainingAh * b.volts;
    sumV += b.volts;
    if (b.tempsValid && b.tempC > maxT) maxT = b.tempC;
  }
  float socAll = capWh > 0 ? remWh / capWh * 100.0f : 0;

  // Smoothed power for the time estimates (positive = discharging)
  if (validN == 0) emaInit = false;
  else {
    emaW = emaInit ? emaW + EMA_ALPHA * (totW - emaW) : totW;
    emaInit = true;
  }

  // Charging detection with hysteresis, so the screen does not flicker at the edges
  bool modeChanged = false;
  bool chargingNow = validN > 0 && totA < -CHARGE_IN_A;
  bool idleNow = validN == 0 || totA > -CHARGE_OUT_A;
  if (!chargingMode) {
    chgCount = chargingNow ? chgCount + 1 : 0;
    if (chgCount >= CHARGE_IN_N) {
      chargingMode = true;
      chargeStartTick = lv_tick_get();
      idleCount = 0;
      modeChanged = true;
    }
  } else {
    idleCount = idleNow ? idleCount + 1 : 0;
    if (idleCount >= CHARGE_OUT_N) {
      chargingMode = false;
      chgCount = 0;
      modeChanged = true;
    }
  }
  if (modeChanged) showMode();

  // Link indicator: one Bluetooth module serves both batteries
  setColor(bleIcon, s.linked ? ACCENT : MUTED);
  lv_label_set_text(bleText, s.linked ? "LINKED" : "NO LINK");
  setColor(bleText, s.linked ? ACCENT : MUTED);

  // Bars on both screens
  for (int i = 0; i < 2; i++) {
    setBar(gl.barTitle[i], gl.barPct[i], gl.bar[i], i, s.b[i], s.linked, false);
    setBar(ch.barTitle[i], ch.barPct[i], ch.bar[i], i, s.b[i], s.linked, true);
  }

  // ---- Glance screen. With no readings everything shows "--", never zeros that look measured.
  if (validN == 0) {
    lv_label_set_text(gl.soc, "--");
    setColor(gl.soc, MUTED);
    setColor(gl.pct, MUTED);
    lv_label_set_text(gl.est, s.linked ? "no readings from the batteries yet" : "looking for the battery module");
    setColor(gl.est, MUTED);
    lv_label_set_text(gl.kw, "--");
    lv_label_set_text(gl.amps, "--");
    lv_label_set_text(gl.volts, "--");
    lv_label_set_text(gl.temp, "--");
    setColor(gl.temp, TXT);
  } else {
    lv_label_set_text_fmt(gl.soc, "%d", (int)lroundf(socAll));
    setColor(gl.soc, TXT);
    setColor(gl.pct, MUTED);
    if (validN == 1) {
      snprintf(buf, sizeof buf, "BAT %d only", onlyIdx + 1);
      setColor(gl.est, WARN);
    } else if (emaW > MIN_ESTIMATE_W && fmtDuration(remWh / emaW, buf2, sizeof buf2)) {
      snprintf(buf, sizeof buf, "about %s left at this draw", buf2);
      setColor(gl.est, ACCENT);
    } else if (emaW < -MIN_ESTIMATE_W) {
      snprintf(buf, sizeof buf, "charging");
      setColor(gl.est, CHG);
    } else {
      snprintf(buf, sizeof buf, "%s", emaW > MIN_ESTIMATE_W ? "plenty left at this draw" : "idle");
      setColor(gl.est, MUTED);
    }
    lv_label_set_text(gl.est, buf);
    snprintf(buf, sizeof buf, "%.1f kW", fabsf(totW) / 1000.0f);
    lv_label_set_text(gl.kw, buf);
    snprintf(buf, sizeof buf, "%.0f A", fabsf(totA));
    lv_label_set_text(gl.amps, buf);
    snprintf(buf, sizeof buf, "%.1f V", sumV / validN);
    lv_label_set_text(gl.volts, buf);
    if (maxT > -100) snprintf(buf, sizeof buf, "%.0f" DEG "F", cToF(maxT));
    else snprintf(buf, sizeof buf, "--");
    lv_label_set_text(gl.temp, buf);
    setColor(gl.temp, tempColor(maxT));
  }

  // ---- Charging screen
  if (validN == 0) {
    lv_label_set_text(ch.amps, "--");
    lv_label_set_text(ch.fullIn, "--");
    lv_label_set_text(ch.onCharger, "--");
    lv_label_set_text(ch.volts, "--");
    lv_label_set_text(ch.kw, "--");
  } else {
    snprintf(buf, sizeof buf, "%.1f", fabsf(totA));
    lv_label_set_text(ch.amps, buf);
    // Time to full: remaining energy over the smoothed charge power. Real chargers slow down
    // near the top, so this is a lower bound, which the caption says.
    if (emaW < -MIN_ESTIMATE_W && fmtDuration((capWh - remWh) / -emaW, buf2, sizeof buf2)) lv_label_set_text(ch.fullIn, buf2);
    else lv_label_set_text(ch.fullIn, "--");
    uint32_t el = lv_tick_elaps(chargeStartTick) / 1000;
    if (!chargingMode) lv_label_set_text(ch.onCharger, "--");
    else if (el < 60) lv_label_set_text(ch.onCharger, "just now");
    else if (el < 3600) lv_label_set_text_fmt(ch.onCharger, "%u min", (unsigned)(el / 60));
    else lv_label_set_text_fmt(ch.onCharger, "%u h %02u m", (unsigned)(el / 3600), (unsigned)((el % 3600) / 60));
    snprintf(buf, sizeof buf, "%.1f V", sumV / validN);
    lv_label_set_text(ch.volts, buf);
    snprintf(buf, sizeof buf, "%.2f kW", fabsf(totW) / 1000.0f);
    lv_label_set_text(ch.kw, buf);
  }

  // ---- Power history (gaps when there is no data)
  const int16_t NONE = -32768;
  int16_t sample = validN ? (int16_t)lroundf(totW / 100.0f) : NONE;  // tenths of kW
  lv_chart_set_next_value(chart, series, validN ? sample : LV_CHART_POINT_NONE);
  if (histCount < HIST) hist[histCount++] = sample;
  else {
    for (int i = 1; i < HIST; i++) hist[i - 1] = hist[i];
    hist[HIST - 1] = sample;
  }
  if (preloadLeft > 0 && --preloadLeft == 0) lv_label_set_text(pwrCap, "LAST 5 MIN");
  int peak = 0;
  for (int i = 0; i < histCount; i++) if (hist[i] != NONE && hist[i] > peak) peak = hist[i];
  if (validN == 0) {
    lv_label_set_text(pwrBig, "--");
    setColor(pwrBig, MUTED);
    lv_label_set_text(pwrSub, "no readings from the batteries yet");
  } else {
    snprintf(buf, sizeof buf, "%.2f kW", totW / 1000.0f);
    lv_label_set_text(pwrBig, buf);
    setColor(pwrBig, totW < -50 ? CHG : TXT);
    snprintf(buf, sizeof buf, "%.1f A total    peak %.1f kW", totA, peak / 10.0f);
    lv_label_set_text(pwrSub, buf);
  }

  // ---- Drive page
  const DriveSummary &d = s.drive;
  if (d.valid) {
    lv_obj_clear_flag(dr.content, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(dr.empty, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(dr.emptySub, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(dr.title, d.live ? "THIS DRIVE" : "LAST DRIVE");
    setColor(dr.title, d.live ? ACCENT : MUTED);
    int mins = (int)lroundf(d.minutes);
    if (mins < 60) snprintf(buf, sizeof buf, "%d min", mins);
    else snprintf(buf, sizeof buf, "%d h %02d min", mins / 60, mins % 60);
    lv_label_set_text(dr.dur, buf);
    snprintf(buf, sizeof buf, "%.0f Wh", d.wh);
    lv_label_set_text(dr.wh, buf);
    snprintf(buf, sizeof buf, "%d " LV_SYMBOL_RIGHT " %d%%", (int)lroundf(d.socStart), (int)lroundf(d.socEnd));
    lv_label_set_text(dr.soc, buf);
    snprintf(buf, sizeof buf, "%.1f kW", d.peakKw);
    lv_label_set_text(dr.peak, buf);
    snprintf(buf, sizeof buf, "%.0f%%", d.hardShare * 100.0f);
    lv_label_set_text(dr.hard, buf);
    if (d.sagA > 0) {
      snprintf(buf, sizeof buf, "%.1f V", d.sagV);
      lv_label_set_text(dr.sag, buf);
      snprintf(buf, sizeof buf, "at %.0f A", d.sagA);
      lv_label_set_text(dr.sagSub, buf);
    } else {
      lv_label_set_text(dr.sag, "--");
      lv_label_set_text(dr.sagSub, "");
    }
    if (d.maxTempC > -100) snprintf(buf, sizeof buf, "%.0f" DEG "F", cToF(d.maxTempC));
    else snprintf(buf, sizeof buf, "--");
    lv_label_set_text(dr.temp, buf);
    setColor(dr.temp, tempColor(d.maxTempC));
  } else {
    lv_obj_add_flag(dr.content, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(dr.empty, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(dr.emptySub, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(dr.emptySub, s.sdState == 2 ? "No SD card: drives are not saved"
                                                   : (s.demo ? "demo data has no history" : "Drive for a minute and the summary appears here"));
  }

  // ---- Alerts: detect new or worsened alerts, jump to the alerts page for them
  int8_t nowSev[MAX_IDS];
  for (int i = 0; i < MAX_IDS; i++) nowSev[i] = -1;
  for (int i = 0; i < al.count; i++) if (al.items[i].id < MAX_IDS) nowSev[al.items[i].id] = al.items[i].sev;
  bool fresh = false;
  for (int i = 0; i < MAX_IDS; i++) {
    if (nowSev[i] > prevSev[i]) {
      fresh = true;
      ackSev[i] = -1;  // a new or worse alert always flashes again
    }
    if (nowSev[i] < 0) ackSev[i] = -1;
    prevSev[i] = nowSev[i];
  }

  // More alerts than rows: the last row says how many are hidden (the most severe come first).
  bool overflow = al.count > MAX_ALERT_ROWS;
  shownCount = overflow ? MAX_ALERT_ROWS - 1 : al.count;
  int worst = -1;
  for (int i = 0; i < al.count; i++) if ((int)al.items[i].sev > worst) worst = al.items[i].sev;
  for (int i = 0; i < MAX_ALERT_ROWS; i++) {
    if (i < shownCount) {
      const Alert &a = al.items[i];
      shown[i].id = a.id < MAX_IDS ? a.id : 0;
      shown[i].sev = a.sev;
      lv_obj_set_style_bg_color(alertStripe[i], C(sevColor(a.sev)), 0);
      lv_label_set_text(alertCode[i], a.code);
      lv_label_set_text(alertText[i], a.text);
      lv_obj_clear_flag(alertRow[i], LV_OBJ_FLAG_HIDDEN);
    } else if (overflow && i == shownCount) {
      lv_obj_set_style_bg_color(alertStripe[i], C(MUTED), 0);
      lv_obj_set_style_bg_color(alertRow[i], C(CARD), 0);
      lv_label_set_text(alertCode[i], "");
      lv_label_set_text_fmt(alertText[i], "+%d more alerts", al.count - shownCount);
      lv_obj_clear_flag(alertRow[i], LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(alertRow[i], LV_OBJ_FLAG_HIDDEN);
    }
  }
  if (al.count == 0) {
    lv_label_set_text(chipLabel, "ALL CLEAR");
    setColor(chipLabel, GOOD);
    lv_obj_clear_flag(alertEmpty, LV_OBJ_FLAG_HIDDEN);
  } else {
    snprintf(buf, sizeof buf, "%d %s", al.count, al.count == 1 ? "ALERT" : "ALERTS");
    lv_label_set_text(chipLabel, buf);
    setColor(chipLabel, sevColor(worst));
    lv_obj_add_flag(alertEmpty, LV_OBJ_FLAG_HIDDEN);
  }
  lv_obj_center(chipLabel);

  // When the last alert clears while you are looking at the alerts page, go back to the
  // home page. Opening the page yourself with nothing active does not bounce you out.
  bool allCleared = prevAlertCount > 0 && al.count == 0 && currentPage == PAGE_ALERTS;
  prevAlertCount = al.count;

  if (fresh) showPage(PAGE_ALERTS);
  else if (modeChanged || allCleared) showPage(PAGE_OVERVIEW);
  else applyFlash();
}
