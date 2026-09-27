// FlightRadarCYD - Live Aircraft Radar for CYD (Cheap Yellow Display)
// Data: OpenSky Network (free, no key) — refreshes every 4 minutes
// RADAR mode: mini radar showing aircraft positions relative to your location
// LIST  mode: closest aircraft sorted by distance with detail overlay on tap
// BOOT button: short-press cycles modes, long-press (1s) opens settings overlay
// Footer: [RADAR] [STATS] [LIST] [*] — tap * or long-press BOOT for settings
// Setup: first boot opens FlightRadarCYD_Setup AP — enter WiFi + lat/lon + radius

#include <Arduino.h>
#include <WiFi.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <time.h>
#include <Arduino_GFX_Library.h>
#include <XPT2046_Touchscreen.h>
#include "Portal.h"
#include "OpenSky.h"
#include "ADSBDB.h"
#include "Airlines.h"
#include "Stats.h"
#include "OTA.h"

// ---------------------------------------------------------------------------
// Display — CYD ILI9341 320×240 landscape
// ---------------------------------------------------------------------------
#define GFX_BL 21
Arduino_DataBus *bus = new Arduino_HWSPI(2/*DC*/, 15/*CS*/, 14/*SCK*/, 13/*MOSI*/, 12/*MISO*/);
Arduino_GFX    *gfx = new Arduino_ILI9341(bus, GFX_NOT_DEFINED, 1/*landscape*/);

// ---------------------------------------------------------------------------
// Touch — XPT2046 on VSPI
// ---------------------------------------------------------------------------
#define XPT2046_IRQ   36
#define XPT2046_MOSI  32
#define XPT2046_MISO  39
#define XPT2046_CLK   25
#define XPT2046_CS    33
#define TOUCH_DEBOUNCE 350

SPIClass touchSPI(VSPI);
XPT2046_Touchscreen ts(XPT2046_CS, XPT2046_IRQ);
static unsigned long lastTouchTime = 0;

// ---------------------------------------------------------------------------
// Layout
// ---------------------------------------------------------------------------
#define HEADER_H   20
#define FOOTER_H   20
#define CONTENT_Y  HEADER_H                          // 20
#define CONTENT_H  (240 - HEADER_H - FOOTER_H)       // 200
#define CONTENT_CX (320 / 2)                         // 160
#define CONTENT_CY (CONTENT_Y + CONTENT_H / 2)       // 120

// Radar: circle fills the 200px tall content area with a small margin
#define RADAR_R    95   // radar circle radius in pixels
// Scale: pixels per km
// (computed at runtime from fc_radius_km)

// Settings overlay geometry (drawn over the content area)
#define CONF_X         10
#define CONF_Y         28
#define CONF_W         300
#define CONF_H         210
#define CONF_IX        (CONF_X + 8)           // inner left edge (8px padding)
#define CONF_IW        (CONF_W - 16)          // inner width = 284px
// Six rows: uniform CONF_ROW_H, inline labels, 8px gaps
#define CONF_ROW_H     18
#define CONF_ROW_STEP  (CONF_ROW_H + 8)       // 26px between row tops
#define CONF_ROW1_Y    (CONF_Y + 29)          // y=57, 10px below title bar
#define CONF_BTN_X0    (CONF_IX + 52)         // button area starts after inline label
// Row 1 — Scan Radius: 3 preset buttons (3×74 + 2×5 = 232 = button area)
#define CONF_RAD_BTN_Y  CONF_ROW1_Y
#define CONF_RAD_BTN_H  CONF_ROW_H
#define CONF_RAD_BTN_W  74
// Row 2 — Distance Units: [km] [mi] (100px each, 32px gap)
#define CONF_UNI_BTN_Y  (CONF_ROW1_Y + CONF_ROW_STEP)
#define CONF_UNI_BTN_H  CONF_ROW_H
#define CONF_UNI_BTN_W  100
#define CONF_UNI_KM_X   CONF_BTN_X0
#define CONF_UNI_MI_X   (CONF_BTN_X0 + CONF_UNI_BTN_W + 32)
// Row 3 — Filter: 5 category buttons (5×44 + 4×3 = 232)
#define CONF_FLT_ROW_Y  (CONF_ROW1_Y + 2*CONF_ROW_STEP)
#define CONF_FLT_BTN_W  44
// Row 4 — Labels: single centred toggle
#define CONF_LBL_ROW_Y  (CONF_ROW1_Y + 3*CONF_ROW_STEP)
#define CONF_LBL_BTN_W  140
#define CONF_LBL_BTN_X  (CONF_BTN_X0 + 46)   // centred in 232px button area
// Row 5 — Location selector: [<] NAME [>] inline
#define CONF_LOC_ROW_Y  (CONF_ROW1_Y + 4*CONF_ROW_STEP)
#define CONF_LOC_ROW_H  CONF_ROW_H
#define CONF_LOC_BTN_W  22
#define CONF_LOC_PREV_X (CONF_IX + 66)
#define CONF_LOC_NEXT_X (CONF_IX + CONF_IW - CONF_LOC_BTN_W)
// Row 6 — Firmware OTA
#define CONF_FW_ROW_Y   (CONF_ROW1_Y + 5*CONF_ROW_STEP)
#define CONF_FW_BTN_H   CONF_ROW_H
#define CONF_FW_BTN_W   76
#define CONF_FW_BTN_X   (CONF_IX + CONF_IW - CONF_FW_BTN_W)
// Save/Cancel buttons along the bottom
#define CONF_ACT_BTN_W  ((CONF_IW - 4) / 2)
#define CONF_ACT_BTN_H  22
#define CONF_ACT_BTN_Y  (CONF_Y + CONF_H - CONF_ACT_BTN_H - 6)  // y=210
#define CONF_CANCEL_X   CONF_IX
#define CONF_SAVE_X     (CONF_IX + CONF_ACT_BTN_W + 4)

// ---------------------------------------------------------------------------
// Colours
// ---------------------------------------------------------------------------
#define COL_HEADER_BG  0x2104   // dark gray — visible above black content
#define COL_FOOTER_BG  0x2104
#define COL_RADAR_BG   0x0020   // very dark green tint
#define COL_RING       0x03E0   // green outer ring
#define COL_RING_LABEL 0x0380   // slightly dimmer ring labels
#define COL_GRID       0x0200   // faint green grid / chart lines
#define COL_USER       0xFFFF   // white user "+"
#define COL_AC_HIGH    0x07FF   // cyan — airborne > 10 000 ft
#define COL_AC_LOW     0xFFE0   // yellow — airborne ≤ 10 000 ft
#define COL_AC_GND     0x39E7   // gray — on ground
#define COL_SELECTED   0x001F   // blue highlight for selected LIST row
#define COL_TITLE      0x07FF   // cyan title
#define COL_DIM        0x7BEF   // dim gray
#define COL_ACCENT     0xFD20   // orange/amber — section titles, vertical rate values
#define COL_GREEN      0x07E0   // bright green — speed values

// ---------------------------------------------------------------------------
// App state
// ---------------------------------------------------------------------------
#define MODE_RADAR    0
#define MODE_STATS    1
#define MODE_LIST     2

static int  fc_mode         = MODE_RADAR;
static int  fc_detail_idx   = -1;          // index into fc_flights[], -1 = none

// List filter state — rebuilt on each drawList(); used by touch handler
static int  list_visible_rows    = 0;
static int  list_data_idx[10]   = {}; // visible row → fc_flights index (10 = LIST_MAX_ROWS)

// Settings overlay state
static bool    conf_open             = false;
static int     conf_pending_radius   = 0;
static uint8_t conf_pending_filter   = FILTER_ALL;
static bool    conf_pending_labels   = true;
static bool    conf_pending_miles    = false;
static int     conf_pending_loc      = 0;
static bool    conf_dirty            = false;

// Per-category filter tables (order: GND, CLB, DSC, HI, LO)
static const uint8_t  FILTER_BITS[5]   = { FILTER_GND, FILTER_CLB, FILTER_DSC, FILTER_HI, FILTER_LO };
static const uint16_t FILTER_COLORS[5] = { 0xC618,     COL_GREEN,  COL_ACCENT, COL_AC_HIGH, COL_AC_LOW };
static const char    *FILTER_LABELS[5] = { "GND",      "CLB",      "DSC",      "HI",         "LO" };

// Long-press STATS for reset
static unsigned long stats_lp_start = 0;
static bool stats_lp_armed = false;
static bool stats_lp_fired = false;
static bool          ota_check_pending = false;   // deferred until no TLS session is running
static unsigned long ota_done_millis   = 0;       // millis() when OTA_DONE was first seen
static unsigned long fc_last_fetch   = 0;  // last successful fetch (drives "upd" display)
static unsigned long fc_last_attempt = 0;  // last fetch attempt, success or failure (throttles retries)
static bool fc_fetch_ok       = false;
static bool fc_wifi_connected = true;   // tracks transitions for logging/redraw
static bool fc_ntp_synced     = false;  // true once clock is valid
static volatile bool fc_fetching   = false;
static volatile bool fc_fetch_done = false;

#define TRAIL_LEN 5
struct TrailEntry { char icao[8]; float bng[TRAIL_LEN]; float dist[TRAIL_LEN]; uint8_t n; uint8_t age; };
static TrailEntry g_trails[MAX_FLIGHTS];


// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
// Authenticated (30s cadence, trails) only when credentials are set and working.
static bool authActive() {
  return fc_client_id[0] != '\0' && !openSkyAuthFailed();
}

static void showStatus(const char *msg) {
  gfx->fillRect(0, 0, gfx->width(), HEADER_H, COL_HEADER_BG);
  gfx->setTextColor(RGB565_WHITE);
  gfx->setTextSize(1);
  gfx->setCursor(4, 6);
  gfx->print(msg);
  Serial.println(msg);
}

