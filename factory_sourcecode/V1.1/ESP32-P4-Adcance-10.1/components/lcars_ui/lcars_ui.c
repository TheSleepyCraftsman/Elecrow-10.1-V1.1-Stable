/*
 * lcars_ui.c - LCARS "Picard / Deep Space" operations console
 * 1024x600, LVGL 8.4, plain C. Shared verbatim by the ESP32-P4 firmware
 * and the desktop simulator. Platform access only through lcars_hal.h
 * (clock, battery, memory, backlight) and lcars_ha.h (Home Assistant
 * values and service calls). Tabs follow the HA "Overview" dashboard:
 * OPS (Home / Bridge Console), MESH (Z2M Diagnostics), HOLIDAY
 * (Holiday Ops), REPLICATOR (Replicator Bay), SYSTEM (panel + HA link).
 *
 * Layout (pixels):
 *   header  y   0..96   : bottom-left elbow + segmented bar, title, clock
 *   frame   y 102..600  : top-left elbow, 5 sidebar tab buttons,
 *                         bottom-left elbow with battery readout
 *   content x 176..1016, y 132..570  (840 x 438), one panel per tab
 */
#include "lcars_ui.h"
#include "lcars_ha.h"
#include "lcars_hal.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Live data is re-applied on every HA poll. LVGL invalidates a label on
 * every lv_label_set_text() even when the text is the same, and on this
 * panel repainting large areas every 2 s shows as flicker. Route all label
 * writes through these so unchanged text costs nothing.
 */
static void lbl_set(lv_obj_t *l, const char *s)
{
    const char *cur = lv_label_get_text(l);
    if (cur && strcmp(cur, s) == 0) return;
    lv_label_set_text(l, s);
}

static void lbl_fmt(lv_obj_t *l, const char *fmt, ...)
{
    char buf[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    lbl_set(l, buf);
}
#define lv_label_set_text(l, s) lbl_set((l), (s))
#define lv_label_set_text_fmt lbl_fmt

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------------------------ */
/* Fonts (Antonio Bold, SIL OFL 1.1, converted with lv_font_conv)      */
/* ------------------------------------------------------------------ */
LV_FONT_DECLARE(lcars_font_16)
LV_FONT_DECLARE(lcars_font_20)
LV_FONT_DECLARE(lcars_font_26)
LV_FONT_DECLARE(lcars_font_34)
LV_FONT_DECLARE(lcars_font_56)

#define F16 (&lcars_font_16)
#define F20 (&lcars_font_20)
#define F26 (&lcars_font_26)
#define F34 (&lcars_font_34)
#define F56 (&lcars_font_56)

/* ------------------------------------------------------------------ */
/* Palette                                                             */
/* ------------------------------------------------------------------ */
#define COL_BLACK   0x000000
#define COL_ORANGE  0xFF9900
#define COL_GOLD    0xFFBB44
#define COL_PEACH   0xFFCC99
#define COL_TAN     0xDDAA77
#define COL_LILAC   0xCC99CC
#define COL_PURPLE  0x9977CC
#define COL_VIOLET  0x9999FF
#define COL_SKY     0x66CCFF
#define COL_ICE     0x5588FF
#define COL_BLUE    0x2F5FD0   /* D-pad circle */
#define COL_AMBER   0xFFAA00   /* D-pad cross  */
#define COL_RED     0xFF4444
#define COL_GREEN   0x44CC88
#define COL_WHITE   0xFFF2DD
#define COL_TRACK   0x2A3142   /* gauge / bar tracks: slate, not brown */
#define COL_PANEL   0x0C101B   /* navy fill inside bays, lifts contrast */
#define COL_MUTED   0x2A3142   /* inactive halves blend toward this */
#define COL_PRESS   0xFFFFFF

/* Geometry */
#define SIDE_W      160
#define BAR_H       22
#define GAP         6
#define CONTENT_X   176
#define CONTENT_Y   132
#define CONTENT_W   840
#define CONTENT_H   438

/* ------------------------------------------------------------------ */
/* Themed-colour registry (lets Red Alert recolour everything)         */
/* ------------------------------------------------------------------ */
typedef enum { K_BG = 0, K_TEXT, K_ARC, K_ARC_MAIN, K_BAR, K_LINE, K_BORDER } kind_t;

typedef struct {
    lv_obj_t *obj;
    uint32_t col;
    uint8_t kind;
} themed_t;

#define MAX_THEMED 900
static themed_t s_themed[MAX_THEMED];
static int s_nthemed;
/* Alert condition, mirroring the LCARdS dashboard: every mode but green
 * recolours the console into its own ramp and flashes its banner. */
typedef struct {
    const char *key;        /* input_select option */
    const char *banner;
    uint32_t ramp[5];       /* by source luminance: >200, >150, >100, >50, rest */
    uint32_t banner_col;
    uint32_t flash_col;     /* elbow colour in the off phase */
} alert_def_t;

static const alert_def_t ALERTS[] = {
    { "red_alert",    "RED ALERT  //  ALL HANDS",
      { 0xFF7766, 0xFF4433, 0xCC2222, 0x881111, 0x330808 }, 0xFF4444, 0x550000 },
    { "yellow_alert", "YELLOW ALERT  //  STAND BY",
      { 0xFFE680, 0xFFCC33, 0xCC9900, 0x806000, 0x332600 }, 0xFFCC33, 0x4D3A00 },
    { "blue_alert",   "BLUE ALERT  //  LANDING PROTOCOL",
      { 0xAAD4FF, 0x5599FF, 0x2F5FD0, 0x1A3380, 0x0A1433 }, 0x66AAFF, 0x0D1A40 },
    { "gray_alert",   "GRAY ALERT  //  POWER CONSERVATION",
      { 0xEEEEEE, 0xBBBBBB, 0x888888, 0x555555, 0x222222 }, 0xCCCCCC, 0x333333 },
    { "black_alert",  "BLACK ALERT  //  SPORE DRIVE",
      { 0x8A8A8A, 0x666666, 0x444444, 0x2C2C2C, 0x161616 }, 0xFFFFFF, 0xFFFFFF },
};
#define ALERT_N ((int)(sizeof ALERTS / sizeof ALERTS[0]))
static const alert_def_t *s_alert;   /* NULL = green / normal */

static uint32_t alert_map(uint32_t c)
{
    if (c == COL_BLACK || !s_alert) return c;
    int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    int l = (r * 30 + g * 59 + b * 11) / 100;
    return s_alert->ramp[l > 200 ? 0 : l > 150 ? 1 : l > 100 ? 2 : l > 50 ? 3 : 4];
}

static void themed_apply(const themed_t *t)
{
    lv_color_t c = lv_color_hex(alert_map(t->col));
    switch (t->kind) {
    case K_BG:     lv_obj_set_style_bg_color(t->obj, c, 0); break;
    case K_TEXT:   lv_obj_set_style_text_color(t->obj, c, 0); break;
    case K_ARC:    lv_obj_set_style_arc_color(t->obj, c, LV_PART_INDICATOR); break;
    case K_ARC_MAIN: lv_obj_set_style_arc_color(t->obj, c, LV_PART_MAIN); break;
    case K_BAR:    lv_obj_set_style_bg_color(t->obj, c, LV_PART_INDICATOR); break;
    case K_LINE:   lv_obj_set_style_line_color(t->obj, c, 0); break;
    case K_BORDER: lv_obj_set_style_border_color(t->obj, c, 0); break;
    }
}

/* Register (or update) the themed colour of an object part. */
static void themed(lv_obj_t *o, uint32_t col, kind_t kind)
{
    for (int i = 0; i < s_nthemed; i++) {
        if (s_themed[i].obj == o && s_themed[i].kind == kind) {
            if (s_themed[i].col == col) return;   /* unchanged: no redraw */
            s_themed[i].col = col;
            themed_apply(&s_themed[i]);
            return;
        }
    }
    themed_t t = { o, col, (uint8_t)kind };
    if (s_nthemed < MAX_THEMED) s_themed[s_nthemed++] = t;
    themed_apply(&t);
}

static void themed_reapply(lv_obj_t *o)
{
    for (int i = 0; i < s_nthemed; i++)
        if (s_themed[i].obj == o) themed_apply(&s_themed[i]);
}

static void themed_reapply_all(void)
{
    for (int i = 0; i < s_nthemed; i++) themed_apply(&s_themed[i]);
}

/* Inactive version of a colour: 30% of it over muted slate, so OFF halves
 * and dim rings read as quiet but clean instead of muddy brown. */
static uint32_t dim(uint32_t c)
{
    uint32_t r = (((c >> 16) & 0xFF) * 30 + ((COL_MUTED >> 16) & 0xFF) * 70) / 100;
    uint32_t g = (((c >> 8) & 0xFF) * 30 + ((COL_MUTED >> 8) & 0xFF) * 70) / 100;
    uint32_t b = ((c & 0xFF) * 30 + (COL_MUTED & 0xFF) * 70) / 100;
    return (r << 16) | (g << 8) | b;
}

/* ------------------------------------------------------------------ */
/* Primitive helpers                                                   */
/* ------------------------------------------------------------------ */
static lv_obj_t *plain(lv_obj_t *p, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    return o;
}

static lv_obj_t *box(lv_obj_t *p, int x, int y, int w, int h, uint32_t col, int radius)
{
    lv_obj_t *o = plain(p, x, y, w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    themed(o, col, K_BG);
    return o;
}

static lv_obj_t *text(lv_obj_t *p, const char *s, const lv_font_t *f, uint32_t col)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_remove_style_all(l);
    lv_obj_set_style_text_font(l, f, 0);
    themed(l, col, K_TEXT);
    lv_label_set_text(l, s);
    return l;
}

static lv_obj_t *text_at(lv_obj_t *p, const char *s, const lv_font_t *f, uint32_t col, int x, int y)
{
    lv_obj_t *l = text(p, s, f, col);
    lv_obj_set_pos(l, x, y);
    return l;
}

/*
 * Elbow. bottom=false: "⌜" (bar on top, arm going down, outer curve
 * top-left). bottom=true: "⌞" (arm going up, bar at bottom).
 * Built from a clipped rounded rect with a black rounded cut-out.
 */
static lv_obj_t *elbow(lv_obj_t *p, int x, int y, int w, int h, int arm_w, int bar_h,
                       int r_out, int r_in, uint32_t col, bool bottom)
{
    lv_obj_t *c = plain(p, x, y, w, h);
    lv_obj_t *outer, *cut;
    if (!bottom) {
        outer = box(c, 0, 0, w + r_out, h + r_out, col, r_out);
        cut = box(c, arm_w, bar_h, w - arm_w + r_in, h - bar_h + r_in, COL_BLACK, r_in);
    } else {
        outer = box(c, 0, -r_out, w + r_out, h + r_out, col, r_out);
        cut = box(c, arm_w, -r_in, w - arm_w + r_in, h - bar_h + r_in, COL_BLACK, r_in);
    }
    (void)cut;
    lv_obj_set_user_data(c, outer);
    return c;
}

/* ---- Buttons ------------------------------------------------------ */
typedef enum { SH_SQ = 0, SH_PILL, SH_L, SH_R, SH_T, SH_B, SH_CIRCLE } shape_t;

/* Button = clickable clip container + coloured shape child + label. */
static void btn_press_cb(lv_event_t *e)
{
    lv_obj_t *c = lv_event_get_current_target(e);
    lv_obj_t *shape = lv_obj_get_child(c, 0);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        lv_obj_set_style_bg_color(shape, lv_color_hex(COL_PRESS), 0);
    } else {
        themed_reapply(shape);
    }
}

