/*
 * lcars_ui.c - LCARS "Picard / Deep Space" operations console
 * 1024x600, LVGL 8.4, plain C. Shared verbatim by the ESP32-P4 firmware
 * and the desktop simulator. Platform access only through lcars_hal.h.
 *
 * Layout (pixels):
 *   header  y   0..96   : bottom-left elbow + segmented bar, title, clock
 *   frame   y 102..600  : top-left elbow, 5 sidebar tab buttons,
 *                         bottom-left elbow with battery readout
 *   content x 176..1016, y 132..570  (840 x 438), one panel per tab
 */
#include "lcars_ui.h"
#include "lcars_hal.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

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
#define COL_GOLD    0xFFCC66
#define COL_PEACH   0xFFCC99
#define COL_TAN     0xDDAA77
#define COL_LILAC   0xCC99CC
#define COL_PURPLE  0x9977CC
#define COL_VIOLET  0x9999FF
#define COL_SKY     0x99CCFF
#define COL_ICE     0x77AAEE
#define COL_BLUE    0x2F5FD0   /* D-pad circle */
#define COL_AMBER   0xFFAA00   /* D-pad cross  */
#define COL_RED     0xDD4444
#define COL_GREEN   0x66CC99
#define COL_WHITE   0xFFF2DD
#define COL_TRACK   0x2A221C   /* gauge / bar tracks */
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
static bool s_alert;

static uint32_t alert_map(uint32_t c)
{
    if (c == COL_BLACK) return COL_BLACK;
    int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    int l = (r * 30 + g * 59 + b * 11) / 100;
    if (l > 200) return 0xFF7766;
    if (l > 150) return 0xFF4433;
    if (l > 100) return 0xCC2222;
    if (l > 50)  return 0x881111;
    return 0x330808;
}

