#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static const char *ev_type_name(unsigned type)
{
    switch(type) {
        case EV_SYN: return "SYN";
        case EV_KEY: return "KEY";
        case EV_REL: return "REL";
        case EV_ABS: return "ABS";
        case EV_MSC: return "MSC";
        default: return "?";
    }
}

static void print_abs(int fd, unsigned code, const char *name)
{
    struct input_absinfo a;
    memset(&a, 0, sizeof(a));
    if(ioctl(fd, EVIOCGABS(code), &a) == 0) {
        printf("abs %-4s (%u): value=%d min=%d max=%d fuzz=%d flat=%d resolution=%d\n",
               name, code, a.value, a.minimum, a.maximum, a.fuzz, a.flat, a.resolution);
    }
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    int seconds = 10;
    if(argc > 1) seconds = atoi(argv[1]);
    const char *path = "/dev/input/event0";
    if(argc > 2) path = argv[2];

    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if(fd < 0) {
        printf("open %s failed: %s\n", path, strerror(errno));
        return 1;
    }
    char name[128];
    memset(name, 0, sizeof(name));
    if(ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0) {
        printf("device %s name=%s\n", path, name);
    }
    print_abs(fd, ABS_X, "X");
    print_abs(fd, ABS_Y, "Y");
    print_abs(fd, ABS_MT_POSITION_X, "MTX");
    print_abs(fd, ABS_MT_POSITION_Y, "MTY");
    print_abs(fd, ABS_MT_TRACKING_ID, "MTID");
    print_abs(fd, ABS_MT_SLOT, "SLOT");

    printf("listening %d seconds...\n", seconds);
    long long deadline = now_ms() + (long long)seconds * 1000;
    int count = 0;
    while(now_ms() < deadline) {
        struct pollfd pfd;
        pfd.fd = fd;
        pfd.events = POLLIN;
        int remain = (int)(deadline - now_ms());
        if(remain < 0) remain = 0;
        int pr = poll(&pfd, 1, remain);
        if(pr <= 0) break;
        if(!(pfd.revents & POLLIN)) continue;
        struct input_event ev;
        while(read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
            printf("t=%lld type=%s(%u) code=0x%x value=%d\n",
                   now_ms(), ev_type_name(ev.type), ev.type, ev.code, ev.value);
            if(ev.type == EV_ABS || ev.type == EV_KEY) count++;
        }
    }
    printf("done, abs/key events=%d\n", count);
    close(fd);
    return 0;
}
