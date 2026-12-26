#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static void show(const char *tag, const struct fb_var_screeninfo *v)
{
    printf("%s: xres=%u yres=%u xvirt=%u yvirt=%u xoff=%u yoff=%u bpp=%u rotate=%u vmode=%u\n",
           tag, v->xres, v->yres, v->xres_virtual, v->yres_virtual,
           v->xoffset, v->yoffset, v->bits_per_pixel, v->rotate, v->vmode);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if(argc < 2) {
        printf("usage: rotateprobe <rotate 0..3> [pan]\n");
        return 2;
    }
    unsigned newrot = (unsigned)strtoul(argv[1], NULL, 10);
    int dopan = argc > 2 && strcmp(argv[2], "pan") == 0;
    int fd = open("/dev/fb0", O_RDWR);
    if(fd < 0) {
        printf("open fb0 failed: %s\n", strerror(errno));
        return 1;
    }
    struct fb_var_screeninfo v;
    memset(&v, 0, sizeof(v));
    if(ioctl(fd, FBIOGET_VSCREENINFO, &v) < 0) {
        printf("GET failed: %s\n", strerror(errno));
        return 1;
    }
    show("before", &v);
    v.rotate = newrot;
    errno = 0;
    int rc = ioctl(fd, FBIOPUT_VSCREENINFO, &v);
    printf("FBIOPUT_VSCREENINFO(rotate=%u) rc=%d errno=%d (%s)\n", newrot, rc, errno, strerror(errno));
    memset(&v, 0, sizeof(v));
    if(ioctl(fd, FBIOGET_VSCREENINFO, &v) == 0) {
        show("after", &v);
    }
    else {
        printf("GET after failed: %s\n", strerror(errno));
    }
    if(dopan) {
        errno = 0;
        rc = ioctl(fd, FBIOPAN_DISPLAY, &v);
        printf("FBIOPAN_DISPLAY rc=%d errno=%d (%s)\n", rc, errno, strerror(errno));
        show("after-pan", &v);
    }
    close(fd);
    return 0;
}