// Choose aircraft colour based on altitude / on_ground / vertical rate.
// High altitude (>10 000ft AGL): cyan regardless of vertical rate.
// Low altitude: yellow=level, green=climbing (≥2 m/s), orange=descending (≤-2 m/s).
static uint16_t acColor(const FlightData &f) {
  if (f.on_ground) return COL_AC_GND;
  float threshold_m = 3048.0f + fc_elevation_ft * 0.3048f;  // 10 000 ft AGL
  if (isnan(f.alt_m) || f.alt_m > threshold_m) return COL_AC_HIGH;
  if (!isnan(f.vert_ms) && f.vert_ms >=  2.0f) return COL_GREEN;
  if (!isnan(f.vert_ms) && f.vert_ms <= -2.0f) return COL_ACCENT;
  return COL_AC_LOW;
}

// Convert m/s → knots, m → feet, m/s → feet-per-minute
static float msToKts(float ms) { return ms * 1.94384f; }
static float mToFt(float m)    { return m  * 3.28084f; }
static float msToFpm(float ms) { return ms * 196.85f; }

// Vertical trend arrow with shaft for the V column.
static void drawArrowVert(int cx, int cy, bool up, uint16_t color) {
  if (up) {
    gfx->fillTriangle(cx, cy-5, cx-3, cy, cx+3, cy, color);
    gfx->drawFastVLine(cx, cy, 5, color);
  } else {
    gfx->fillTriangle(cx, cy+5, cx+3, cy, cx-3, cy, color);
    gfx->drawFastVLine(cx, cy-5, 5, color);
  }
}

// ---------------------------------------------------------------------------
// Header
// ---------------------------------------------------------------------------
static void drawHeader() {
  gfx->fillRect(0, 0, 320, HEADER_H, COL_HEADER_BG);
  char buf[32];

  // Title — symbol color reflects fetch state
  uint16_t symColor = fc_fetching        ? COL_ACCENT :
                      !fc_wifi_connected ? RGB565_RED  :
                      (fc_fetch_ok || fc_last_fetch == 0) ? COL_TITLE : RGB565_RED;
  gfx->setTextSize(1);
  gfx->setCursor(4, 6);
  gfx->setTextColor(symColor);
  gfx->print("\x1e");
  gfx->setTextColor(COL_TITLE);
  gfx->print(" FlightRadarCYD");

  // Dual clocks: HHMMZ / HHMM <TZ>
  {
    time_t now  = time(nullptr);
    struct tm utc, loc;
    gmtime_r(&now, &utc);
    getLocalTime(&loc, 0);
    char tz[8];
    strftime(tz, sizeof(tz), "%Z", &loc);
    char zulu[8], local[12];
    snprintf(zulu,  sizeof(zulu),  "%02d%02dZ",   utc.tm_hour, utc.tm_min);
    snprintf(local, sizeof(local), "%02d%02d %s", loc.tm_hour, loc.tm_min, tz[0] ? tz : "LT");
    // center between title (ends ~x=100) and upd text (starts ~x=250)
    int w  = (5 + 3 + (int)strlen(local)) * 6;  // "HHMMZ" + " / " + local
    int cx = 100 + (150 - w) / 2;
    gfx->setTextColor(COL_DIM);
    gfx->setCursor(cx, 6);
    gfx->print(zulu);
    gfx->print(" / ");
    gfx->print(local);
  }

  // Last update — elapsed minutes since last successful fetch
  gfx->setTextColor(COL_DIM);
  if (fc_client_id[0] != '\0' && openSkyAuthFailed()) {
    gfx->setTextColor(RGB565_RED);
    snprintf(buf, sizeof(buf), "auth fail");
  } else if (fc_last_fetch == 0) {
    snprintf(buf, sizeof(buf), "upd --");
  } else {
    int mins = (int)((millis() - fc_last_fetch) / 60000UL);
    if (mins == 0) snprintf(buf, sizeof(buf), "upd <1m ago");
    else           snprintf(buf, sizeof(buf), "upd %dm ago", mins);
  }
  int tw = strlen(buf) * 6;
  gfx->setCursor(320 - tw - 4, 6);
  gfx->print(buf);
}

// ---------------------------------------------------------------------------
// Footer  — [O RADAR] | [# STATS] | [= LIST] | [*]
// Mode zones 95px each (0-95, 95-190, 190-285); gear gets remaining 35px (285-320).
// Dividers at 95, 190, 285.
// ---------------------------------------------------------------------------
static void drawFooter() {
  int fy = 240 - FOOTER_H;
  gfx->fillRect(0, fy, 320, FOOTER_H, COL_FOOTER_BG);
  gfx->drawFastHLine(0, fy, 320, 0x4208);
  gfx->drawFastVLine(95,  fy, FOOTER_H, 0x4208);
  gfx->drawFastVLine(190, fy, FOOTER_H, 0x4208);
  gfx->drawFastVLine(285, fy, FOOTER_H, 0x4208);

  gfx->setTextSize(1);

  // Zone centres: 47, 142, 237, 302
  gfx->setTextColor(fc_mode == MODE_RADAR ? COL_TITLE : COL_DIM);
  gfx->setCursor(20,  fy + 6);
  gfx->print(fc_mode == MODE_RADAR ? "[O] RADAR" : " O  RADAR");

  gfx->setTextColor(fc_mode == MODE_STATS ? COL_TITLE : COL_DIM);
  gfx->setCursor(115, fy + 6);
  gfx->print(fc_mode == MODE_STATS ? "[#] STATS" : " #  STATS");

  gfx->setTextColor(fc_mode == MODE_LIST ? COL_TITLE : COL_DIM);
  gfx->setCursor(213, fy + 6);
  gfx->print(fc_mode == MODE_LIST ? "[=] LIST" : " =  LIST");

  gfx->setTextColor(conf_open ? COL_TITLE : COL_DIM);
  gfx->setCursor(293, fy + 6);
  gfx->print(conf_open ? "[*]" : " * ");
}

// ---------------------------------------------------------------------------
static uint16_t lerpColor(uint16_t c1, uint16_t c2, int num, int den) {
  int r = ((c1>>11)&0x1F) + (((int)((c2>>11)&0x1F) - (int)((c1>>11)&0x1F)) * num / den);
  int g = ((c1>>5 )&0x3F) + (((int)((c2>>5 )&0x3F) - (int)((c1>>5 )&0x3F)) * num / den);
  int b = ( c1     &0x1F) + (((int)( c2     &0x1F) - (int)( c1     &0x1F)) * num / den);
  return ((uint16_t)r<<11)|((uint16_t)g<<5)|(uint16_t)b;
}

static void updateTrails() {
  for (int i = 0; i < MAX_FLIGHTS; i++)
    if (g_trails[i].icao[0]) g_trails[i].age++;

  for (int i = 0; i < fc_flight_count; i++) {
    const FlightData &f = fc_flights[i];
    int slot = -1;
    for (int j = 0; j < MAX_FLIGHTS; j++)
      if (strcmp(g_trails[j].icao, f.icao) == 0) { slot = j; break; }
    if (slot < 0)
      for (int j = 0; j < MAX_FLIGHTS; j++)
        if (!g_trails[j].icao[0]) { slot = j; break; }
    if (slot < 0) continue;

    TrailEntry &e = g_trails[slot];
    strncpy(e.icao, f.icao, sizeof(e.icao) - 1);
    e.icao[sizeof(e.icao)-1] = '\0';
    if (e.n == TRAIL_LEN) {
      memmove(e.bng,  e.bng  + 1, (TRAIL_LEN - 1) * sizeof(float));
      memmove(e.dist, e.dist + 1, (TRAIL_LEN - 1) * sizeof(float));
      e.n = TRAIL_LEN - 1;
    }
    e.bng[e.n]  = f.bearing;
    e.dist[e.n] = f.dist_km;
    e.n++;
    e.age = 0;
  }

  for (int i = 0; i < MAX_FLIGHTS; i++)
    if (g_trails[i].icao[0] && g_trails[i].age > 1) {
      g_trails[i].icao[0] = '\0';
      g_trails[i].n = 0;
      g_trails[i].age = 0;
    }
}

