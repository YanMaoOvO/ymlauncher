#include "page_main.h"
#include "page_demo.h"
#include "page_file_manager.h"
#include "page_calculator.h"
#include "page_bird.h"
#include "page_ftp.h"

extern void switchRobot(void);

/*
 * T10 main page, laid out for the real landscape panel (960x240).
 * The original Q3 page was a single vertical list sized for 240x240.
 */

static lv_timer_t * timer_time;
static lv_timer_t * timer_battery;
static lv_obj_t * label_time;
static lv_obj_t * label_battery;

static void btn_demo_click(lv_event_t * e);
static void btn_robot_click(lv_event_t * e);
static void btn_file_manager_click(lv_event_t * e);
static void btn_calculator_click(lv_event_t * e);
static void btn_bird_click(lv_event_t * e);
static void btn_ftp_click(lv_event_t * e);
static void timer_time_tick(lv_timer_t * timer);
static void timer_battery_tick(lv_timer_t * timer);

static lv_obj_t * create_tile(lv_obj_t * parent, const char * text, lv_event_cb_t cb)
{
    lv_obj_t * btn = lv_btn_create(parent);
    lv_obj_set_size(btn, lv_pct(32), 78);
    lv_obj_set_style_radius(btn, 12, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_t * label = lv_label_create(btn);
    lv_label_set_text(label, text);
    lv_obj_center(label);
    lv_obj_add_event_cb(btn, cb, LV_EVENT_CLICKED, NULL);
    return btn;
}

lv_obj_t * page_main(void)
{
    lv_obj_t * screen = lv_obj_create(lv_scr_act());
    lv_obj_set_size(screen, lv_pct(100), lv_pct(100));
    lv_obj_set_style_pad_all(screen, 12, 0);
    lv_obj_set_style_pad_row(screen, 8, 0);
    lv_obj_set_style_border_width(screen, 0, 0);
    lv_obj_set_style_radius(screen, 0, 0);
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x20242B), 0);
    lv_obj_clear_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);

    /* Status bar */
    lv_obj_t * header = lv_obj_create(screen);
    lv_obj_set_size(header, lv_pct(100), 26);
    lv_obj_set_style_bg_opa(header, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(header, 0, 0);
    lv_obj_set_style_pad_all(header, 0, 0);
    lv_obj_clear_flag(header, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    label_time = lv_label_create(header);
    lv_label_set_text(label_time, "T10");
    lv_obj_set_style_text_color(label_time, lv_color_hex(0xF1F3F4), 0);

    lv_obj_t * label_title = lv_label_create(header);
    lv_label_set_text(label_title, "LVGL 8.2  |  sun8iw21 V833");
    lv_obj_set_style_text_color(label_title, lv_color_hex(0x9AA4B2), 0);

    label_battery = lv_label_create(header);
    lv_label_set_text(label_battery, "--%");
    lv_obj_set_style_text_color(label_battery, lv_color_hex(0xA5D6A7), 0);

    /* Six launcher tiles in two rows of three. */
    lv_obj_t * grid = lv_obj_create(screen);
    lv_obj_set_width(grid, lv_pct(100));
    lv_obj_set_flex_grow(grid, 1);
    lv_obj_set_style_bg_opa(grid, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(grid, 0, 0);
    lv_obj_set_style_pad_all(grid, 0, 0);
    lv_obj_set_style_pad_column(grid, 10, 0);
    lv_obj_set_style_pad_row(grid, 8, 0);
    lv_obj_clear_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);

    create_tile(grid, "Stock Firmware", btn_robot_click);
    create_tile(grid, "File Manager", btn_file_manager_click);
    create_tile(grid, "Calculator", btn_calculator_click);
    create_tile(grid, "Demo", btn_demo_click);
    create_tile(grid, "Flappy Bird", btn_bird_click);
    create_tile(grid, "FTP Service", btn_ftp_click);

    timer_time    = lv_timer_create(timer_time_tick, 250, NULL);
    timer_battery = lv_timer_create(timer_battery_tick, 1000, NULL);
    timer_time_tick(timer_time);
    timer_battery_tick(timer_battery);

    return screen;
}

static void btn_demo_click(lv_event_t * e)
{
    page_open(page_demo(), NULL);
}

static void btn_robot_click(lv_event_t * e)
{
    switchRobot();
}

static void btn_file_manager_click(lv_event_t * e)
{
    page_open(page_file_manager(), NULL);
}

static void btn_calculator_click(lv_event_t * e)
{
    page_open(page_calculator(), NULL);
}

static void btn_bird_click(lv_event_t * e)
{
    page_open(page_bird(), NULL);
}

static void btn_ftp_click(lv_event_t * e)
{
    page_open(page_ftp(), NULL);
}

static void timer_time_tick(lv_timer_t * timer)
{
    char time_text[32];
    struct timeval tv;
    gettimeofday(&tv, NULL);

    struct tm * tm;
    tm = localtime(&tv.tv_sec);

    lv_snprintf(time_text, sizeof(time_text), "%04d-%02d-%02d  %02d:%02d:%02d",
        tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
        tm->tm_hour, tm->tm_min, tm->tm_sec);
    lv_label_set_text(label_time, time_text);
}

static void timer_battery_tick(lv_timer_t * timer)
{
    char battery_text[48];
    int capacity = 0;
    char status[24] = "Unknown";
    int voltage = 0;

    FILE * fp_capacity = fopen("/sys/class/power_supply/battery/capacity", "r");
    FILE * fp_status   = fopen("/sys/class/power_supply/battery/status", "r");
    FILE * fp_voltage  = fopen("/sys/class/power_supply/battery/voltage_now", "r");

    if(fp_capacity != NULL && fp_status != NULL && fp_voltage != NULL) {
        fscanf(fp_capacity, "%d", &capacity);
        fscanf(fp_status, "%23s", status);
        fscanf(fp_voltage, "%d", &voltage);
        snprintf(battery_text, sizeof(battery_text), "%d%%  %s  %.3fV", capacity, status, voltage / 1000000.0);
        lv_label_set_text(label_battery, battery_text);
    }
    if(fp_capacity != NULL) fclose(fp_capacity);
    if(fp_status != NULL) fclose(fp_status);
    if(fp_voltage != NULL) fclose(fp_voltage);
}
