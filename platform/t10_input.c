#include "t10_input.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "t10_fb.h"

/*
 * Hynitron hyn_ts on this T10 reports (verified with physical touches):
 *   ABS_MT_POSITION_Y : 0..960  -> logical horizontal axis, left to right
 *   ABS_MT_POSITION_X : 0..240  -> logical vertical axis, top to bottom
 *   BTN_TOUCH         : 1 down / 0 up, single slot (ABS_MT_SLOT max is 0)
 *
 * The Q3 driver reversed X and expected 240x240 coordinates.  Those transforms
 * are intentionally not used here.
 */
static int input_fd = -1;
static int raw_x = 0;
static int raw_y = 0;
static bool pressed = false;
static unsigned down_count = 0;

bool t10_input_init(void)
{
    input_fd = open("/dev/input/event0", O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if(input_fd < 0) {
        fprintf(stderr, "[t10-input] open /dev/input/event0 failed: %s\n", strerror(errno));
        return false;
    }
    /*
     * While the Launcher owns the panel, yield the touchscreen exclusively to
     * this process.  Without the grab, touches delivered to the stopped stock
     * robot_run would accumulate in its evdev client queue and be replayed
     * when it is resumed, causing phantom clicks in the original UI.
     * Closing input_fd (including on SIGTERM or crash) releases the grab.
     */
    if(ioctl(input_fd, EVIOCGRAB, (void *)1) < 0) {
        fprintf(stderr, "[t10-input] EVIOCGRAB event0 failed: %s\n", strerror(errno));
    }
    printf("[t10-input] /dev/input/event0 opened\n");
    return true;
}

void t10_input_read(lv_indev_drv_t * drv, lv_indev_data_t * data)
{
    (void)drv;
    struct input_event ev;
    while(input_fd >= 0 && read(input_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        if(ev.type == EV_ABS) {
            if(ev.code == ABS_MT_POSITION_X) {
                raw_x = ev.value;
            }
            else if(ev.code == ABS_MT_POSITION_Y) {
                raw_y = ev.value;
            }
            else if(ev.code == ABS_MT_TRACKING_ID && ev.value < 0) {
                pressed = false;
            }
        }
        else if(ev.type == EV_KEY && ev.code == BTN_TOUCH) {
            bool was_pressed = pressed;
            pressed = ev.value != 0;
            if(pressed && !was_pressed) {
                down_count++;
            }
            else if(!pressed && was_pressed) {
                printf("[t10-input] tap #%u raw=(%d,%d) logical=(%d,%d)\n",
                       down_count, raw_x, raw_y, raw_y, raw_x);
            }
        }
    }

    int lx = raw_y;
    int ly = raw_x;
    if(lx < 0) lx = 0;
    if(lx >= T10_FB_DISPLAY_WIDTH) lx = T10_FB_DISPLAY_WIDTH - 1;
    if(ly < 0) ly = 0;
    if(ly >= T10_FB_DISPLAY_HEIGHT) ly = T10_FB_DISPLAY_HEIGHT - 1;
    data->point.x = (lv_coord_t)lx;
    data->point.y = (lv_coord_t)ly;
    data->state = pressed ? LV_INDEV_STATE_PR : LV_INDEV_STATE_REL;
}
