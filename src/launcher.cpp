#include "launcher.h"

#include <Arduino.h>
#include <math.h>
#include <stdio.h>

#include "brightness.h"
#include "sheep.h"
#include "rootmaker_display.h"      // extern Ryzobee board (the battery chip lives there)

extern const lv_font_t font_chinese_16;
extern const lv_font_t font_chinese_20;


/* Home screen untouched this long -> backlight off (a touch or the button wakes it). */
#define SLEEP_AFTER_MS 13000

typedef enum { VIEW_HOME, VIEW_BRIGHTNESS, VIEW_SHEEP, VIEW_SLEEP } view_t;

static lv_obj_t *s_home_scr   = NULL;
static lv_obj_t *s_bri_scr    = NULL;
static lv_obj_t *s_bri_slider = NULL;
static lv_obj_t *s_bri_label  = NULL;
static lv_obj_t *s_sheep_scr  = NULL;
static lv_obj_t *s_sleep_scr  = NULL;   /* plain black; catches the waking touch so it never taps an icon */
static uint32_t  s_home_since = 0;      /* when the home screen came up (for the idle test) */
static volatile bool s_start_req = false;   /* 开始 pressed: main.cpp starts the WiFi link and the voice */
static view_t    s_view       = VIEW_HOME;

static void show_home(void);
static void show_brightness(void);
static void show_sheep(void);
static void draw_sun_icon(lv_obj_t *icon);
static void draw_sheep_icon(lv_obj_t *icon);
static void battery_update(void);

/* --------------------------------------------------------------- screens */

