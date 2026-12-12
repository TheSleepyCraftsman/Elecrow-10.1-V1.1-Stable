/*
 * LCARS console simulator - LVGL 8.4 + SDL2, 1024x600.
 *
 * Compiles the very same ../components/lcars_ui/lcars_ui.c as the firmware.
 *
 *   lcars_sim                 open a window (mouse = touch)
 *   lcars_sim --zoom 1.5      scale the window (pixels stay 1024x600)
 *   lcars_sim --shots DIR     headless: render every tab (+ Red Alert) to
 *                             DIR/<tab>.bmp and exit (no window, no SDL video)
 *
 * Keys: 1-5 switch tab, A toggle Red Alert, P save screenshot, Esc quit.
 * Backlight slider dims the window just like the real panel.
 */
#define SDL_MAIN_HANDLED
#include <SDL.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lcars_hal.h"
#include "lcars_ui.h"
#include "lvgl.h"

#define HOR LCARS_HOR_RES
#define VER LCARS_VER_RES

void hal_sim_fix_time(int year, int mon, int day, int h, int m, int s, int yday);

static uint16_t s_fb[HOR * VER]; /* RGB565 framebuffer mirror */
static bool s_dirty = true;
static int s_mouse_x, s_mouse_y;
static bool s_mouse_down;

/* ---------------- LVGL display / input glue ---------------- */
static void flush_cb(lv_disp_drv_t *drv, const lv_area_t *a, lv_color_t *px)
{
    for (int y = a->y1; y <= a->y2; y++) {
        memcpy(&s_fb[y * HOR + a->x1], px, (size_t)(a->x2 - a->x1 + 1) * sizeof(uint16_t));
        px += a->x2 - a->x1 + 1;
    }
    s_dirty = true;
    lv_disp_flush_ready(drv);
}

static void mouse_read_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    (void)drv;
    data->point.x = (lv_coord_t)s_mouse_x;
    data->point.y = (lv_coord_t)s_mouse_y;
    data->state = s_mouse_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static void lvgl_init(void)
{
    static lv_disp_draw_buf_t buf;
    static lv_color_t px[HOR * 100];
    static lv_disp_drv_t disp;
    static lv_indev_drv_t indev;

    lv_init();
    lv_disp_draw_buf_init(&buf, px, NULL, HOR * 100);
    lv_disp_drv_init(&disp);
    disp.hor_res = HOR;
    disp.ver_res = VER;
    disp.flush_cb = flush_cb;
    disp.draw_buf = &buf;
    lv_disp_drv_register(&disp);

    lv_indev_drv_init(&indev);
    indev.type = LV_INDEV_TYPE_POINTER;
    indev.read_cb = mouse_read_cb;
    lv_indev_drv_register(&indev);
}

/* ---------------- BMP writer (24-bit, no dependencies) ---------------- */
static int save_bmp(const char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    const int row = HOR * 3, size = 54 + row * VER;
    uint8_t h[54] = { 'B', 'M' };
    h[2] = (uint8_t)size; h[3] = (uint8_t)(size >> 8); h[4] = (uint8_t)(size >> 16); h[5] = (uint8_t)(size >> 24);
    h[10] = 54; h[14] = 40;
    h[18] = HOR & 0xFF; h[19] = HOR >> 8;
    h[22] = VER & 0xFF; h[23] = VER >> 8;
    h[26] = 1; h[28] = 24;
    fwrite(h, 1, 54, f);
    static uint8_t line[HOR * 3];
    for (int y = VER - 1; y >= 0; y--) {
        for (int x = 0; x < HOR; x++) {
            uint16_t c = s_fb[y * HOR + x];
            uint8_t r = (uint8_t)(((c >> 11) & 0x1F) * 255 / 31);
            uint8_t g = (uint8_t)(((c >> 5) & 0x3F) * 255 / 63);
            uint8_t b = (uint8_t)((c & 0x1F) * 255 / 31);
            line[x * 3] = b; line[x * 3 + 1] = g; line[x * 3 + 2] = r;
        }
        fwrite(line, 1, row, f);
    }
    fclose(f);
    return 0;
}

static void pump(int ms)
{
    for (int t = 0; t < ms; t += 5) {
        lv_tick_inc(5);
        lv_timer_handler();
    }
    lv_refr_now(NULL);
}

static void click(int x, int y)
{
    s_mouse_x = x; s_mouse_y = y;
    s_mouse_down = true;  pump(60);
    s_mouse_down = false; pump(60);
}

