#include "t10_fb.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static int fbfd = -1;
static struct fb_var_screeninfo vinfo;
static struct fb_fix_screeninfo finfo;
static uint32_t * fbp = NULL;
static size_t fb_words = 0;
static unsigned front_yoffset = 0;
static unsigned back_yoffset = 0;
static bool frame_open = false;
static bool page_flip_enabled = true;
static unsigned frame_flushes = 0;
static unsigned frame_pixels = 0;
static unsigned long frames_presented = 0;
static unsigned long flushes_total = 0;
static bool logged_first_flush = false;

int t10_fb_get_fd(void)
{
    return fbfd;
}

struct fb_var_screeninfo * t10_fb_get_vinfo(void)
{
    return &vinfo;
}

bool t10_fb_init(void)
{
    memset(&vinfo, 0, sizeof(vinfo));
    memset(&finfo, 0, sizeof(finfo));
    fbfd = open("/dev/fb0", O_RDWR);
    if(fbfd < 0) {
        fprintf(stderr, "[t10-fb] open /dev/fb0 failed: %s\n", strerror(errno));
        return false;
    }
    if(ioctl(fbfd, FBIOGET_VSCREENINFO, &vinfo) < 0) {
        fprintf(stderr, "[t10-fb] FBIOGET_VSCREENINFO failed: %s\n", strerror(errno));
        return false;
    }
    if(ioctl(fbfd, FBIOGET_FSCREENINFO, &finfo) < 0) {
        fprintf(stderr, "[t10-fb] FBIOGET_FSCREENINFO failed: %s\n", strerror(errno));
        return false;
    }

    printf("[t10-fb] var %ux%u virtual %ux%u yoffset=%u bpp=%u rotate=%u\n",
           vinfo.xres, vinfo.yres, vinfo.xres_virtual, vinfo.yres_virtual,
           vinfo.yoffset, vinfo.bits_per_pixel, vinfo.rotate);
    printf("[t10-fb] fix line=%u smem_len=%u\n", finfo.line_length, finfo.smem_len);

    if(vinfo.xres != T10_FB_RAW_WIDTH || vinfo.yres != T10_FB_RAW_HEIGHT ||
       vinfo.bits_per_pixel != 32 || finfo.line_length < T10_FB_RAW_WIDTH * 4u) {
        fprintf(stderr, "[t10-fb] unsupported framebuffer geometry\n");
        return false;
    }
    if(vinfo.yoffset != 0 && vinfo.yoffset != T10_FB_RAW_HEIGHT) {
        fprintf(stderr, "[t10-fb] unexpected yoffset %u\n", vinfo.yoffset);
        return false;
    }
    front_yoffset = vinfo.yoffset;
    back_yoffset = (front_yoffset == 0) ? T10_FB_RAW_HEIGHT : 0;
    fb_words = finfo.smem_len / sizeof(uint32_t);
    size_t needed = (size_t)(front_yoffset > back_yoffset ? front_yoffset : back_yoffset) *
                    (finfo.line_length / 4u) +
                    (size_t)T10_FB_RAW_HEIGHT * (finfo.line_length / 4u);
    if(needed > fb_words) {
        fprintf(stderr, "[t10-fb] mmap too small: need=%u words have=%u\n",
                (unsigned)needed, (unsigned)fb_words);
        return false;
    }

    fbp = mmap(NULL, finfo.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fbfd, 0);
    if(fbp == MAP_FAILED) {
        fbp = NULL;
        fprintf(stderr, "[t10-fb] mmap failed: %s\n", strerror(errno));
        return false;
    }
    printf("[t10-fb] mapped %u bytes, front yoffset=%u, back yoffset=%u, logical %dx%d\n",
           finfo.smem_len, front_yoffset, back_yoffset,
           T10_FB_DISPLAY_WIDTH, T10_FB_DISPLAY_HEIGHT);
    printf("[t10-fb] page-flip double buffering enabled; one off-screen draw then FBIOPAN_DISPLAY per frame\n");
    return true;
}

void t10_fb_deinit(void)
{
    if(fbp) {
        munmap(fbp, finfo.smem_len);
        fbp = NULL;
    }
    if(fbfd >= 0) {
        close(fbfd);
        fbfd = -1;
    }
}

