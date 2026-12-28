/*
  rumbletest_api_hidraw.c - Bliss-Box API rumble tester over Linux hidraw

  The same tool as rumbletest_api.c (Windows/hidapi), with hidapi replaced by
  the kernel hidraw interface so it links statically and needs nothing but
  libc on the machine: no libudev, no libusb, no hidapi.

  Same packet as HidApi.cs + BBAPI.sendRumble: feature report ID 0x12, 9 bytes

      [0] 0x12                report id
      [1] 4 = large motor, 5 = small motor
      [2] 0                   blank (command line compatibility)
      [3] 0                   blank
      [4] 2                   state
      [5] strength            0 - 255
      [6] length low byte     milliseconds
      [7] length high byte
      [8] 0

  stop = the same packet with strength 0 and length 0, exactly what rumble.cs
  sends from its stop button.

  Linux needs write access to /dev/hidraw*:  sudo usermod -aG input $USER
  (or a udev rule). On MiSTer everything already runs as root.

  build:  zig cc -target x86_64-linux-musl -O2 -static -s \
              -o rumbleBlissBoxAPI rumbletest_api_hidraw.c
*/

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <termios.h>
#include <dirent.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <linux/hidraw.h>

#define BB_VID   0x16D0
#define MAXDEV   16
#define REPORTID 0x12

struct bbdev {
    char           path[64];
    char           name[128];
    unsigned short pid;
};

static struct bbdev devs[MAXDEV];
static int          dev_count = 0;
static int          fd = -1;
static int          port = 0;

static int      motor     = 4;      /* 4 large, 5 small */
static int      strength  = 255;    /* 0 .. 255 */
static unsigned length_ms = 2000;   /* 1 .. 65535 */

static void flush_out(void) { fflush(stdout); }

static const char *mname(int m)
{
    if (m == 4) return "large";
    if (m == 5) return "small";
    return "both";
}

static int is_bb_pid(unsigned short pid)
{
    if (pid >= 0x0d04 && pid <= 0x0d07) return 1;   /* Gamer-Pro Advanced 1-4 */
    if (pid == 0x0a5f || pid == 0x0a60) return 1;   /* other BB models */
    return 0;
}

static unsigned clampu(int v, int lo, int hi)
{
    if (v < lo) return (unsigned)lo;
    if (v > hi) return (unsigned)hi;
    return (unsigned)v;
}

/* --- console input ------------------------------------------------------- */

static struct termios saved_tio;
static int raw_active = 0;

static void raw_on(void)
{
    struct termios t;
    if (raw_active) return;
    if (tcgetattr(STDIN_FILENO, &saved_tio) != 0) return;
    t = saved_tio;
    t.c_lflag &= ~(ICANON | ECHO);
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &t) != 0) return;
    raw_active = 1;
}

static void raw_off(void)
{
    if (!raw_active) return;
    tcsetattr(STDIN_FILENO, TCSANOW, &saved_tio);
    raw_active = 0;
}

static int ask(const char *prompt, char *buf, size_t n)
{
    size_t l;
    raw_off();
    printf("%s", prompt);
    flush_out();
    if (!fgets(buf, (int)n, stdin)) return 0;
    l = strlen(buf);
    while (l && (buf[l - 1] == '\n' || buf[l - 1] == '\r')) buf[--l] = 0;
    return 1;
}

static int ask_int(const char *prompt, int current)
{
    char b[64];
    if (!ask(prompt, b, sizeof(b))) return current;
    if (!b[0]) return current;
    return atoi(b);
}

static int poll_key(void)
{
    fd_set fds;
    struct timeval tv;
    char c;
    FD_ZERO(&fds);
    FD_SET(STDIN_FILENO, &fds);
    tv.tv_sec = 0;
    tv.tv_usec = 0;
    if (select(STDIN_FILENO + 1, &fds, NULL, NULL, &tv) <= 0) return 0;
    if (read(STDIN_FILENO, &c, 1) <= 0) return 0;
    return 1;
}