static lv_obj_t *button(lv_obj_t *p, int x, int y, int w, int h, uint32_t col, shape_t sh,
                        const char *label, const lv_font_t *f, lv_align_t align,
                        lv_event_cb_t cb, void *ud)
{
    lv_obj_t *c = plain(p, x, y, w, h);
    /* PRESS_LOCK (as lv_btn has): a finger that drifts off the edge while
     * pressed still counts as a click instead of "press lost". The extended
     * click area catches near misses just outside the drawn shape. */
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_set_ext_click_area(c, 6);
    switch (sh) {
    case SH_SQ:     box(c, 0, 0, w, h, col, 0); break;
    case SH_PILL:   box(c, 0, 0, w, h, col, LV_RADIUS_CIRCLE); break;
    case SH_CIRCLE: box(c, 0, 0, w, h, col, LV_RADIUS_CIRCLE); break;
    case SH_L:      box(c, 0, 0, w + h, h, col, h / 2); break;
    case SH_R:      box(c, -h, 0, w + h, h, col, h / 2); break;
    case SH_T:      box(c, 0, 0, w, h + w, col, w / 2); break;
    case SH_B:      box(c, 0, -w, w, h + w, col, w / 2); break;
    }
    if (label) {
        lv_obj_t *l = text(c, label, f ? f : F20, COL_BLACK);
        int px = (sh == SH_L || sh == SH_PILL) && align != LV_ALIGN_CENTER ? h / 2 : 8;
        int dx = 0, dy = 0;
        if (align == LV_ALIGN_BOTTOM_RIGHT) { dx = -(sh == SH_R || sh == SH_PILL ? h / 2 : 8); dy = -2; }
        else if (align == LV_ALIGN_BOTTOM_LEFT) { dx = px; dy = -2; }
        else if (align == LV_ALIGN_LEFT_MID) { dx = px; }
        else if (align == LV_ALIGN_RIGHT_MID) { dx = -(sh == SH_R || sh == SH_PILL ? h / 2 : 8); }
        lv_obj_align(l, align, dx, dy);
    }
    lv_obj_add_event_cb(c, btn_press_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(c, btn_press_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(c, btn_press_cb, LV_EVENT_PRESS_LOST, NULL);
    if (cb) lv_obj_add_event_cb(c, cb, LV_EVENT_CLICKED, ud);
    return c;
}

static void button_set_color(lv_obj_t *btn, uint32_t col)
{
    themed(lv_obj_get_child(btn, 0), col, K_BG);
}

static lv_obj_t *button_label(lv_obj_t *btn)
{
    return lv_obj_get_child(btn, 1);
}

/*
 * Bracketed bay: LCARS "[  ]" brackets with a title on the top-left
 * stub. Returns a transparent inner container for content
 * (x+22 .. x+w-22, y+16 .. y+h-12).
 */
static lv_obj_t *bay(lv_obj_t *p, int x, int y, int w, int h, uint32_t col, const char *title)
{
    const int t = 8, stub = 34;
    /* navy panel behind the content (not themed: stays navy in Red Alert) */
    lv_obj_t *fill = plain(p, x + t + 4, y + 4, w - 2 * t - 8, h - 8);
    lv_obj_set_style_bg_color(fill, lv_color_hex(COL_PANEL), 0);
    lv_obj_set_style_bg_opa(fill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(fill, 6, 0);
    box(p, x, y, t, h, col, 0);
    box(p, x, y, stub, t, col, t / 2);
    box(p, x, y + h - t, stub, t, col, t / 2);
    box(p, x + w - t, y, t, h, col, 0);
    box(p, x + w - stub, y, stub, t, col, t / 2);
    box(p, x + w - stub, y + h - t, stub, t, col, t / 2);
    if (title) {
        lv_obj_t *bg = plain(p, x + stub + 6, y - 8, 10, 24);
        lv_obj_set_width(bg, LV_SIZE_CONTENT);
        lv_obj_t *l = text(bg, title, F20, col);
        lv_obj_set_style_pad_hor(bg, 4, 0);
        (void)l;
    }
    return plain(p, x + 22, y + 18, w - 44, h - 30);
}

/* Arc gauge: 270° sweep, flat LCARS ends, value in the middle. */
typedef struct {
    lv_obj_t *arc;
    lv_obj_t *val;
} gauge_t;

static gauge_t gauge(lv_obj_t *p, int x, int y, int d, uint32_t col, const char *caption)
{
    gauge_t g;
    /* outer scale ring */
    lv_obj_t *ring = lv_arc_create(p);
    lv_obj_remove_style_all(ring);
    lv_obj_clear_flag(ring, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(ring, x, y);
    lv_obj_set_size(ring, d, d);
    lv_arc_set_bg_angles(ring, 135, 45);
    lv_arc_set_angles(ring, 135, 135);
    lv_obj_set_style_arc_width(ring, 3, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(ring, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(ring, false, LV_PART_MAIN);
    themed(ring, dim(col), K_ARC_MAIN);

    g.arc = lv_arc_create(p);
    lv_obj_remove_style_all(g.arc);
    lv_obj_clear_flag(g.arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(g.arc, x + 10, y + 10);
    lv_obj_set_size(g.arc, d - 20, d - 20);
    lv_arc_set_bg_angles(g.arc, 135, 45);
    lv_arc_set_range(g.arc, 0, 100);
    lv_arc_set_value(g.arc, 0);
    lv_obj_set_style_arc_width(g.arc, 18, LV_PART_MAIN);
    lv_obj_set_style_arc_width(g.arc, 18, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(g.arc, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(g.arc, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(g.arc, false, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(g.arc, false, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(g.arc, lv_color_hex(COL_TRACK), LV_PART_MAIN);
    themed(g.arc, col, K_ARC);

    g.val = text(p, "--", F34, COL_WHITE);
    lv_obj_align_to(g.val, g.arc, LV_ALIGN_CENTER, 0, -4);
    lv_obj_t *cap = text(p, caption, F16, col);
    lv_obj_align_to(cap, g.arc, LV_ALIGN_BOTTOM_MID, 0, 8);
    return g;
}

static void gauge_set(gauge_t *g, int pct, const char *valtxt)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    lv_arc_set_value(g->arc, (int16_t)pct);
    lv_label_set_text(g->val, valtxt);
    lv_obj_align_to(g->val, g->arc, LV_ALIGN_CENTER, 0, -4);
}

static lv_obj_t *hbar(lv_obj_t *p, int x, int y, int w, int h, int max, uint32_t col)
{
    lv_obj_t *b = lv_bar_create(p);
    lv_obj_remove_style_all(b);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_bar_set_range(b, 0, max);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(b, lv_color_hex(COL_TRACK), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_INDICATOR);
    themed(b, col, K_BAR);
    return b;
}

static lv_obj_t *slider(lv_obj_t *p, int x, int y, int w, int h, int min, int max, uint32_t col)
{
    lv_obj_t *s = lv_slider_create(p);
    lv_obj_remove_style_all(s);
    lv_obj_set_pos(s, x, y);
    lv_obj_set_size(s, w, h);
    lv_slider_set_range(s, min, max);
    lv_obj_set_ext_click_area(s, 14);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, lv_color_hex(COL_TRACK), LV_PART_MAIN);
    lv_obj_set_style_radius(s, h / 2, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(s, h / 2, LV_PART_INDICATOR);
    themed(s, col, K_BAR);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_bg_color(s, lv_color_hex(COL_WHITE), LV_PART_KNOB);
    lv_obj_set_style_radius(s, 4, LV_PART_KNOB);
    lv_obj_set_style_pad_hor(s, 4, LV_PART_KNOB);
    lv_obj_set_style_pad_ver(s, 6, LV_PART_KNOB);
    return s;
}

/* ------------------------------------------------------------------ */
/* Home Assistant binding helpers                                      */
/* ------------------------------------------------------------------ */
#define HOLD_MS 4000      /* a local tap wins over HA for this long */
#define CONFIRM_MS 3000   /* window for the second tap of a confirm button */

static void upcase(char *s)
{
    for (; *s; s++) {
        if (*s == '_') *s = ' ';
        else if (*s >= 'a' && *s <= 'z') *s = (char)(*s - 32);
    }
}

/* Value of key, upper-cased for display; "--" if unknown, "OFFLINE" if unavailable. */
static void ha_txt(lcars_ha_key_t k, char *b, size_t n)
{
    if (!lcars_ha_value(k, b, n) || !b[0]) {
        snprintf(b, n, "--");
        return;
    }
    if (!strcmp(b, "unavailable") || !strcmp(b, "unknown") || !strcmp(b, "None")) {
        snprintf(b, n, "OFFLINE");
        return;
    }
    upcase(b);
}

static void ha_toggle_call(const char *entities, bool on)
{
    lcars_ha_service("homeassistant", on ? "turn_on" : "turn_off", entities, NULL);
}

/* Bound on/off control: an opposing pair (ON] [OFF) or a single pill. */
typedef struct {
    lcars_ha_key_t key;
    const char *entities;
    const char *name;     /* single pill: "NAME  ON" */
    uint32_t col;
    lv_obj_t *on, *off;   /* off == NULL: single pill */
    lv_obj_t *state_lbl;  /* optional */
    int8_t local;         /* -1: follow HA */
    uint32_t local_tick;
} tog_t;

#define MAX_TOGS 32
static tog_t s_togs[MAX_TOGS];
static int s_ntogs;

/* 1 on, 0 off, -1 unavailable / unknown */
static int tog_state(const tog_t *t)
{
    if (t->local >= 0 && lv_tick_elaps(t->local_tick) < HOLD_MS) return t->local;
    if (!lcars_ha_is_avail(t->key)) return -1;
    return lcars_ha_is_on(t->key) ? 1 : 0;
}

static void tog_render(tog_t *t)
{
    int s = tog_state(t);
    if (t->off) {
        button_set_color(t->on, s == 1 ? t->col : dim(t->col));
        button_set_color(t->off, s == 0 ? t->col : dim(t->col));
    } else {
        button_set_color(t->on, s == 1 ? t->col : s == 0 ? dim(t->col) : COL_TRACK);
        lv_label_set_text_fmt(button_label(t->on), "%s  %s", t->name, s == 1 ? "ON" : s == 0 ? "OFF" : "OFFLINE");
        themed(button_label(t->on), s < 0 ? COL_TAN : COL_BLACK, K_TEXT);
    }
    if (t->state_lbl) {
        lv_label_set_text(t->state_lbl, s == 1 ? "ACTIVE" : s == 0 ? "STANDBY" : "OFFLINE");
        themed(t->state_lbl, s == 1 ? COL_GREEN : s == 0 ? COL_TAN : COL_RED, K_TEXT);
    }
}

static void tog_set(tog_t *t, bool on)
{
    t->local = on ? 1 : 0;
    t->local_tick = lv_tick_get();
    ha_toggle_call(t->entities, on);
    tog_render(t);
}

static void tog_pair_cb(lv_event_t *e)
{
    tog_t *t = lv_event_get_user_data(e);
    tog_set(t, lv_event_get_current_target(e) == t->on);
}

static void tog_single_cb(lv_event_t *e)
{
    tog_t *t = lv_event_get_user_data(e);
    tog_set(t, tog_state(t) != 1);
}

static tog_t *tog_new(lcars_ha_key_t key, const char *entities, uint32_t col)
{
    if (s_ntogs >= MAX_TOGS) return NULL;
    tog_t *t = &s_togs[s_ntogs++];
    memset(t, 0, sizeof *t);
    t->key = key;
    t->entities = entities;
    t->col = col;
    t->local = -1;
    return t;
}

/* Opposing paired control: (ON pill] caption [OFF pill) */
static tog_t *tog_pair(lv_obj_t *p, int x, int y, int bw, int cw, int h, uint32_t col, const char *ltxt,
                       const char *caption, const char *rtxt, lcars_ha_key_t key, const char *entities)
{
    tog_t *t = tog_new(key, entities, col);
    if (!t) return NULL;
    t->on = button(p, x, y, bw, h, col, SH_L, ltxt, F20, LV_ALIGN_LEFT_MID, tog_pair_cb, t);
    lv_obj_t *cap = text(p, caption, F20, col);
    lv_obj_set_width(cap, cw);
    lv_obj_set_style_text_align(cap, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(cap, x + bw, y + (h - 24) / 2);
    box(p, x + bw + 6, y, 4, h, dim(col), 0);
    box(p, x + bw + cw - 10, y, 4, h, dim(col), 0);
    t->off = button(p, x + bw + cw, y, bw, h, col, SH_R, rtxt, F20, LV_ALIGN_RIGHT_MID, tog_pair_cb, t);
    tog_render(t);
    return t;
}

static tog_t *tog_pill(lv_obj_t *p, int x, int y, int w, int h, uint32_t col, shape_t sh, const char *name,
                       const lv_font_t *f, lcars_ha_key_t key, const char *entities)
{
    tog_t *t = tog_new(key, entities, col);
    if (!t) return NULL;
    t->name = name;
    t->on = button(p, x, y, w, h, col, sh, "", f, LV_ALIGN_CENTER, tog_single_cb, t);
    tog_render(t);
    return t;
}

/* Two-tap confirm button for destructive actions. */
typedef void (*confirm_fn_t)(void);
typedef struct {
    lv_obj_t *btn;
    const char *label;
    uint32_t col;
    uint32_t armed_tick;
    bool armed;
    confirm_fn_t fn;
} confirm_t;

#define MAX_CONFIRMS 4
static confirm_t s_confirms[MAX_CONFIRMS];
static int s_nconfirms;

static void confirm_render(confirm_t *c)
{
    button_set_color(c->btn, c->armed ? COL_WHITE : c->col);
    lv_label_set_text(button_label(c->btn), c->armed ? "TAP AGAIN TO CONFIRM" : c->label);
}

static void confirm_cb(lv_event_t *e)
{
    confirm_t *c = lv_event_get_user_data(e);
    if (c->armed && lv_tick_elaps(c->armed_tick) < CONFIRM_MS) {
        c->armed = false;
        c->fn();
    } else {
        c->armed = true;
        c->armed_tick = lv_tick_get();
    }
    confirm_render(c);
}

static void confirm_tick(void)
{
    for (int i = 0; i < s_nconfirms; i++) {
        confirm_t *c = &s_confirms[i];
        if (c->armed && lv_tick_elaps(c->armed_tick) >= CONFIRM_MS) {
            c->armed = false;
            confirm_render(c);
        }
    }
}

static lv_obj_t *confirm_button(lv_obj_t *p, int x, int y, int w, int h, uint32_t col, shape_t sh,
                                const char *label, const lv_font_t *f, confirm_fn_t fn)
{
    if (s_nconfirms >= MAX_CONFIRMS) return NULL;
    confirm_t *c = &s_confirms[s_nconfirms++];
    c->label = label;
    c->col = col;
    c->fn = fn;
    c->armed = false;
    c->btn = button(p, x, y, w, h, col, sh, label, f, LV_ALIGN_CENTER, confirm_cb, c);
    /* the press handler restores the themed colour; keep the armed look */
    confirm_render(c);
    return c->btn;
}

static void press_cb(lv_event_t *e)
{
    lcars_ha_service("button", "press", (const char *)lv_event_get_user_data(e), NULL);
}

/* ------------------------------------------------------------------ */
/* Global UI state                                                     */
/* ------------------------------------------------------------------ */
static const char *const TAB_NAMES[LCARS_TAB_COUNT] = { "OPS", "ZIGBEE", "HOLIDAY", "REPLICATOR", "SYSTEM" };
static const char *const TAB_CODES[LCARS_TAB_COUNT] = { "01", "02", "03", "04", "05" };
static const char *const TAB_TITLES[LCARS_TAB_COUNT] = {
    "OPERATIONS OVERVIEW", "ZIGBEE MESH  //  LQI", "HOLIDAY OPERATIONS",
    "REPLICATOR BAY  //  KOBRA S1", "SYSTEM CONFIGURATION"
};
static const uint32_t TAB_COLS[LCARS_TAB_COUNT] = { COL_ORANGE, COL_LILAC, COL_GOLD, COL_VIOLET, COL_SKY };

#define ESPH_N LCARS_ESPH_COUNT
#define WLED_N LCARS_WLED_COUNT
#define MESH_N LCARS_MESH_DEVS
#define CHART_PTS 60

static struct {
    lv_obj_t *root;
    lv_obj_t *tab_btn[LCARS_TAB_COUNT];
    lv_obj_t *panel[LCARS_TAB_COUNT];
    lcars_tab_t tab;
    uint32_t ha_gen;

    lv_obj_t *title;
    lv_obj_t *clock;
    lv_obj_t *date;
    lv_obj_t *stardate;
    lv_obj_t *status;
    lv_obj_t *batt_big;
    lv_obj_t *alert_banner;
    lv_obj_t *flash[8];
    int nflash;
    lv_timer_t *alert_timer;
    bool flash_phase;
    char alert_mode[24];         /* last mode applied, e.g. green_alert */
    uint32_t alert_local_tick;   /* local alert change wins for HOLD_MS */
    bool alert_local;

    /* ops */
    gauge_t g_load, g_temp, g_hum;
    lv_obj_t *cond_box, *cond_lbl;
    lv_obj_t *st_val[6];

    /* mesh */
    lv_obj_t *mesh_node[MESH_N];
    lv_obj_t *mesh_bar[MESH_N];
    lv_obj_t *mesh_val[MESH_N];
    lv_obj_t *mesh_name[MESH_N];
    lv_obj_t *mesh_detail;
    lv_obj_t *bridge_box, *bridge_lbl;
    lv_obj_t *telem_lbl[2];
    int mesh_sel;

    /* holiday */
    lv_obj_t *sched_lbl;
    tog_t *sched;
    tog_t *wled[WLED_N];
    lv_obj_t *wled_bri[WLED_N], *wled_bri_lbl[WLED_N], *wled_preset[WLED_N];
    uint32_t wled_bri_tick[WLED_N];

    /* replicator */
    gauge_t g_prog;
    lv_obj_t *k_name, *k_state, *k_layer, *k_time;
    lv_obj_t *k_nozzle, *k_bed;
    lv_obj_t *chart;
    lv_chart_series_t *ser_noz, *ser_bed;
    lv_obj_t *ace[4];
    uint32_t chart_tick;

    /* system */
    lv_obj_t *bl_slider, *bl_val;
    lv_obj_t *vbar[5], *vbar_val[5];
    lv_obj_t *link_big, *link_info;
    lv_obj_t *mode_btn[6];
    lv_obj_t *sysinfo;
} ui;

/* ------------------------------------------------------------------ */
/* Header / frame                                                      */
/* ------------------------------------------------------------------ */
static void tab_btn_cb(lv_event_t *e)
{
    lcars_ui_show_tab((lcars_tab_t)(intptr_t)lv_event_get_user_data(e));
}

#if LVGL_VERSION_MAJOR >= 9
/* LVGL 9 keeps this struct private (lv_obj_event_private.h); its layout is
 * just the point being tested and the result. */
struct _lv_hit_test_info_t {
    const lv_point_t *point;
    bool res;
};
#endif

static bool point_in(const lv_area_t *a, const lv_point_t *p)
{
    return p->x >= a->x1 && p->x <= a->x2 && p->y >= a->y1 && p->y <= a->y2;
}

/* Elbow segments in the sidebar look like buttons, so make them act as
 * ones: flash while pressed, then jump to a tab. */
static void elbow_cb(lv_event_t *e)
{
    lv_obj_t *c = lv_event_get_current_target(e);
    lv_obj_t *outer = lv_obj_get_user_data(c);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_HIT_TEST) {
        /* only the coloured arm and bar, not the black cut-out (child 1) */
        lv_hit_test_info_t *info = lv_event_get_param(e);
        lv_area_t cut;
        lv_obj_get_coords(lv_obj_get_child(c, 1), &cut);
        info->res = !point_in(&cut, info->point);
        return;
    }
    if (code == LV_EVENT_PRESSED) {
        lv_obj_set_style_bg_color(outer, lv_color_hex(COL_PRESS), 0);
        return;
    }
    themed_reapply(outer);
    if (code == LV_EVENT_CLICKED) lcars_ui_show_tab((lcars_tab_t)(intptr_t)lv_event_get_user_data(e));
}

static void elbow_make_button(lv_obj_t *el, lcars_tab_t tab)
{
    lv_obj_add_flag(el, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK | LV_OBJ_FLAG_ADV_HITTEST);
    lv_obj_add_event_cb(el, elbow_cb, LV_EVENT_HIT_TEST, (void *)(intptr_t)tab);
    lv_obj_add_event_cb(el, elbow_cb, LV_EVENT_PRESSED, (void *)(intptr_t)tab);
    lv_obj_add_event_cb(el, elbow_cb, LV_EVENT_RELEASED, (void *)(intptr_t)tab);
    lv_obj_add_event_cb(el, elbow_cb, LV_EVENT_PRESS_LOST, (void *)(intptr_t)tab);
    lv_obj_add_event_cb(el, elbow_cb, LV_EVENT_CLICKED, (void *)(intptr_t)tab);
}

static void build_frame(lv_obj_t *root)
{
    /* --- header: ⌞ elbow + segmented bar --- */
    lv_obj_t *e1 = elbow(root, 0, 0, 470, 96, SIDE_W, BAR_H, 46, 22, COL_ORANGE, true);
    elbow_make_button(e1, LCARS_TAB_OPS);
    ui.flash[ui.nflash++] = lv_obj_get_user_data(e1);
    lv_obj_t *l = text(e1, "LCARS", F20, COL_BLACK);
    lv_obj_set_pos(l, 10, 40);
    box(root, 470 + GAP, 96 - BAR_H, 120, BAR_H, COL_LILAC, 0);
    box(root, 596 + GAP, 96 - BAR_H, 60, BAR_H, COL_VIOLET, 0);
    box(root, 662 + GAP, 96 - BAR_H, 260, BAR_H, COL_PEACH, 0);
    button(root, 928 + GAP, 96 - BAR_H, 90, BAR_H, COL_ORANGE, SH_R, NULL, NULL, LV_ALIGN_CENTER, NULL, NULL);

    ui.title = text_at(root, TAB_TITLES[0], F34, COL_ORANGE, 180, 2);
    ui.status = text_at(root, "", F16, COL_PEACH, 182, 46);
    ui.alert_banner = text_at(root, "RED ALERT  //  ALL HANDS", F34, COL_RED, 180, 2);
    lv_obj_add_flag(ui.alert_banner, LV_OBJ_FLAG_HIDDEN);

    ui.clock = text(root, "--:--:--", F56, COL_GOLD);
    lv_obj_align(ui.clock, LV_ALIGN_TOP_RIGHT, -8, 2);
    ui.stardate = text(root, "STARDATE -----.-", F20, COL_LILAC);
    lv_obj_align(ui.stardate, LV_ALIGN_TOP_RIGHT, -210, 10);
    ui.date = text(root, "----.--.--", F20, COL_SKY);
    lv_obj_align(ui.date, LV_ALIGN_TOP_RIGHT, -210, 38);

    /* --- main frame: ⌜ elbow + segmented bar --- */
    lv_obj_t *e2 = elbow(root, 0, 102, 470, 74, SIDE_W, BAR_H, 46, 22, COL_PEACH, false);
    elbow_make_button(e2, LCARS_TAB_OPS);
    ui.flash[ui.nflash++] = lv_obj_get_user_data(e2);
    l = text(e2, "02-7741", F20, COL_BLACK);
    lv_obj_set_pos(l, SIDE_W - 66, 46);
    box(root, 470 + GAP, 102, 200, BAR_H, COL_ORANGE, 0);
    box(root, 676 + GAP, 102, 40, BAR_H, COL_TAN, 0);
    box(root, 722 + GAP, 102, 200, BAR_H, COL_LILAC, 0);
    button(root, 928 + GAP, 102, 90, BAR_H, COL_VIOLET, SH_R, NULL, NULL, LV_ALIGN_CENTER, NULL, NULL);

    /* --- sidebar tab buttons --- */
    for (int i = 0; i < LCARS_TAB_COUNT; i++) {
        char buf[32];
        snprintf(buf, sizeof buf, "%s-%s", TAB_CODES[i], TAB_NAMES[i]);
        ui.tab_btn[i] = button(root, 0, 182 + i * 62, SIDE_W, 56, TAB_COLS[i], SH_SQ, buf, F20,
                               LV_ALIGN_BOTTOM_RIGHT, tab_btn_cb, (void *)(intptr_t)i);
    }

    /* --- bottom: ⌞ elbow with battery readout + bar --- */
    lv_obj_t *e3 = elbow(root, 0, 494, 470, 106, SIDE_W, BAR_H, 46, 22, COL_TAN, true);
    elbow_make_button(e3, LCARS_TAB_SYSTEM);
    ui.flash[ui.nflash++] = lv_obj_get_user_data(e3);
    text_at(e3, "PWR", F16, COL_BLACK, 10, 6);
    ui.batt_big = text_at(e3, "---%", F34, COL_BLACK, 10, 22);
    box(root, 470 + GAP, 600 - BAR_H, 300, BAR_H, COL_VIOLET, 0);
    box(root, 776 + GAP, 600 - BAR_H, 80, BAR_H, COL_ORANGE, 0);
    button(root, 862 + GAP, 600 - BAR_H, 156, BAR_H, COL_LILAC, SH_R, NULL, NULL, LV_ALIGN_CENTER, NULL, NULL);
}

/* ------------------------------------------------------------------ */
/* Tab 1: Operations overview                                          */
/* ------------------------------------------------------------------ */
static const char *const ST_NAMES[6] = { "HA LINK", "ZIGBEE2MQTT", "WATER LEAK", "FUSES", "WLED", "ESPHOME" };

static void build_ops(lv_obj_t *pnl)
{
    lv_obj_t *a = bay(pnl, 0, 8, 560, 232, COL_ORANGE, "PRIMARY SYSTEMS");
    ui.g_load = gauge(a, 8, 6, 160, COL_ORANGE, "HOUSE LOAD");
    ui.g_temp = gauge(a, 180, 6, 160, COL_GOLD, "OUTSIDE TEMP");
    ui.g_hum = gauge(a, 352, 6, 160, COL_SKY, "OUTSIDE HUMIDITY");

    lv_obj_t *b = bay(pnl, 580, 8, 260, 232, COL_LILAC, "CONDITION");
    ui.cond_box = box(b, 0, 0, 216, 40, COL_GREEN, 20);
    ui.cond_lbl = text(ui.cond_box, "CONDITION --", F26, COL_BLACK);
    lv_obj_center(ui.cond_lbl);
    for (int i = 0; i < 6; i++) {
        int y = 50 + i * 25;
        box(b, 0, y + 2, 10, 20, i % 2 ? COL_VIOLET : COL_SKY, 0);
        text_at(b, ST_NAMES[i], F20, COL_PEACH, 18, y);
        ui.st_val[i] = text_at(b, "--", F20, COL_TAN, 122, y);
    }

    lv_obj_t *c = bay(pnl, 0, 258, 840, 180, COL_PEACH, "PRIMARY CONTROLS");
    tog_pair(c, 10, 20, 120, 130, 48, COL_GOLD, "ON", "CHRISTMAS", "OFF", HK_XMAS, HA_E_XMAS);
    tog_pair(c, 412, 20, 120, 130, 48, COL_ORANGE, "ON", "ZIGBEE MAIN", "OFF", HK_ZB_MAIN, HA_E_ZB_MAIN);
    tog_pair(c, 10, 88, 120, 130, 48, COL_SKY, "ON", "PORCH LIGHTS", "OFF", HK_PORCH_A, HA_E_PORCH);
    tog_pair(c, 412, 88, 120, 130, 48, COL_VIOLET, "ON", "GARAGE LIGHTS", "OFF", HK_GARAGE_A, HA_E_GARAGE);
}

/* status row: text + colour */
static void st_set(int i, const char *txt, uint32_t col)
{
    lv_label_set_text(ui.st_val[i], txt);
    themed(ui.st_val[i], col, K_TEXT);
}

static uint32_t mode_col(const char *mode)
{
    if (strstr(mode, "red")) return COL_RED;
    if (strstr(mode, "yellow")) return COL_AMBER;
    if (strstr(mode, "blue")) return COL_ICE;
    if (strstr(mode, "gray")) return 0x999999;
    if (strstr(mode, "black")) return 0x555555;
    return COL_GREEN;
}

static void refresh_ops(const lcars_ha_stat_t *st)
{
    char b[64], u[16];
    int load = lcars_ha_int(HK_LOAD_W, -1);
    if (load >= 0) {
        snprintf(b, sizeof b, "%d W", load);
        gauge_set(&ui.g_load, load * 100 / 1800, b);
    } else {
        gauge_set(&ui.g_load, 0, "--");
    }
    lcars_ha_value(HK_TEMP_UNIT, u, sizeof u);
    bool fahr = strchr(u, 'F') != NULL;
    int t = lcars_ha_int(HK_WEATHER_T, -999);
    if (t > -999) {
        snprintf(b, sizeof b, "%d\xC2\xB0", t);
        gauge_set(&ui.g_temp, fahr ? (t - 20) * 100 / 90 : (t + 5) * 100 / 45, b);
    } else {
        gauge_set(&ui.g_temp, 0, "--");
    }
    int h = lcars_ha_int(HK_WEATHER_H, -1);
    if (h >= 0) {
        snprintf(b, sizeof b, "%d%%", h);
        gauge_set(&ui.g_hum, h, b);
    } else {
        gauge_set(&ui.g_hum, 0, "--");
    }

    /* status rows */
    st_set(0, st->link == HA_LINK_OK ? "ONLINE" : st->link == HA_LINK_AUTH_FAILED ? "AUTH FAIL"
              : st->link == HA_LINK_UNCONFIGURED ? "NO CONFIG" : st->link == HA_LINK_WIFI_DOWN ? "NO WI-FI"
              : st->link == HA_LINK_CONNECTING ? "LINKING" : "NO REPLY",
           st->link == HA_LINK_OK ? COL_GREEN : COL_RED);
    /* Zigbee2MQTT: devices online out of the mesh, or the bridge itself down */
    int zon = 0, ztot = 0;
    if (lcars_ha_is_avail(HK_Z2M_BRIDGE) && !lcars_ha_is_on(HK_Z2M_BRIDGE)) st_set(1, "BRIDGE DOWN", COL_RED);
    else if (lcars_ha_value(HK_Z2M_ONLINE, b, sizeof b) && sscanf(b, "%d/%d", &zon, &ztot) == 2 && ztot > 0) {
        char o[24];
        snprintf(o, sizeof o, "%d/%d ONLINE", zon, ztot);
        st_set(1, o, zon == ztot ? COL_GREEN : zon ? COL_GOLD : COL_RED);
    } else {
        st_set(1, "--", COL_TAN);
    }
    if (!lcars_ha_is_avail(HK_WATER_LEAK)) st_set(2, "--", COL_TAN);
    else st_set(2, lcars_ha_is_on(HK_WATER_LEAK) ? "LEAK!" : "DRY", lcars_ha_is_on(HK_WATER_LEAK) ? COL_RED : COL_GREEN);
    int blown = 0, rep = 0;
    if (lcars_ha_value(HK_FUSES, b, sizeof b) && sscanf(b, "%d/%d", &blown, &rep) == 2) {
        if (rep == 0) st_set(3, "NO DATA", COL_TAN);
        else if (blown) { snprintf(b, sizeof b, "%d BLOWN", blown); st_set(3, b, COL_RED); }
        else { snprintf(b, sizeof b, "%d/8 OK", rep); st_set(3, b, COL_GREEN); }
    } else {
        st_set(3, "--", COL_TAN);
    }
    for (int i = 0; i < 2; i++) {
        int on = 0, tot = 0;
        if (lcars_ha_value(i ? HK_ESPH_ONLINE : HK_WLED_ONLINE, b, sizeof b) && sscanf(b, "%d/%d", &on, &tot) == 2) {
            char o[24];
            snprintf(o, sizeof o, "%d/%d ONLINE", on, tot);
            st_set(4 + i, o, on == tot ? COL_GREEN : on ? COL_GOLD : COL_TAN);
        } else {
            st_set(4 + i, "--", COL_TAN);
        }
    }

    /* header status line: crew + weather */
    char crew[32], wx[32];
    ha_txt(HK_CREW, crew, sizeof crew);
    ha_txt(HK_WEATHER, wx, sizeof wx);
    if (t > -999) snprintf(b, sizeof b, "%d\xC2\xB0", t);
    else b[0] = 0;
    char line[160];
    snprintf(line, sizeof line, "CREW  %s   \xC2\xB7   %s %s   \xC2\xB7   LOAD %s",
             crew, wx, b, load >= 0 ? "" : "--");
    if (load >= 0) snprintf(line + strlen(line), sizeof line - strlen(line), "%d W", load);
    lv_label_set_text(ui.status, line);
}

/* ------------------------------------------------------------------ */
/* Tab 2: Zigbee mesh (LQI scope)                                      */
/* ------------------------------------------------------------------ */
static uint32_t lqi_col(int lqi)
{
    if (lqi < 0) return 0x554433;
    if (lqi >= 150) return COL_SKY;
    if (lqi >= 80) return COL_GOLD;
    return COL_RED;
}

static uint32_t kind_col(uint8_t kind)
{
    return kind == MESH_ROUTER ? COL_LILAC : kind == MESH_BULB ? COL_GOLD : COL_PEACH;
}

static void mesh_select(int idx)
{
    static const char *const kinds[] = { "", "ROUTER", "BULB / ROUTER", "END DEVICE" };
    if (ui.mesh_sel >= 0) {
        themed(ui.mesh_name[ui.mesh_sel], COL_PEACH, K_TEXT);
        lv_obj_set_style_border_width(ui.mesh_node[ui.mesh_sel], 0, 0);
    }
    ui.mesh_sel = idx;
    themed(ui.mesh_name[idx], COL_WHITE, K_TEXT);
    lv_obj_set_style_border_width(ui.mesh_node[idx], 3, 0);
    lv_obj_set_style_border_color(ui.mesh_node[idx], lv_color_hex(COL_WHITE), 0);
    lv_obj_set_style_border_opa(ui.mesh_node[idx], LV_OPA_COVER, 0);
    int lqi = lcars_ha_int((lcars_ha_key_t)(HK_LQI_FIRST + idx), -1);
    char q[12];
    if (lqi >= 0) snprintf(q, sizeof q, "%d", lqi);
    else snprintf(q, sizeof q, "--");
    lv_label_set_text_fmt(ui.mesh_detail, "%s  //  %s  //  LQI %s", LCARS_MESH[idx].name,
                          kinds[LCARS_MESH[idx].kind], q);
}

static void mesh_cb(lv_event_t *e)
{
    mesh_select((int)(intptr_t)lv_event_get_user_data(e));
}

static lv_obj_t *ring(lv_obj_t *p, int cx, int cy, int r, uint32_t col)
{
    lv_obj_t *a = lv_arc_create(p);
    lv_obj_remove_style_all(a);
    lv_obj_clear_flag(a, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(a, cx - r, cy - r);
    lv_obj_set_size(a, 2 * r, 2 * r);
    lv_arc_set_bg_angles(a, 0, 360);
    lv_arc_set_angles(a, 0, 0);
    lv_obj_set_style_arc_width(a, 2, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(a, LV_OPA_COVER, LV_PART_MAIN);
    themed(a, col, K_ARC_MAIN);
    return a;
}

static void build_mesh(lv_obj_t *pnl)
{
    lv_obj_t *a = bay(pnl, 0, 8, 430, 430, COL_LILAC, "LQI SCOPE");
    const int cx = 193, cy = 170;
    static const int radius[4] = { 0, 70, 118, 160 };
    ring(a, cx, cy, radius[1], dim(COL_LILAC));
    ring(a, cx, cy, radius[2], dim(COL_GOLD));
    ring(a, cx, cy, radius[3], dim(COL_PEACH));
    box(a, cx - 22, cy - 22, 44, 44, COL_ORANGE, LV_RADIUS_CIRCLE);

    int count[4] = { 0 }, k[4] = { 0 };
    for (int i = 0; i < MESH_N; i++) count[LCARS_MESH[i].kind]++;
    for (int i = 0; i < MESH_N; i++) {
        uint8_t kd = LCARS_MESH[i].kind;
        float ang = (float)(-M_PI / 2 + (k[kd]++ + (kd == MESH_BULB ? 0.5f : 0.0f)) * 2 * M_PI / count[kd]);
        int x = cx + (int)(radius[kd] * cosf(ang)), y = cy + (int)(radius[kd] * sinf(ang));
        int d = kd == MESH_ROUTER ? 26 : kd == MESH_BULB ? 22 : 18;
        lv_obj_t *n = box(a, x - d / 2, y - d / 2, d, d, lqi_col(-1), LV_RADIUS_CIRCLE);
        lv_obj_add_flag(n, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
        lv_obj_set_ext_click_area(n, 10);
        lv_obj_add_event_cb(n, mesh_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        ui.mesh_node[i] = n;
    }
    text_at(a, "RINGS  ROUTERS / BULBS / END DEVICES   \xC2\xB7   COLOUR = LQI", F16, COL_TAN, 0, 344);
    ui.mesh_detail = text_at(a, "", F16, COL_WHITE, 0, 368);

    lv_obj_t *b = bay(pnl, 450, 8, 390, 430, COL_VIOLET, "LINK QUALITY  (0-255)");
    for (int i = 0; i < MESH_N; i++) {
        lv_obj_t *row = plain(b, 0, i * 24, 346, 23);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
        lv_obj_add_event_cb(row, mesh_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        box(row, 0, 3, 8, 18, kind_col(LCARS_MESH[i].kind), 0);
        ui.mesh_name[i] = text_at(row, LCARS_MESH[i].name, F16, COL_PEACH, 14, 2);
        ui.mesh_bar[i] = hbar(row, 136, 6, 160, 12, 255, lqi_col(-1));
        ui.mesh_val[i] = text_at(row, "--", F16, COL_TAN, 306, 2);
    }
    tog_pill(b, 0, 366, 214, 34, COL_LILAC, SH_PILL, "PERMIT JOIN", F20, HK_PERMIT_JOIN, HA_E_PERMIT_JOIN);
    /* Zigbee2MQTT bridge state: read-only pill beside Permit Join */
    ui.bridge_box = box(b, 222, 366, 124, 34, COL_TAN, LV_RADIUS_CIRCLE);
    ui.bridge_lbl = text(ui.bridge_box, "BRIDGE --", F20, COL_BLACK);
    lv_obj_center(ui.bridge_lbl);
    ui.mesh_sel = -1;
    mesh_select(0);
}

static void refresh_mesh(void)
{
    for (int i = 0; i < MESH_N; i++) {
        int lqi = lcars_ha_int((lcars_ha_key_t)(HK_LQI_FIRST + i), -1);
        uint32_t c = lqi_col(lqi);
        lv_bar_set_value(ui.mesh_bar[i], lqi < 0 ? 0 : lqi, LV_ANIM_OFF);
        themed(ui.mesh_bar[i], c, K_BAR);
        if (lqi >= 0) lv_label_set_text_fmt(ui.mesh_val[i], "%d", lqi);
        else lv_label_set_text(ui.mesh_val[i], "--");
        themed(ui.mesh_val[i], lqi < 0 ? COL_TAN : c, K_TEXT);
        themed(ui.mesh_node[i], c, K_BG);
    }
    if (ui.mesh_sel >= 0) mesh_select(ui.mesh_sel);

    bool avail = lcars_ha_is_avail(HK_Z2M_BRIDGE), up = avail && lcars_ha_is_on(HK_Z2M_BRIDGE);
    const char *bt = !avail ? "BRIDGE --" : up ? "BRIDGE UP" : "BRIDGE DOWN";
    if (strcmp(lv_label_get_text(ui.bridge_lbl), bt)) {
        lv_label_set_text(ui.bridge_lbl, bt);
        lv_obj_center(ui.bridge_lbl);
    }
    themed(ui.bridge_box, !avail ? COL_TAN : up ? COL_GREEN : COL_RED, K_BG);
}

/* ------------------------------------------------------------------ */
/* Tab 3: Holiday ops (WLED + ESPHome)                                 */
/* ------------------------------------------------------------------ */
static void wled_bri_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    int v = lv_slider_get_value(ui.wled_bri[i]);
    lv_label_set_text_fmt(ui.wled_bri_lbl[i], "BRI %d%%", v);
    ui.wled_bri_tick[i] = lv_tick_get();
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) {
        char extra[32];
        snprintf(extra, sizeof extra, "\"brightness_pct\":%d", v);
        lcars_ha_service("light", "turn_on", LCARS_WLED[i].light, extra);
        ui.wled[i]->local = 1;
        ui.wled[i]->local_tick = lv_tick_get();
        tog_render(ui.wled[i]);
    }
}

static void wled_preset_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    lcars_ha_service("select", "select_next", LCARS_WLED[i].preset, "\"cycle\":true");
}

static void all_dark(void)
{
    char ents[400];
    int n = snprintf(ents, sizeof ents, "%s", HA_E_XMAS);
    for (int i = 0; i < WLED_N; i++) n += snprintf(ents + n, sizeof ents - n, ",%s", LCARS_WLED[i].light);
    lcars_ha_service("homeassistant", "turn_off", ents, NULL);
    n = 0;
    ents[0] = 0;
    for (int i = 0; i < ESPH_N; i++) n += snprintf(ents + n, sizeof ents - n, "%s%s", i ? "," : "", LCARS_ESPH[i].entity);
    lcars_ha_service("homeassistant", "turn_off", ents, NULL);
    for (int i = 0; i < s_ntogs; i++) {
        tog_t *t = &s_togs[i];
        bool holiday = t->key == HK_XMAS || (t->key >= HK_WLED_FIRST && t->key <= HK_ESPH_LAST);
        if (holiday) {
            t->local = 0;
            t->local_tick = lv_tick_get();
            tog_render(t);
        }
    }
}

static void build_holiday(lv_obj_t *pnl)
{
    tog_pill(pnl, 0, 4, 300, 46, COL_GOLD, SH_L, "CHRISTMAS LIGHTING", F26, HK_XMAS, HA_E_XMAS);
    ui.sched = tog_pill(pnl, 306, 4, 304, 46, COL_TAN, SH_SQ, "AUTO SCHEDULE", F20, HK_SCHEDULE, HA_E_SCHEDULE);
    ui.sched_lbl = text_at(pnl, "", F16, COL_TAN, 306, 52);
    confirm_button(pnl, 616, 4, 224, 46, COL_RED, SH_R, "ALL DARK", F26, all_dark);
    /* Christmas telemetry boards: two NTC temperatures + ingress voltage each */
    ui.telem_lbl[0] = text_at(pnl, "TELEM A  --", F16, COL_TAN, 0, 52);
    ui.telem_lbl[1] = text_at(pnl, "TELEM B  --", F16, COL_TAN, 616, 52);

    for (int i = 0; i < WLED_N; i++) {
        char t[40];
        snprintf(t, sizeof t, "WLED  //  %s", LCARS_WLED[i].name);
        lv_obj_t *b = bay(pnl, (i % 3) * 285, 78 + (i / 3) * 144, 270, 136, COL_GOLD, t);
        lcars_ha_key_t ks = (lcars_ha_key_t)(HK_WLED_FIRST + i * 3);
        tog_t *tg = tog_new(ks, LCARS_WLED[i].light, COL_GOLD);
        ui.wled[i] = tg;
        tg->state_lbl = text_at(b, "", F16, COL_TAN, 0, -2);
        ui.wled_bri_lbl[i] = text_at(b, "BRI --", F16, COL_PEACH, 150, -2);
        tg->on = button(b, 0, 18, 108, 32, COL_GOLD, SH_L, "ON", F20, LV_ALIGN_LEFT_MID, tog_pair_cb, tg);
        tg->off = button(b, 118, 18, 108, 32, COL_GOLD, SH_R, "OFF", F20, LV_ALIGN_RIGHT_MID, tog_pair_cb, tg);
        ui.wled_bri[i] = slider(b, 4, 60, 218, 14, 1, 100, COL_ORANGE);
        lv_obj_add_event_cb(ui.wled_bri[i], wled_bri_cb, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(ui.wled_bri[i], wled_bri_cb, LV_EVENT_RELEASED, (void *)(intptr_t)i);
        ui.wled_preset[i] = button(b, 0, 82, 226, 24, COL_LILAC, SH_PILL, "PRESET  --", F16, LV_ALIGN_LEFT_MID,
                                   wled_preset_cb, (void *)(intptr_t)i);
        tog_render(tg);
    }

    lv_obj_t *c = bay(pnl, 0, 368, 840, 70, COL_SKY, "ESPHOME FIELD NODES");
    for (int i = 0; i < ESPH_N; i++) {
        tog_pill(c, i * 159, 0, 155, 38, COL_SKY, SH_PILL, LCARS_ESPH[i].name, F16,
                 (lcars_ha_key_t)(HK_ESPH_FIRST + i), LCARS_ESPH[i].entity);
    }
}

static void refresh_holiday(void)
{
    char b[48], p[64];
    for (int i = 0; i < 2; i++) {
        int t1 = lcars_ha_int(i ? HK_NTC_B1 : HK_NTC_A1, -999), t2 = lcars_ha_int(i ? HK_NTC_B2 : HK_NTC_A2, -999);
        char v[16], a1[8], a2[8], raw[24];
        bool hv = lcars_ha_is_avail(i ? HK_TELEM_B_V : HK_TELEM_A_V) &&
                  lcars_ha_value(i ? HK_TELEM_B_V : HK_TELEM_A_V, raw, sizeof raw);
        if (hv) snprintf(v, sizeof v, "%.1fV", strtod(raw, NULL));
        if (t1 > -999) snprintf(a1, sizeof a1, "%d\xC2\xB0", t1); else snprintf(a1, sizeof a1, "--");
        if (t2 > -999) snprintf(a2, sizeof a2, "%d\xC2\xB0", t2); else snprintf(a2, sizeof a2, "--");
        lv_label_set_text_fmt(ui.telem_lbl[i], "TELEM %c  %s / %sF  %s", 'A' + i, a1, a2, hv ? v : "--V");
        int hot = t1 > t2 ? t1 : t2;
        themed(ui.telem_lbl[i], hot >= 140 ? COL_RED : hot >= 120 ? COL_GOLD : COL_TAN, K_TEXT);
    }
    ha_txt(HK_DUSK, b, sizeof b);
    lv_label_set_text_fmt(ui.sched_lbl, "DUSK %s  -  20:30", b);
    for (int i = 0; i < WLED_N; i++) {
        bool avail = lcars_ha_is_avail((lcars_ha_key_t)(HK_WLED_FIRST + i * 3));
        if (!lv_obj_has_state(ui.wled_bri[i], LV_STATE_PRESSED) && lv_tick_elaps(ui.wled_bri_tick[i]) > HOLD_MS) {
            int bri = lcars_ha_int((lcars_ha_key_t)(HK_WLED_FIRST + i * 3 + 1), 0);
            int pct = (bri * 100 + 127) / 255;
            if (avail && pct > 0) {
                lv_slider_set_value(ui.wled_bri[i], pct, LV_ANIM_OFF);
                lv_label_set_text_fmt(ui.wled_bri_lbl[i], "BRI %d%%", pct);
            } else {
                lv_label_set_text(ui.wled_bri_lbl[i], "BRI --");
            }
        }
        ha_txt((lcars_ha_key_t)(HK_WLED_FIRST + i * 3 + 2), b, sizeof b);
        snprintf(p, sizeof p, "PRESET  %s", b);
        lv_label_set_text(button_label(ui.wled_preset[i]), p);
        button_set_color(ui.wled_preset[i], avail ? COL_LILAC : COL_TRACK);
    }
}

/* ------------------------------------------------------------------ */
/* Tab 4: Replicator bay (Anycubic Kobra S1)                           */
/* ------------------------------------------------------------------ */
static void cancel_print(void)
{
    lcars_ha_service("button", "press", HA_E_K_BTN("cancel_print"), NULL);
}

static void build_replicator(lv_obj_t *pnl)
{
    lv_obj_t *a = bay(pnl, 0, 8, 400, 232, COL_VIOLET, "FABRICATION");
    ui.g_prog = gauge(a, 0, 6, 160, COL_VIOLET, "PROGRESS");
    ui.k_state = text_at(a, "--", F26, COL_WHITE, 176, 0);
    ui.k_name = text_at(a, "--", F16, COL_PEACH, 176, 36);
    lv_label_set_long_mode(ui.k_name, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(ui.k_name, 180);
    ui.k_layer = text_at(a, "LAYER --", F20, COL_LILAC, 176, 120);
    ui.k_time = text_at(a, "REMAINING --", F20, COL_GOLD, 176, 148);

    lv_obj_t *b = bay(pnl, 420, 8, 420, 232, COL_ORANGE, "THERMAL TELEMETRY");
    text_at(b, "NOZZLE", F16, COL_ORANGE, 0, 0);
    ui.k_nozzle = text_at(b, "--", F26, COL_WHITE, 0, 18);
    text_at(b, "HOTBED", F16, COL_ICE, 190, 0);
    ui.k_bed = text_at(b, "--", F26, COL_WHITE, 190, 18);
    ui.chart = lv_chart_create(b);
    lv_obj_remove_style_all(ui.chart);
    lv_obj_set_pos(ui.chart, 0, 56);
    lv_obj_set_size(ui.chart, 376, 140);
    lv_chart_set_type(ui.chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(ui.chart, CHART_PTS);
    lv_chart_set_update_mode(ui.chart, LV_CHART_UPDATE_MODE_SHIFT);
    lv_chart_set_range(ui.chart, LV_CHART_AXIS_PRIMARY_Y, 0, 600);
    lv_chart_set_div_line_count(ui.chart, 4, 6);
    lv_obj_set_style_bg_opa(ui.chart, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(ui.chart, lv_color_hex(0x0C0906), 0);
    lv_obj_set_style_line_color(ui.chart, lv_color_hex(COL_TRACK), 0);
    lv_obj_set_style_line_width(ui.chart, 1, 0);
    lv_obj_set_style_border_width(ui.chart, 2, 0);
    lv_obj_set_style_border_opa(ui.chart, LV_OPA_COVER, 0);
    themed(ui.chart, COL_TAN, K_BORDER);
    lv_obj_set_style_pad_all(ui.chart, 4, 0);
    lv_obj_set_style_line_width(ui.chart, 3, LV_PART_ITEMS);
    lv_obj_set_style_width(ui.chart, 0, LV_PART_INDICATOR);
    lv_obj_set_style_height(ui.chart, 0, LV_PART_INDICATOR);
    ui.ser_noz = lv_chart_add_series(ui.chart, lv_color_hex(COL_ORANGE), LV_CHART_AXIS_PRIMARY_Y);
    ui.ser_bed = lv_chart_add_series(ui.chart, lv_color_hex(COL_ICE), LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_all_value(ui.chart, ui.ser_noz, LV_CHART_POINT_NONE);
    lv_chart_set_all_value(ui.chart, ui.ser_bed, LV_CHART_POINT_NONE);
    text_at(b, "LAST 5 MIN", F16, COL_TAN, 300, 0);

    lv_obj_t *c = bay(pnl, 0, 258, 400, 180, COL_LILAC, "FABRICATOR CONTROL");
    tog_pair(c, 0, 0, 110, 136, 40, COL_LILAC, "ON", "PRINTER POWER", "OFF", HK_K_OUTLET, HA_E_K_OUTLET);
    button(c, 0, 50, 112, 40, COL_GOLD, SH_L, "PAUSE", F20, LV_ALIGN_CENTER, press_cb, (void *)HA_E_K_BTN("pause_print"));
    button(c, 118, 50, 112, 40, COL_GREEN, SH_SQ, "RESUME", F20, LV_ALIGN_CENTER, press_cb, (void *)HA_E_K_BTN("resume_print"));
    confirm_button(c, 236, 50, 120, 40, COL_RED, SH_R, "CANCEL", F16, cancel_print);
    text_at(c, "ACE PRO", F16, COL_TAN, 0, 98);
    for (int i = 0; i < 4; i++) {
        ui.ace[i] = box(c, 64 + i * 74, 96, 70, 24, COL_TRACK, 4);
        lv_obj_t *l = text(ui.ace[i], "--", F16, COL_PEACH);
        lv_obj_center(l);
    }

    /* Gantry jog: blue circle, amber cross (X/Y), Z column, homing */
    lv_obj_t *d = bay(pnl, 420, 258, 420, 180, COL_ICE, "GANTRY JOG  //  XY  \xC2\xB7  Z  \xC2\xB7  HOME");
    const int D = 148, cx = D / 2, cy = D / 2 - 6, arm = 42, half = arm / 2, inner = 24, len = 66;
    box(d, cx - D / 2, cy - D / 2, D, D, COL_BLUE, LV_RADIUS_CIRCLE);
    box(d, cx - D / 2 + 10, cy - D / 2 + 10, D - 20, D - 20, 0x1C3C8C, LV_RADIUS_CIRCLE);
    button(d, cx - half, cy - len, arm, len - inner, COL_AMBER, SH_T, "Y+", F16, LV_ALIGN_CENTER, press_cb, (void *)HA_E_K_BTN("move_y_plus"));
    button(d, cx - half, cy + inner, arm, len - inner, COL_AMBER, SH_B, "Y-", F16, LV_ALIGN_CENTER, press_cb, (void *)HA_E_K_BTN("move_y_minus"));
    button(d, cx - len, cy - half, len - inner, arm, COL_AMBER, SH_L, "X-", F16, LV_ALIGN_CENTER, press_cb, (void *)HA_E_K_BTN("move_x_minus"));
    button(d, cx + inner, cy - half, len - inner, arm, COL_AMBER, SH_R, "X+", F16, LV_ALIGN_CENTER, press_cb, (void *)HA_E_K_BTN("move_x_plus"));
    button(d, cx - 20, cy - 20, 40, 40, 0xE08A00, SH_CIRCLE, "XY", F16, LV_ALIGN_CENTER, press_cb, (void *)HA_E_K_BTN("home_x_and_y"));
    button(d, 166, 0, 90, 64, COL_ICE, SH_T, "Z+", F20, LV_ALIGN_CENTER, press_cb, (void *)HA_E_K_BTN("move_z_plus"));
    button(d, 166, 70, 90, 64, COL_ICE, SH_B, "Z-", F20, LV_ALIGN_CENTER, press_cb, (void *)HA_E_K_BTN("move_z_minus"));
    button(d, 264, 0, 112, 40, COL_SKY, SH_R, "HOME ALL", F16, LV_ALIGN_CENTER, press_cb, (void *)HA_E_K_BTN("home_all_axes"));
    button(d, 264, 46, 112, 40, COL_SKY, SH_R, "HOME Z", F16, LV_ALIGN_CENTER, press_cb, (void *)HA_E_K_BTN("home_z_axis"));
    button(d, 264, 92, 112, 40, COL_TAN, SH_R, "MOTORS OFF", F16, LV_ALIGN_CENTER, press_cb, (void *)HA_E_K_BTN("release_motors"));
}

static void refresh_replicator(void)
{
    char b[64], s[64], u[16];
    lcars_ha_value(HK_TEMP_UNIT, u, sizeof u);
    int prog = lcars_ha_int(HK_K_PROGRESS, -1);
    if (prog >= 0) {
        snprintf(b, sizeof b, "%d%%", prog);
        gauge_set(&ui.g_prog, prog, b);
    } else {
        gauge_set(&ui.g_prog, 0, "--");
    }
    ha_txt(HK_K_JOB_STATE, b, sizeof b);
    ha_txt(HK_K_STATUS, s, sizeof s);
    lv_label_set_text_fmt(ui.k_state, "%s", strcmp(b, "--") ? b : s);
    if (!lcars_ha_value(HK_K_JOB_NAME, b, sizeof b) || !lcars_ha_is_avail(HK_K_JOB_NAME)) snprintf(b, sizeof b, "NO JOB");
    lv_label_set_text(ui.k_name, b);
    int layer = lcars_ha_int(HK_K_LAYER, -1), layers = lcars_ha_int(HK_K_LAYERS, -1);
    if (layer >= 0 && layers > 0) lv_label_set_text_fmt(ui.k_layer, "LAYER %d / %d", layer, layers);
    else lv_label_set_text(ui.k_layer, "LAYER --");
    int rem = lcars_ha_int(HK_K_REMAIN, -1), el = lcars_ha_int(HK_K_ELAPSED, -1);
    if (rem >= 0) lv_label_set_text_fmt(ui.k_time, "%dH %02dM LEFT  \xC2\xB7  %dM RUN", rem / 60, rem % 60, el < 0 ? 0 : el);
    else lv_label_set_text(ui.k_time, "REMAINING --");

    int noz = lcars_ha_int(HK_K_NOZZLE, -999), noz_t = lcars_ha_int(HK_K_NOZZLE_T, -999);
    int bed = lcars_ha_int(HK_K_BED, -999), bed_t = lcars_ha_int(HK_K_BED_T, -999);
    if (noz > -999) lv_label_set_text_fmt(ui.k_nozzle, "%d / %d%s", noz, noz_t > -999 ? noz_t : 0, u);
    else lv_label_set_text(ui.k_nozzle, "--");
    if (bed > -999) lv_label_set_text_fmt(ui.k_bed, "%d / %d%s", bed, bed_t > -999 ? bed_t : 0, u);
    else lv_label_set_text(ui.k_bed, "--");
    bool fahr = strchr(u, 'F') != NULL;
    static int chart_max;
    if (chart_max != (fahr ? 600 : 320)) {   /* set_range always redraws the chart */
        chart_max = fahr ? 600 : 320;
        lv_chart_set_range(ui.chart, LV_CHART_AXIS_PRIMARY_Y, 0, chart_max);
    }
    if (lv_tick_elaps(ui.chart_tick) >= 5000 && noz > -999) {   /* 60 points x 5 s */
        ui.chart_tick = lv_tick_get();
        lv_chart_set_next_value(ui.chart, ui.ser_noz, (lv_coord_t)noz);
        lv_chart_set_next_value(ui.chart, ui.ser_bed, (lv_coord_t)(bed > -999 ? bed : 0));
    }

    int slot = lcars_ha_int(HK_K_ACE_SLOT, 0);
    for (int i = 0; i < 4; i++) {
        ha_txt((lcars_ha_key_t)(HK_K_ACE_1 + i), b, sizeof b);
        if (strlen(b) > 8) b[8] = 0; /* "PLA HIGH SPEED" -> "PLA HIGH" */
        lv_obj_t *l = lv_obj_get_child(ui.ace[i], 0);
        if (strcmp(lv_label_get_text(l), b) != 0) {
            lv_label_set_text(l, b);
            lv_obj_center(l);
        }
        themed(ui.ace[i], slot == i + 1 ? COL_VIOLET : COL_TRACK, K_BG);
        themed(l, slot == i + 1 ? COL_BLACK : COL_PEACH, K_TEXT);
    }
}

/* ------------------------------------------------------------------ */
/* Tab 5: System / settings                                            */
/* ------------------------------------------------------------------ */
static const char *const MODES[6] = { "green_alert", "yellow_alert", "red_alert", "blue_alert", "gray_alert", "black_alert" };

static void bl_apply(int v)
{
    lcars_hal_set_backlight((uint8_t)v);
    lv_label_set_text_fmt(ui.bl_val, "%d%%", v);
}

static void bl_cb(lv_event_t *e)
{
    bl_apply(lv_slider_get_value(lv_event_get_target(e)));
}

static void bl_preset_cb(lv_event_t *e)
{
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    lv_slider_set_value(ui.bl_slider, v, LV_ANIM_ON);
    bl_apply(v);
}

static void alert_mode_apply(const char *mode);

static void set_alert_mode(const char *mode)
{
    char extra[48];
    snprintf(extra, sizeof extra, "\"option\":\"%s\"", mode);
    lcars_ha_service("input_select", "select_option", HA_E_ALERT_MODE, extra);
    ui.alert_local = true;
    ui.alert_local_tick = lv_tick_get();
    alert_mode_apply(mode);
}

static void mode_cb(lv_event_t *e)
{
    set_alert_mode(MODES[(int)(intptr_t)lv_event_get_user_data(e)]);
}

static void build_system(lv_obj_t *pnl)
{
    lv_obj_t *a = bay(pnl, 0, 8, 400, 150, COL_SKY, "DISPLAY  //  BACKLIGHT");
    ui.bl_val = text_at(a, "--%", F34, COL_WHITE, 0, 0);
    ui.bl_slider = slider(a, 90, 14, 256, 22, 5, 100, COL_SKY);
    lv_slider_set_value(ui.bl_slider, lcars_hal_get_backlight(), LV_ANIM_OFF);
    lv_obj_add_event_cb(ui.bl_slider, bl_cb, LV_EVENT_VALUE_CHANGED, NULL);
    static const int presets[] = { 25, 50, 75, 100 };
    for (int i = 0; i < 4; i++) {
        char b[8];
        snprintf(b, sizeof b, "%d", presets[i]);
        button(a, i * 88, 62, 82, 40, i % 2 ? COL_ICE : COL_SKY, i == 0 ? SH_L : i == 3 ? SH_R : SH_SQ, b, F20,
               LV_ALIGN_CENTER, bl_preset_cb, (void *)(intptr_t)presets[i]);
    }
    lv_label_set_text_fmt(ui.bl_val, "%d%%", lcars_hal_get_backlight());

    lv_obj_t *b = bay(pnl, 0, 176, 400, 262, COL_LILAC, "TELEMETRY");
    static const char *const vn[] = { "HEAP", "HEAP LOW", "PSRAM", "BATT", "BL" };
    static const uint32_t vc[] = { COL_ORANGE, COL_GOLD, COL_LILAC, COL_GREEN, COL_SKY };
    for (int i = 0; i < 5; i++) {
        int x = 8 + i * 70;
        ui.vbar_val[i] = text_at(b, "--", F20, vc[i], x, 0);
        ui.vbar[i] = hbar(b, x, 28, 44, 150, 100, vc[i]);
        text_at(b, vn[i], F16, COL_PEACH, x, 184);
    }

    lv_obj_t *c = bay(pnl, 420, 8, 420, 230, COL_ICE, "HOME ASSISTANT LINK");
    ui.link_big = text_at(c, "--", F34, COL_WHITE, 0, 0);
    ui.link_info = text_at(c, "", F16, COL_PEACH, 0, 46);
    lv_obj_set_style_text_line_space(ui.link_info, 2, 0);

    lv_obj_t *d = bay(pnl, 420, 256, 420, 182, COL_RED, "ALERT CONDITION  //  LCARDS");
    static const char *const ml[6] = { "GREEN", "YELLOW", "RED", "BLUE", "GRAY", "BLACK" };
    for (int i = 0; i < 6; i++) {
        uint32_t col = mode_col(MODES[i]);
        shape_t sh = i % 3 == 0 ? SH_L : i % 3 == 2 ? SH_R : SH_SQ;
        ui.mode_btn[i] = button(d, (i % 3) * 126, (i / 3) * 50, 120, 44, col, sh, ml[i], F20, LV_ALIGN_CENTER,
                                mode_cb, (void *)(intptr_t)i);
    }
    ui.sysinfo = text_at(d, "", F16, COL_TAN, 0, 104);
}

static const char *link_name(lcars_ha_link_t l)
{
    switch (l) {
    case HA_LINK_OK: return "ONLINE";
    case HA_LINK_CONNECTING: return "LINKING";
    case HA_LINK_AUTH_FAILED: return "TOKEN REJECTED";
    case HA_LINK_ERROR: return "NO REPLY";
    case HA_LINK_WIFI_DOWN: return "WI-FI DOWN";
    default: return "NOT CONFIGURED";
    }
}

static void refresh_system_link(const lcars_ha_stat_t *st)
{
    lv_label_set_text(ui.link_big, link_name(st->link));
    themed(ui.link_big, st->link == HA_LINK_OK ? COL_GREEN : st->link == HA_LINK_CONNECTING ? COL_GOLD : COL_RED, K_TEXT);
    lv_label_set_text_fmt(ui.link_info,
                          "NETWORK  %s\nADDRESS  %s     SIGNAL  %d DBM\n"
                          "UPDATES  %u OK  /  %u BAD\n"
                          "COMMANDS  %u SENT  /  %u FAILED\nLINK  %s",
                          st->ssid[0] ? st->ssid : "--", st->ip[0] ? st->ip : "--", st->rssi,
                          (unsigned)st->polls_ok, (unsigned)st->polls_err,
                          (unsigned)st->calls_ok, (unsigned)st->calls_err,
                          st->transport[0] ? st->transport : "--");
}

/* ------------------------------------------------------------------ */
/* Alert condition (HA input_select <-> console alert visuals)         */
/* ------------------------------------------------------------------ */
static void alert_timer_cb(lv_timer_t *t)
{
    (void)t;
    if (!s_alert) return;
    ui.flash_phase = !ui.flash_phase;
    if (ui.flash_phase) lv_obj_clear_flag(ui.alert_banner, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(ui.alert_banner, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < ui.nflash; i++) {
        if (ui.flash_phase) themed_reapply(ui.flash[i]);
        else lv_obj_set_style_bg_color(ui.flash[i], lv_color_hex(s_alert->flash_col), 0);
    }
}

static void alert_visuals(const alert_def_t *a)
{
    if (a == s_alert) return;
    s_alert = a;
    themed_reapply_all();
    if (a) {
        lv_label_set_text(ui.alert_banner, a->banner);
        lv_obj_set_style_text_color(ui.alert_banner, lv_color_hex(a->banner_col), 0);
        lv_obj_add_flag(ui.title, LV_OBJ_FLAG_HIDDEN);
        ui.flash_phase = false;
        alert_timer_cb(NULL);
        if (!ui.alert_timer) ui.alert_timer = lv_timer_create(alert_timer_cb, 600, NULL);
    } else {
        if (ui.alert_timer) lv_timer_del(ui.alert_timer);
        ui.alert_timer = NULL;
        lv_obj_add_flag(ui.alert_banner, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(ui.title, LV_OBJ_FLAG_HIDDEN);
    }
}

static void alert_mode_apply(const char *mode)
{
    if (!mode[0] || !strcmp(mode, ui.alert_mode)) return;
    snprintf(ui.alert_mode, sizeof ui.alert_mode, "%s", mode);
    char name[24];
    snprintf(name, sizeof name, "%s", mode);
    char *us = strchr(name, '_');
    if (us) *us = 0;
    upcase(name);
    lv_label_set_text_fmt(ui.cond_lbl, "CONDITION %s", name);
    lv_obj_center(ui.cond_lbl);
    themed(ui.cond_box, mode_col(mode), K_BG);
    for (int i = 0; i < 6; i++) {
        lv_obj_set_style_border_width(lv_obj_get_child(ui.mode_btn[i], 0), strcmp(MODES[i], mode) ? 0 : 4, 0);
        lv_obj_set_style_border_color(lv_obj_get_child(ui.mode_btn[i], 0), lv_color_hex(COL_WHITE), 0);
        lv_obj_set_style_border_opa(lv_obj_get_child(ui.mode_btn[i], 0), LV_OPA_COVER, 0);
    }
    const alert_def_t *def = NULL;
    for (int i = 0; i < ALERT_N; i++)
        if (!strcmp(ALERTS[i].key, mode)) def = &ALERTS[i];
    alert_visuals(def);
}

void lcars_ui_set_red_alert(bool on)
{
    if (!ui.root) return;
    set_alert_mode(on ? "red_alert" : "green_alert");
}

bool lcars_ui_alert_banner_hidden(void)
{
    return !ui.alert_banner || lv_obj_has_flag(ui.alert_banner, LV_OBJ_FLAG_HIDDEN);
}

bool lcars_ui_get_red_alert(void)
{
    return s_alert == &ALERTS[0];
}

/* ------------------------------------------------------------------ */
/* Live data                                                           */
/* ------------------------------------------------------------------ */
static void fmt_bytes(char *buf, size_t n, uint32_t b)
{
    if (b >= 1024u * 1024u)
        snprintf(buf, n, "%u.%u MB", (unsigned)(b / (1024u * 1024u)), (unsigned)((b % (1024u * 1024u)) * 10u / (1024u * 1024u)));
    else
        snprintf(buf, n, "%u KB", (unsigned)(b / 1024u));
}

static int pct_used(uint32_t free_b, uint32_t total)
{
    if (total == 0) return 0;
    return (int)(100ull * (total - free_b) / total);
}

static void refresh_ha(void)
{
    lcars_ha_stat_t st;
    lcars_ha_get_stat(&st);
    refresh_ops(&st);
    refresh_system_link(&st);
    refresh_mesh();
    refresh_holiday();
    refresh_replicator();
    for (int i = 0; i < s_ntogs; i++) tog_render(&s_togs[i]);

    char mode[24];
    bool local = ui.alert_local && lv_tick_elaps(ui.alert_local_tick) < HOLD_MS;
    if (!local && lcars_ha_value(HK_ALERT_MODE, mode, sizeof mode) && lcars_ha_is_avail(HK_ALERT_MODE)) {
        ui.alert_local = false;
        alert_mode_apply(mode);
    }
}

void lcars_ui_refresh_live(void)
{
    if (!ui.root) return;
    lcars_time_t t;
    if (lcars_hal_get_time(&t)) {
        static const char *const wd[] = { "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT" };
        static const int tt[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
        int y = t.year - (t.month < 3);
        int w = (y + y / 4 - y / 100 + y / 400 + tt[(t.month - 1) % 12] + t.day) % 7;
        lv_label_set_text_fmt(ui.clock, "%02d:%02d:%02d", t.hour, t.min, t.sec);
        lv_label_set_text_fmt(ui.date, "%04d.%02d.%02d  %s", t.year, t.month, t.day, wd[w]);
        /* playful stardate: (year-2000)*1000 + fraction of year */
        int frac = (t.yday * 24 + t.hour) * 10000 / (365 * 24);
        lv_label_set_text_fmt(ui.stardate, "STARDATE %d.%d", (t.year - 2000) * 1000 + frac / 10, frac % 10);
    } else {
        lv_label_set_text(ui.clock, "--:--:--");
    }

    int bat = lcars_hal_get_battery_pct();
    bool chg = lcars_hal_is_charging();
    if (bat >= 0) lv_label_set_text_fmt(ui.batt_big, "%d%%%s", bat, chg ? "+" : "");
    else lv_label_set_text(ui.batt_big, "EXT");

    lcars_mem_t m;
    lcars_hal_get_mem(&m);
    uint8_t bl = lcars_hal_get_backlight();
    int v[5];
    v[0] = pct_used(m.heap_free, m.heap_total);
    v[1] = pct_used(m.heap_min_free, m.heap_total);
    v[2] = pct_used(m.psram_free, m.psram_total);
    v[3] = bat < 0 ? 0 : bat;
    v[4] = bl;
    for (int i = 0; i < 5; i++) {
        lv_bar_set_value(ui.vbar[i], v[i], LV_ANIM_OFF);
        if (i == 3 && bat < 0) lv_label_set_text(ui.vbar_val[i], "--");
        else lv_label_set_text_fmt(ui.vbar_val[i], "%d%%", v[i]);
    }

    char hb[16], pb[16];
    fmt_bytes(hb, sizeof hb, m.heap_free);
    fmt_bytes(pb, sizeof pb, m.psram_free);
    uint32_t up = lcars_hal_uptime_s();
    lv_label_set_text_fmt(ui.sysinfo, "%s  \xC2\xB7  LVGL %d.%d.%d  \xC2\xB7  UP %ud %02u:%02u:%02u\nHEAP %s  \xC2\xB7  PSRAM %s FREE",
                          lcars_hal_platform_name(), LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH,
                          (unsigned)(up / 86400), (unsigned)(up / 3600 % 24), (unsigned)(up / 60 % 60),
                          (unsigned)(up % 60), hb, pb);

    confirm_tick();
    uint32_t gen = lcars_ha_generation();
    if (gen != ui.ha_gen) {
        ui.ha_gen = gen;
        refresh_ha();
    } else {
        /* expire optimistic holds even without new data */
        for (int i = 0; i < s_ntogs; i++)
            if (s_togs[i].local >= 0 && lv_tick_elaps(s_togs[i].local_tick) >= HOLD_MS) {
                s_togs[i].local = -1;
                tog_render(&s_togs[i]);
            }
    }
}

static void live_timer_cb(lv_timer_t *t)
{
    (void)t;
    lcars_ui_refresh_live();
}

/* ------------------------------------------------------------------ */
/* Public API                                                          */
/* ------------------------------------------------------------------ */
void lcars_ui_show_tab(lcars_tab_t tab)
{
    if (!ui.root || tab >= LCARS_TAB_COUNT) return;
    ui.tab = tab;
    for (int i = 0; i < LCARS_TAB_COUNT; i++) {
        if (i == (int)tab) lv_obj_clear_flag(ui.panel[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(ui.panel[i], LV_OBJ_FLAG_HIDDEN);
        button_set_color(ui.tab_btn[i], i == (int)tab ? COL_WHITE : TAB_COLS[i]);
    }
    lv_label_set_text(ui.title, TAB_TITLES[tab]);
    themed(ui.title, TAB_COLS[tab], K_TEXT);
}

void lcars_ui_create(lv_obj_t *parent)
{
    if (!parent) parent = lv_scr_act();
    memset(&ui, 0, sizeof ui);
    s_nthemed = 0;
    s_ntogs = 0;
    s_nconfirms = 0;
    s_alert = NULL;

    lv_obj_set_style_bg_color(parent, lv_color_hex(COL_BLACK), 0);
    lv_obj_set_style_bg_opa(parent, LV_OPA_COVER, 0);
    lv_obj_clear_flag(parent, LV_OBJ_FLAG_SCROLLABLE);

    ui.root = plain(parent, 0, 0, LCARS_HOR_RES, LCARS_VER_RES);
    lv_obj_set_style_bg_color(ui.root, lv_color_hex(COL_BLACK), 0);
    lv_obj_set_style_bg_opa(ui.root, LV_OPA_COVER, 0);

    build_frame(ui.root);
    for (int i = 0; i < LCARS_TAB_COUNT; i++)
        ui.panel[i] = plain(ui.root, CONTENT_X, CONTENT_Y, CONTENT_W, CONTENT_H);
    build_ops(ui.panel[LCARS_TAB_OPS]);
    build_mesh(ui.panel[LCARS_TAB_MESH]);
    build_holiday(ui.panel[LCARS_TAB_HOLIDAY]);
    build_replicator(ui.panel[LCARS_TAB_REPLICATOR]);
    build_system(ui.panel[LCARS_TAB_SYSTEM]);

    alert_mode_apply("green_alert");
    lcars_ui_show_tab(LCARS_TAB_OPS);
    ui.ha_gen = lcars_ha_generation() - 1; /* force a first HA refresh */
    lcars_ui_refresh_live();
    lv_timer_create(live_timer_cb, 1000, NULL);
}
