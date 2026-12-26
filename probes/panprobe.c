#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static void show_var(const char * tag, const struct fb_var_screeninfo * v)
{
    printf("%s: xres=%u yres=%u xvirt=%u yvirt=%u xoff=%u yoff=%u rotate=%u\n",
           tag, v->xres, v->yres, v->xres_virtual, v->yres_virtual,
           v->xoffset, v->yoffset, v->rotate);
}

int main(int argc, char ** argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    int fd = open("/dev/fb0", O_RDWR);
    if(fd < 0) {
        perror("open /dev/fb0");
        return 1;
    }
    struct fb_var_screeninfo v;
    memset(&v, 0, sizeof(v));
    if(ioctl(fd, FBIOGET_VSCREENINFO, &v) < 0) {
        perror("FBIOGET_VSCREENINFO");
        return 1;
    }
    show_var("before", &v);
    if(argc > 1) {
        unsigned target = (unsigned)strtoul(argv[1], NULL, 0);
        v.yoffset = target;
        errno = 0;
        int rc = ioctl(fd, FBIOPAN_DISPLAY, &v);
        printf("FBIOPAN_DISPLAY(yoffset=%u) rc=%d errno=%d (%s)\n",
               target, rc, errno, strerror(errno));
        memset(&v, 0, sizeof(v));
        if(ioctl(fd, FBIOGET_VSCREENINFO, &v) == 0) show_var("after", &v);
        usleep(100000);
    }
    if(argc > 2 && strcmp(argv[2], "wait") == 0) {
        unsigned int crt = 0;
        errno = 0;
        int rc = ioctl(fd, FBIO_WAITFORVSYNC, &crt);
        printf("FBIO_WAITFORVSYNC rc=%d errno=%d (%s) crt=%u\n", rc, errno, strerror(errno), crt);
    }
    close(fd);
    return 0;
}