static int wait_or_key(unsigned ms)
{
    struct timespec t0, now;
    unsigned long long elapsed;

    raw_on();
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        if (poll_key()) return 1;
        clock_gettime(CLOCK_MONOTONIC, &now);
        elapsed = (unsigned long long)(now.tv_sec - t0.tv_sec) * 1000ULL;
        elapsed += (unsigned long long)(now.tv_nsec - t0.tv_nsec) / 1000000ULL;
        if (elapsed >= ms) break;
        {
            struct timespec s;
            s.tv_sec = 0;
            s.tv_nsec = 5L * 1000000L;
            nanosleep(&s, NULL);
        }
    }
    return 0;
}

/* --- devices ------------------------------------------------------------- */

/* /sys/class/hidraw/hidrawN/device/uevent holds
     HID_ID=0003:000016D0:00000D04
     HID_NAME=Bliss-Box ...
   which is all hidapi's enumeration gives us on Windows anyway */
static int read_uevent(const char *dir, unsigned short *vid,
                       unsigned short *pid, char *name, size_t n)
{
    char path[256];
    char line[256];
    FILE *f;
    int have_id = 0;

    snprintf(path, sizeof(path), "%s/device/uevent", dir);
    f = fopen(path, "r");
    if (!f) return 0;
    name[0] = 0;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "HID_ID=", 7)) {
            unsigned bus, v, p;
            if (sscanf(line + 7, "%x:%x:%x", &bus, &v, &p) == 3) {
                *vid = (unsigned short)v;
                *pid = (unsigned short)p;
                have_id = 1;
            }
        } else if (!strncmp(line, "HID_NAME=", 9)) {
            size_t l = strlen(line + 9);
            while (l && (line[9 + l - 1] == '\n' || line[9 + l - 1] == '\r'))
                line[9 + --l] = 0;
            snprintf(name, n, "%s", line + 9);
        }
    }
    fclose(f);
    return have_id;
}

static void scan(void)
{
    int i, j;

    dev_count = 0;
    for (i = 0; i < 64 && dev_count < MAXDEV; i++) {
        char dir[128];
        unsigned short vid = 0, pid = 0;
        char name[128];

        snprintf(dir, sizeof(dir), "/sys/class/hidraw/hidraw%d", i);
        if (access(dir, F_OK) != 0) {
            if (i > 0) break;
            continue;
        }
        if (!read_uevent(dir, &vid, &pid, name, sizeof(name))) continue;
        if (vid != BB_VID || !is_bb_pid(pid)) continue;

        snprintf(devs[dev_count].path, sizeof(devs[0].path), "/dev/hidraw%d", i);
        if (!name[0]) snprintf(name, sizeof(name), "Bliss-Box %04X", pid);
        snprintf(devs[dev_count].name, sizeof(devs[0].name), "%s", name);
        devs[dev_count].pid = pid;
        dev_count++;
    }

    /* lowest product id first, so port 0 is player 1 */
    for (i = 1; i < dev_count; i++) {
        struct bbdev t = devs[i];
        for (j = i - 1; j >= 0 && devs[j].pid > t.pid; j--) devs[j + 1] = devs[j];
        devs[j + 1] = t;
    }
}

static void list_devices(void)
{
    int i;
    printf("\n");
    for (i = 0; i < dev_count; i++)
        printf("    %d) %s  (%s)\n", i, devs[i].name, devs[i].path);
}

static void close_port(void)
{
    if (fd >= 0) {
        close(fd);
        fd = -1;
    }
}

static int open_port(int idx)
{
    close_port();
    if (dev_count <= 0) {
        printf("\n  No Bliss-Box devices found. Plug one in and restart.\n");
        printf("  (the API tool must be closed - it keeps the port open)\n");
        return -1;
    }
    if (idx < 0) idx = dev_count - 1;
    if (idx >= dev_count) idx = 0;
    fd = open(devs[idx].path, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        printf("\n  Cannot open %s: %s\n", devs[idx].path, strerror(errno));
        if (errno == EACCES || errno == EPERM)
            printf("  add yourself to the input group:  sudo usermod -aG input $USER\n"
                   "  (log out and back in), or run this as root\n");
        else
            printf("  (close the API tool if it is running)\n");
        return -1;
    }
    port = idx;
    return 0;
}

/* --- the rumble packet --------------------------------------------------- */

