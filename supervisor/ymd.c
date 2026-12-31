/*
 * ymd - tiny boot supervisor for the T10 LVGL launcher.
 *
 * The stock T10 rootfs already calls /mnt/app/run_before.sh before starting
 * /mnt/app/firmware/robot_run.  This supervisor is only a user of that
 * existing hook.  It never writes the rootfs or the stock binaries.
 *
 * State machine:
 *   STOCK    robot_run owns the screen and runs normally
 *   LAUNCHER robot_run is SIGSTOPped, framebuffer snapshot is stored, the
 *            LVGL demo is running in the foreground
 *
 * T key: /dev/input/event2, grabbed exclusively by ymd.
 *   STOCK -> LAUNCHER : five accepted T presses within 3 seconds
 *   LAUNCHER -> STOCK : one T press (or the Stock Firmware tile)
 * This local hand-over does NOT depend on USB or ADB being available.
 * ADB bring-up runs independently in the background only while the cable is
 * connected.  SIGUSR1 is a remote maintenance toggle for tests; SIGTERM asks
 * ymd to restore the stock UI and exit.
 *
 * A small watchdog is connected to the parent through a pipe.  If ymd dies
 * unexpectedly, the kernel closes the write end; the watchdog kills a
 * surviving demo, restores the saved stock framebuffer, and SIGCONTs
 * robot_run.  The launcher therefore cannot leave the stock process frozen.
 */
#define _GNU_SOURCE

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define YMD_VERSION "1.6"
#define BASE "/mnt/app/lvgl-port"
#define DEMO_EXE BASE "/bin/demo"
#define FB_DEV "/dev/fb0"
#define INPUT_T "/dev/input/event2"
#define STOCK_EXE "/mnt/app/firmware/robot_run"
#define RUN_DIR BASE "/run"
#define LOG_DIR BASE "/log"
#define LOCK_FILE RUN_DIR "/ymd.lock"
#define YMD_PID_FILE RUN_DIR "/ymd.pid"
#define DEMO_PID_FILE RUN_DIR "/demo.pid"
#define ROBOT_PID_FILE RUN_DIR "/robot_run.pid"
#define STATE_FILE RUN_DIR "/state"
#define SNAPSHOT_FILE RUN_DIR "/stock_fb.bin"
#define STATE_TMP STATE_FILE ".tmp"
#define SNAPSHOT_TMP SNAPSHOT_FILE ".tmp"
#define LAUNCHER_LOG LOG_DIR "/launcher.log"
#define USB_MODE_LOG LOG_DIR "/usb-mode.log"
#define SET_USB_MODE "/mnt/app/firmware/tools/set_usb_mode"
#define GADGET_DIR "/sys/kernel/config/usb_gadget/g1"
#define USB_ONLINE "/sys/class/power_supply/usb/online"
#define T_GESTURE_COUNT 5
#define T_GESTURE_WINDOW_MS 3000LL
/* Mode-change guard: drop release/bounce residue after leaving/entering UI. */
#define T_DEBOUNCE_MS 300LL
/* Fast multi-tap debounce: measured genuine taps can be only ~130ms apart;
 * contact duplicates were 0..33ms apart. 80ms keeps all five real taps. */
#define T_TAP_DEBOUNCE_MS 80LL
#define LOCAL_READY_STABLE_MS 3000LL
#define MAX_FB_BYTES (8u * 1024u * 1024u)
#define SNAP_MAGIC 0x594d4431u /* YMD1 */
#define SNAP_VERSION 1u

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t header_size;
    uint32_t smem_len;
    uint32_t line_length;
    uint32_t xres;
    uint32_t yres;
    uint32_t xres_virtual;
    uint32_t yres_virtual;
    uint32_t bits_per_pixel;
    uint32_t xoffset;
    uint32_t yoffset;
} SnapHeader;

enum ymd_mode {
    MODE_STOCK = 0,
    MODE_LAUNCHER = 1
};

enum gadget_mode {
    GADGET_WAIT = 0,
    GADGET_UVC,
    GADGET_ADB,
    GADGET_OTHER
};

static volatile sig_atomic_t stop_requested = 0;
static volatile sig_atomic_t toggle_requested = 0;
static volatile sig_atomic_t child_changed = 0;

static int event_fd = -1;
static int lock_fd = -1;
static int watchdog_wfd = -1;
static pid_t watchdog_pid = -1;
static pid_t launcher_pid = -1;
static pid_t stock_pid = -1;
static enum ymd_mode current_mode = MODE_STOCK;
static uint8_t *snapshot = NULL;
static SnapHeader snapshot_header;
static long long input_guard_until_ms = 0;
static long long adb_last_service_ms = 0;
static long long adb_last_switch_ms = 0;
static long long adb_mode_since_ms = 0;
static long long adb_adb_stable_since_ms = 0;
static long long adb_uvc_stable_since_ms = 0;
static enum gadget_mode adb_last_mode = GADGET_WAIT;
static int adb_cable_last = -1;
static int adb_ready_reported = 0;