// RADAR display
// ---------------------------------------------------------------------------
static void drawRadar() {
  // Background
  gfx->fillRect(0, CONTENT_Y, 320, CONTENT_H, COL_RADAR_BG);

  float scale = (float)RADAR_R / (float)fc_radius_km;  // px per km
  int cx = CONTENT_CX;
  int cy = CONTENT_CY;

  // Faint cardinal grid lines
  gfx->drawFastHLine(cx - RADAR_R, cy, RADAR_R * 2, COL_GRID);
  gfx->drawFastVLine(cx, cy - RADAR_R, RADAR_R * 2, COL_GRID);

  // Range rings at 33%, 66%, 100%
  for (int ri = 1; ri <= 3; ri++) {
    int rr = (RADAR_R * ri) / 3;
    gfx->drawCircle(cx, cy, rr, ri == 3 ? COL_RING : COL_GRID);
    // Range label
    char rlbl[12];
    if (fc_use_miles)
      snprintf(rlbl, sizeof(rlbl), "%.0fmi", (fc_radius_km * ri) / 3.0f * 0.621371f);
    else
      snprintf(rlbl, sizeof(rlbl), "%dkm", (fc_radius_km * ri) / 3);
    gfx->setTextColor(COL_RING_LABEL);
    gfx->setTextSize(1);
    gfx->setCursor(cx + rr + 2, cy - 4);
    gfx->print(rlbl);
  }


  // User position "+"
  gfx->setTextColor(COL_USER);
  gfx->drawFastHLine(cx - 5, cy, 11, COL_USER);
  gfx->drawFastVLine(cx, cy - 5, 11, COL_USER);

  // Trail dots — authenticated mode only (30s fetches make trails meaningful)
  if (authActive()) {
    for (int i = 0; i < fc_flight_count; i++) {
      const FlightData &f = fc_flights[i];
      // Determine category for filter check
      {
        float thr_m = 3048.0f + fc_elevation_ft * 0.3048f;
        uint8_t cat;
        if (f.on_ground) cat = FILTER_GND;
        else if (!isnan(f.alt_m) && f.alt_m > thr_m) cat = FILTER_HI;
        else if (!isnan(f.vert_ms) && f.vert_ms >= 2.0f)  cat = FILTER_CLB;
        else if (!isnan(f.vert_ms) && f.vert_ms <= -2.0f) cat = FILTER_DSC;
        else cat = FILTER_LO;
        if (!(fc_filter_mask & cat)) continue;
      }
      TrailEntry *e = nullptr;
      for (int j = 0; j < MAX_FLIGHTS; j++)
        if (strcmp(g_trails[j].icao, f.icao) == 0) { e = &g_trails[j]; break; }
      if (!e || e->n == 0) continue;

      uint16_t col = acColor(f);

      // Build screen-space point list: trail history + current position
      float ptx[TRAIL_LEN + 1], pty[TRAIL_LEN + 1];
      int npts = 0;
      for (int k = 0; k < (int)e->n; k++) {
        float tbng = e->bng[k] * (float)M_PI / 180.0f;
        ptx[npts] = cx + sinf(tbng) * e->dist[k] * scale;
        pty[npts] = cy - cosf(tbng) * e->dist[k] * scale;
        npts++;
      }
      float cbng = f.bearing * (float)M_PI / 180.0f;
      ptx[npts] = cx + sinf(cbng) * f.dist_km * scale;
      pty[npts] = cy - cosf(cbng) * f.dist_km * scale;
      npts++;

      // Catmull-Rom spline through stored positions, dot every 4px
      for (int k = 0; k + 1 < npts; k++) {
        int km1 = (k > 0)        ? k - 1 : k;
        int kp2 = (k + 2 < npts) ? k + 2 : k + 1;
        float p0x = ptx[km1], p0y = pty[km1];
        float p1x = ptx[k],   p1y = pty[k];
        float p2x = ptx[k+1], p2y = pty[k+1];
        float p3x = ptx[kp2], p3y = pty[kp2];
        float dx = p2x - p1x, dy = p2y - p1y;
        int steps = max(1, (int)sqrtf(dx*dx + dy*dy) / 4);
        uint16_t dotCol = lerpColor(COL_GRID, col, k + 1, npts);
        for (int s = 0; s < steps; s++) {
          float t = (float)s / steps, t2 = t*t, t3 = t2*t;
          int px = (int)(0.5f * (2*p1x + (-p0x+p2x)*t + (2*p0x-5*p1x+4*p2x-p3x)*t2 + (-p0x+3*p1x-3*p2x+p3x)*t3));
          int py = (int)(0.5f * (2*p1y + (-p0y+p2y)*t + (2*p0y-5*p1y+4*p2y-p3y)*t2 + (-p0y+3*p1y-3*p2y+p3y)*t3));
          if (px < 0 || px >= 320 || py < CONTENT_Y || py >= CONTENT_Y + CONTENT_H) continue;
          gfx->drawPixel(px, py, dotCol);
        }
      }
    }
  }

  // Draw aircraft
  {
    float thr_m = 3048.0f + fc_elevation_ft * 0.3048f;
    for (int i = 0; i < fc_flight_count; i++) {
      const FlightData &f = fc_flights[i];

      // Category filter
      uint8_t cat;
      if (f.on_ground) cat = FILTER_GND;
      else if (!isnan(f.alt_m) && f.alt_m > thr_m) cat = FILTER_HI;
      else if (!isnan(f.vert_ms) && f.vert_ms >= 2.0f)  cat = FILTER_CLB;
      else if (!isnan(f.vert_ms) && f.vert_ms <= -2.0f) cat = FILTER_DSC;
      else cat = FILTER_LO;
      if (!(fc_filter_mask & cat)) continue;

      float track_rad = f.track * (float)M_PI / 180.0f;
      float bng_rad   = f.bearing * (float)M_PI / 180.0f;

      int sx = cx + (int)(sinf(bng_rad) * f.dist_km * scale);
      int sy = cy - (int)(cosf(bng_rad) * f.dist_km * scale);

      if (sx < 1 || sx > 318 || sy < CONTENT_Y + 1 || sy > CONTENT_Y + CONTENT_H - 2) continue;

      uint16_t col = acColor(f);

      gfx->fillCircle(sx, sy, 2, col);

      if (!f.on_ground) {
        int hx = sx + (int)(sinf(track_rad) * 8);
        int hy = sy - (int)(cosf(track_rad) * 8);
        gfx->drawLine(sx, sy, hx, hy, col);
      }

      if (fc_show_labels && f.dist_km <= fc_radius_km * 0.5f) {
        gfx->setTextColor(col);
        gfx->setTextSize(1);
        gfx->setCursor(sx + 4, sy - 4);
        gfx->print(f.callsign);
      }
    }
  }

  // "No aircraft" overlay
  if (fc_flight_count == 0 && fc_fetch_ok) {
    gfx->setTextColor(COL_DIM);
    gfx->setTextSize(1);
    gfx->setCursor(90, cy - 5);
    gfx->print("No aircraft found");
  }
}

// ---------------------------------------------------------------------------
// STATS display
// Layout (CONTENT_Y=20, CONTENT_H=200):
//   +6  "Stats (last 24h)" title  |  +14 divider
//   DIV_X=88: left panel = Current/Peak/Unique/Updates; right panel = unique AC/hr bar chart
//   +15..+106: left: rows at +26/+40/+54/+68  |  right: legend +24, bars ..+94, ticks +96
//   +106 divider  |  +112..+168 five record rows at 14px pitch
// ---------------------------------------------------------------------------
static void drawStats() {
  gfx->fillRect(0, CONTENT_Y, 320, CONTENT_H, 0x0000);
  gfx->setTextSize(1);
  char buf[32];

  // — Header: title + horizontal rule —
  gfx->setTextColor(COL_ACCENT);
  gfx->setCursor(4, CONTENT_Y + 6);
  if (fc_loc_count > 1) {
    char stitle[28];
    snprintf(stitle, sizeof(stitle), "Stats: %.8s (24h)", fc_locations[fc_active_loc].name);
    gfx->print(stitle);
  } else {
    gfx->print("Stats (last 24h)");
  }
  {
    const char *hint = "hold STATS to reset";
    gfx->setTextColor(COL_DIM);
    gfx->setCursor(320 - (int)strlen(hint) * 6 - 4, CONTENT_Y + 6);
    gfx->print(hint);
  }
  gfx->drawFastHLine(0, CONTENT_Y + 14, 320, COL_GRID);

  // Two-panel split: left=counts (~1/4), right=chart (~3/4)
  const int DIV_X = 88;
  gfx->drawFastVLine(DIV_X, CONTENT_Y + 15, 91, 0x4208);

  // Left panel: Current / Peak / Unique / Updates
  {
    auto statRow = [&](int y, const char *label, int value) {
      gfx->setTextColor(COL_DIM);
      gfx->setCursor(4, y);
      gfx->print(label);
      snprintf(buf, sizeof(buf), " %d", value);
      gfx->setTextColor(COL_TITLE);
      gfx->print(buf);
    };
    statRow(CONTENT_Y + 26, "Current:", fc_flight_count);
    statRow(CONTENT_Y + 40, "Max:",     stats_peak_count);
    if (stats_seen_capped) {
      gfx->setTextColor(COL_DIM);  gfx->setCursor(4, CONTENT_Y + 54); gfx->print("Unique:");
      gfx->setTextColor(COL_TITLE); gfx->print(" >2000");
    } else {
      statRow(CONTENT_Y + 54, "Unique:", stats_unique_count);
    }
    statRow(CONTENT_Y + 68, "Updates:", stats_fetch_count);
    if (stats_fetch_fail_count > 0)
      statRow(CONTENT_Y + 82, "Errors:",  stats_fetch_fail_count);
  }

  // Right panel: bar chart + legend
  {
    const int SPARK_X   = DIV_X + 3;  // x=91
    const int SPARK_BOT = CONTENT_Y + 94;
    const int SPARK_H   = 62;
    const int BAR_STEP  = 9;   // 24 × 9 = 216 px
    const int BAR_W     = 3;

    int cur_h = stats_current_hour >= 0 ? stats_current_hour : 0;

    uint8_t trueMax = 0;
    for (int bar = 0; bar < 24; bar++) {
      int hour_idx = (cur_h + 1 + bar) % 24;
      if (stats_hourly_unique[hour_idx] > trueMax) trueMax = stats_hourly_unique[hour_idx];
    }
    uint8_t maxH = trueMax > 0 ? trueMax : 1;

    gfx->setCursor(SPARK_X, CONTENT_Y + 24);
    gfx->setTextColor(COL_DIM);
    gfx->print("unique AC/hr");
    if (trueMax > 0) {
      gfx->print(" (Max: ");
      gfx->setTextColor(COL_TITLE);
      snprintf(buf, sizeof(buf), "%d", trueMax);
      gfx->print(buf);
      gfx->setTextColor(COL_DIM);
      gfx->print(")");
    }

    gfx->drawFastHLine(SPARK_X, SPARK_BOT, 24 * BAR_STEP, COL_GRID);

    for (int bar = 0; bar < 24; bar++) {
      int hour_idx = (cur_h + 1 + bar) % 24;
      if (stats_hourly_unique[hour_idx] == 0) continue;
      int bx   = SPARK_X + bar * BAR_STEP + 3;  // 3px left gap within step
      int barH = max(1, (int)((long)SPARK_H * stats_hourly_unique[hour_idx] / maxH));
      int val  = stats_hourly_unique[hour_idx];
      // Heatmap: lerp from COL_ACCENT orange (R31 G41 B0) → COL_TITLE cyan (R0 G63 B31)
      int r = (31 * (maxH - val)) / maxH;
      int g = 41 + (22 * val) / maxH;
      int b = (31 * val) / maxH;
      uint16_t col = ((uint16_t)r << 11) | ((uint16_t)g << 5) | (uint16_t)b;
      gfx->fillRect(bx, SPARK_BOT - barH, BAR_W, barH, col);
    }

    // Tick marks + labels: -24h (left), -12h (center), now (right)
    const struct { int bar; const char *lbl; } ticks[] = {
      {0,  "-24h"},
      {11, "-12h"},
      {23, "now" },
    };
    gfx->setTextColor(COL_DIM);
    for (int i = 0; i < 3; i++) {
      int cx = SPARK_X + ticks[i].bar * BAR_STEP + BAR_STEP / 2;
      gfx->drawFastVLine(cx, SPARK_BOT, 2, COL_DIM);
      int lblW = (int)strlen(ticks[i].lbl) * 6;
      int tx = (i == 0) ? cx - 2 : (i == 2) ? cx - lblW + 2 : cx - lblW / 2;
      gfx->setCursor(tx, SPARK_BOT + 2);
      gfx->print(ticks[i].lbl);
    }
  }
  gfx->drawFastHLine(0, CONTENT_Y + 106, 320, COL_GRID);

  // — Records section (no heading — context clear from layout) —
  // Columns: label x=4 | callsign x=60 | type x=120 | value right@276 | time x=286
  auto printRecord = [&](int y, const char *label, const StatRecord &r, const char *value) {
    const uint16_t valColor = COL_TITLE;
    gfx->setTextColor(COL_DIM);
    gfx->setCursor(4, y);
    gfx->print(label);
    if (r.cs[0]) {
      gfx->setTextColor(COL_AC_HIGH);
      gfx->setCursor(60, y);
      gfx->print(r.cs);
      if (r.ac_type[0]) {
        gfx->setTextColor(COL_DIM);
        gfx->setCursor(120, y);
        gfx->print(r.ac_type);
      }
      gfx->setTextColor(valColor);
      gfx->setCursor(276 - (int)strlen(value) * 6, y);
      gfx->print(value);
      if (r.hhmm[0]) {
        gfx->setTextColor(COL_DIM);
        gfx->setCursor(286, y);
        gfx->print(r.hhmm);
      }
    } else {
      gfx->setTextColor(COL_DIM);
      gfx->setCursor(60, y);
      gfx->print("--");
    }
  };

  if (stats_closest.cs[0]) {
    float d = fc_use_miles ? stats_closest_dist * 0.621371f : stats_closest_dist;
    snprintf(buf, sizeof(buf), "%.1f%s %s", d, fc_use_miles ? "mi" : "km",
             fc_compass(stats_closest.bearing));
  }
  printRecord(CONTENT_Y + 112, "Closest:",  stats_closest, buf);

  if (stats_highest.cs[0])
    snprintf(buf, sizeof(buf), "%dft %s", (int)mToFt(stats_highest_alt),
             fc_compass(stats_highest.bearing));
  printRecord(CONTENT_Y + 126, "Highest:",  stats_highest, buf);

  if (stats_fastest.cs[0])
    snprintf(buf, sizeof(buf), "%dkts %s", (int)msToKts(stats_fastest_spd),
             fc_compass(stats_fastest.bearing));
  printRecord(CONTENT_Y + 140, "Fastest:",  stats_fastest, buf);

  if (stats_climb.cs[0])
    snprintf(buf, sizeof(buf), "%dfpm %s", (int)msToFpm(stats_climb_rate),
             fc_compass(stats_climb.bearing));
  printRecord(CONTENT_Y + 154, "Climb:",    stats_climb,   buf);

  if (stats_desc.cs[0])
    snprintf(buf, sizeof(buf), "%dfpm %s", (int)msToFpm(-stats_desc_rate),
             fc_compass(stats_desc.bearing));
  printRecord(CONTENT_Y + 168, "Descent:",  stats_desc,    buf);
}

