#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static void print_var(const struct fb_var_screeninfo *v)
{
    printf("var: xres=%u yres=%u xres_virtual=%u yres_virtual=%u\n",
           v->xres, v->yres, v->xres_virtual, v->yres_virtual);
    printf("var: xoffset=%u yoffset=%u bpp=%u grayscale=%u\n",
           v->xoffset, v->yoffset, v->bits_per_pixel, v->grayscale);
    printf("var: red=(off=%u len=%u msb=%u) green=(off=%u len=%u msb=%u) blue=(off=%u len=%u msb=%u) transp=(off=%u len=%u msb=%u)\n",
           v->red.offset, v->red.length, v->red.msb_right,
           v->green.offset, v->green.length, v->green.msb_right,
           v->blue.offset, v->blue.length, v->blue.msb_right,
           v->transp.offset, v->transp.length, v->transp.msb_right);
    printf("var: nonstd=%u activate=%u height=%u width=%u accel=%u pixclock=%u\n",
           v->nonstd, v->activate, v->height, v->width, v->accel_flags, v->pixclock);
    printf("var: margins l=%u r=%u u=%u d=%u hsync=%u vsync=%u sync=%u vmode=%u rotate=%u colorspace=%u\n",
           v->left_margin, v->right_margin, v->upper_margin, v->lower_margin,
           v->hsync_len, v->vsync_len, v->sync, v->vmode, v->rotate, v->colorspace);
}

static void print_fix(const struct fb_fix_screeninfo *f)
{
    printf("fix: id=%.*s smem_start=0x%lx smem_len=%u type=%u type_aux=%u visual=%u\n",
           16, f->id, (unsigned long)f->smem_start, f->smem_len, f->type, f->type_aux, f->visual);
    printf("fix: xpanstep=%u ypanstep=%u ywrapstep=%u line_length=%u\n",
           f->xpanstep, f->ypanstep, f->ywrapstep, f->line_length);
    printf("fix: mmio_start=0x%lx mmio_len=%u accel=%u\n",
           (unsigned long)f->mmio_start, f->mmio_len, f->accel);
}

static int print_file(const char *path)
{
    char buf[256];
    int fd = open(path, O_RDONLY);
    if(fd < 0) {
        printf("%s: open failed: %s\n", path, strerror(errno));
        return -1;
    }
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if(n < 0) {
        printf("%s: read failed: %s\n", path, strerror(errno));
        return -1;
    }
    buf[n] = 0;
    for(ssize_t i = 0; i < n; i++) {
        if(buf[i] == '\n') buf[i] = '|';
    }
    printf("%s: %s\n", path, buf);
    return 0;
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    printf("fbprobe uid=%u euid=%u\n", (unsigned)getuid(), (unsigned)geteuid());

    int fd = open("/dev/fb0", O_RDWR);
    if(fd < 0) {
        printf("open /dev/fb0 failed: %s\n", strerror(errno));
        return 1;
    }

    struct fb_var_screeninfo var;
    struct fb_fix_screeninfo fix;
    memset(&var, 0, sizeof(var));
    memset(&fix, 0, sizeof(fix));
    if(ioctl(fd, FBIOGET_VSCREENINFO, &var) < 0) {
        printf("FBIOGET_VSCREENINFO failed: %s\n", strerror(errno));
    }
    else {
        print_var(&var);
    }
    if(ioctl(fd, FBIOGET_FSCREENINFO, &fix) < 0) {
        printf("FBIOGET_FSCREENINFO failed: %s\n", strerror(errno));
    }
    else {
        print_fix(&fix);
    }

    print_file("/sys/class/graphics/fb0/virtual_size");
    print_file("/sys/class/graphics/fb0/stride");
    print_file("/sys/class/graphics/fb0/bits_per_pixel");
    print_file("/sys/class/graphics/fb0/pan");
    print_file("/sys/class/graphics/fb0/modes");
    print_file("/sys/class/graphics/fb0/rotate");
    print_file("/sys/class/graphics/fb0/blank");

    struct stat st;
    printf("/proc/sprocomm_tpInfo: %s\n", stat("/proc/sprocomm_tpInfo", &st) == 0 ? "present" : strerror(errno));
    printf("/dev/input/event0: %s\n", access("/dev/input/event0", R_OK | W_OK) == 0 ? "rw" : strerror(errno));

    if(fix.line_length && fix.smem_len) {
        unsigned char *p = mmap(NULL, fix.smem_len, PROT_READ, MAP_SHARED, fd, 0);
        if(p == MAP_FAILED) {
            printf("mmap read-only failed: %s\n", strerror(errno));
        }
        else {
            printf("mmap ok: %u bytes\n", fix.smem_len);
            for(unsigned y = 0; y < var.yres_virtual; y += 120) {
                size_t off = (size_t)y * fix.line_length + 120u * (var.bits_per_pixel / 8u);
                if(off + 4 <= fix.smem_len) {
                    uint32_t px;
                    memcpy(&px, p + off, 4);
                    printf("sample y=%u x=120 px=0x%08x\n", y, px);
                }
            }
            munmap(p, fix.smem_len);
        }
    }
    close(fd);
    return 0;
}