static long long t_first_press_ms = 0;
static int t_press_count = 0;
static int stock_local_ready = 0;
static long long stock_local_ready_since_ms = 0;

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static void log_msg(const char *fmt, ...)
{
    struct timeval tv;
    struct tm tm;
    char stamp[32];
    va_list ap;

    gettimeofday(&tv, NULL);
    localtime_r(&tv.tv_sec, &tm);
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm);
    printf("%s.%03ld [ymd %d] ", stamp, tv.tv_usec / 1000, (int)getpid());
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
    fflush(stdout);
}

static void on_stop_signal(int sig)
{
    (void)sig;
    stop_requested = 1;
}

static void on_toggle_signal(int sig)
{
    (void)sig;
    toggle_requested = 1;
}

static void on_child_signal(int sig)
{
    (void)sig;
    child_changed = 1;
}

static void sleep_ms(unsigned int ms)
{
    struct timespec ts;
    ts.tv_sec = ms / 1000u;
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    nanosleep(&ts, NULL);
}

static ssize_t write_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0;
    while(done < len) {
        ssize_t n = write(fd, p + done, len - done);
        if(n < 0) {
            if(errno == EINTR) continue;
            return -1;
        }
        if(n == 0) return -1;
        done += (size_t)n;
    }
    return (ssize_t)done;
}

static ssize_t pwrite_all(int fd, const void *buf, size_t len, off_t off)
{
    const uint8_t *p = (const uint8_t *)buf;
    size_t done = 0;
    while(done < len) {
        ssize_t n = pwrite(fd, p + done, len - done, off + (off_t)done);
        if(n < 0) {
            if(errno == EINTR) continue;
            return -1;
        }
        if(n == 0) return -1;
        done += (size_t)n;
    }
    return (ssize_t)done;
}

static int write_text_atomic(const char *path, const char *tmp_path, const char *text)
{
    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    size_t len = strlen(text);
    if(fd < 0) return -1;
    if(write_all(fd, text, len) != (ssize_t)len || fsync(fd) < 0) {
        close(fd);
        unlink(tmp_path);
        return -1;
    }
    close(fd);
    if(rename(tmp_path, path) < 0) {
        unlink(tmp_path);
        return -1;
    }
    return 0;
}

static int read_text_trim(const char *path, char *buf, size_t bufsize)
{
    int fd;
    ssize_t n;
    if(bufsize == 0) return -1;
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if(fd < 0) return -1;
    n = read(fd, buf, bufsize - 1);
    close(fd);
    if(n <= 0) return -1;
    buf[n] = 0;
    while(n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r' || buf[n - 1] == ' ')) {
        buf[--n] = 0;
    }
    return 0;
}

/*
 * Stock cold boot first brings up a UVC gadget (robot_run's camera mode), with
 * an idle adbd alongside it.  The host therefore cannot open ADB until the
 * vendor helper selects ADB-only mode.  Earlier attempts that ran adbd's init
 * script at t~3s got overwritten when robot_run bound UVC at t~14s.
 *
 * We now read the actual configfs function links and only call the vendor
 * helper after the stock UVC gadget is fully configured and stable.
 */
static enum gadget_mode get_gadget_mode(void)
{
    char state[64];
    char udc[128];
    int has_uvc;
    int has_adb;
    int has_mtp;

    if(read_text_trim(GADGET_DIR "/UDC", udc, sizeof(udc)) < 0 || udc[0] == 0)
        return GADGET_WAIT;
    if(read_text_trim("/sys/class/android_usb/android0/state", state, sizeof(state)) < 0)
        return GADGET_WAIT;
    if(strcmp(state, "CONFIGURED") != 0) return GADGET_WAIT;

    has_uvc = access(GADGET_DIR "/configs/c.1/uvc.usb0", F_OK) == 0;
    has_adb = access(GADGET_DIR "/configs/c.1/ffs.adb", F_OK) == 0;
    has_mtp = access(GADGET_DIR "/configs/c.1/mtp.gs0", F_OK) == 0;
    if(has_adb && !has_uvc) return GADGET_ADB;
    if(has_uvc && !has_adb) return GADGET_UVC;
    if(has_adb || has_uvc || has_mtp) return GADGET_OTHER;
    return GADGET_WAIT;
}

static const char *gadget_mode_name(enum gadget_mode mode)
{
    switch(mode) {
        case GADGET_UVC: return "UVC";
        case GADGET_ADB: return "ADB";
        case GADGET_OTHER: return "mixed-or-other";
        default: return "not-configured";
    }
}

static void write_state(const char *name)
{
    char buf[64];
    snprintf(buf, sizeof(buf), "%s\n", name);
    if(write_text_atomic(STATE_FILE, STATE_TMP, buf) < 0) {
        log_msg("state write failed: %s", strerror(errno));
    }
}

static int write_pid_file(const char *path, pid_t pid)
{
    char buf[32];
    snprintf(buf, sizeof(buf), "%d\n", (int)pid);
    return write_text_atomic(path, "/mnt/app/lvgl-port/run/pid.tmp", buf);
}

static pid_t read_pid_file(const char *path)
{
    char buf[32];
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    ssize_t n;
    if(fd < 0) return -1;
    n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if(n <= 0) return -1;
    buf[n] = 0;
    return (pid_t)atoi(buf);
}