// ---------------------------------------------------------------------------
// LIST display — up to 10 closest aircraft, touch row for detail
// ---------------------------------------------------------------------------
#define LIST_ROW_H   17
#define LIST_MAX_ROWS 10

static void drawListRow(int rowIdx, int dataIdx, bool selected) {
  if (dataIdx >= fc_flight_count) return;
  const FlightData &f = fc_flights[dataIdx];
  int ry = CONTENT_Y + 14 + rowIdx * LIST_ROW_H;

  uint16_t bg  = selected ? COL_SELECTED : (rowIdx % 2 == 0 ? 0x0000 : 0x2104);
  uint16_t col = acColor(f);

  gfx->fillRect(0, ry, 320, LIST_ROW_H, bg);

  gfx->setTextColor(col);
  gfx->setTextSize(1);

  // Callsign
  gfx->setCursor(4, ry + 5);
  gfx->print(f.callsign);

  // Altitude
  char buf[48];
  if (f.on_ground) {
    gfx->setTextColor(COL_DIM);
    gfx->setCursor(74, ry + 5);
    gfx->print("GND");
  } else if (!isnan(f.alt_m)) {
    snprintf(buf, sizeof(buf), "%5.0fft", mToFt(f.alt_m));
    gfx->setCursor(68, ry + 5);
    gfx->print(buf);
  }

  // Speed
  if (f.vel_ms > 1.0f) {
    snprintf(buf, sizeof(buf), "%3.0fkn", msToKts(f.vel_ms));
    gfx->setTextColor(col);
    gfx->setCursor(138, ry + 5);
    gfx->print(buf);
  }

  // Distance
  if (fc_use_miles)
    snprintf(buf, sizeof(buf), "%4.0fmi", f.dist_km * 0.621371f);
  else
    snprintf(buf, sizeof(buf), "%4.0fkm", f.dist_km);
  gfx->setTextColor(col);
  gfx->setCursor(186, ry + 5);
  gfx->print(buf);

  // Compass direction
  gfx->setTextColor(COL_DIM);
  gfx->setCursor(240, ry + 5);
  gfx->print(fc_compass(f.bearing));

  // Heading indicator: centre dot + direction line snapped to 45° increments
  static const int8_t hdg_dx[8] = { 0,  5,  6,  5,  0, -5, -6, -5};
  static const int8_t hdg_dy[8] = {-6, -5,  0,  5,  6,  5,  0, -5};
  int dir8 = (int)((f.track + 22.5f) / 45.0f) % 8;
  gfx->fillCircle(280, ry + 8, 2, col);
  gfx->drawLine(280, ry + 8, 280 + hdg_dx[dir8], ry + 8 + hdg_dy[dir8], col);

  // Vertical trend
  if (!f.on_ground && !isnan(f.vert_ms)) {
    if (f.vert_ms >= 2.0f)
      drawArrowVert(307, ry + 8, true,  col);
    else if (f.vert_ms <= -2.0f)
      drawArrowVert(307, ry + 8, false, col);
  }
}

static void drawList() {
  gfx->fillRect(0, CONTENT_Y, 320, CONTENT_H, RGB565_BLACK);

  // Column header bar
  gfx->fillRect(0, CONTENT_Y, 320, 14, COL_HEADER_BG);
  gfx->setTextColor(COL_DIM);
  gfx->setTextSize(1);
  gfx->setCursor(4,   CONTENT_Y + 3); gfx->print("CALLSIGN");
  gfx->setCursor(68,  CONTENT_Y + 3); gfx->print("  ALT");
  gfx->setCursor(138, CONTENT_Y + 3); gfx->print(" SPD");
  gfx->setCursor(186, CONTENT_Y + 3); gfx->print(" DIST");
  gfx->setCursor(240, CONTENT_Y + 3); gfx->print("DIR");
  gfx->setCursor(268, CONTENT_Y + 3); gfx->print("HDG");
  gfx->setCursor(296, CONTENT_Y + 3); gfx->print("V");

  if (fc_flight_count == 0) {
    gfx->setTextColor(COL_DIM);
    gfx->setCursor(80, CONTENT_Y + 90);
    gfx->print(fc_fetch_ok ? "No aircraft in range" : "Waiting for data...");
    list_visible_rows = 0;
    return;
  }

  // Apply same category filter as radar
  float thr_m = 3048.0f + fc_elevation_ft * 0.3048f;
  int visRow = 0;
  int totalVisible = 0;
  for (int i = 0; i < fc_flight_count; i++) {
    const FlightData &f = fc_flights[i];
    uint8_t cat;
    if (f.on_ground)                                   cat = FILTER_GND;
    else if (!isnan(f.alt_m) && f.alt_m > thr_m)     cat = FILTER_HI;
    else if (!isnan(f.vert_ms) && f.vert_ms >=  2.0f) cat = FILTER_CLB;
    else if (!isnan(f.vert_ms) && f.vert_ms <= -2.0f) cat = FILTER_DSC;
    else                                               cat = FILTER_LO;
    if (!(fc_filter_mask & cat)) continue;
    totalVisible++;
    if (visRow < LIST_MAX_ROWS) {
      list_data_idx[visRow] = i;
      drawListRow(visRow, i, (fc_detail_idx == i));
      visRow++;
    }
  }
  list_visible_rows = visRow;

  if (totalVisible > LIST_MAX_ROWS) {
    gfx->setTextColor(COL_DIM);
    gfx->setTextSize(1);
    int ry = CONTENT_Y + 14 + LIST_MAX_ROWS * LIST_ROW_H;
    gfx->setCursor(4, ry);
    char buf[32];
    snprintf(buf, sizeof(buf), "  + %d more outside view", totalVisible - LIST_MAX_ROWS);
    gfx->print(buf);
  }
}