static int send_rumble(int type, int state, int amount, unsigned loop_ms)
{
    unsigned char rep[9];

    if (fd < 0) return -1;
    memset(rep, 0, sizeof(rep));
    rep[0] = REPORTID;
    rep[1] = (unsigned char)type;
    rep[2] = 0;
    rep[3] = 0;
    rep[4] = (unsigned char)state;
    rep[5] = (unsigned char)amount;
    rep[6] = (unsigned char)(loop_ms & 0xff);
    rep[7] = (unsigned char)((loop_ms >> 8) & 0xff);
    rep[8] = 0;

    /* hidraw takes the report number as the first byte, same as hidapi */
    if (ioctl(fd, HIDIOCSFEATURE(sizeof(rep)), rep) < 0) {
        printf("  failed: %s\n", strerror(errno));
        return -1;
    }
    return 0;
}

static void stop_motor(int type)
{
    send_rumble(type, 2, 0, 0);
}

static int play(int which)
{
    int stopped = 0;

    if (which == 4 || which == 0) {
        if (send_rumble(4, 2, strength, length_ms) < 0) return 0;
    }
    if (which == 5 || which == 0) {
        if (send_rumble(5, 2, strength, length_ms) < 0) {
            if (which == 0) stop_motor(4);
            return 0;
        }
    }

    stopped = wait_or_key(length_ms);

    if (which == 4 || which == 0) stop_motor(4);
    if (which == 5 || which == 0) stop_motor(5);
    return stopped;
}

static int run_motor(int which)
{
    printf("\n  %s  %d/255  %lu ms\n", mname(which), strength,
           (unsigned long)length_ms);
    flush_out();
    return play(which);
}

/* --- the interface ------------------------------------------------------- */

static void show_screen(void)
{
    printf("\n");
    printf("  ============================================\n");
    printf("   Bliss-Box API rumble    port %d: %s\n", port,
           fd >= 0 ? devs[port].name : "none");
    printf("  ============================================\n");
    printf("   settings: %s  %d/255  %lu ms", mname(motor), strength,
           (unsigned long)length_ms);
    printf("\n\n");
    printf("   motor:   1 large   2 small   3 both\n");
    printf("   quick:   4 large   5 small   6 both      (255, 1 s)\n");
    printf("            0 quit       d next port\n");
    flush_out();
}

int main(int argc, char *argv[])
{
    char buf[64];
    int c;

    scan();
    if (open_port(argc > 1 ? atoi(argv[1]) : 0) != 0) {
        close_port();
        return 2;
    }
    atexit(raw_off);

    for (;;) {
        show_screen();
        if (ask("   choose motor: ", buf, sizeof(buf)) == 0) break;

        c = buf[0];
        if (c == '0' || c == 'q' || c == 'Q') break;
        if (c == 'd' || c == 'D') {
            list_devices();
            open_port(port + 1);
            continue;
        }
        if (c >= '4' && c <= '6') {
            int saved_motor = motor;
            int saved_strength = strength;
            unsigned saved_length = length_ms;

            motor = (c == '4') ? 4 : (c == '5') ? 5 : 0;
            strength = 255;
            length_ms = 1000;
            printf("\n   quick test: %s 255/255  1000 ms\n", mname(motor));
            printf("\n   playing - press any key to stop\n");
            flush_out();
            if (run_motor(motor)) printf("   stopped\n");
            else                  printf("   done\n");

            motor = saved_motor;
            strength = saved_strength;
            length_ms = saved_length;
            continue;
        }
        if (c == '1') motor = 4;
        else if (c == '2') motor = 5;
        else if (c == '3') motor = 0;

        strength = (int)clampu(ask_int("   strength    (0-255, Enter = keep): ",
                                       strength), 0, 255);
        length_ms = clampu(ask_int("   length ms   (1-65535, Enter = keep): ",
                                   (int)length_ms), 1, 65535);

        printf("\n   playing - press any key to stop\n");
        flush_out();
        if (run_motor(motor)) printf("   stopped\n");
        else                  printf("   done\n");
        flush_out();
    }

    if (fd >= 0) {
        stop_motor(4);
        stop_motor(5);
    }
    close_port();
    printf("\n  bye.\n");
    return 0;
}