static void themed_apply(const themed_t *t)
{
    lv_color_t c = lv_color_hex(s_alert ? alert_map(t->col) : t->col);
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

static uint32_t dim(uint32_t c)
{
    uint32_t r = ((c >> 16) & 0xFF) * 35 / 100;
    uint32_t g = ((c >> 8) & 0xFF) * 35 / 100;
    uint32_t b = (c & 0xFF) * 35 / 100;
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
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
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
/* Global UI state                                                     */
/* ------------------------------------------------------------------ */
static const char *const TAB_NAMES[LCARS_TAB_COUNT] = { "OPS", "MESH", "HOLIDAY", "SENSORS", "SYSTEM" };
static const char *const TAB_CODES[LCARS_TAB_COUNT] = { "01", "02", "03", "04", "05" };
static const char *const TAB_TITLES[LCARS_TAB_COUNT] = {
    "OPERATIONS OVERVIEW", "ZIGBEE MESH  //  LQI", "HOLIDAY OPERATIONS",
    "SENSOR TELEMETRY", "SYSTEM CONFIGURATION"
};
static const uint32_t TAB_COLS[LCARS_TAB_COUNT] = { COL_ORANGE, COL_LILAC, COL_GOLD, COL_VIOLET, COL_SKY };

static struct {
    lv_obj_t *root;
    lv_obj_t *tab_btn[LCARS_TAB_COUNT];
    lv_obj_t *panel[LCARS_TAB_COUNT];
    lcars_tab_t tab;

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

    /* ops */
    gauge_t g_power, g_temp, g_hum;
    lv_obj_t *cond_box, *cond_lbl;

    /* mesh */
    lv_obj_t *mesh_node[LCARS_MESH_MAX];
    lv_obj_t *mesh_line[LCARS_MESH_MAX];
    lv_obj_t *mesh_bar[LCARS_MESH_MAX];
    lv_obj_t *mesh_val[LCARS_MESH_MAX];
    lv_obj_t *mesh_name[LCARS_MESH_MAX];
    lv_obj_t *mesh_detail;
    int mesh_sel;

    /* sensors */
    lv_obj_t *chart;
    lv_chart_series_t *ser_in, *ser_out;
    lv_obj_t *chart_title;
    lv_obj_t *room_tile[6];
    int room_sel;

    /* system */
    lv_obj_t *bl_slider, *bl_val;
    lv_obj_t *vbar[5], *vbar_val[5];
    lv_obj_t *alert_btn;
    lv_obj_t *dpad_log;
    lv_obj_t *sysinfo;
    char dpad_hist[64];
    lcars_dpad_cb_t dpad_cb;
} ui;

/* ------------------------------------------------------------------ */
/* Header / frame                                                      */
/* ------------------------------------------------------------------ */
static void tab_btn_cb(lv_event_t *e)
{
    lcars_ui_show_tab((lcars_tab_t)(intptr_t)lv_event_get_user_data(e));
}

static void build_frame(lv_obj_t *root)
{
    /* --- header: ⌞ elbow + segmented bar --- */
    lv_obj_t *e1 = elbow(root, 0, 0, 470, 96, SIDE_W, BAR_H, 46, 22, COL_ORANGE, true);
    ui.flash[ui.nflash++] = lv_obj_get_user_data(e1);
    lv_obj_t *l = text(e1, "LCARS 47", F20, COL_BLACK);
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
    lv_obj_align(ui.clock, LV_ALIGN_TOP_RIGHT, -8, -6);
    ui.stardate = text(root, "STARDATE -----.-", F20, COL_LILAC);
    lv_obj_align(ui.stardate, LV_ALIGN_TOP_RIGHT, -210, 10);
    ui.date = text(root, "----.--.--", F20, COL_SKY);
    lv_obj_align(ui.date, LV_ALIGN_TOP_RIGHT, -210, 38);

    /* --- main frame: ⌜ elbow + segmented bar --- */
    lv_obj_t *e2 = elbow(root, 0, 102, 470, 74, SIDE_W, BAR_H, 46, 22, COL_PEACH, false);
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
    ui.flash[ui.nflash++] = lv_obj_get_user_data(e3);
    text_at(e3, "PWR", F16, COL_BLACK, 10, 6);
    ui.batt_big = text_at(e3, "---%", F34, COL_BLACK, 10, 22);
    box(root, 470 + GAP, 600 - BAR_H, 300, BAR_H, COL_VIOLET, 0);
    box(root, 776 + GAP, 600 - BAR_H, 80, BAR_H, COL_ORANGE, 0);
    button(root, 862 + GAP, 600 - BAR_H, 156, BAR_H, COL_LILAC, SH_R, NULL, NULL, LV_ALIGN_CENTER, NULL, NULL);
}

/* ------------------------------------------------------------------ */
/* Tab 1: Ops overview                                                 */
/* ------------------------------------------------------------------ */
typedef struct {
    lv_obj_t *l, *r;
    uint32_t col;
    uint8_t sel; /* 0 = left, 1 = right */
} pair_t;

#define MAX_PAIRS 8
static pair_t s_pairs[MAX_PAIRS];
static int s_npairs;

static void pair_apply(pair_t *pr)
{
    button_set_color(pr->l, pr->sel == 0 ? pr->col : dim(pr->col));
    button_set_color(pr->r, pr->sel == 1 ? pr->col : dim(pr->col));
}

static void pair_cb(lv_event_t *e)
{
    pair_t *pr = lv_event_get_user_data(e);
    pr->sel = (lv_event_get_current_target(e) == pr->r) ? 1 : 0;
    pair_apply(pr);
}

/* Opposing paired control: (LEFT pill] caption [RIGHT pill) */
static pair_t *pair(lv_obj_t *p, int x, int y, int bw, int cw, int h, uint32_t col,
                    const char *ltxt, const char *caption, const char *rtxt, uint8_t sel)
{
    if (s_npairs >= MAX_PAIRS) return NULL;
    pair_t *pr = &s_pairs[s_npairs++];
    pr->col = col;
    pr->sel = sel;
    pr->l = button(p, x, y, bw, h, col, SH_L, ltxt, F20, LV_ALIGN_LEFT_MID, pair_cb, pr);
    lv_obj_t *cap = text(p, caption, F20, col);
    lv_obj_set_width(cap, cw);
    lv_obj_set_style_text_align(cap, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(cap, x + bw, y + (h - 24) / 2);
    box(p, x + bw + 6, y, 4, h, dim(col), 0);
    box(p, x + bw + cw - 10, y, 4, h, dim(col), 0);
    pr->r = button(p, x + bw + cw, y, bw, h, col, SH_R, rtxt, F20, LV_ALIGN_RIGHT_MID, pair_cb, pr);
    pair_apply(pr);
    return pr;
}

static void build_ops(lv_obj_t *pnl)
{
    lv_obj_t *a = bay(pnl, 0, 8, 560, 232, COL_ORANGE, "PRIMARY SYSTEMS");
    ui.g_power = gauge(a, 8, 6, 160, COL_ORANGE, "HOUSE LOAD");
    ui.g_temp = gauge(a, 180, 6, 160, COL_GOLD, "INDOOR TEMP");
    ui.g_hum = gauge(a, 352, 6, 160, COL_SKY, "HUMIDITY");

    lv_obj_t *b = bay(pnl, 580, 8, 260, 232, COL_LILAC, "CONDITION");
    ui.cond_box = box(b, 0, 4, 216, 44, COL_GREEN, 22);
    ui.cond_lbl = text(ui.cond_box, "CONDITION GREEN", F26, COL_BLACK);
    lv_obj_center(ui.cond_lbl);
    static const char *const sys[] = { "HA CORE", "ZIGBEE2MQTT", "WLED  3/3", "ESPHOME  5/5" };
    static const char *const st[] = { "ONLINE", "ONLINE", "NOMINAL", "NOMINAL" };
    for (int i = 0; i < 4; i++) {
        box(b, 0, 62 + i * 34, 14, 24, i % 2 ? COL_VIOLET : COL_SKY, 0);
        text_at(b, sys[i], F20, COL_PEACH, 24, 62 + i * 34);
        lv_obj_t *s = text(b, st[i], F20, COL_GREEN);
        lv_obj_set_pos(s, 150, 62 + i * 34);
    }

    lv_obj_t *c = bay(pnl, 0, 258, 840, 180, COL_PEACH, "PAIRED CONTROLS");
    pair(c, 10, 20, 120, 130, 48, COL_ORANGE, "ALL ON", "LIGHTING", "ALL OFF", 1);
    pair(c, 412, 20, 120, 130, 48, COL_VIOLET, "HEAT", "CLIMATE", "COOL", 0);
    pair(c, 10, 88, 120, 130, 48, COL_RED, "ARM", "SECURITY", "DISARM", 1);
    pair(c, 412, 88, 120, 130, 48, COL_SKY, "DAY", "SCENE", "NIGHT", 0);

    lcars_ui_set_power_kw(2.4f);
    lcars_ui_set_indoor_temp_c(21.5f);
    lcars_ui_set_humidity_pct(46);
}

/* ------------------------------------------------------------------ */
/* Tab 2: Zigbee mesh                                                  */
/* ------------------------------------------------------------------ */
typedef struct {
    const char *name;
    uint8_t type;   /* 0 coordinator, 1 router, 2 end device */
    int8_t parent;
    uint8_t lqi;
} zdev_t;

static zdev_t s_mesh[LCARS_MESH_MAX] = {
    { "COORDINATOR",  0, -1, 255 },
    { "KITCHEN PLUG", 1, 0, 228 },
    { "HALL REPEATER", 1, 0, 196 },
    { "GARAGE PLUG",  1, 0, 142 },
    { "OFFICE PLUG",  1, 0, 210 },
    { "FRONT DOOR",   2, 2, 118 },
    { "MOTION HALL",  2, 2, 164 },
    { "GARAGE TILT",  2, 3, 61 },
    { "FREEZER TEMP", 2, 3, 88 },
    { "DESK BUTTON",  2, 4, 181 },
    { "WINDOW LR",    2, 1, 152 },
    { "LEAK SENSOR",  2, 1, 39 },
};
static lv_point_t s_mesh_pts[LCARS_MESH_MAX][2];

static uint32_t lqi_col(uint8_t lqi)
{
    if (lqi >= 150) return COL_SKY;
    if (lqi >= 80) return COL_GOLD;
    return COL_RED;
}

static uint32_t type_col(uint8_t type)
{
    return type == 0 ? COL_ORANGE : type == 1 ? COL_LILAC : COL_PEACH;
}

static void mesh_select(int idx)
{
    static const char *const types[] = { "COORDINATOR", "ROUTER", "END DEVICE" };
    if (ui.mesh_sel >= 0) {
        themed(ui.mesh_name[ui.mesh_sel], COL_PEACH, K_TEXT);
        lv_obj_set_style_border_width(ui.mesh_node[ui.mesh_sel], 0, 0);
    }
    ui.mesh_sel = idx;
    themed(ui.mesh_name[idx], COL_WHITE, K_TEXT);
    lv_obj_set_style_border_width(ui.mesh_node[idx], 3, 0);
    lv_obj_set_style_border_color(ui.mesh_node[idx], lv_color_hex(COL_WHITE), 0);
    lv_obj_set_style_border_opa(ui.mesh_node[idx], LV_OPA_COVER, 0);
    const zdev_t *d = &s_mesh[idx];
    if (d->type == 0) {
        lv_label_set_text_fmt(ui.mesh_detail, "%s  //  %s  //  CHANNEL 15  //  PAN 0x1A62",
                              d->name, types[d->type]);
    } else {
        lv_label_set_text_fmt(ui.mesh_detail, "%s  //  %s  //  LQI %d  //  VIA %s", d->name,
                              types[d->type], d->lqi, s_mesh[d->parent].name);
    }
}

static void mesh_cb(lv_event_t *e)
{
    mesh_select((int)(intptr_t)lv_event_get_user_data(e));
}

static void build_mesh(lv_obj_t *pnl)
{
    lv_obj_t *a = bay(pnl, 0, 8, 430, 430, COL_LILAC, "MESH TOPOLOGY");
    const int cx = 193, cy = 180;
    int px[LCARS_MESH_MAX], py[LCARS_MESH_MAX];
    int child_n[LCARS_MESH_MAX] = { 0 }, child_i[LCARS_MESH_MAX] = { 0 };
    for (int i = 0; i < LCARS_MESH_MAX; i++)
        if (s_mesh[i].parent >= 0) child_n[s_mesh[i].parent]++;

    /* positions: coordinator centre, routers on r=95, end devices fanned at r=165 */
    int router_k = 0;
    for (int i = 0; i < LCARS_MESH_MAX; i++) {
        if (s_mesh[i].type == 0) { px[i] = cx; py[i] = cy; }
        else if (s_mesh[i].type == 1) {
            float ang = (float)(M_PI / 4 + router_k * M_PI / 2);
            px[i] = cx + (int)(95 * cosf(ang));
            py[i] = cy + (int)(95 * sinf(ang));
            router_k++;
        }
    }
    for (int i = 0; i < LCARS_MESH_MAX; i++) {
        if (s_mesh[i].type != 2) continue;
        int p = s_mesh[i].parent;
        float base = atan2f((float)(py[p] - cy), (float)(px[p] - cx));
        int n = child_n[p], k = child_i[p]++;
        float ang = base + (n > 1 ? (k - (n - 1) / 2.0f) * 0.55f : 0.0f);
        px[i] = cx + (int)(160 * cosf(ang));
        py[i] = cy + (int)(160 * sinf(ang));
    }

    /* links first (below nodes) */
    for (int i = 0; i < LCARS_MESH_MAX; i++) {
        ui.mesh_line[i] = NULL;
        if (s_mesh[i].parent < 0) continue;
        int p = s_mesh[i].parent;
        s_mesh_pts[i][0].x = (lv_coord_t)px[p];
        s_mesh_pts[i][0].y = (lv_coord_t)py[p];
        s_mesh_pts[i][1].x = (lv_coord_t)px[i];
        s_mesh_pts[i][1].y = (lv_coord_t)py[i];
        lv_obj_t *ln = lv_line_create(a);
        lv_obj_remove_style_all(ln);
        lv_line_set_points(ln, s_mesh_pts[i], 2);
        lv_obj_set_style_line_width(ln, s_mesh[i].type == 1 ? 5 : 3, 0);
        lv_obj_set_style_line_rounded(ln, true, 0);
        themed(ln, lqi_col(s_mesh[i].lqi), K_LINE);
        ui.mesh_line[i] = ln;
    }
    /* nodes */
    for (int i = 0; i < LCARS_MESH_MAX; i++) {
        int d = s_mesh[i].type == 0 ? 44 : s_mesh[i].type == 1 ? 28 : 20;
        lv_obj_t *n = box(a, px[i] - d / 2, py[i] - d / 2, d, d, type_col(s_mesh[i].type), LV_RADIUS_CIRCLE);
        lv_obj_add_flag(n, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_ext_click_area(n, 10);
        lv_obj_add_event_cb(n, mesh_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        ui.mesh_node[i] = n;
    }
    lv_obj_t *lg = text_at(a, "ORANGE COORD  /  LILAC ROUTER  /  PEACH END DEVICE", F16, COL_TAN, 0, 352);
    (void)lg;
    ui.mesh_detail = text_at(a, "", F16, COL_WHITE, 0, 376);

    /* LQI list */
    lv_obj_t *b = bay(pnl, 450, 8, 390, 430, COL_VIOLET, "LINK QUALITY  (LQI 0-255)");
    for (int i = 0; i < LCARS_MESH_MAX; i++) {
        int y = 4 + i * 32;
        lv_obj_t *row = plain(b, 0, y, 346, 28);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, mesh_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        box(row, 0, 2, 10, 24, type_col(s_mesh[i].type), 0);
        ui.mesh_name[i] = text_at(row, s_mesh[i].name, F20, COL_PEACH, 16, 0);
        if (s_mesh[i].type == 0) {
            ui.mesh_bar[i] = NULL;
            ui.mesh_val[i] = text_at(row, "ROOT", F20, COL_ORANGE, 304, 0);
            continue;
        }
        ui.mesh_bar[i] = hbar(row, 128, 7, 166, 14, 255, lqi_col(s_mesh[i].lqi));
        lv_bar_set_value(ui.mesh_bar[i], s_mesh[i].lqi, LV_ANIM_OFF);
        ui.mesh_val[i] = text_at(row, "", F20, lqi_col(s_mesh[i].lqi), 304, 0);
        lv_label_set_text_fmt(ui.mesh_val[i], "%d", s_mesh[i].lqi);
    }
    ui.mesh_sel = -1;
    mesh_select(0);
}

/* ------------------------------------------------------------------ */
/* Tab 3: Holiday ops (WLED + ESPHome)                                 */
/* ------------------------------------------------------------------ */
static const char *const FX_NAMES[] = { "SOLID", "TWINKLE", "CANDY CANE", "CHASE", "RAINBOW", "FIREWORKS" };
#define FX_COUNT ((int)(sizeof FX_NAMES / sizeof FX_NAMES[0]))
static const uint32_t SWATCH[] = { 0xE03030, 0x30B050, 0xFFF4E0, 0xFFB050 };

typedef struct {
    const char *name;
    const char *info;
    bool on;
    int bri;
    int fx;
    int swatch;
    lv_obj_t *bri_lbl, *fx_btn, *sw[4], *on_l, *on_r, *state;
} wled_t;

static wled_t s_wled[3] = {
    { .name = "ROOFLINE", .info = "300 LED  //  2 SEG", .on = true, .bri = 80, .fx = 2, .swatch = 0 },
    { .name = "TREE", .info = "500 LED  //  1 SEG", .on = true, .bri = 65, .fx = 1, .swatch = 2 },
    { .name = "PORCH ARCH", .info = "150 LED  //  1 SEG", .on = false, .bri = 100, .fx = 3, .swatch = 1 },
};

typedef struct {
    const char *name;
    bool on;
    lv_obj_t *btn;
} esph_t;

static esph_t s_esph[4] = {
    { .name = "SANTA INFLATABLE", .on = true }, { .name = "PORCH ARCH RELAY", .on = false },
    { .name = "TREE OUTLET", .on = true }, { .name = "SNOWMAN FAN", .on = true },
};
static bool s_holiday_mode = true;
static lv_obj_t *s_holiday_btn;

static void wled_refresh(wled_t *w)
{
    button_set_color(w->on_l, w->on ? COL_GOLD : dim(COL_GOLD));
    button_set_color(w->on_r, !w->on ? COL_GOLD : dim(COL_GOLD));
    lv_label_set_text_fmt(w->bri_lbl, "BRI %d%%", w->bri);
    lv_label_set_text_fmt(button_label(w->fx_btn), "FX  %s", FX_NAMES[w->fx]);
    for (int i = 0; i < 4; i++) {
        lv_obj_set_style_border_width(w->sw[i], i == w->swatch ? 3 : 0, 0);
    }
    lv_label_set_text(w->state, w->on ? "ACTIVE" : "STANDBY");
    themed(w->state, w->on ? COL_GREEN : COL_TAN, K_TEXT);
}

static void wled_on_cb(lv_event_t *e)
{
    wled_t *w = lv_event_get_user_data(e);
    w->on = lv_event_get_current_target(e) == w->on_l;
    wled_refresh(w);
}

static void wled_bri_cb(lv_event_t *e)
{
    wled_t *w = lv_event_get_user_data(e);
    w->bri = lv_slider_get_value(lv_event_get_target(e));
    lv_label_set_text_fmt(w->bri_lbl, "BRI %d%%", w->bri);
}

static void wled_fx_cb(lv_event_t *e)
{
    wled_t *w = lv_event_get_user_data(e);
    w->fx = (w->fx + 1) % FX_COUNT;
    wled_refresh(w);
}

static void wled_sw_cb(lv_event_t *e)
{
    lv_obj_t *t = lv_event_get_current_target(e);
    wled_t *w = lv_event_get_user_data(e);
    for (int i = 0; i < 4; i++)
        if (w->sw[i] == t) w->swatch = i;
    wled_refresh(w);
}

static void esph_refresh(esph_t *d)
{
    button_set_color(d->btn, d->on ? COL_SKY : dim(COL_SKY));
    lv_label_set_text_fmt(button_label(d->btn), "%s  %s", d->name, d->on ? "ON" : "OFF");
}

static void esph_cb(lv_event_t *e)
{
    esph_t *d = lv_event_get_user_data(e);
    d->on = !d->on;
    esph_refresh(d);
}

static void holiday_refresh(void)
{
    button_set_color(s_holiday_btn, s_holiday_mode ? COL_GOLD : dim(COL_GOLD));
    lv_label_set_text(button_label(s_holiday_btn), s_holiday_mode ? "HOLIDAY MODE  ENGAGED" : "HOLIDAY MODE  OFFLINE");
}

static void holiday_cb(lv_event_t *e)
{
    (void)e;
    s_holiday_mode = !s_holiday_mode;
    holiday_refresh();
}

static void all_dark_cb(lv_event_t *e)
{
    (void)e;
    for (int i = 0; i < 3; i++) { s_wled[i].on = false; wled_refresh(&s_wled[i]); }
    for (int i = 0; i < 4; i++) { s_esph[i].on = false; esph_refresh(&s_esph[i]); }
}

static void build_holiday(lv_obj_t *pnl)
{
    s_holiday_btn = button(pnl, 0, 6, 330, 48, COL_GOLD, SH_L, "", F26, LV_ALIGN_LEFT_MID, holiday_cb, NULL);
    holiday_refresh();
    lv_obj_t *sb = box(pnl, 336, 6, 180, 48, COL_TAN, 0);
    lv_obj_center(text(sb, "SCHEDULE 16:30 - 23:30", F20, COL_BLACK));
    lv_obj_t *sb2 = box(pnl, 522, 6, 90, 48, COL_LILAC, 0);
    lv_obj_center(text(sb2, "SUNSET +0", F20, COL_BLACK));
    button(pnl, 618, 6, 222, 48, COL_RED, SH_R, "ALL DARK", F26, LV_ALIGN_RIGHT_MID, all_dark_cb, NULL);

    for (int i = 0; i < 3; i++) {
        wled_t *w = &s_wled[i];
        char t[40];
        snprintf(t, sizeof t, "WLED  //  %s", w->name);
        lv_obj_t *b = bay(pnl, i * 285, 78, 270, 250, COL_GOLD, t);
        text_at(b, w->info, F16, COL_TAN, 0, 0);
        w->state = text_at(b, "", F16, COL_GREEN, 170, 0);
        w->on_l = button(b, 0, 26, 108, 40, COL_GOLD, SH_L, "ON", F20, LV_ALIGN_LEFT_MID, wled_on_cb, w);
        w->on_r = button(b, 118, 26, 108, 40, COL_GOLD, SH_R, "OFF", F20, LV_ALIGN_RIGHT_MID, wled_on_cb, w);
        w->bri_lbl = text_at(b, "", F20, COL_PEACH, 0, 76);
        lv_obj_t *s = slider(b, 84, 82, 128, 16, 1, 100, COL_ORANGE);
        lv_slider_set_value(s, w->bri, LV_ANIM_OFF);
        lv_obj_add_event_cb(s, wled_bri_cb, LV_EVENT_VALUE_CHANGED, w);
        w->fx_btn = button(b, 0, 112, 226, 40, COL_LILAC, SH_PILL, "FX", F20, LV_ALIGN_LEFT_MID, wled_fx_cb, w);
        for (int k = 0; k < 4; k++) {
            lv_obj_t *sw = plain(b, k * 58, 166, 50, 34);
            lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(sw, lv_color_hex(SWATCH[k]), 0);
            lv_obj_set_style_radius(sw, 6, 0);
            lv_obj_set_style_border_color(sw, lv_color_hex(COL_WHITE), 0);
            lv_obj_set_style_border_opa(sw, LV_OPA_COVER, 0);
            lv_obj_add_flag(sw, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_add_event_cb(sw, wled_sw_cb, LV_EVENT_CLICKED, w);
            w->sw[k] = sw;
        }
        wled_refresh(w);
    }

    lv_obj_t *c = bay(pnl, 0, 346, 840, 92, COL_SKY, "ESPHOME NODES");
    for (int i = 0; i < 4; i++) {
        s_esph[i].btn = button(c, i * 200, 8, 190, 44, COL_SKY, SH_PILL, "", F20, LV_ALIGN_CENTER,
                               esph_cb, &s_esph[i]);
        esph_refresh(&s_esph[i]);
    }
}

/* ------------------------------------------------------------------ */
/* Tab 4: Sensors / telemetry                                          */
/* ------------------------------------------------------------------ */
typedef struct {
    const char *name;
    int temp10;  /* tenths of °C */
    int hum;
    int batt;
    int phase;   /* demo curve phase */
} room_t;

static const room_t s_rooms[6] = {
    { "LIVING ROOM", 215, 44, 92, 0 },  { "KITCHEN", 228, 51, 77, 3 },
    { "MASTER BED", 194, 47, 64, 6 },   { "OFFICE", 221, 40, 88, 9 },
    { "GARAGE", 87, 62, 41, 12 },       { "BASEMENT", 176, 58, 99, 15 },
};

#define CHART_PTS 24
static lv_coord_t s_ser_in[CHART_PTS], s_ser_out[CHART_PTS];

static void room_fill(int r)
{
    const room_t *rm = &s_rooms[r];
    for (int i = 0; i < CHART_PTS; i++) {
        float t = (float)(i + rm->phase) / CHART_PTS * 2.0f * (float)M_PI;
        s_ser_in[i] = (lv_coord_t)(rm->temp10 + 12 * sinf(t) + 5 * sinf(3 * t));
        s_ser_out[i] = (lv_coord_t)(20 + 45 * sinf((float)(i - 9) / CHART_PTS * 2.0f * (float)M_PI));
    }
    lv_chart_refresh(ui.chart);
    lv_label_set_text_fmt(ui.chart_title, "%s  vs  OUTSIDE  //  24H  //  DEG C", rm->name);
}

static void room_select(int r)
{
    for (int i = 0; i < 6; i++)
        lv_obj_set_style_border_width(ui.room_tile[i], i == r ? 3 : 0, 0);
    ui.room_sel = r;
    room_fill(r);
}

static void room_cb(lv_event_t *e)
{
    room_select((int)(intptr_t)lv_event_get_user_data(e));
}

static void build_sensors(lv_obj_t *pnl)
{
    lv_obj_t *a = bay(pnl, 0, 8, 400, 430, COL_VIOLET, "ENVIRONMENTAL");
    for (int i = 0; i < 6; i++) {
        const room_t *r = &s_rooms[i];
        int x = (i % 2) * 182, y = 4 + (i / 2) * 128;
        uint32_t col = r->temp10 < 120 ? COL_ICE : r->temp10 > 225 ? COL_ORANGE : COL_VIOLET;
        lv_obj_t *t = plain(a, x, y, 172, 118);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_border_color(t, lv_color_hex(COL_WHITE), 0);
        lv_obj_set_style_border_opa(t, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(t, 14, 0);
        lv_obj_add_event_cb(t, room_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        ui.room_tile[i] = t;
        box(t, 0, 0, 172, 28, col, 14);
        box(t, 0, 14, 172, 14, col, 0);
        text_at(t, r->name, F20, COL_BLACK, 10, 2);
        char buf[32];
        snprintf(buf, sizeof buf, "%d.%d\xC2\xB0", r->temp10 / 10, r->temp10 % 10);
        text_at(t, buf, F34, COL_WHITE, 10, 34);
        snprintf(buf, sizeof buf, "RH %d%%", r->hum);
        text_at(t, buf, F20, COL_SKY, 104, 38);
        snprintf(buf, sizeof buf, "BAT %d%%", r->batt);
        text_at(t, buf, F20, r->batt < 50 ? COL_RED : COL_TAN, 104, 64);
        box(t, 10, 96, 152, 8, COL_TRACK, 0);
        box(t, 10, 96, 152 * r->hum / 100, 8, col, 0);
    }

    lv_obj_t *b = bay(pnl, 420, 8, 420, 430, COL_ORANGE, "THERMAL TELEMETRY");
    ui.chart_title = text_at(b, "", F16, COL_PEACH, 0, 0);
    ui.chart = lv_chart_create(b);
    lv_obj_remove_style_all(ui.chart);
    lv_obj_set_pos(ui.chart, 0, 24);
    lv_obj_set_size(ui.chart, 376, 230);
    lv_chart_set_type(ui.chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(ui.chart, CHART_PTS);
    lv_chart_set_range(ui.chart, LV_CHART_AXIS_PRIMARY_Y, -50, 300);
    lv_chart_set_div_line_count(ui.chart, 6, 8);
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
    ui.ser_in = lv_chart_add_series(ui.chart, lv_color_hex(COL_ORANGE), LV_CHART_AXIS_PRIMARY_Y);
    ui.ser_out = lv_chart_add_series(ui.chart, lv_color_hex(COL_ICE), LV_CHART_AXIS_PRIMARY_Y);
    lv_chart_set_ext_y_array(ui.chart, ui.ser_in, s_ser_in);
    lv_chart_set_ext_y_array(ui.chart, ui.ser_out, s_ser_out);
    text_at(b, "-24H", F16, COL_TAN, 0, 258);
    text_at(b, "-12H", F16, COL_TAN, 172, 258);
    text_at(b, "NOW", F16, COL_TAN, 350, 258);
    box(b, 0, 286, 16, 16, COL_ORANGE, 0);
    text_at(b, "SELECTED ROOM", F16, COL_PEACH, 22, 284);
    box(b, 140, 286, 16, 16, COL_ICE, 0);
    text_at(b, "OUTSIDE", F16, COL_PEACH, 162, 284);

    static const char *const rd_name[] = { "PRESSURE", "CO2", "PM2.5" };
    static const char *const rd_val[] = { "1013 HPA", "612 PPM", "7 UG/M3" };
    static const uint32_t rd_col[] = { COL_LILAC, COL_GOLD, COL_SKY };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *bt = button(b, i * 126, 318, 120, 66, rd_col[i], i == 0 ? SH_L : i == 2 ? SH_R : SH_SQ,
                              rd_name[i], F16, LV_ALIGN_BOTTOM_RIGHT, NULL, NULL);
        lv_obj_t *v = text(bt, rd_val[i], F26, COL_BLACK);
        lv_obj_align(v, LV_ALIGN_TOP_RIGHT, i == 2 ? -33 : -8, 2);
    }
    room_select(0);
}

/* ------------------------------------------------------------------ */
/* Tab 5: System / settings                                            */
/* ------------------------------------------------------------------ */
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

static void alert_btn_cb(lv_event_t *e)
{
    (void)e;
    lcars_ui_set_red_alert(!s_alert);
}

static void dpad_cb(lv_event_t *e)
{
    char k = (char)(intptr_t)lv_event_get_user_data(e);
    const char *name = k == 'U' ? "UP" : k == 'D' ? "DOWN" : k == 'L' ? "LEFT" : k == 'R' ? "RIGHT" : "CENTRE";
    /* keep the last 5 entries, newest first */
    char *h = ui.dpad_hist;
    size_t nl = strlen(name), hl = strlen(h);
    if (hl > 0) {
        /* make room: shift existing history right by name + '\n' */
        if (nl + 1 + hl >= sizeof ui.dpad_hist) hl = sizeof ui.dpad_hist - nl - 2;
        memmove(h + nl + 1, h, hl);
        h[nl] = '\n';
        h[nl + 1 + hl] = 0;
    } else {
        h[nl] = 0;
    }
    memcpy(h, name, nl);
    int lines = 0;
    for (char *p = h; *p; p++) {
        if (*p == '\n' && ++lines == 5) { *p = 0; break; }
    }
    lv_label_set_text(ui.dpad_log, ui.dpad_hist);
    if (ui.dpad_cb) ui.dpad_cb(k);
}

static void build_system(lv_obj_t *pnl)
{
    /* Display / backlight */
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

    /* Vertical telemetry bars */
    lv_obj_t *b = bay(pnl, 0, 176, 400, 262, COL_LILAC, "TELEMETRY");
    static const char *const vn[] = { "HEAP", "HEAP LOW", "PSRAM", "BATT", "BL" };
    static const uint32_t vc[] = { COL_ORANGE, COL_GOLD, COL_LILAC, COL_GREEN, COL_SKY };
    for (int i = 0; i < 5; i++) {
        int x = 8 + i * 70;
        ui.vbar_val[i] = text_at(b, "--", F20, vc[i], x, 0);
        lv_obj_t *vb = hbar(b, x, 28, 44, 150, 100, vc[i]);
        ui.vbar[i] = vb;
        text_at(b, vn[i], F16, COL_PEACH, x, 184);
    }

    /* D-pad: blue circle, amber cross */
    lv_obj_t *c = bay(pnl, 420, 8, 420, 290, COL_ICE, "NAVIGATION  //  D-PAD");
    const int D = 240, cx = D / 2 + 4, cy = D / 2 + 2, arm = 66, half = arm / 2, inner = 40, len = 104;
    box(c, cx - D / 2, cy - D / 2, D, D, COL_BLUE, LV_RADIUS_CIRCLE);
    box(c, cx - D / 2 + 16, cy - D / 2 + 16, D - 32, D - 32, 0x1C3C8C, LV_RADIUS_CIRCLE);
    button(c, cx - half, cy - len, arm, len - inner, COL_AMBER, SH_T, "U", F26, LV_ALIGN_CENTER, dpad_cb, (void *)(intptr_t)'U');
    button(c, cx - half, cy + inner, arm, len - inner, COL_AMBER, SH_B, "D", F26, LV_ALIGN_CENTER, dpad_cb, (void *)(intptr_t)'D');
    button(c, cx - len, cy - half, len - inner, arm, COL_AMBER, SH_L, "L", F26, LV_ALIGN_CENTER, dpad_cb, (void *)(intptr_t)'L');
    button(c, cx + inner, cy - half, len - inner, arm, COL_AMBER, SH_R, "R", F26, LV_ALIGN_CENTER, dpad_cb, (void *)(intptr_t)'R');
    button(c, cx - 32, cy - 32, 64, 64, 0xE08A00, SH_CIRCLE, "OK", F20, LV_ALIGN_CENTER, dpad_cb, (void *)(intptr_t)'C');
    text_at(c, "INPUT LOG", F20, COL_ICE, 270, 0);
    box(c, 270, 28, 106, 4, COL_ICE, 0);
    ui.dpad_log = text_at(c, "--", F20, COL_PEACH, 270, 40);
    lv_obj_set_style_text_line_space(ui.dpad_log, 2, 0);

    /* Red alert + system info */
    lv_obj_t *d = bay(pnl, 420, 316, 420, 122, COL_RED, "ALERT STATUS");
    ui.alert_btn = button(d, 0, 6, 180, 56, COL_RED, SH_PILL, "RED ALERT", F26, LV_ALIGN_CENTER, alert_btn_cb, NULL);
    ui.sysinfo = text_at(d, "", F16, COL_TAN, 196, 0);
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

void lcars_ui_refresh_live(void)
{
    if (!ui.root) return;
    lcars_time_t t;
    char buf[160];
    if (lcars_hal_get_time(&t)) {
        static const char *const wd[] = { "SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT" };
        /* Zeller-free weekday: Sakamoto */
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
    char hb[16], pb[16];
    fmt_bytes(hb, sizeof hb, m.heap_free);
    fmt_bytes(pb, sizeof pb, m.psram_free);
    uint8_t bl = lcars_hal_get_backlight();
    snprintf(buf, sizeof buf, "HEAP %s FREE  \xC2\xB7  PSRAM %s FREE  \xC2\xB7  BL %d%%  \xC2\xB7  %s",
             hb, pb, bl, lcars_hal_platform_name());
    lv_label_set_text(ui.status, buf);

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

    uint32_t up = lcars_hal_uptime_s();
    lv_label_set_text_fmt(ui.sysinfo, "PLATFORM  %s\nLVGL  %d.%d.%d\nUPTIME  %ud %02u:%02u:%02u\nDISPLAY  1024 x 600",
                          lcars_hal_platform_name(), LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR, LVGL_VERSION_PATCH,
                          (unsigned)(up / 86400), (unsigned)(up / 3600 % 24), (unsigned)(up / 60 % 60),
                          (unsigned)(up % 60));
}

static void live_timer_cb(lv_timer_t *t)
{
    (void)t;
    lcars_ui_refresh_live();
}

/* ------------------------------------------------------------------ */
/* Red alert                                                           */
/* ------------------------------------------------------------------ */
static void alert_timer_cb(lv_timer_t *t)
{
    (void)t;
    ui.flash_phase = !ui.flash_phase;
    if (ui.flash_phase) lv_obj_clear_flag(ui.alert_banner, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(ui.alert_banner, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < ui.nflash; i++) {
        if (ui.flash_phase) themed_reapply(ui.flash[i]);
        else lv_obj_set_style_bg_color(ui.flash[i], lv_color_hex(0x550000), 0);
    }
}

void lcars_ui_set_red_alert(bool on)
{
    if (!ui.root || on == s_alert) return;
    s_alert = on;
    themed_reapply_all();
    if (on) {
        lv_label_set_text(ui.cond_lbl, "CONDITION RED");
        lv_label_set_text(button_label(ui.alert_btn), "STAND DOWN");
        lv_obj_add_flag(ui.title, LV_OBJ_FLAG_HIDDEN);
        ui.flash_phase = false;
        alert_timer_cb(NULL);
        ui.alert_timer = lv_timer_create(alert_timer_cb, 600, NULL);
    } else {
        if (ui.alert_timer) lv_timer_del(ui.alert_timer);
        ui.alert_timer = NULL;
        lv_obj_add_flag(ui.alert_banner, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(ui.title, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(ui.cond_lbl, "CONDITION GREEN");
        lv_label_set_text(button_label(ui.alert_btn), "RED ALERT");
        themed_reapply_all();
    }
    lv_obj_center(ui.cond_lbl);
}

bool lcars_ui_get_red_alert(void)
{
    return s_alert;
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

void lcars_ui_set_zigbee_lqi(int idx, uint8_t lqi)
{
    if (!ui.root || idx <= 0 || idx >= LCARS_MESH_MAX) return;
    s_mesh[idx].lqi = lqi;
    uint32_t c = lqi_col(lqi);
    lv_bar_set_value(ui.mesh_bar[idx], lqi, LV_ANIM_ON);
    themed(ui.mesh_bar[idx], c, K_BAR);
    lv_label_set_text_fmt(ui.mesh_val[idx], "%d", lqi);
    themed(ui.mesh_val[idx], c, K_TEXT);
    if (ui.mesh_line[idx]) themed(ui.mesh_line[idx], c, K_LINE);
    if (ui.mesh_sel == idx) mesh_select(idx);
}

void lcars_ui_set_power_kw(float kw)
{
    char b[24];
    int t = (int)(kw * 10.0f + 0.5f);
    snprintf(b, sizeof b, "%d.%d KW", t / 10, t % 10);
    gauge_set(&ui.g_power, t, b); /* 0..10 kW */
}

void lcars_ui_set_indoor_temp_c(float c)
{
    char b[24];
    int t = (int)(c * 10.0f + (c >= 0 ? 0.5f : -0.5f));
    snprintf(b, sizeof b, "%d.%d\xC2\xB0", t / 10, (t < 0 ? -t : t) % 10);
    gauge_set(&ui.g_temp, (t - 100) * 100 / 250, b); /* 10..35 °C */
}

void lcars_ui_set_humidity_pct(int pct)
{
    char b[24];
    snprintf(b, sizeof b, "%d%%", pct);
    gauge_set(&ui.g_hum, pct, b);
}

void lcars_ui_set_dpad_cb(lcars_dpad_cb_t cb)
{
    ui.dpad_cb = cb;
}

void lcars_ui_create(lv_obj_t *parent)
{
    if (!parent) parent = lv_scr_act();
    memset(&ui, 0, sizeof ui);
    s_nthemed = 0;
    s_npairs = 0;
    s_alert = false;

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
    build_sensors(ui.panel[LCARS_TAB_SENSORS]);
    build_system(ui.panel[LCARS_TAB_SYSTEM]);

    lcars_ui_show_tab(LCARS_TAB_OPS);
    lcars_ui_refresh_live();
    lv_timer_create(live_timer_cb, 1000, NULL);
}