void t10_fb_flush(lv_disp_drv_t * drv, const lv_area_t * area, lv_color_t * color_p)
{
    if(fbp == NULL) {
        lv_disp_flush_ready(drv);
        return;
    }

    /*
     * Page-flip mode. The display controller scans the "front" buffer while
     * LVGL renders only into the other, off-screen raw buffer.  A partial
     * dirty-rectangle update would leave the back buffer stale (it is the
     * front from two frames ago), so at the beginning of every LVGL frame
     * copy the visible columns of the current front into the back.  LVGL then
     * applies this frame's dirty rectangles to that complete copy.  Only the
     * final flush calls FBIOPAN_DISPLAY, so the panel never scans a buffer
     * that is half updated.  The next frame uses the old front as its back.
     */
    const uint32_t stride = finfo.line_length / sizeof(uint32_t);
    const bool is_last = lv_disp_flush_is_last(drv);
    if(!frame_open) {
        frame_open = true;
        frame_flushes = 0;
        frame_pixels = 0;
        if(page_flip_enabled) {
            const uint32_t * front = fbp + (size_t)front_yoffset * stride;
            uint32_t * back = fbp + (size_t)back_yoffset * stride;
            for(uint32_t row = 0; row < T10_FB_RAW_HEIGHT; row++) {
                memcpy(back + (size_t)row * stride + T10_FB_VISIBLE_X,
                       front + (size_t)row * stride + T10_FB_VISIBLE_X,
                       T10_FB_DISPLAY_HEIGHT * sizeof(uint32_t));
            }
        }
    }
    flushes_total++;
    frame_flushes++;

    int32_t x1 = area->x1 < 0 ? 0 : area->x1;
    int32_t y1 = area->y1 < 0 ? 0 : area->y1;
    int32_t x2 = area->x2 >= T10_FB_DISPLAY_WIDTH ? T10_FB_DISPLAY_WIDTH - 1 : area->x2;
    int32_t y2 = area->y2 >= T10_FB_DISPLAY_HEIGHT ? T10_FB_DISPLAY_HEIGHT - 1 : area->y2;
    if(x1 <= x2 && y1 <= y2) {
        const uint32_t * src = (const uint32_t *)color_p;
        const int32_t src_w = area->x2 - area->x1 + 1;
        const unsigned dest_yoffset = page_flip_enabled ? back_yoffset : front_yoffset;
        uint32_t * buf = fbp + (size_t)dest_yoffset * stride;

        if(!logged_first_flush) {
            logged_first_flush = true;
            printf("[t10-fb] first flush: logical (%d,%d)-(%d,%d), drawing to yoffset=%u\n",
                   x1, y1, x2, y2, dest_yoffset);
        }

        /*
         * LVGL (960x240, upright) -> raw buffer (480x960, sideways):
         *   raw_x = 120 + logical_y
         *   raw_y = 959 - logical_x
         * The alpha byte is forced opaque; the panel's color fields are R=16,
         * G=8, B=0 which matches LVGL's 0xAARRGGBB little-endian 32-bit color.
         */
        for(int32_t ly = y1; ly <= y2; ly++) {
            const uint32_t raw_x = T10_FB_VISIBLE_X + (uint32_t)ly;
            const uint32_t * srow = src + (size_t)(ly - area->y1) * (size_t)src_w;
            for(int32_t lx = x1; lx <= x2; lx++) {
                const uint32_t raw_y = T10_FB_RAW_HEIGHT - 1u - (uint32_t)lx;
                buf[(size_t)raw_y * stride + raw_x] = srow[lx - area->x1] | 0xFF000000u;
            }
        }
        frame_pixels += (unsigned)((x2 - x1 + 1) * (y2 - y1 + 1));
    }

    if(is_last) {
        if(page_flip_enabled) {
            struct fb_var_screeninfo pan = vinfo;
            pan.yoffset = back_yoffset;
            __sync_synchronize();
            errno = 0;
            int rc = ioctl(fbfd, FBIOPAN_DISPLAY, &pan);
            if(rc == 0) {
                unsigned old_front = front_yoffset;
                front_yoffset = back_yoffset;
                back_yoffset = old_front;
                vinfo.yoffset = front_yoffset;
                frames_presented++;
                /* Harmless if the kernel has no real vsync implementation. */
                unsigned int crt = 0;
                ioctl(fbfd, FBIO_WAITFORVSYNC, &crt);
                if(frames_presented <= 4 || (frames_presented % 300ul) == 0ul) {
                    printf("[t10-fb] frame #%lu: flushes=%u dirty_px=%u, presented yoffset=%u, next back=%u\n",
                           frames_presented, frame_flushes, frame_pixels, front_yoffset, back_yoffset);
                }
            }
            else {
                /*
                 * Keep the port usable on a kernel/driver without panning:
                 * copy the completed back frame to the front and fall back to
                 * drawing directly in front for subsequent frames.
                 */
                fprintf(stderr, "[t10-fb] FBIOPAN_DISPLAY(yoffset=%u) failed: %s; falling back to direct front writes\n",
                        back_yoffset, strerror(errno));
                const uint32_t * back = fbp + (size_t)back_yoffset * stride;
                uint32_t * front = fbp + (size_t)front_yoffset * stride;
                for(uint32_t row = 0; row < T10_FB_RAW_HEIGHT; row++) {
                    memcpy(front + (size_t)row * stride + T10_FB_VISIBLE_X,
                           back + (size_t)row * stride + T10_FB_VISIBLE_X,
                           T10_FB_DISPLAY_HEIGHT * sizeof(uint32_t));
                }
                back_yoffset = front_yoffset;
                page_flip_enabled = false;
            }
        }
        frame_open = false;
    }
    lv_disp_flush_ready(drv);
}