// ---------------------------------------------------------------------------
// Aircraft detail overlay (called over the list after row tap)
// ---------------------------------------------------------------------------
static void drawDetail(int idx) {
  if (idx < 0 || idx >= fc_flight_count) return;
  const FlightData &f = fc_flights[idx];
  uint16_t col = acColor(f);

  // Overlay panel — bottom portion of content area
  int py = CONTENT_Y + CONTENT_H - 76;
  gfx->fillRect(0, py, 320, 76, 0x000A);  // near-black blue tint
  gfx->drawFastHLine(0, py, 320, col);

  char buf[72];
  gfx->setTextColor(col);
  gfx->setTextSize(2);
  gfx->setCursor(4, py + 4);
  gfx->print(f.callsign);

  // Airline name + aircraft type
  gfx->setTextColor(COL_DIM);
  gfx->setTextSize(1);
  gfx->setCursor(4, py + 24);
  {
    const AirlineEntry *airline = airlineLookup(f.callsign);
    bool hasType  = f.ac_type[0]  != '\0';
    bool hasMaker = f.ac_maker[0] != '\0';
    buf[0] = '\0';
    if (airline) {
      bool hasCs = airline->callsign[0] != '\0';
      if (hasCs && hasType)
        snprintf(buf, sizeof(buf), "%s (%s) %s", airline->name, airline->callsign, f.ac_type);
      else if (hasCs)
        snprintf(buf, sizeof(buf), "%s (%s)", airline->name, airline->callsign);
      else if (hasType)
        snprintf(buf, sizeof(buf), "%s  %s", airline->name, f.ac_type);
      else
        strncpy(buf, airline->name, sizeof(buf) - 1);
    } else if (hasType && hasMaker)
      snprintf(buf, sizeof(buf), "%s %s", f.ac_maker, f.ac_type);
    else if (hasType)
      strncpy(buf, f.ac_type, sizeof(buf) - 1);
    if (buf[0]) gfx->print(buf);
  }

  // Altitude + speed + vertical trend
  gfx->setTextColor(RGB565_WHITE);
  gfx->setCursor(4, py + 36);
  if (f.on_ground) {
    gfx->print("ON GROUND");
  } else if (!isnan(f.alt_m)) {
    snprintf(buf, sizeof(buf), "%.0fft  %.0fkn", mToFt(f.alt_m), msToKts(f.vel_ms));
    gfx->print(buf);
    if (!isnan(f.vert_ms)) {
      if (f.vert_ms >= 2.0f)
        drawArrowVert(gfx->getCursorX() + 6, py + 39, true,  RGB565_WHITE);
      else if (f.vert_ms <= -2.0f)
        drawArrowVert(gfx->getCursorX() + 6, py + 39, false, RGB565_WHITE);
    }
  }

  // Distance + heading
  gfx->setCursor(4, py + 48);
  snprintf(buf, sizeof(buf), "%.0f%s  %s  hdg %.0f%c",
           fc_use_miles ? f.dist_km * 0.621371f : f.dist_km,
           fc_use_miles ? "mi" : "km",
           fc_compass(f.bearing), f.track, 248);
  gfx->print(buf);

  // Dismiss hint
  gfx->setTextColor(0x4208);
  gfx->setCursor(4, py + 62);
  gfx->print("tap to dismiss");
}

// ---------------------------------------------------------------------------
// Settings overlay
// ---------------------------------------------------------------------------
static void drawConfBtn(int x, int y, int w, int h,
                        const char *label, bool selected) {
  uint16_t border = selected ? COL_TITLE  : (uint16_t)0x39E7;  // cyan : mid-gray
  uint16_t text   = selected ? COL_TITLE  : (uint16_t)0xFFFF;  // cyan : white
  uint16_t fill   = selected ? (uint16_t)0x0841 : (uint16_t)0x0000;
  gfx->fillRect(x, y, w, h, fill);
  gfx->drawRect(x, y, w, h, border);
  int tw = strlen(label) * 6;
  gfx->setTextColor(text);
  gfx->setCursor(x + (w - tw) / 2, y + (h - 8) / 2);
  gfx->print(label);
}

// Category filter button: colour-coded, bright when shown, dim when hidden.
static void drawFilterBtn(int x, int y, int idx, bool shown) {
  uint16_t ac  = FILTER_COLORS[idx];
  uint16_t border = shown ? ac         : (uint16_t)0x4208;
  uint16_t text   = shown ? ac         : (uint16_t)0x4208;
  uint16_t fill   = shown ? (uint16_t)0x0841 : (uint16_t)0x0000;
  gfx->fillRect(x, y, CONF_FLT_BTN_W, CONF_ROW_H, fill);
  gfx->drawRect(x, y, CONF_FLT_BTN_W, CONF_ROW_H, border);
  int tw = strlen(FILTER_LABELS[idx]) * 6;
  gfx->setTextColor(text);
  gfx->setTextSize(1);
  gfx->setCursor(x + (CONF_FLT_BTN_W - tw) / 2, y + (CONF_ROW_H - 8) / 2);
  gfx->print(FILTER_LABELS[idx]);
}

// Repaints only the firmware row — called during OTA progress to avoid full-overlay flicker.
static void drawConfFwRow() {
  gfx->fillRect(CONF_IX, CONF_FW_ROW_Y, CONF_IW, CONF_FW_BTN_H, 0x0841);
  gfx->setTextSize(1);
  gfx->setTextColor(RGB565_WHITE);
  gfx->setCursor(CONF_IX, CONF_FW_ROW_Y + 6);
  gfx->print("Firmware:");

  // Status text
  char verBuf[28] = "";
  uint16_t verColor = COL_DIM;
  switch (ota_status) {
    case OTA_IDLE:
      strncpy(verBuf, FIRMWARE_VERSION_STR, sizeof(verBuf) - 1);
      break;
    case OTA_CHECKING:
      strncpy(verBuf, "Checking...", sizeof(verBuf) - 1);
      break;
    case OTA_UP_TO_DATE:
      strncpy(verBuf, "Up to date", sizeof(verBuf) - 1);
      verColor = COL_GREEN;
      break;
    case OTA_AVAILABLE:
      snprintf(verBuf, sizeof(verBuf), "%s available", ota_latest_tag);
      verColor = COL_GREEN;
      break;
    case OTA_DOWNLOADING:
      snprintf(verBuf, sizeof(verBuf), "Updating %d%%", (int)ota_progress);
      verColor = COL_ACCENT;
      break;
    case OTA_DONE: {
      int secs = ota_done_millis ? max(0, 5 - (int)((millis() - ota_done_millis) / 1000)) : 5;
      snprintf(verBuf, sizeof(verBuf), "Done! Restart in %d...", secs);
      verColor = COL_GREEN;
      break;
    }
    case OTA_ERROR:
      strncpy(verBuf, "Failed", sizeof(verBuf) - 1);
      verColor = RGB565_RED;
      break;
  }
  gfx->setTextColor(verColor);
  gfx->setCursor(CONF_IX + 58, CONF_FW_ROW_Y + 6);
  gfx->print(verBuf);

  // Button or progress bar on the right
  if (ota_status == OTA_DOWNLOADING) {
    gfx->drawRect(CONF_FW_BTN_X, CONF_FW_ROW_Y, CONF_FW_BTN_W, CONF_FW_BTN_H, 0x39E7);
    int filled = (int)((long)CONF_FW_BTN_W * ota_progress / 100);
    if (filled > 2) gfx->fillRect(CONF_FW_BTN_X + 1, CONF_FW_ROW_Y + 1,
                                   filled - 2, CONF_FW_BTN_H - 2, COL_TITLE);
  } else if (ota_status != OTA_DONE) {
    const char *btnLbl  = (ota_status == OTA_AVAILABLE) ? "UPDATE" :
                          (ota_status == OTA_ERROR)     ? "RETRY"  : "CHECK";
    bool btnActive = (ota_status == OTA_AVAILABLE);
    bool btnDim    = (ota_status == OTA_CHECKING);
    uint16_t border = btnActive ? COL_TITLE : (uint16_t)(btnDim ? 0x2104 : 0x39E7);
    uint16_t text   = btnActive ? COL_TITLE : (uint16_t)(btnDim ? COL_DIM : 0xFFFF);
    uint16_t fill   = btnActive ? (uint16_t)0x0841 : (uint16_t)0x0000;
    gfx->fillRect(CONF_FW_BTN_X, CONF_FW_ROW_Y, CONF_FW_BTN_W, CONF_FW_BTN_H, fill);
    gfx->drawRect(CONF_FW_BTN_X, CONF_FW_ROW_Y, CONF_FW_BTN_W, CONF_FW_BTN_H, border);
    int tw = strlen(btnLbl) * 6;
    gfx->setTextColor(text);
    gfx->setCursor(CONF_FW_BTN_X + (CONF_FW_BTN_W - tw) / 2,
                   CONF_FW_ROW_Y + (CONF_FW_BTN_H - 8) / 2);
    gfx->print(btnLbl);
  }
}