static void style_screen(lv_obj_t *scr)
{
    lv_obj_set_style_bg_color(scr, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
}

static void backlight_restore_cb(lv_timer_t *t)
{
    (void)t;
    brightness_set(brightness_load(), false);       /* the level the user chose */
}

static void show_home(void)
{
    if (s_view == VIEW_SHEEP) sheep_stop();
    if (s_view == VIEW_SLEEP) {
        /* Light up only after the home screen has been drawn, so the black screen never flashes. */
        lv_timer_t *t = lv_timer_create(backlight_restore_cb, 80, NULL);
        lv_timer_set_repeat_count(t, 1);
    }
    s_view = VIEW_HOME;
    s_home_since = lv_tick_get();
    battery_update();                               /* fresh number whenever the home screen comes up */
    lv_screen_load(s_home_scr);
}

static void go_sleep(void)
{
    s_view = VIEW_SLEEP;
    lv_screen_load(s_sleep_scr);
    brightness_off();
}

static void sleep_touch_cb(lv_event_t *e)
{
    (void)e;
    if (s_view == VIEW_SLEEP) show_home();
}

static void start_cb(lv_event_t *e)
{
    (void)e;
    launcher_start();
}

static void brightness_cb(lv_event_t *e)
{
    (void)e;
    show_brightness();
}

static void back_cb(lv_event_t *e)
{
    (void)e;
    show_home();
}

static void add_back_button(lv_obj_t *scr)
{
    lv_obj_t *back = lv_button_create(scr);
    lv_obj_set_size(back, 40, 40);
    lv_obj_align(back, LV_ALIGN_TOP_LEFT, 6, 4);
    lv_obj_set_style_radius(back, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x1E293B), 0);
    lv_obj_add_event_cb(back, back_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(back);
    lv_label_set_text(bl, LV_SYMBOL_LEFT);
    lv_obj_center(bl);
}

/* The home page: the sheep's face, his name, a big 开始 button (and brightness: the small sun at the bottom).
   Nothing runs until 开始: no WiFi, no voice chip, no 3D. */
static void build_home(void)
{
    s_home_scr = lv_obj_create(NULL);
    style_screen(s_home_scr);

    lv_obj_t *face = lv_obj_create(s_home_scr);
    lv_obj_set_size(face, 64, 64);
    lv_obj_set_style_radius(face, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(face, lv_color_hex(0xEAB308), 0);
    lv_obj_set_style_bg_opa(face, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(face, 0, 0);
    lv_obj_set_style_pad_all(face, 0, 0);
    lv_obj_remove_flag(face, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(face, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(face, LV_ALIGN_CENTER, 0, -70);
    draw_sheep_icon(face);

    lv_obj_t *name = lv_label_create(s_home_scr);
    lv_label_set_text(name, "懒羊羊");
    lv_obj_set_style_text_font(name, &font_chinese_20, 0);
    lv_obj_set_style_text_color(name, lv_color_white(), 0);
    lv_obj_align(name, LV_ALIGN_CENTER, 0, -18);

    lv_obj_t *btn = lv_button_create(s_home_scr);
    lv_obj_set_size(btn, 120, 50);
    lv_obj_align(btn, LV_ALIGN_CENTER, 0, 30);
    lv_obj_set_style_radius(btn, 25, 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0xFACC15), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(0xCA8A04), LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_add_event_cb(btn, start_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *bl = lv_label_create(btn);
    lv_label_set_text(bl, "开始");
    lv_obj_set_style_text_font(bl, &font_chinese_20, 0);
    lv_obj_set_style_text_color(bl, lv_color_hex(0x4A3000), 0);
    lv_obj_center(bl);

    lv_obj_t *bri = lv_obj_create(s_home_scr);
    lv_obj_set_size(bri, 64, 64);                       /* the sun is drawn for 64 px: shown at 60 % */
    lv_obj_set_style_transform_pivot_x(bri, 32, 0);
    lv_obj_set_style_transform_pivot_y(bri, 32, 0);
    lv_obj_set_style_transform_scale(bri, 154, 0);
    lv_obj_set_style_radius(bri, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(bri, lv_color_hex(0xD97706), 0);
    lv_obj_set_style_bg_opa(bri, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(bri, 0, 0);
    lv_obj_set_style_pad_all(bri, 0, 0);
    lv_obj_set_style_opa(bri, LV_OPA_60, LV_STATE_PRESSED);
    lv_obj_remove_flag(bri, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(bri, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_event_cb(bri, brightness_cb, LV_EVENT_CLICKED, NULL);
    draw_sun_icon(bri);
}

static void build_sleep(void)
{
    s_sleep_scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_sleep_scr, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_sleep_scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(s_sleep_scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_sleep_scr, sleep_touch_cb, LV_EVENT_PRESSED, NULL);
}

/* -------------------------------------------------------------- battery */

typedef struct { lv_obj_t *box, *fill, *lbl, *bolt; } bat_ui_t;
static bat_ui_t s_bat;
static bool     s_bat_built = false;
static bool     s_bat_charging = false;

#define BAT_BODY_W   28
#define BAT_BODY_H   14
#define BAT_FILL_MAX (BAT_BODY_W - 4)       /* inside the 2 px outline */

static lv_obj_t *plain_obj(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_set_style_pad_all(o, 0, 0);
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

/* A small battery (outline, level bar, tip) with the percentage beside it. */
static void build_battery(lv_obj_t *parent, lv_align_t align, int x, int y)
{
    bat_ui_t &u = s_bat;
    s_bat_built = true;
    u.box = plain_obj(parent);
    lv_obj_add_flag(u.box, LV_OBJ_FLAG_FLOATING);               /* not one of the app icons: stays out of the grid */
    lv_obj_set_size(u.box, 84, 22);
    lv_obj_align(u.box, align, x, y);

    lv_obj_t *body = plain_obj(u.box);
    lv_obj_set_size(body, BAT_BODY_W, BAT_BODY_H);
    lv_obj_align(body, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_border_width(body, 2, 0);
    lv_obj_set_style_border_color(body, lv_color_hex(0xCBD5E1), 0);
    lv_obj_set_style_radius(body, 4, 0);

    u.fill = plain_obj(body);
    lv_obj_set_style_bg_opa(u.fill, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(u.fill, 2, 0);
    lv_obj_set_size(u.fill, BAT_FILL_MAX, BAT_BODY_H - 4);
    lv_obj_align(u.fill, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *tip = plain_obj(u.box);
    lv_obj_set_size(tip, 3, 6);
    lv_obj_set_style_bg_opa(tip, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(tip, lv_color_hex(0xCBD5E1), 0);
    lv_obj_set_style_radius(tip, 1, 0);
    lv_obj_align_to(tip, body, LV_ALIGN_OUT_RIGHT_MID, 1, 0);

    u.lbl = lv_label_create(u.box);
    lv_obj_set_style_text_font(u.lbl, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_color(u.lbl, lv_color_white(), 0);
    lv_label_set_text(u.lbl, "--%");
    lv_obj_align_to(u.lbl, tip, LV_ALIGN_OUT_RIGHT_MID, 5, 0);

    u.bolt = lv_label_create(u.box);                            /* the charging bolt, over the battery */
    lv_obj_set_style_text_font(u.bolt, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(u.bolt, lv_color_white(), 0);
    lv_label_set_text(u.bolt, LV_SYMBOL_CHARGE);
    lv_obj_align_to(u.bolt, body, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_flag(u.bolt, LV_OBJ_FLAG_HIDDEN);
}

/** Warm the chip's voltage filter so the first number is not a single noisy sample. */
static void battery_warm_up(void)
{
    for (int i = 0; i < 10; i++) board.rootmaker.bat.updateVoltageFilter();
}

static void battery_update(void)
{
    if (!s_bat_built) return;
    bat_ui_t &u = s_bat;
    Rootmaker_bat &bat = board.rootmaker.bat;
    if (!bat.isConnected()) {                               /* no power chip answering: show nothing */
        lv_obj_add_flag(u.box, LV_OBJ_FLAG_HIDDEN);
        return;
    }

    bool charging = bat.isCharging();
    if (charging != s_bat_charging) {                       /* the voltage jumps when a charger is (un)plugged */
        s_bat_charging = charging;
        bat.resetVoltageFilter();
        battery_warm_up();
    }

    int pct = bat.getBatteryLevel();
    if (bat.isChargeFull()) pct = 100;
    if (pct > 100) pct = 100;

    int w = (BAT_FILL_MAX * pct) / 100;
    if (pct > 0 && w < 2) w = 2;
    uint32_t color = charging ? 0x22C55E : (pct <= 20 ? 0xEF4444 : (pct <= 40 ? 0xFBBF24 : 0x22C55E));
    lv_obj_remove_flag(u.box, LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text_fmt(u.lbl, "%d%%", pct);
    lv_obj_set_width(u.fill, w);
    lv_obj_set_style_bg_color(u.fill, lv_color_hex(color), 0);
    if (charging) lv_obj_remove_flag(u.bolt, LV_OBJ_FLAG_HIDDEN);
    else          lv_obj_add_flag(u.bolt, LV_OBJ_FLAG_HIDDEN);
}

static void battery_timer_cb(lv_timer_t *t)
{
    (void)t;
    battery_update();
}

/* ---------------------------------------------------------- brightness */

/* A sun: a disc with eight rays, drawn from shapes so no icon font is needed. */
static void draw_sun_icon(lv_obj_t *icon)
{
    static lv_point_precise_t rays[8][2];
    for (int i = 0; i < 8; i++) {
        float a = i * (float)M_PI / 4.0f;
        rays[i][0].x = (lv_value_precise_t)lroundf(32 + 17 * sinf(a));
        rays[i][0].y = (lv_value_precise_t)lroundf(32 - 17 * cosf(a));
        rays[i][1].x = (lv_value_precise_t)lroundf(32 + 25 * sinf(a));
        rays[i][1].y = (lv_value_precise_t)lroundf(32 - 25 * cosf(a));
        lv_obj_t *l = lv_line_create(icon);
        lv_line_set_points(l, rays[i], 2);
        lv_obj_set_style_line_width(l, 3, 0);
        lv_obj_set_style_line_color(l, lv_color_white(), 0);
        lv_obj_set_style_line_rounded(l, true, 0);
        lv_obj_set_pos(l, 0, 0);
        lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE);
    }
    lv_obj_t *disc = lv_obj_create(icon);
    lv_obj_set_size(disc, 22, 22);
    lv_obj_set_style_radius(disc, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(disc, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(disc, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(disc, 0, 0);
    lv_obj_remove_flag(disc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(disc, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_center(disc);
}

static void bri_show(int pct)
{
    lv_label_set_text_fmt(s_bri_label, "%d%%", pct);
}

static void bri_slider_cb(lv_event_t *e)
{
    int pct = lv_slider_get_value(s_bri_slider);
    bri_show(pct);
    brightness_set(pct, lv_event_get_code(e) == LV_EVENT_RELEASED);   /* live while dragging, saved on release */
}

static void bri_step_cb(lv_event_t *e)
{
    int step = (int)(intptr_t)lv_event_get_user_data(e);
    int pct = lv_slider_get_value(s_bri_slider) + step;
    if (pct < BRIGHTNESS_MIN_PCT) pct = BRIGHTNESS_MIN_PCT;
    if (pct > 100) pct = 100;
    lv_slider_set_value(s_bri_slider, pct, LV_ANIM_OFF);
    bri_show(pct);
    brightness_set(pct, true);
}

static lv_obj_t *round_button(lv_obj_t *parent, const char *symbol, int step, lv_align_t align, int x, int y)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 52, 52);
    lv_obj_align(b, align, x, y);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1E293B), 0);
    lv_obj_add_event_cb(b, bri_step_cb, LV_EVENT_CLICKED, (void *)(intptr_t)step);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, symbol);
    lv_obj_set_style_text_font(l, &lv_font_montserrat_24, 0);
    lv_obj_center(l);
    return b;
}

static void build_brightness(void)
{
    s_bri_scr = lv_obj_create(NULL);
    style_screen(s_bri_scr);

    lv_obj_t *title = lv_label_create(s_bri_scr);
    lv_label_set_text(title, "屏幕亮度");
    lv_obj_set_style_text_font(title, &font_chinese_20, 0);
    lv_obj_set_style_text_color(title, lv_color_white(), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 10);

    add_back_button(s_bri_scr);

    s_bri_label = lv_label_create(s_bri_scr);
    lv_obj_set_style_text_font(s_bri_label, &lv_font_montserrat_24, 0);
    lv_obj_set_style_text_color(s_bri_label, lv_color_white(), 0);
    lv_obj_align(s_bri_label, LV_ALIGN_CENTER, 0, -38);

    s_bri_slider = lv_slider_create(s_bri_scr);
    lv_obj_set_size(s_bri_slider, 190, 22);
    lv_obj_align(s_bri_slider, LV_ALIGN_CENTER, 0, 6);
    lv_slider_set_range(s_bri_slider, BRIGHTNESS_MIN_PCT, 100);
    lv_obj_set_style_bg_color(s_bri_slider, lv_color_hex(0x334155), LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_bri_slider, lv_color_hex(0xFBBF24), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s_bri_slider, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_pad_all(s_bri_slider, 8, LV_PART_KNOB);           /* a knob big enough for a finger */
    lv_obj_add_event_cb(s_bri_slider, bri_slider_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s_bri_slider, bri_slider_cb, LV_EVENT_RELEASED, NULL);

    round_button(s_bri_scr, LV_SYMBOL_MINUS, -10, LV_ALIGN_BOTTOM_LEFT, 40, -22);
    round_button(s_bri_scr, LV_SYMBOL_PLUS, 10, LV_ALIGN_BOTTOM_RIGHT, -40, -22);
}

static void show_brightness(void)
{
    s_view = VIEW_BRIGHTNESS;
    int pct = brightness_load();
    lv_slider_set_value(s_bri_slider, pct, LV_ANIM_OFF);
    bri_show(pct);
    lv_screen_load(s_bri_scr);
}

/* --------------------------------------------------------------- sheep */

static lv_obj_t *disc(lv_obj_t *parent, int w, int h, uint32_t color, int x, int y)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_align(o, LV_ALIGN_CENTER, x, y);
    return o;
}

/* A sleepy sheep face: cream face on the yellow wool circle, two closed-ish eyes, a little mouth. */
static void draw_sheep_icon(lv_obj_t *icon)
{
    disc(icon, 40, 34, 0xFCE6C6, 0, 7);
    disc(icon, 10, 5, 0x2B2118, -8, 4);
    disc(icon, 10, 5, 0x2B2118, 8, 4);
    disc(icon, 8, 3, 0xC2455E, 0, 15);
}

static void show_sheep(void)
{
    s_view = VIEW_SHEEP;
    sheep_start();
    lv_screen_load(s_sheep_scr);
}

/* ---------------------------------------------------------------- idle */

static void tick_cb(lv_timer_t *t)
{
    (void)t;
    /* Home screen untouched (and up) long enough -> screen off. */
    if (s_view == VIEW_HOME && lv_display_get_inactive_time(NULL) >= SLEEP_AFTER_MS &&
        lv_tick_elaps(s_home_since) >= SLEEP_AFTER_MS) {
        go_sleep();
    }
}

void launcher_init(void)
{
    build_home();
    build_battery(s_home_scr, LV_ALIGN_TOP_LEFT, 8, 6);
    battery_warm_up();
    lv_timer_create(battery_timer_cb, 10000, NULL);
    build_brightness();
    build_sleep();
    s_sheep_scr = sheep_init();                     /* only the sheep on screen: no back button */
    lv_timer_create(tick_cb, 200, NULL);
    show_home();                                    /* the home page; 开始 starts everything */
}

void launcher_start(void)
{
    if (s_view == VIEW_SHEEP) return;
    s_start_req = true;
    show_sheep();
}

bool launcher_take_start(void)
{
    if (!s_start_req) return false;
    s_start_req = false;
    return true;
}

bool launcher_on_home(void)
{
    return s_view == VIEW_HOME;
}

void launcher_wake(void)
{
    if (s_view == VIEW_SLEEP) show_home();
}

bool launcher_sleeping(void)
{
    return s_view == VIEW_SLEEP;
}
