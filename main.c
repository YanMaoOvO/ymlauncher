#include "lvgl/lvgl.h"
#include "lvgl/demos/lv_demos.h"
#include "lv_lib_100ask/lv_lib_100ask.h"
#include "platform/t10_fb.h"
#include "platform/t10_input.h"
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <pthread.h>
#include <time.h>
#include <sys/time.h>
#include <sys/ioctl.h>
#include <string.h>
#include "platform/audio_ctrl.h"

//请教DeepSeek实现了简易页面管理器，100ask那个实际上不太好用……
#include "pages/page_manager.h"
#include "pages/page_main.h"
#include "pages/page_demo.h"
#include "pages/page_audio.h"
#include "pages/page_file_manager.h"
#include "pages/page_calculator.h"
#include "pages/page_apple.h"
#include "pages/page_bird.h"
#include "pages/page_image.h"
#include "pages/page_ftp.h"

#define DISP_BUF_SIZE (LV_SCR_WIDTH * LV_SCR_HEIGHT)

#define PATH_MAX_LENGTH 256
char homepath[PATH_MAX_LENGTH] = {0};

int dispd  = 0;     // 背光
int fbd    = 0;     // 帧缓冲设备
int powerd = 0;     //电源按钮
int homed  = 0;     // 主页按钮

uint32_t sleepTs      = -1;
uint32_t homeClickTs = -1;
uint32_t backgroundTs = -1;

bool deepSleep  = false;
bool dontDeepSleep  = false;

extern void lcdBrightness(int brightness);
extern void sysSleep(void);
extern void sysWake(void);
extern void sysDeepSleep(void);
extern void setDontDeepSleep(bool b);
extern void switchRobot(void);
extern void switchBackground(void);
extern void switchForeground(void);

extern lv_style_t getFontStyle(const char * filename, uint16_t weight, uint16_t style);

extern uint32_t tick_get(void);

void readKeyPower(void);
void readKeyHome(void);
void lcdOpen(void);
void lcdClose(void);
void touchOpen(void);
void touchClose(void);

static lv_style_t style_default;

