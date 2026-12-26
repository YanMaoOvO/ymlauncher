#ifndef T10_INPUT_H
#define T10_INPUT_H

#include <stdbool.h>
#include "lvgl/lvgl.h"

bool t10_input_init(void);
void t10_input_read(lv_indev_drv_t * drv, lv_indev_data_t * data);

#endif