static void drawConf() {
  // Overlay box
  gfx->fillRect(CONF_X, CONF_Y, CONF_W, CONF_H, 0x0841);
  gfx->drawRect(CONF_X, CONF_Y, CONF_W, CONF_H, COL_TITLE);

  // Title bar — asterisk indicates unsaved changes
  int titleDivY = CONF_Y + 19;
  gfx->fillRect(CONF_X + 1, CONF_Y + 1, CONF_W - 2, 18, 0x2104);
  gfx->drawFastHLine(CONF_X, titleDivY, CONF_W, COL_TITLE);
  gfx->setTextColor(COL_TITLE);
  gfx->setTextSize(1);
  const char *title = conf_dirty ? "* SETTINGS" : "  SETTINGS";
  gfx->setCursor(CONF_X + (CONF_W - (int)strlen(title) * 6) / 2, CONF_Y + 6);
  gfx->print(title);

  // ── Row 1: Scan Radius ──
  gfx->setTextColor(RGB565_WHITE);
  gfx->setTextSize(1);
  gfx->setCursor(CONF_IX, CONF_RAD_BTN_Y + (CONF_ROW_H - 8) / 2);
  gfx->print("Radius:");

  int presetKm[3];
  char presetLbl[3][8];
  if (conf_pending_miles) {
    int miVals[3] = {15, 30, 60};
    for (int i = 0; i < 3; i++) {
      presetKm[i] = (int)(miVals[i] * 1.60934f + 0.5f);
      snprintf(presetLbl[i], sizeof(presetLbl[i]), "%dmi", miVals[i]);
    }
  } else {
    int kmVals[3] = {25, 50, 100};
    for (int i = 0; i < 3; i++) {
      presetKm[i] = kmVals[i];
      snprintf(presetLbl[i], sizeof(presetLbl[i]), "%dkm", kmVals[i]);
    }
  }
  for (int i = 0; i < 3; i++) {
    int bx = CONF_BTN_X0 + i * (CONF_RAD_BTN_W + 5);
    drawConfBtn(bx, CONF_RAD_BTN_Y, CONF_RAD_BTN_W, CONF_RAD_BTN_H,
                presetLbl[i], conf_pending_radius == presetKm[i]);
  }

  // ── Row 2: Distance Units ──
  gfx->setTextColor(RGB565_WHITE);
  gfx->setCursor(CONF_IX, CONF_UNI_BTN_Y + (CONF_ROW_H - 8) / 2);
  gfx->print("Units:");
  drawConfBtn(CONF_UNI_KM_X, CONF_UNI_BTN_Y, CONF_UNI_BTN_W, CONF_UNI_BTN_H,
              "km", !conf_pending_miles);
  drawConfBtn(CONF_UNI_MI_X, CONF_UNI_BTN_Y, CONF_UNI_BTN_W, CONF_UNI_BTN_H,
              "mi", conf_pending_miles);

  // ── Row 3: Filter categories ──
  gfx->setTextColor(RGB565_WHITE);
  gfx->setCursor(CONF_IX, CONF_FLT_ROW_Y + (CONF_ROW_H - 8) / 2);
  gfx->print("Filter:");
  for (int i = 0; i < 5; i++) {
    int bx = CONF_BTN_X0 + i * (CONF_FLT_BTN_W + 3);
    drawFilterBtn(bx, CONF_FLT_ROW_Y, i, (conf_pending_filter & FILTER_BITS[i]) != 0);
  }

  // ── Row 4: Callsign Labels ──
  gfx->setTextColor(RGB565_WHITE);
  gfx->setCursor(CONF_IX, CONF_LBL_ROW_Y + (CONF_ROW_H - 8) / 2);
  gfx->print("Labels:");
  drawConfBtn(CONF_LBL_BTN_X, CONF_LBL_ROW_Y, CONF_LBL_BTN_W, CONF_ROW_H,
              conf_pending_labels ? "ON" : "OFF", conf_pending_labels);

  // ── Row 5: Location selector ──
  gfx->fillRect(CONF_IX, CONF_LOC_ROW_Y, CONF_IW, CONF_LOC_ROW_H, 0x0000);
  gfx->setTextColor(RGB565_WHITE);
  gfx->setCursor(CONF_IX, CONF_LOC_ROW_Y + (CONF_LOC_ROW_H - 8) / 2);
  gfx->print("Location:");
  drawConfBtn(CONF_LOC_PREV_X, CONF_LOC_ROW_Y, CONF_LOC_BTN_W, CONF_LOC_ROW_H, "<", false);
  drawConfBtn(CONF_LOC_NEXT_X, CONF_LOC_ROW_Y, CONF_LOC_BTN_W, CONF_LOC_ROW_H, ">", false);
  {
    const char *lname = fc_locations[conf_pending_loc].name;
    int nw = strlen(lname) * 6;
    int nameX = CONF_LOC_PREV_X + CONF_LOC_BTN_W +
                (CONF_LOC_NEXT_X - CONF_LOC_PREV_X - CONF_LOC_BTN_W - nw) / 2;
    gfx->setTextColor(conf_pending_loc != fc_active_loc ? COL_ACCENT : COL_TITLE);
    gfx->setCursor(nameX, CONF_LOC_ROW_Y + (CONF_LOC_ROW_H - 8) / 2);
    gfx->print(lname);
  }

  // ── Row 6: Firmware / OTA ──
  drawConfFwRow();

  // ── Bottom divider + action buttons ──
  gfx->drawFastHLine(CONF_X, CONF_ACT_BTN_Y - 4, CONF_W, COL_TITLE);
  drawConfBtn(CONF_CANCEL_X, CONF_ACT_BTN_Y, CONF_ACT_BTN_W, CONF_ACT_BTN_H,
              "CANCEL", false);
  drawConfBtn(CONF_SAVE_X, CONF_ACT_BTN_Y, CONF_ACT_BTN_W, CONF_ACT_BTN_H,
              "SAVE", conf_dirty);
}

static void redraw();  // forward declaration

// Snap radius_km to the nearest preset for the given unit system
static int snapToPreset(int radius_km, bool use_miles) {
  int km[3];
  if (use_miles) {
    int mi[3] = {15, 30, 60};
    for (int i = 0; i < 3; i++) km[i] = (int)(mi[i] * 1.60934f + 0.5f);
  } else {
    km[0] = 25; km[1] = 50; km[2] = 100;
  }
  int best = km[0], bestD = abs(radius_km - km[0]);
  for (int i = 1; i < 3; i++) {
    int d = abs(radius_km - km[i]);
    if (d < bestD) { bestD = d; best = km[i]; }
  }
  return best;
}

static void confOpen() {
  conf_pending_radius = fc_radius_km;
  conf_pending_filter = fc_filter_mask;
  conf_pending_labels = fc_show_labels;
  conf_pending_miles  = fc_use_miles;
  conf_pending_loc    = fc_active_loc;
  conf_dirty          = false;
  conf_open           = true;
  drawFooter();
  drawConf();
}

static void confClose() {
  conf_open = false;
  redraw();   // repaint underlying mode cleanly
}

static void confSave() {
  bool locationChanged = (conf_pending_loc != fc_active_loc);
  bool gndChanged      = ((conf_pending_filter ^ fc_filter_mask) & FILTER_GND) != 0;
  bool needsFetch      = (conf_pending_radius > fc_radius_km) ||
                         gndChanged ||
                         locationChanged;
  bool radiusShrank    = (!locationChanged && conf_pending_radius < fc_radius_km);

  fc_radius_km   = conf_pending_radius;
  fc_filter_mask = conf_pending_filter;
  fc_show_labels = conf_pending_labels;
  fc_use_miles   = conf_pending_miles;

  Preferences prefs;
  prefs.begin("flightcyd", false);
  prefs.putInt  ("radius",   fc_radius_km);
  prefs.putUChar("filter",   fc_filter_mask);
  prefs.putBool ("show_lbl", fc_show_labels);
  prefs.putBool ("miles",    fc_use_miles);
  if (locationChanged) prefs.putInt("loc_idx", conf_pending_loc);
  prefs.end();

  if (locationChanged) {
    saveStats();              // flush outgoing location before switching
    fc_active_loc = conf_pending_loc;
    fcApplyLocation(fc_active_loc);
    setStatsLocation(fc_active_loc);
    clearStats();             // not resetStats() — that would wipe the incoming location
    loadStats();
    Serial.printf("[Conf] Switched to location %d: %s\n",
                  fc_active_loc, fc_locations[fc_active_loc].name);
  }

  conf_dirty = false;
  if (needsFetch) {
    fc_last_attempt = 0;
  } else if (radiusShrank) {
    int n = 0;
    for (int i = 0; i < fc_flight_count; i++)
      if (fc_flights[i].dist_km <= fc_radius_km) fc_flights[n++] = fc_flights[i];
    fc_flight_count = n;
    for (int j = 0; j < MAX_FLIGHTS; j++) {
      if (!g_trails[j].icao[0]) continue;
      bool found = false;
      for (int k = 0; k < fc_flight_count && !found; k++)
        if (strcmp(fc_flights[k].icao, g_trails[j].icao) == 0) found = true;
      if (!found) { g_trails[j].icao[0] = '\0'; g_trails[j].n = 0; g_trails[j].age = 0; }
    }
  }
  confClose();
}

// ---------------------------------------------------------------------------
// Full redraw of current mode
// ---------------------------------------------------------------------------
static void redraw() {
  drawHeader();
  if      (fc_mode == MODE_RADAR) drawRadar();
  else if (fc_mode == MODE_STATS) drawStats();
  else                            drawList();
  drawFooter();
  if (fc_mode == MODE_LIST && fc_detail_idx >= 0) drawDetail(fc_detail_idx);
  if (conf_open) drawConf();
}

// ---------------------------------------------------------------------------
// Fetch — runs on core 0 so loop() on core 1 stays responsive
// ---------------------------------------------------------------------------
static void fetchTaskFn(void *) {
  float uLat = atof(fc_lat);
  float uLon = atof(fc_lon);
  fc_fetch_ok = openSkyFetch(uLat, uLon, (float)fc_radius_km,
                              fc_client_id, fc_client_secret,
                              !(fc_filter_mask & FILTER_GND));
  __sync_synchronize();   // parse buffer writes visible before core 1 sees fc_fetch_done
  fc_fetch_done = true;
  fc_fetching   = false;
  vTaskDelete(NULL);
}