int main(int argc, char *argv[])
{
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
	
	printf("ciallo lvgl\n");
	#if LV_USE_PERF_MONITOR
	printf("monitor on\n");
	#endif

    bool isDaemonMode = true;
    const char * start_page = "main";

    powerd = open("/dev/input/event1", O_RDWR);
    fcntl(powerd, 4, 2048);
    homed = open("/dev/input/event2", O_RDWR);
    fcntl(homed, 4, 2048);

    for (uint32_t i = 0; i < argc; i++)
    {
        char * arg = argv[i];
        printf("argv[%d] = %s\n", i, arg);
        if(strcmp(arg, "-d") == 0) {
            isDaemonMode = false;
        }
        if(strncmp(arg, "--page=", 7) == 0) {
            start_page = arg + 7;
        }

        if(strcmp(arg, "-w") == 0) {
            daemon(1, 0);
            switchBackground();
            while(1) {
                usleep(25000);
                readKeyHome();
            }
        }
    }

	printf("kill robot\n");
	system("killall robotd");
    system("killall robot_run");
    system("killall robot_run_1");
    usleep(100000);

    getcwd(homepath, PATH_MAX_LENGTH);

    if(isDaemonMode) daemon(1,0);
	//daemon函数将本程序置于后台，脱离终端
	//若要进行调试，请使用-d参数

    setenv("TZ", "CST-8", 1);
    tzset();

    dispd = open("/dev/disp", O_RDWR);
    if(!t10_fb_init()) {
        fprintf(stderr, "t10 framebuffer init failed\n");
        return 1;
    }
    fbd = t10_fb_get_fd();

    printf("[init] lv_init\n");
    lv_init();
    printf("[init] lv_init done\n");

    static lv_color_t bufA[DISP_BUF_SIZE];
    static lv_color_t bufB[DISP_BUF_SIZE];

    static lv_disp_draw_buf_t disp_buf;
    lv_disp_draw_buf_init(&disp_buf, bufA, bufB, DISP_BUF_SIZE);
    
    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.draw_buf   = &disp_buf;
    disp_drv.flush_cb   = t10_fb_flush;
    disp_drv.hor_res    = T10_FB_DISPLAY_WIDTH;
    disp_drv.ver_res    = T10_FB_DISPLAY_HEIGHT;
    lv_disp_t *disp = lv_disp_drv_register(&disp_drv);
    lv_disp_set_default(disp);
    printf("[init] display registered %dx%d\n", disp_drv.hor_res, disp_drv.ver_res);

    if(!t10_input_init()) {
        fprintf(stderr, "t10 touchscreen init failed\n");
        return 1;
    }
    printf("[init] t10 input initialized\n");
    static lv_indev_drv_t indev_drv;
    lv_indev_drv_init(&indev_drv);
    indev_drv.type = LV_INDEV_TYPE_POINTER;
    indev_drv.read_cb = t10_input_read;
    lv_indev_drv_register(&indev_drv);
    printf("[init] input registered\n");

	lv_ffmpeg_init();
    printf("[init] ffmpeg initialized\n");

    lv_obj_t * screen = lv_obj_create(NULL);
    lv_scr_load(screen);

    lv_freetype_init(128, 4, 0);
    printf("[init] freetype initialized\n");

    lv_ft_info_t ft_info;
    ft_info.name   = "/mnt/app/lvgl-port/res/font.ttf";
    ft_info.weight = 16;
    ft_info.style  = FT_FONT_STYLE_NORMAL;
    ft_info.mem    = NULL;

    if(lv_ft_font_init(&ft_info)) {
        printf("[init] font loaded\n");
        lv_theme_t * theme = lv_theme_default_init(disp, lv_palette_main(LV_PALETTE_LIGHT_GREEN), lv_palette_main(LV_PALETTE_GREEN), true, ft_info.font);
        theme->font_normal = ft_info.font;
        theme->font_large = ft_info.font;
        theme->font_small = ft_info.font;  //为啥子设置不上？
        lv_disp_set_theme(disp, theme);
    
        lv_style_init(&style_default);
        lv_style_set_text_font(&style_default, ft_info.font);
        lv_obj_add_style(lv_scr_act(), &style_default, 0);
    }

    page_manager_init();
    printf("[init] page manager initialized\n");
    if(strcmp(start_page, "demo") == 0) {
        page_open(page_demo(), NULL);
    }
    else if(strcmp(start_page, "calculator") == 0) {
        page_open(page_calculator(), NULL);
    }
    else if(strcmp(start_page, "files") == 0) {
        page_open(page_file_manager(), NULL);
    }
    else if(strcmp(start_page, "bird") == 0) {
        page_open(page_bird(), NULL);
    }
    else if(strcmp(start_page, "ftp") == 0) {
        page_open(page_ftp(), NULL);
    }
    else {
        page_open(page_main(), NULL);
    }
    printf("[init] start page '%s' opened\n", start_page);

    while(1) {
        readKeyHome();
        if(backgroundTs == -1){
            readKeyPower();
         	if(sleepTs == -1) {
            	lv_timer_handler();
	            usleep(5000);
            }
            else {
                if(dontDeepSleep) 
                    sleepTs = tick_get();

                else if(!deepSleep && tick_get() - sleepTs >= 60000) 
                    sysDeepSleep();
                
                usleep(25000);
            }
        }
        else {
            usleep(25000);
        }
    }

    if(fbd) close(fbd);
    if(dispd) close(dispd);
    if(homed) close(homed);
    if(powerd) close(powerd);
    return 0;
}

/*Set in lv_conf.h as `LV_TICK_CUSTOM_SYS_TIME_EXPR`*/
uint32_t tick_get(void)
{
    static uint32_t start_ms = 0;
    if(start_ms == 0) {
        struct timeval tv_start;
        gettimeofday(&tv_start, NULL);
        start_ms = (tv_start.tv_sec * 1000000 + tv_start.tv_usec) / 1000;
    }

    struct timeval tv_now;
    gettimeofday(&tv_now, NULL);
    uint32_t now_ms;
    now_ms = (tv_now.tv_sec * 1000000 + tv_now.tv_usec) / 1000;

    uint32_t time_ms = now_ms - start_ms;
    return time_ms;
}

void lcdOpen(void) {
    int buffer[8] = {0};
    buffer[1] = 1;
    ioctl(dispd, 0xFu, buffer);
    printf("[lcd]opened\n");
}

