#ifndef T10_FB_H
#define T10_FB_H

#include <stdbool.h>
#include <stdint.h>
#include "lvgl/lvgl.h"

/*
 * Alaphegg T10 / sun8iw21 framebuffer layout (verified on firmware 1.0.0.1016):
 *
 *   /dev/fb0           : 480 x 960 pixels, 32 bpp (B,G,R,A in memory)
 *   virtual buffer     : 480 x 1920 = two 480x960 buffers
 *   active scan buffer : vinfo.yoffset (0 or 960 rows)
 *   visible panel      : raw columns 120..359 (240 columns) of either buffer
 *
 * The panel is scanned 90 degrees clockwise relative to the raw buffer.  We
 * keep fb hardware rotation at 0 (what the original firmware uses) and turn
 * LVGL's upright 960x240 image into the visible raw columns in software.
 */
#define T10_FB_RAW_WIDTH       480
#define T10_FB_RAW_HEIGHT      960
#define T10_FB_VISIBLE_X       120
#define T10_FB_DISPLAY_WIDTH   960
#define T10_FB_DISPLAY_HEIGHT  240

bool t10_fb_init(void);
void t10_fb_deinit(void);
void t10_fb_flush(lv_disp_drv_t * drv, const lv_area_t * area, lv_color_t * color_p);

struct fb_var_screeninfo;
struct fb_var_screeninfo * t10_fb_get_vinfo(void);
int t10_fb_get_fd(void);

#endif