// ---------------------------------------------------------------------------
// Touch handler
// ---------------------------------------------------------------------------
static void handleTouch(int tx, int ty) {
  int footerY      = 240 - FOOTER_H;
  int footerTouchY = footerY - 16;  // extend tap zone upward

  // ── Settings overlay is open: all taps handled here ──
  if (conf_open) {
    // Action buttons (CANCEL / SAVE)
    if (ty >= CONF_ACT_BTN_Y && ty < CONF_ACT_BTN_Y + CONF_ACT_BTN_H) {
      if (tx >= CONF_CANCEL_X && tx < CONF_CANCEL_X + CONF_ACT_BTN_W) {
        confClose();
        return;
      }
      if (tx >= CONF_SAVE_X && tx < CONF_SAVE_X + CONF_ACT_BTN_W) {
        confSave();
        return;
      }
    }

    // Radius preset buttons
    if (ty >= CONF_RAD_BTN_Y && ty < CONF_RAD_BTN_Y + CONF_RAD_BTN_H) {
      int presetKm[3];
      if (conf_pending_miles) {
        int miVals[3] = {15, 30, 60};
        for (int i = 0; i < 3; i++)
          presetKm[i] = (int)(miVals[i] * 1.60934f + 0.5f);
      } else {
        int kmVals[3] = {25, 50, 100};
        for (int i = 0; i < 3; i++) presetKm[i] = kmVals[i];
      }
      for (int i = 0; i < 3; i++) {
        int bx = CONF_BTN_X0 + i * (CONF_RAD_BTN_W + 5);
        if (tx >= bx && tx < bx + CONF_RAD_BTN_W) {
          if (conf_pending_radius != presetKm[i]) {
            conf_pending_radius = presetKm[i];
            conf_dirty = (conf_pending_radius != fc_radius_km ||
                          conf_pending_filter != fc_filter_mask ||
                          conf_pending_labels != fc_show_labels ||
                          conf_pending_miles  != fc_use_miles   ||
                          conf_pending_loc    != fc_active_loc);
            drawConf();
          }
          return;
        }
      }
    }

    // Distance Units buttons
    if (ty >= CONF_UNI_BTN_Y && ty < CONF_UNI_BTN_Y + CONF_UNI_BTN_H) {
      bool newMiles = conf_pending_miles;
      if (tx >= CONF_UNI_KM_X && tx < CONF_UNI_KM_X + CONF_UNI_BTN_W) newMiles = false;
      if (tx >= CONF_UNI_MI_X && tx < CONF_UNI_MI_X + CONF_UNI_BTN_W) newMiles = true;
      if (newMiles != conf_pending_miles) {
        conf_pending_miles  = newMiles;
        conf_pending_radius = snapToPreset(conf_pending_radius, conf_pending_miles);
        conf_dirty = (conf_pending_radius != fc_radius_km ||
                      conf_pending_filter != fc_filter_mask ||
                      conf_pending_labels != fc_show_labels ||
                      conf_pending_miles  != fc_use_miles   ||
                      conf_pending_loc    != fc_active_loc);
        drawConf();
      }
      return;
    }

    // Filter category buttons
    if (ty >= CONF_FLT_ROW_Y && ty < CONF_FLT_ROW_Y + CONF_ROW_H) {
      for (int i = 0; i < 5; i++) {
        int bx = CONF_BTN_X0 + i * (CONF_FLT_BTN_W + 3);
        if (tx >= bx && tx < bx + CONF_FLT_BTN_W) {
          conf_pending_filter ^= FILTER_BITS[i];
          conf_dirty = (conf_pending_radius != fc_radius_km ||
                        conf_pending_filter != fc_filter_mask ||
                        conf_pending_labels != fc_show_labels ||
                        conf_pending_miles  != fc_use_miles   ||
                        conf_pending_loc    != fc_active_loc);
          drawConf();
          return;
        }
      }
      return;
    }

    // Labels toggle
    if (ty >= CONF_LBL_ROW_Y && ty < CONF_LBL_ROW_Y + CONF_ROW_H &&
        tx >= CONF_LBL_BTN_X && tx < CONF_LBL_BTN_X + CONF_LBL_BTN_W) {
      conf_pending_labels = !conf_pending_labels;
      conf_dirty = (conf_pending_radius != fc_radius_km ||
                    conf_pending_filter != fc_filter_mask ||
                    conf_pending_labels != fc_show_labels ||
                    conf_pending_miles  != fc_use_miles   ||
                    conf_pending_loc    != fc_active_loc);
      drawConf();
      return;
    }

    // Location prev/next
    if (ty >= CONF_LOC_ROW_Y && ty < CONF_LOC_ROW_Y + CONF_LOC_ROW_H && fc_loc_count > 1) {
      int newLoc = conf_pending_loc;
      if (tx >= CONF_LOC_PREV_X && tx < CONF_LOC_PREV_X + CONF_LOC_BTN_W)
        newLoc = (conf_pending_loc - 1 + fc_loc_count) % fc_loc_count;
      else if (tx >= CONF_LOC_NEXT_X && tx < CONF_LOC_NEXT_X + CONF_LOC_BTN_W)
        newLoc = (conf_pending_loc + 1) % fc_loc_count;
      if (newLoc != conf_pending_loc) {
        conf_pending_loc = newLoc;
        conf_dirty = (conf_pending_radius != fc_radius_km ||
                      conf_pending_filter != fc_filter_mask ||
                      conf_pending_labels != fc_show_labels ||
                      conf_pending_miles  != fc_use_miles   ||
                      conf_pending_loc    != fc_active_loc);
        drawConf();
      }
      return;
    }

    // OTA firmware button
    if (tx >= CONF_FW_BTN_X && tx < CONF_FW_BTN_X + CONF_FW_BTN_W &&
        ty >= CONF_FW_ROW_Y && ty < CONF_FW_ROW_Y + CONF_FW_BTN_H) {
      if (ota_status == OTA_AVAILABLE) {
        otaUpdate();
      } else if (ota_status != OTA_CHECKING && ota_status != OTA_DOWNLOADING) {
        ota_done_millis = 0;
        if (!fc_fetching && !statsTypesFetchBusy()) {
          otaCheck();
        } else {
          ota_check_pending = true;
        }
      }
      drawConf();
      return;
    }

    // Tap outside overlay = cancel
    if (tx < CONF_X || tx >= CONF_X + CONF_W ||
        ty < CONF_Y || ty >= CONF_Y + CONF_H) {
      confClose();
    }
    return;
  }

  // ── Footer: switch modes or open settings ──
  if (ty >= footerTouchY) {
    if (tx >= 265) {
      confOpen();
      return;
    }
    int newMode = (tx < 95) ? MODE_RADAR : (tx < 190) ? MODE_STATS : MODE_LIST;
    if (newMode != fc_mode) {
      fc_mode       = newMode;
      fc_detail_idx = -1;
      if (fc_mode == MODE_STATS) stats_fetching_types = true;
      redraw();
    }
    return;
  }

  // LIST mode: tap inside the overlay to dismiss it
  if (fc_mode == MODE_LIST && fc_detail_idx >= 0 && ty >= CONTENT_Y + CONTENT_H - 76) {
    fc_detail_idx = -1;
    drawList();
    drawFooter();
    return;
  }

  // LIST mode: tap a row to show/dismiss detail
  if (fc_mode == MODE_LIST && ty >= CONTENT_Y + 14) {
    int rowIdx = (ty - (CONTENT_Y + 14)) / LIST_ROW_H;
    if (rowIdx >= 0 && rowIdx < list_visible_rows) {
      int dataIdx = list_data_idx[rowIdx];
      fc_detail_idx = (fc_detail_idx == dataIdx) ? -1 : dataIdx;
      drawList();
      drawFooter();
      if (fc_detail_idx >= 0) {
        drawDetail(fc_detail_idx);
        bool updated = adsbdbFetchType(fc_flights[fc_detail_idx]);
        if (updated) drawDetail(fc_detail_idx);
      }
    }
  }
}

static void runSetupPortal() {
  fcInitPortal();
  while (!portalDone) { fcRunPortal(); delay(5); }
  fcClosePortal();
  gfx->invertDisplay(fc_invert_display);  // apply if changed during portal
}

// ---------------------------------------------------------------------------
// setup()
// ---------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  Serial.println("FlightRadarCYD - Live Aircraft Radar");

  // Load saved settings before display init so inversion is known
  fcLoadSettings();

  // Display init
  if (!gfx->begin()) Serial.println("gfx->begin() failed!");
  gfx->invertDisplay(fc_invert_display);
  gfx->fillScreen(RGB565_BLACK);
  pinMode(GFX_BL, OUTPUT);
  digitalWrite(GFX_BL, HIGH);

  // BOOT button (GPIO 0, active LOW)
  pinMode(0, INPUT_PULLUP);

  // Touch init
  touchSPI.begin(XPT2046_CLK, XPT2046_MISO, XPT2046_MOSI, XPT2046_CS);
  ts.begin(touchSPI);
  ts.setRotation(1);

  // Mount LittleFS early — needed so portal can read/write locations.json
  LittleFS.begin(true);

  // Load locations (migrates from NVS lat/lon if no locations.json yet)
  fcLoadLocations();

  bool showPortal = !fc_has_settings;

  if (!showPortal) {
    showStatus("Hold BOOT to change settings...");
    for (int i = 0; i < 30 && !showPortal; i++) {
      if (digitalRead(0) == LOW) showPortal = true;
      delay(100);
    }
  }

  if (showPortal) runSetupPortal();

  // Connect WiFi. Never give up: after a power cut the router is often still
  // booting when we come up. Pressing BOOT while retrying opens the portal.
  gfx->fillScreen(RGB565_BLACK);
  WiFi.mode(WIFI_STA);
  WiFi.begin(fc_wifi_ssid, fc_wifi_pass);
  int dots = 0;
  unsigned long wStart = millis();
  unsigned long attemptStart = wStart;
  bool retrying = false;
  while (WiFi.status() != WL_CONNECTED) {
    if (millis() - attemptStart > 30000) {
      Serial.printf("[WiFi] No connection to \"%s\" after %lums, retrying\n",
                    fc_wifi_ssid, millis() - wStart);
      retrying = true;
      WiFi.disconnect();
      WiFi.begin(fc_wifi_ssid, fc_wifi_pass);
      attemptStart = millis();
    }
    if (retrying && digitalRead(0) == LOW) {
      runSetupPortal();
      gfx->fillScreen(RGB565_BLACK);
      WiFi.mode(WIFI_STA);
      WiFi.begin(fc_wifi_ssid, fc_wifi_pass);
      attemptStart = millis();
      retrying = false;
    }
    delay(500);
    char msg[48];
    if (retrying)
      snprintf(msg, sizeof(msg), "No WiFi, retrying%.*s BOOT=setup", (dots % 4) + 1, "....");
    else
      snprintf(msg, sizeof(msg), "Connecting to WiFi%.*s", (dots % 4) + 1, "....");
    showStatus(msg);
    dots++;
  }
  Serial.printf("[WiFi] Connected in %lums\n", millis() - wStart);
  showStatus("WiFi connected!");
  showStatus("Loading airline data...");
  airlinesLoad();

  // NTP — gmtOffset/daylightOffset left 0; POSIX TZ string drives local time
  configTime(0, 0, "pool.ntp.org", "time.nist.gov");
  setenv("TZ", fc_tz_posix, 1);
  tzset();
  {
    struct tm t;
    int tries = 0;
    unsigned long ntpStart = millis();
    while (!getLocalTime(&t, 0) && tries++ < 20) delay(500);  // up to 10s for NTP
    if (getLocalTime(&t, 0)) { Serial.printf("[NTP] Synced in %lums\n", millis() - ntpStart); fc_ntp_synced = true; }
    else                       Serial.printf("[NTP] Failed after %lums — will retry\n", millis() - ntpStart);
  }
  setStatsLocation(fc_active_loc);
  loadStats();

  // Draw initial shell so display isn't blank while waiting
  drawHeader();
  if      (fc_mode == MODE_RADAR) drawRadar();
  else if (fc_mode == MODE_STATS) drawStats();
  else                            drawList();
  drawFooter();
}