void lcdClose(void) {
    int buffer[8] = {0};
    ioctl(dispd, 0xFu, buffer);
    printf("[lcd]closed\n");
}

void touchOpen(void) {
	int tpd = open("/proc/sprocomm_tpInfo", 526338);
    write(tpd, "1", 1u);
    close(tpd);
    printf("[tp]opened\n");
}

void touchClose(void) {
    int tpd = open("/proc/sprocomm_tpInfo", 526338);
    write(tpd, "0", 1u);
    close(tpd);
    printf("[tp]closed\n");
}

void lcdBrightness(int brightness) {
	int buffer[8] = {0};
    buffer[1] = brightness;
	ioctl(dispd, 0x102u, buffer);
}

void readKeyPower(void) {
    char buffer[16] = {0};
    while (read(powerd, buffer, 0x10u) > 0) {
		if(buffer[10] != 0x74) return;

		if(buffer[12] == 0x00) {
			printf("[key]power_up\n");
			if(sleepTs == -1 && !deepSleep) {
				sysSleep();
			}
			else {
				sysWake();
			}
		}
		else {
			printf("[key]power_down\n");
		}
	}
}

void readKeyHome(void) {
	char buffer[16] = {0};
	while (read(homed, buffer, 0x10u) > 0) {
		if(buffer[10] != 0x73) return;

		if(buffer[12] == 0x00) {
			printf("[key]home_up\n");
            uint32_t ts = tick_get();
            if(homeClickTs != -1 && ts - homeClickTs <= 300){
                switchForeground();
                homeClickTs = -1;
            } else {
                homeClickTs = ts;
            }
        } else {
            printf("[key]home_down\n");
        }
    }
}

void sysWake(void) {
    if(sleepTs != -1) {
        deepSleep = false;
        sleepTs   = -1;
        touchOpen();
        lcdOpen();
    }
}

void sysSleep(void) {
    if(sleepTs == -1) {
        deepSleep = false;
        sleepTs   = tick_get();
        touchClose();
        lcdClose();
    }
}

void sysDeepSleep(void) {
	deepSleep = true;
    // 睡死过去，相当省电
    system("echo \"0\" >/sys/class/rtc/rtc0/wakealarm");
    system("echo \"mem\" > /sys/power/state");

    // 按电源键会醒过来，继续执行下面的代码

    sysWake(); // 那睡觉的起来了嗷（改到这里是为了防止其他醒来的情况，比如插拔usb）
    char buffer[16] = {0};
    while(read(powerd, buffer, 0x10u) > 0);    //清空电源键的缓冲区，因为开机按的电源键也算数
}

void setDontDeepSleep(bool b){
    dontDeepSleep = b;
}

void switchRobot(void){
    /*
     * The Q3 helper scripts are not present in this T10 deployment.  Rebooting
     * is the reversible way back to the stock firmware: the factory init
     * scripts start /mnt/app/firmware/robot_run again after a normal reboot.
     * No partition, rootfs or vendor file is modified by this exit path.
     */
    printf("[sys] leaving port: reboot to stock firmware\n");
    system("sync");
    system("reboot");
}

void switchBackground(void){
    if(backgroundTs != -1) return;
    backgroundTs = tick_get();
    sleepTs    = -1;
    if(fbd) close(fbd);
    if(dispd) close(dispd);
    if(powerd) close(powerd);
}

void switchForeground(void)
{
    if(backgroundTs == -1) return;

    chdir(homepath);
    system("chmod 777 switch_foreground");
    system("sh ./switch_foreground &");
    // 等待自己被脚本杀死，然后开始新的轮回
    // 因为这里确实处理不好设备占用问题，只能把两个全杀了再重启自己
    sleep(114514);
}

lv_style_t getFontStyle(const char *filename, uint16_t weight, uint16_t font_style)
{
    lv_style_t style;
    lv_style_init(&style);

    lv_ft_info_t ft_info;
    ft_info.name   = filename;
    ft_info.weight = weight;
    ft_info.style  = font_style;
    ft_info.mem    = NULL;

    if(lv_ft_font_init(&ft_info)) {
        lv_style_set_text_font(&style, ft_info.font);
    }
    
    return style;
}