static int run_shots(const char *dir)
{
    static const char *const names[] = { "1_ops", "2_mesh", "3_holiday", "4_sensors", "5_system" };
    char path[512];
    hal_sim_fix_time(2026, 12, 12, 21, 47, 9, 345);
    lvgl_init();
    lcars_ui_create(lv_scr_act());
    pump(200);
    for (int i = 0; i < LCARS_TAB_COUNT; i++) {
        lcars_ui_show_tab((lcars_tab_t)i);
        if (i == LCARS_TAB_MESH) click(176 + 450 + 22 + 60, 132 + 26 + 7 * 32 + 12);  /* select GARAGE TILT */
        if (i == LCARS_TAB_SYSTEM) { click(742, 210); click(670, 280); click(742, 280); } /* D-pad U, L, OK */
        pump(100);
        snprintf(path, sizeof path, "%s/%s.bmp", dir, names[i]);
        if (save_bmp(path) != 0) { fprintf(stderr, "cannot write %s\n", path); return 1; }
        printf("wrote %s\n", path);
    }
    /* Red alert, captured in its bright phase */
    lcars_ui_show_tab(LCARS_TAB_OPS);
    lcars_ui_set_red_alert(true);
    pump(50);
    snprintf(path, sizeof path, "%s/6_red_alert.bmp", dir);
    save_bmp(path);
    printf("wrote %s\n", path);

    lv_mem_monitor_t mon;
    lv_mem_monitor(&mon);
    printf("LVGL heap: %u bytes used of %u (peak %u, frag %u%%)\n", (unsigned)(mon.total_size - mon.free_size),
           (unsigned)mon.total_size, (unsigned)mon.max_used, (unsigned)mon.frag_pct);
    return 0;
}

/* ---------------- Interactive SDL window ---------------- */
int main(int argc, char **argv)
{
    float zoom = 1.0f;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--shots") && i + 1 < argc) return run_shots(argv[i + 1]);
        if (!strcmp(argv[i], "--zoom") && i + 1 < argc) zoom = (float)atof(argv[++i]);
    }
    if (zoom < 0.25f) zoom = 1.0f;

    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *win = SDL_CreateWindow("LCARS Console Simulator - 1024x600", SDL_WINDOWPOS_CENTERED,
                                       SDL_WINDOWPOS_CENTERED, (int)(HOR * zoom), (int)(VER * zoom), 0);
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    SDL_RenderSetLogicalSize(ren, HOR, VER);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, HOR, VER);

    lvgl_init();
    lcars_ui_create(lv_scr_act());

    uint32_t last = SDL_GetTicks();
    int shot = 0;
    bool run = true;
    while (run) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
            case SDL_QUIT: run = false; break;
            case SDL_MOUSEMOTION: s_mouse_x = ev.motion.x; s_mouse_y = ev.motion.y; break;
            case SDL_MOUSEBUTTONDOWN:
                if (ev.button.button == SDL_BUTTON_LEFT) { s_mouse_down = true; s_mouse_x = ev.button.x; s_mouse_y = ev.button.y; }
                break;
            case SDL_MOUSEBUTTONUP:
                if (ev.button.button == SDL_BUTTON_LEFT) s_mouse_down = false;
                break;
            case SDL_KEYDOWN: {
                SDL_Keycode k = ev.key.keysym.sym;
                if (k == SDLK_ESCAPE) run = false;
                else if (k >= SDLK_1 && k <= SDLK_5) lcars_ui_show_tab((lcars_tab_t)(k - SDLK_1));
                else if (k == SDLK_a) lcars_ui_set_red_alert(!lcars_ui_get_red_alert());
                else if (k == SDLK_p) {
                    char p[64];
                    snprintf(p, sizeof p, "lcars_shot_%02d.bmp", shot++);
                    if (save_bmp(p) == 0) printf("saved %s\n", p);
                }
                break;
            }
            default: break;
            }
        }
        uint32_t now = SDL_GetTicks();
        lv_tick_inc(now - last);
        last = now;
        lv_timer_handler();

        if (s_dirty) {
            SDL_UpdateTexture(tex, NULL, s_fb, HOR * (int)sizeof(uint16_t));
            s_dirty = false;
        }
        uint8_t bl = (uint8_t)(40 + lcars_hal_get_backlight() * 215 / 100);
        SDL_SetTextureColorMod(tex, bl, bl, bl);
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
        SDL_Delay(5);
    }
    SDL_DestroyTexture(tex);
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