// ---------------------------------------------------------------------------
// loop()
// ---------------------------------------------------------------------------
void loop() {

  // BOOT button: short-press cycles modes, long-press (≥1s) toggles settings
  if (digitalRead(0) == LOW) {
    delay(50);
    if (digitalRead(0) == LOW) {
      unsigned long pressStart = millis();
      while (digitalRead(0) == LOW) delay(10);
      if (millis() - pressStart >= 1000) {
        if (conf_open) confClose();
        else           confOpen();
      } else if (!conf_open) {
        fc_mode = (fc_mode + 1) % 3;
        fc_detail_idx = -1;
        if (fc_mode == MODE_STATS) stats_fetching_types = true;
        redraw();
      }
    }
  }

  // OTA: 5-second countdown then restart
  if (ota_status == OTA_DONE) {
    if (ota_done_millis == 0) ota_done_millis = millis();
    static unsigned long lastOtaRedraw = 0;
    if (millis() - lastOtaRedraw > 500) {
      lastOtaRedraw = millis();
      if (conf_open) {
        drawConfFwRow();
      } else {
        // Full-screen countdown if overlay was closed
        int secs = max(0, 5 - (int)((millis() - ota_done_millis) / 1000));
        char buf[32];
        snprintf(buf, sizeof(buf), "Restarting in %d...", secs);
        showStatus(buf);
      }
    }
    if (millis() - ota_done_millis >= 5000) {
      saveStats();
      ESP.restart();
    }
  }

  // Redraw only the firmware row while OTA check/download is in progress
  if (conf_open && (ota_status == OTA_CHECKING || ota_status == OTA_DOWNLOADING)) {
    static unsigned long lastOtaRedraw = 0;
    if (millis() - lastOtaRedraw > 400) {
      lastOtaRedraw = millis();
      drawConfFwRow();
    }
  }
  // Redraw firmware row once when OTA status changes (catches the CHECKING→UP_TO_DATE transition)
  {
    static OtaStatus prevOtaStatus = OTA_IDLE;
    if (ota_status != prevOtaStatus) {
      prevOtaStatus = ota_status;
      if (conf_open) drawConfFwRow();
    }
  }

  // Deferred NTP sync detection (fires once if boot sync failed but clock later became valid)
  if (!fc_ntp_synced && time(nullptr) > 1700000000UL) {
    fc_ntp_synced = true;
    struct tm t2; time_t now2 = time(nullptr); gmtime_r(&now2, &t2);
    Serial.printf("[NTP] Clock synced (deferred): %04d-%02d-%02d %02d:%02dZ\n",
                  t2.tm_year + 1900, t2.tm_mon + 1, t2.tm_mday, t2.tm_hour, t2.tm_min);
  }

  // Post-fetch: runs on core 1 (display-safe) — must check before starting a new fetch
  if (fc_fetch_done) {
    fc_fetch_done = false;
    // On failure the previous list stays up; the header shows the error and age.
    if (fc_fetch_ok) openSkyCommit();
    updateStats(fc_fetch_ok);
    fc_last_attempt = millis();
    if (fc_fetch_ok) {
      fc_last_fetch = millis();
      // Category breakdown of what was fetched and what the display filter shows
      int cnt[5] = {};
      float thr_m = 3048.0f + fc_elevation_ft * 0.3048f;
      for (int i = 0; i < fc_flight_count; i++) {
        const FlightData &f = fc_flights[i];
        uint8_t cat;
        if (f.on_ground)                                   cat = FILTER_GND;
        else if (!isnan(f.alt_m) && f.alt_m > thr_m)     cat = FILTER_HI;
        else if (!isnan(f.vert_ms) && f.vert_ms >=  2.0f) cat = FILTER_CLB;
        else if (!isnan(f.vert_ms) && f.vert_ms <= -2.0f) cat = FILTER_DSC;
        else                                               cat = FILTER_LO;
        for (int j = 0; j < 5; j++)
          if (FILTER_BITS[j] == cat) { cnt[j]++; break; }
      }
      int shown = 0;
      for (int j = 0; j < 5; j++)
        if (fc_filter_mask & FILTER_BITS[j]) shown += cnt[j];
      Serial.printf("[Radar] shown=%d  fetched=%d  gnd_skip=%d — gnd=%d clb=%d dsc=%d hi=%d lo=%d\n",
                    shown, fc_flight_count, fc_hidden_ground,
                    cnt[0], cnt[1], cnt[2], cnt[3], cnt[4]);
    }
    fc_detail_idx = -1;
    redraw();
    if (fc_fetch_ok && authActive()) updateTrails();
  }

  // Kick off background fetch when due
  unsigned long fetchInterval = authActive() ? OPENSKY_INTERVAL_AUTH : OPENSKY_INTERVAL_ANON;
  // Don't start while type fetch is running: both tasks pin to core 0, concurrent TLS starves both.
  // Start a deferred OTA check now that the network is free
  if (ota_check_pending && !fc_fetching && !statsTypesFetchBusy()) {
    ota_check_pending = false;
    otaCheck();
    if (conf_open) drawConf();
  }

  if (!fc_fetching && !statsTypesFetchBusy() &&
      ota_status != OTA_CHECKING && ota_status != OTA_DOWNLOADING &&
      (fc_last_attempt == 0 || (millis() - fc_last_attempt) > fetchInterval)) {
    if (WiFi.status() != WL_CONNECTED) {
      if (fc_wifi_connected) {
        fc_wifi_connected = false;
        stats_fetch_fail_count++;
        Serial.printf("[WiFi] Connection lost, reconnecting...\n");
        redraw();
      }
      WiFi.reconnect();
      fc_last_attempt = millis();
      return;
    }
    if (!fc_wifi_connected) {
      fc_wifi_connected = true;
      Serial.printf("[WiFi] Reconnected\n");
    }
    fc_fetching   = true;
    fc_fetch_done = false;
    drawHeader();
    xTaskCreatePinnedToCore(fetchTaskFn, "fetch", 8192, NULL, 1, NULL, 0);
  }

  // Touch — shared read for both long-press and regular handlers
  {
    bool isTouching = ts.tirqTouched() && ts.touched();
    int tx = -1, ty = -1;
    if (isTouching) {
      TS_Point p = ts.getPoint();
      tx = map(p.x, 200, 3900, 0, gfx->width());
      ty = map(p.y, 240, 3900, 0, gfx->height());
      tx = constrain(tx, 0, gfx->width()  - 1);
      ty = constrain(ty, 0, gfx->height() - 1);
    }

    // Long-press STATS tab for 2s → reset stats for active location
    if (!isTouching) {
      stats_lp_armed = false;
      stats_lp_fired = false;
    } else {
      int footerLpY = 240 - FOOTER_H - 16;
      bool inStats  = !conf_open && ty >= footerLpY && tx >= 95 && tx < 190;
      if (inStats && !stats_lp_fired) {
        if (!stats_lp_armed) {
          stats_lp_armed = true;
          stats_lp_start = millis();
        } else if (millis() - stats_lp_start >= 2000) {
          stats_lp_fired = true;
          stats_lp_armed = false;
          setStatsLocation(fc_active_loc);
          resetStats();
          loadStats();
          if (fc_mode == MODE_STATS) { drawStats(); drawFooter(); }
          showStatus("Stats cleared.");
          lastTouchTime = millis();
        }
      } else if (!inStats) {
        stats_lp_armed = false;
      }
    }

    // Regular debounced touch
    if (isTouching && !stats_lp_fired && tx >= 0) {
      unsigned long now = millis();
      if (now - lastTouchTime > TOUCH_DEBOUNCE) {
        lastTouchTime = now;
        handleTouch(tx, ty);
      }
    }
  }

  // Background type lookup — start task when needed, redraw as types arrive.
  // Task runs on core 0; loop() on core 1 is never blocked.
  // Don't launch while fc_fetching: both tasks pin to core 0, so concurrent
  // TLS sessions starve each other and leave the OpenSky stream timed out.
  if (fc_mode == MODE_STATS && stats_fetching_types && !fc_fetching) {
    startTypesFetch();
    if (stats_type_arrived) {
      stats_type_arrived = false;
      if (!conf_open) {
        drawStats();
        drawFooter();
      }
    }
  }

  delay(10);
}