static char proc_state(pid_t pid)
{
    char path[64];
    char buf[512];
    int fd;
    ssize_t n;
    char *p;
    if(pid <= 1) return 0;
    snprintf(path, sizeof(path), "/proc/%d/stat", (int)pid);
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if(fd < 0) return 0;
    n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if(n <= 0) return 0;
    buf[n] = 0;
    p = strrchr(buf, ')');
    if(p == NULL || p[1] != ' ' || p[2] == 0) return 0;
    return p[2];
}

static int proc_exe_is(pid_t pid, const char *expected)
{
    char path[64];
    char buf[512];
    ssize_t n;
    if(pid <= 1) return 0;
    snprintf(path, sizeof(path), "/proc/%d/exe", (int)pid);
    n = readlink(path, buf, sizeof(buf) - 1);
    if(n <= 0) return 0;
    buf[n] = 0;
    return strcmp(buf, expected) == 0;
}

static int proc_comm_is(pid_t pid, const char *expected)
{
    char path[64];
    char buf[128];
    int fd;
    ssize_t n;
    if(pid <= 1) return 0;
    snprintf(path, sizeof(path), "/proc/%d/comm", (int)pid);
    fd = open(path, O_RDONLY | O_CLOEXEC);
    if(fd < 0) return 0;
    n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if(n <= 0) return 0;
    buf[n] = 0;
    while(n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = 0;
    return strcmp(buf, expected) == 0;
}

static pid_t find_pid_by(const char *comm, const char *exe)
{
    DIR *dir = opendir("/proc");
    struct dirent *ent;
    pid_t found = -1;
    if(dir == NULL) return -1;
    while((ent = readdir(dir)) != NULL) {
        char *end = NULL;
        long v = strtol(ent->d_name, &end, 10);
        pid_t pid;
        if(end == NULL || *end != 0 || v <= 1) continue;
        pid = (pid_t)v;
        if(comm != NULL && !proc_comm_is(pid, comm)) continue;
        if(exe != NULL && !proc_exe_is(pid, exe)) continue;
        found = pid;
        break;
    }
    closedir(dir);
    return found;
}

static pid_t find_robot_pid(void)
{
    pid_t pid = find_pid_by("robot_run", STOCK_EXE);
    if(pid > 1) return pid;
    return find_pid_by(NULL, STOCK_EXE);
}

static void release_snapshot_memory(void)
{
    if(snapshot != NULL) {
        free(snapshot);
        snapshot = NULL;
    }
    memset(&snapshot_header, 0, sizeof(snapshot_header));
}

static int save_snapshot_file(const uint8_t *data, const SnapHeader *hdr)
{
    int fd;
    int dirfd;
    ssize_t n;
    fd = open(SNAPSHOT_TMP, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if(fd < 0) return -1;
    n = write_all(fd, hdr, sizeof(*hdr));
    if(n == (ssize_t)sizeof(*hdr)) n = write_all(fd, data, hdr->smem_len);
    if(n != (ssize_t)hdr->smem_len || fsync(fd) < 0) {
        close(fd);
        unlink(SNAPSHOT_TMP);
        return -1;
    }
    close(fd);
    if(rename(SNAPSHOT_TMP, SNAPSHOT_FILE) < 0) {
        unlink(SNAPSHOT_TMP);
        return -1;
    }
    dirfd = open(RUN_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if(dirfd >= 0) {
        (void)fsync(dirfd);
        close(dirfd);
    }
    return 0;
}

static int load_snapshot_file(uint8_t **data_out, SnapHeader *hdr_out)
{
    int fd;
    SnapHeader hdr;
    uint8_t *buf = NULL;
    size_t got = 0;
    fd = open(SNAPSHOT_FILE, O_RDONLY | O_CLOEXEC);
    if(fd < 0) return -1;
    if(read(fd, &hdr, sizeof(hdr)) != (ssize_t)sizeof(hdr)) goto fail;
    if(hdr.magic != SNAP_MAGIC || hdr.version != SNAP_VERSION ||
       hdr.header_size != sizeof(hdr) || hdr.smem_len == 0 ||
       hdr.smem_len > MAX_FB_BYTES) goto fail;
    buf = (uint8_t *)malloc(hdr.smem_len);
    if(buf == NULL) goto fail;
    while(got < hdr.smem_len) {
        ssize_t n = read(fd, buf + got, hdr.smem_len - got);
        if(n < 0) {
            if(errno == EINTR) continue;
            goto fail;
        }
        if(n == 0) goto fail;
        got += (size_t)n;
    }
    close(fd);
    *data_out = buf;
    *hdr_out = hdr;
    return 0;

fail:
    if(buf != NULL) free(buf);
    close(fd);
    return -1;
}

static int restore_framebuffer(const uint8_t *data, const SnapHeader *hdr)
{
    int fd;
    struct fb_var_screeninfo pan;
    unsigned int crt = 0;
    int rc = -1;

    fd = open(FB_DEV, O_RDWR | O_CLOEXEC);
    if(fd < 0) {
        log_msg("restore fb: open failed: %s", strerror(errno));
        return -1;
    }
    if(pwrite_all(fd, data, hdr->smem_len, 0) != (ssize_t)hdr->smem_len) {
        log_msg("restore fb: write failed: %s", strerror(errno));
        goto out;
    }
    memset(&pan, 0, sizeof(pan));
    if(ioctl(fd, FBIOGET_VSCREENINFO, &pan) < 0) {
        log_msg("restore fb: FBIOGET_VSCREENINFO failed: %s", strerror(errno));
        goto out;
    }
    pan.xoffset = hdr->xoffset;
    pan.yoffset = hdr->yoffset;
    __sync_synchronize();
    if(ioctl(fd, FBIOPAN_DISPLAY, &pan) < 0) {
        log_msg("restore fb: FBIOPAN_DISPLAY(%u) failed: %s", hdr->yoffset, strerror(errno));
        goto out;
    }
    (void)ioctl(fd, FBIO_WAITFORVSYNC, &crt);
    rc = 0;
out:
    close(fd);
    return rc;
}

static int capture_framebuffer(pid_t stock, uint8_t **data_out, SnapHeader *hdr_out)
{
    int fd = -1;
    int i;
    struct fb_var_screeninfo vinfo;
    struct fb_fix_screeninfo finfo;
    uint8_t *buf = NULL;
    SnapHeader hdr;
    size_t got = 0;

    if(kill(stock, SIGSTOP) < 0) {
        log_msg("SIGSTOP stock %d failed: %s", (int)stock, strerror(errno));
        return -1;
    }
    for(i = 0; i < 100; i++) {
        char st = proc_state(stock);
        if(st == 'T' || st == 't') break;
        if(st == 0) {
            log_msg("stock disappeared after SIGSTOP");
            return -1;
        }
        sleep_ms(10);
    }
    if(i == 100) {
        log_msg("stock did not enter stopped state; resuming");
        (void)kill(stock, SIGCONT);
        return -1;
    }
    /* Let the current scan/update settle before copying both FB pages. */
    sleep_ms(120);

    fd = open(FB_DEV, O_RDWR | O_CLOEXEC);
    if(fd < 0) {
        log_msg("capture fb: open failed: %s", strerror(errno));
        goto fail_resume;
    }
    memset(&vinfo, 0, sizeof(vinfo));
    memset(&finfo, 0, sizeof(finfo));
    if(ioctl(fd, FBIOGET_VSCREENINFO, &vinfo) < 0 ||
       ioctl(fd, FBIOGET_FSCREENINFO, &finfo) < 0) {
        log_msg("capture fb: ioctl failed: %s", strerror(errno));
        goto fail_resume;
    }
    if(finfo.smem_len == 0 || finfo.smem_len > MAX_FB_BYTES ||
       vinfo.bits_per_pixel != 32) {
        log_msg("capture fb: unexpected geometry smem=%u bpp=%u",
                (unsigned)finfo.smem_len, (unsigned)vinfo.bits_per_pixel);
        goto fail_resume;
    }
    buf = (uint8_t *)malloc(finfo.smem_len);
    if(buf == NULL) {
        log_msg("capture fb: malloc %u failed", (unsigned)finfo.smem_len);
        goto fail_resume;
    }
    while(got < finfo.smem_len) {
        ssize_t n = pread(fd, buf + got, finfo.smem_len - got, (off_t)got);
        if(n < 0) {
            if(errno == EINTR) continue;
            log_msg("capture fb: pread failed: %s", strerror(errno));
            goto fail_resume;
        }
        if(n == 0) {
            log_msg("capture fb: unexpected EOF at %u", (unsigned)got);
            goto fail_resume;
        }
        got += (size_t)n;
    }
    close(fd);
    fd = -1;

    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = SNAP_MAGIC;
    hdr.version = SNAP_VERSION;
    hdr.header_size = sizeof(hdr);
    hdr.smem_len = finfo.smem_len;
    hdr.line_length = finfo.line_length;
    hdr.xres = vinfo.xres;
    hdr.yres = vinfo.yres;
    hdr.xres_virtual = vinfo.xres_virtual;
    hdr.yres_virtual = vinfo.yres_virtual;
    hdr.bits_per_pixel = vinfo.bits_per_pixel;
    hdr.xoffset = vinfo.xoffset;
    hdr.yoffset = vinfo.yoffset;

    if(save_snapshot_file(buf, &hdr) < 0) {
        log_msg("save snapshot failed: %s", strerror(errno));
        goto fail_resume;
    }
    *data_out = buf;
    *hdr_out = hdr;
    log_msg("stock frame captured: %u bytes, yoffset=%u, line=%u",
            (unsigned)hdr.smem_len, (unsigned)hdr.yoffset, (unsigned)hdr.line_length);
    return 0;

fail_resume:
    if(fd >= 0) close(fd);
    if(buf != NULL) free(buf);
    (void)kill(stock, SIGCONT);
    return -1;
}

static int select_vendor_adb_mode(void)
{
    char cmd[512];
    int rc;
    log_msg("selecting vendor ADB-only USB mode via %s adb_on", SET_USB_MODE);
    snprintf(cmd, sizeof(cmd), "%s adb_on >>%s 2>&1", SET_USB_MODE, USB_MODE_LOG);
    rc = system(cmd);
    log_msg("vendor USB helper returned %d", rc);
    return rc == 0 ? 0 : -1;
}

static int usb_cable_online(void)
{
    char value[32];
    if(read_text_trim(USB_ONLINE, value, sizeof(value)) < 0) return 1;
    return value[0] == '1';
}

/*
 * Local readiness is intentionally about the stock process being initialized,
 * NOT about USB.  S99usb is spawned by robot_run as its hardware init helper;
 * after seeing both it and robot_run for three seconds, local touch/display
 * setup is complete and a T gesture may safely freeze robot_run even on
 * battery with no cable attached.
 */
static void service_local_ready(long long now)
{
    pid_t robot = find_robot_pid();
    pid_t usb = find_pid_by("S99usb", NULL);
    if(stock_local_ready) return;
    if(robot > 1 && usb > 1) {
        if(stock_local_ready_since_ms == 0) {
            stock_local_ready_since_ms = now;
            log_msg("stock local init: robot_run pid=%d and USB helper pid=%d present; holding 3s",
                    (int)robot, (int)usb);
        } else if(now - stock_local_ready_since_ms >= LOCAL_READY_STABLE_MS) {
            stock_local_ready = 1;
            log_msg("stock local init stable for 3s; T gesture enabled (USB cable=%s)",
                    usb_cable_online() ? "connected" : "disconnected");
        }
    } else {
        stock_local_ready_since_ms = 0;
    }
}

/*
 * Non-blocking USB/ADB maintenance.  It never gates local Launcher entry.
 *
 * Cable present:
 *   wait until stock UVC gadget is configured and stable 2s
 *   -> vendor set_usb_mode adb_on
 *   -> observe ADB-only gadget stable 3s
 * Cable absent:
 *   do nothing at all; stock power management and local T switching continue.
 */
static void service_adb(long long now)
{
    pid_t adb;
    enum gadget_mode mode;
    int online;

    if(now - adb_last_service_ms < 100) return;
    adb_last_service_ms = now;
    online = usb_cable_online();
    if(online != adb_cable_last) {
        adb_cable_last = online;
        adb_mode_since_ms = now;
        adb_last_mode = GADGET_WAIT;
        adb_adb_stable_since_ms = 0;
        adb_uvc_stable_since_ms = 0;
        adb_ready_reported = 0;
        if(online)
            log_msg("USB cable connected; automatic ADB bring-up active (Launcher T gesture remains local)");
        else
            log_msg("USB cable disconnected; ADB bring-up deferred, local T gesture still enabled");
    }
    if(!online) return;

    adb = find_pid_by("adbd", NULL);
    mode = get_gadget_mode();
    if(mode != adb_last_mode) {
        log_msg("gadget mode: %s -> %s (adbd=%d, cable=online)",
                gadget_mode_name(adb_last_mode), gadget_mode_name(mode), (int)adb);
        adb_last_mode = mode;
        adb_mode_since_ms = now;
        if(mode != GADGET_ADB) {
            adb_adb_stable_since_ms = 0;
            adb_ready_reported = 0;
        }
        if(mode != GADGET_UVC) adb_uvc_stable_since_ms = 0;
    }

    if(mode == GADGET_ADB && adb > 1) {
        adb_uvc_stable_since_ms = 0;
        if(adb_adb_stable_since_ms == 0) {
            adb_adb_stable_since_ms = now;
            log_msg("ADB-only gadget configured, adbd pid=%d; holding 3s for host enumeration", (int)adb);
        } else if(now - adb_adb_stable_since_ms >= 3000 && !adb_ready_reported) {
            adb_ready_reported = 1;
            log_msg("ADB ready: ADB-only gadget stable for 3s");
        }
        return;
    }

    if(mode == GADGET_UVC) {
        adb_adb_stable_since_ms = 0;
        adb_ready_reported = 0;
        if(adb_uvc_stable_since_ms == 0) {
            adb_uvc_stable_since_ms = now;
            log_msg("stock UVC gadget active; holding 2s before vendor ADB switch");
        } else if(now - adb_uvc_stable_since_ms >= 2000 &&
                  (adb_last_switch_ms == 0 || now - adb_last_switch_ms >= 8000)) {
            log_msg("stock UVC phase stable for 2s; selecting ADB-only mode");
            adb_last_switch_ms = now;
            (void)select_vendor_adb_mode();
        }
        return;
    }

    /* Unconfigured/transitional/mixed gadget while cable is online. */
    adb_adb_stable_since_ms = 0;
    adb_uvc_stable_since_ms = 0;
    adb_ready_reported = 0;
    if(stock_local_ready && now - adb_mode_since_ms >= 3000 &&
       (adb_last_switch_ms == 0 || now - adb_last_switch_ms >= 8000)) {
        log_msg("gadget %s while cable online; invoking vendor ADB helper fallback",
                gadget_mode_name(mode));
        adb_last_switch_ms = now;
        (void)select_vendor_adb_mode();
    }
}

static void child_reset_signals(void)
{
    signal(SIGTERM, SIG_DFL);
    signal(SIGINT, SIG_DFL);
    signal(SIGUSR1, SIG_DFL);
    signal(SIGCHLD, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
}

static pid_t spawn_launcher(void)
{
    pid_t pid = fork();
    if(pid != 0) return pid;

    child_reset_signals();
    {
        pid_t parent = getppid();
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if(getppid() != parent) _exit(126);
    }
    (void)setsid();
    if(chdir(BASE) < 0) _exit(125);
    if(watchdog_wfd >= 0) close(watchdog_wfd);
    if(event_fd >= 0) close(event_fd);
    if(lock_fd >= 0) close(lock_fd);
    {
        int fd = open(LAUNCHER_LOG, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        if(fd >= 0) {
            dup2(fd, STDOUT_FILENO);
            dup2(fd, STDERR_FILENO);
            if(fd > STDERR_FILENO) close(fd);
        }
    }
    {
        int fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
        if(fd >= 0) {
            dup2(fd, STDIN_FILENO);
            if(fd > STDIN_FILENO) close(fd);
        }
    }
    setenv("LD_LIBRARY_PATH", BASE "/lib", 1);
    unsetenv("LD_PRELOAD");
    execl(DEMO_EXE, DEMO_EXE, "-d", "--managed", (char *)NULL);
    dprintf(STDERR_FILENO, "ymd: execl %s failed: %s\n", DEMO_EXE, strerror(errno));
    _exit(127);
}

static int enter_launcher(void)
{
    pid_t robot;
    pid_t pid;
    int i;

    if(current_mode != MODE_STOCK) return -1;
    robot = find_robot_pid();
    if(robot <= 1) {
        log_msg("cannot start launcher: stock robot_run not found");
        return -1;
    }
    if(!stock_local_ready) {
        log_msg("T gesture reached 5/5 but stock local init is not stable yet; keeping stock visible");
        return -1;
    }
    log_msg("entering launcher: local-only hand-over (USB cable=%s); ADB is independent",
            usb_cable_online() ? "connected" : "disconnected");
    stock_pid = robot;
    if(write_pid_file(ROBOT_PID_FILE, robot) < 0) {
        log_msg("write robot pidfile failed: %s", strerror(errno));
    }
    {
        uint8_t *captured = NULL;
        SnapHeader hdr;
        memset(&hdr, 0, sizeof(hdr));
        if(capture_framebuffer(robot, &captured, &hdr) < 0) return -1;
        release_snapshot_memory();
        snapshot = captured;
        snapshot_header = hdr;
    }

    pid = spawn_launcher();
    if(pid < 0) {
        log_msg("fork launcher failed: %s; restoring stock", strerror(errno));
        (void)restore_framebuffer(snapshot, &snapshot_header);
        (void)kill(robot, SIGCONT);
        return -1;
    }
    launcher_pid = pid;
    current_mode = MODE_LAUNCHER;
    write_pid_file(DEMO_PID_FILE, launcher_pid);
    write_state("launcher");
    log_msg("launcher started pid=%d; stock robot_run pid=%d remains frozen", (int)pid, (int)robot);

    /* Catch an immediate exec/startup failure without waiting for a key. */
    for(i = 0; i < 10; i++) {
        int status;
        pid_t w = waitpid(launcher_pid, &status, WNOHANG);
        if(w == launcher_pid) {
            log_msg("launcher exited immediately (status=0x%x); restoring stock", status);
            launcher_pid = -1;
            unlink(DEMO_PID_FILE);
            (void)restore_framebuffer(snapshot, &snapshot_header);
            (void)kill(stock_pid, SIGCONT);
            current_mode = MODE_STOCK;
            write_state("stock");
            return -1;
        }
        sleep_ms(50);
    }
    return 0;
}

static void leave_launcher(const char *reason)
{
    int status = 0;
    int i;
    pid_t got;

    if(current_mode != MODE_LAUNCHER) return;
    log_msg("leaving launcher (%s)", reason);
    if(launcher_pid > 1) {
        (void)kill(launcher_pid, SIGTERM);
        got = 0;
        for(i = 0; i < 200; i++) {
            got = waitpid(launcher_pid, &status, WNOHANG);
            if(got == launcher_pid) break;
            if(got < 0 && errno != EINTR) break;
            sleep_ms(10);
        }
        if(got != launcher_pid) {
            log_msg("launcher pid=%d did not stop in 2s; SIGKILL", (int)launcher_pid);
            (void)kill(launcher_pid, SIGKILL);
            (void)waitpid(launcher_pid, &status, 0);
        } else {
            log_msg("launcher pid=%d stopped status=0x%x", (int)launcher_pid, status);
        }
        launcher_pid = -1;
    }
    unlink(DEMO_PID_FILE);

    if(snapshot != NULL) {
        if(restore_framebuffer(snapshot, &snapshot_header) < 0) {
            log_msg("stock framebuffer restore failed; stock process will repaint");
        } else {
            log_msg("stock framebuffer restored (yoffset=%u)", (unsigned)snapshot_header.yoffset);
        }
    }
    if(stock_pid > 1) {
        if(kill(stock_pid, SIGCONT) < 0) {
            log_msg("SIGCONT stock %d failed: %s", (int)stock_pid, strerror(errno));
        } else {
            log_msg("stock robot_run pid=%d resumed state=%c", (int)stock_pid, proc_state(stock_pid));
        }
    }
    current_mode = MODE_STOCK;
    write_state("stock");
}

static void emergency_recover(void)
{
    pid_t robot;
    pid_t demo;
    char st;
    uint8_t *data = NULL;
    SnapHeader hdr;

    log_msg("WATCHDOG: supervisor pipe closed unexpectedly");
    robot = read_pid_file(ROBOT_PID_FILE);
    if(robot <= 1 || proc_state(robot) == 0) robot = find_robot_pid();
    if(robot <= 1) {
        log_msg("WATCHDOG: no stock robot_run found");
        return;
    }
    st = proc_state(robot);
    if(st != 'T' && st != 't') {
        log_msg("WATCHDOG: stock pid=%d state=%c already running; nothing to resume", (int)robot, st);
        return;
    }
    log_msg("WATCHDOG: stock pid=%d is stopped; emergency restore", (int)robot);
    demo = read_pid_file(DEMO_PID_FILE);
    if(demo > 1 && proc_exe_is(demo, DEMO_EXE)) {
        (void)kill(demo, SIGKILL);
        sleep_ms(100);
    }
    if(load_snapshot_file(&data, &hdr) == 0) {
        if(restore_framebuffer(data, &hdr) == 0) log_msg("WATCHDOG: framebuffer restored");
        free(data);
    } else {
        log_msg("WATCHDOG: snapshot unavailable; stock will repaint");
    }
    if(kill(robot, SIGCONT) == 0) {
        log_msg("WATCHDOG: stock robot_run pid=%d resumed", (int)robot);
    } else {
        log_msg("WATCHDOG: SIGCONT %d failed: %s", (int)robot, strerror(errno));
    }
    unlink(DEMO_PID_FILE);
    unlink(YMD_PID_FILE);
    write_state("stock");
}

static void watchdog_loop(int read_fd)
{
    char c = 0;
    for(;;) {
        ssize_t n = read(read_fd, &c, 1);
        if(n == 1) {
            if(c == 'Q') _exit(0);
            continue;
        }
        if(n < 0 && errno == EINTR) continue;
        break;
    }
    close(read_fd);
    emergency_recover();
    _exit(0);
}

static int start_watchdog(void)
{
    int fds[2];
    pid_t pid;
    if(pipe(fds) < 0) {
        log_msg("pipe failed: %s", strerror(errno));
        return -1;
    }
    fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    pid = fork();
    if(pid < 0) {
        log_msg("watchdog fork failed: %s", strerror(errno));
        close(fds[0]);
        close(fds[1]);
        return -1;
    }
    if(pid == 0) {
        close(fds[1]);
        child_reset_signals();
        watchdog_loop(fds[0]);
    }
    close(fds[0]);
    watchdog_wfd = fds[1];
    watchdog_pid = pid;
    log_msg("watchdog armed pid=%d", (int)pid);
    return 0;
}

static void disarm_watchdog(void)
{
    if(watchdog_wfd >= 0) {
        (void)write_all(watchdog_wfd, "Q", 1);
        close(watchdog_wfd);
        watchdog_wfd = -1;
    }
    if(watchdog_pid > 1) {
        int status;
        (void)waitpid(watchdog_pid, &status, 0);
        watchdog_pid = -1;
    }
}

static int open_key_device(void)
{
    event_fd = open(INPUT_T, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if(event_fd < 0) {
        log_msg("open %s failed: %s", INPUT_T, strerror(errno));
        return -1;
    }
    if(ioctl(event_fd, EVIOCGRAB, (void *)1) < 0) {
        log_msg("EVIOCGRAB %s failed: %s", INPUT_T, strerror(errno));
        close(event_fd);
        event_fd = -1;
        return -1;
    }
    /* Drop any events queued before the grab. */
    {
        struct input_event ev;
        while(read(event_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) { }
    }
    log_msg("%s opened and exclusively grabbed for T-key switching", INPUT_T);
    return 0;
}

static int consume_key_events(void)
{
    struct input_event ev;
    int toggle = 0;
    while(event_fd >= 0 && read(event_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        if(ev.type == EV_KEY) {
            log_msg("event2 EV_KEY code=%u value=%d", (unsigned)ev.code, ev.value);
            if(ev.value == 1) toggle = 1;
        }
    }
    return toggle;
}

static int acquire_lock(void)
{
    char buf[32];
    lock_fd = open(LOCK_FILE, O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if(lock_fd < 0) return -1;
    if(flock(lock_fd, LOCK_EX | LOCK_NB) < 0) {
        close(lock_fd);
        lock_fd = -1;
        return -1;
    }
    snprintf(buf, sizeof(buf), "%d\n", (int)getpid());
    (void)ftruncate(lock_fd, 0);
    (void)write_all(lock_fd, buf, strlen(buf));
    (void)fsync(lock_fd);
    return 0;
}

static void normal_shutdown(void)
{
    if(current_mode == MODE_LAUNCHER) leave_launcher("supervisor stop requested");
    disarm_watchdog();
    write_state("stopped");
    unlink(DEMO_PID_FILE);
    unlink(YMD_PID_FILE);
    if(event_fd >= 0) {
        (void)ioctl(event_fd, EVIOCGRAB, (void *)0);
        close(event_fd);
        event_fd = -1;
    }
    if(lock_fd >= 0) {
        close(lock_fd);
        lock_fd = -1;
    }
    release_snapshot_memory();
    log_msg("supervisor exited normally; stock UI remains active");
}

int main(int argc, char **argv)
{
    struct sigaction sa;

    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    if(argc > 1 && strcmp(argv[1], "--version") == 0) {
        printf("ymd %s\n", YMD_VERSION);
        return 0;
    }

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_stop_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sa.sa_handler = on_toggle_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGUSR1, &sa, NULL);
    sa.sa_handler = on_child_signal;
    sa.sa_flags = SA_NOCLDSTOP;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGCHLD, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);

    if(acquire_lock() < 0) {
        log_msg("another ymd instance is already running; exiting");
        return 0;
    }
    write_pid_file(YMD_PID_FILE, getpid());
    write_state("starting");
    log_msg("ymd %s starting pid=%d", YMD_VERSION, (int)getpid());
    if(start_watchdog() < 0) {
        log_msg("refusing takeover without watchdog");
        normal_shutdown();
        return 1;
    }
    if(open_key_device() < 0) {
        log_msg("T-key device unavailable; keeping stock visible");
    } else {
        write_state("stock");
        /* Boot preference: original program first.  The event loop starts
         * immediately and never waits for USB/ADB.  Stock local init and USB
         * maintenance are serviced asynchronously below. */
        log_msg("boot default is STOCK; original UI foreground; press T 5 times within 3s for Launcher");
    }

    while(!stop_requested) {
        int key_press = 0;
        long long now;
        if(event_fd >= 0) {
            struct pollfd pfd;
            int pr;
            pfd.fd = event_fd;
            pfd.events = POLLIN;
            pfd.revents = 0;
            pr = poll(&pfd, 1, 50);
            if(pr > 0) {
                if(pfd.revents & POLLIN) key_press = consume_key_events();
                if(pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
                    log_msg("event2 poll error/hup revents=0x%x; reopening", (unsigned)pfd.revents);
                    ioctl(event_fd, EVIOCGRAB, (void *)0);
                    close(event_fd);
                    event_fd = -1;
                    (void)open_key_device();
                }
            } else if(pr < 0 && errno != EINTR) {
                sleep_ms(50);
            }
        } else {
            sleep_ms(100);
            if((now_ms() / 1000) % 2 == 0) (void)open_key_device();
        }

        now = now_ms();
        service_local_ready(now);
        service_adb(now);

        if(current_mode == MODE_LAUNCHER) {
            int status = 0;
            pid_t w = waitpid(launcher_pid, &status, WNOHANG);
            if(w == launcher_pid) {
                if(WIFEXITED(status)) {
                    log_msg("launcher exited normally code=%d", WEXITSTATUS(status));
                } else if(WIFSIGNALED(status)) {
                    log_msg("launcher died by signal %d", WTERMSIG(status));
                } else {
                    log_msg("launcher exited status=0x%x", status);
                }
                launcher_pid = -1;
                leave_launcher("launcher exited");
                input_guard_until_ms = now_ms() + T_DEBOUNCE_MS;
                toggle_requested = 0;
                key_press = 0;
                t_press_count = 0;
                t_first_press_ms = 0;
            } else if(w < 0 && errno != EINTR) {
                log_msg("waitpid launcher failed: %s", strerror(errno));
            }
        }

        if(toggle_requested) {
            toggle_requested = 0;
            log_msg("SIGUSR1 maintenance toggle requested (remote override; physical T needs 5 taps in 3s)");
            if(current_mode == MODE_LAUNCHER) {
                leave_launcher("SIGUSR1");
            } else {
                (void)enter_launcher();
            }
            input_guard_until_ms = now_ms() + T_DEBOUNCE_MS;
            t_press_count = 0;
            t_first_press_ms = 0;
            key_press = 0;
        }

        if(key_press) {
            now = now_ms();
            if(now < input_guard_until_ms) {
                log_msg("T key ignored during debounce window");
            } else if(current_mode == MODE_LAUNCHER) {
                log_msg("T key in Launcher: switching back to STOCK");
                t_press_count = 0;
                t_first_press_ms = 0;
                input_guard_until_ms = now + T_DEBOUNCE_MS;
                leave_launcher("T key");
            } else {
                input_guard_until_ms = now + T_TAP_DEBOUNCE_MS;
                if(t_press_count == 0 || now - t_first_press_ms > T_GESTURE_WINDOW_MS) {
                    t_first_press_ms = now;
                    t_press_count = 1;
                } else {
                    t_press_count++;
                }
                if(t_press_count >= T_GESTURE_COUNT) {
                    log_msg("T gesture recognized: 5 presses within 3s");
                    t_press_count = 0;
                    t_first_press_ms = 0;
                    (void)enter_launcher();
                } else {
                    log_msg("T gesture: %d/%d (window %lldms)",
                            t_press_count, T_GESTURE_COUNT, now - t_first_press_ms);
                }
            }
        }
        child_changed = 0;
    }

    normal_shutdown();
    return 0;
}
