/*
  rumbletest.c - MiSTer (ARM) port of VisualC/rumbletest/rumbletest.c

  Same screen as the Windows tool: choose effect, then strength / length /
  period, it plays and any key stops it.

  Instead of SDL2 it drives the kernel force-feedback API directly
  (/dev/input/event*, EVIOCSFF, EV_FF), so it needs no SDL and no packages.
  Effect 1 constant -> FF_CONSTANT, 2 sine -> FF_PERIODIC FF_SINE,
  3 square -> FF_PERIODIC FF_SQUARE (kernel has it; if the device does not,
  it falls back to on/off rumble, then to sine, like the Windows version).

  MiSTer drives rumble the same way Main_MiSTer's rumble_input_device() does:
  evdev FF on the controller's /dev/input/eventN with FF_RUMBLE. The build is
  just a cross-compile to 32-bit ARM, because the DE10-Nano is armhf:

  build:  zig cc -target arm-linux-musleabihf -O2 -static -s -o rumbletest rumbletest.c

  diagnostics:  ./rumbletest --diag
    prints kernel, uid, every input node with its permissions, open error,
    name/phys/driver, which FF effects it advertises, free effect slots and
    whether a test effect uploads - the usual reasons rumble is silent on
    MiSTer show up there.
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
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <linux/input.h>

#define MAXDEV 32

struct dev {
    char path[32];
    char name[64];
    int  fd;
    int  slots;
    unsigned long bits[8];
};

#define FF_HAS(d, bit) (((d)->bits[(bit) / (8 * sizeof(unsigned long))] >> \
                         ((bit) % (8 * sizeof(unsigned long)))) & 1UL)

static struct dev devs[MAXDEV];
static int  device_count = 0;
static int  device = 0;
static int  denied = 0;

static int  effect = 'c';           /* 'c' constant, 's' sine, 'q' square */
static float strength = 0.6f;       /* 0.1 .. 1.0 */
static unsigned length_ms = 2000;
static unsigned period_ms = 100;

static int last_id = -1;

static void flush_out(void) { fflush(stdout); }

static const char *ename(int e)
{
    switch (e) {
    case 's': return "sine";
    case 'q': return "square";
    default:  return "constant";
    }
}

/* what a failed ioctl/write usually means on MiSTer */
static const char *hint_for(int e)
{
    switch (e) {
    case EACCES:
    case EPERM:
        return "permission - run as root; the MiSTer menu also opens these devices";
    case ENOSPC:
        return "no free effect slots - another program holds them (reboot MiSTer)";
    case EINVAL:
        return "driver rejected this effect type for this pad";
    case ENODEV:
    case ENXIO:
        return "device went away - replug the pad";
    case EBUSY:
        return "device is busy";
    case ENOENT:
        return "no such device node";
    default:
        return NULL;
    }
}

static void fail(const char *what, int e)
{
    const char *h = hint_for(e);
    printf("  failed: %s (%s, errno %d)%s%s\n", what, strerror(e), e,
           h ? " - " : "", h ? h : "");
}

static float clampf(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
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

/* one keypress without Enter; quietly skipped when stdin is not a tty */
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
    raw_off();                              /* line input needs cooked mode */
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
    if (!b[0]) return current;              /* Enter keeps the current value */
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

/* sleep in slices so a keypress can interrupt */
static int wait_or_key(unsigned ms)
{
    struct timespec t0, now;
    unsigned long long elapsed;
    static const unsigned slice = 10;

    raw_on();
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (;;) {
        if (poll_key()) { return 1; }
        clock_gettime(CLOCK_MONOTONIC, &now);
        elapsed = (unsigned long long)(now.tv_sec - t0.tv_sec) * 1000ULL;
        elapsed += (unsigned long long)(now.tv_nsec - t0.tv_nsec) / 1000000ULL;
        if (elapsed >= ms) break;
        {
            struct timespec s;
            s.tv_sec = 0;
            s.tv_nsec = (long)slice * 1000000L;
            nanosleep(&s, NULL);
        }
    }
    return 0;
}

/* --- devices ------------------------------------------------------------- */

static void scan(void)
{
    int i;
    device_count = 0;
    denied = 0;
    for (i = 0; i < 64 && device_count < MAXDEV; i++) {
        struct dev *d = &devs[device_count];
        memset(d, 0, sizeof(*d));
        snprintf(d->path, sizeof(d->path), "/dev/input/event%d", i);
        d->fd = open(d->path, O_RDWR | O_NONBLOCK);
        if (d->fd < 0) {
            if (errno == EACCES || errno == EPERM) denied++;
            continue;
        }
        if (ioctl(d->fd, EVIOCGBIT(EV_FF, FF_MAX), d->bits) < 0 ||
            (!FF_HAS(d, FF_RUMBLE) && !FF_HAS(d, FF_CONSTANT) &&
             !FF_HAS(d, FF_PERIODIC))) {
            close(d->fd);
            d->fd = -1;
            continue;
        }
        ioctl(d->fd, EVIOCGNAME(sizeof(d->name) - 1), d->name);
        if (!d->name[0]) strcpy(d->name, "(no name)");
        ioctl(d->fd, EVIOCGEFFECTS, &d->slots);
        device_count++;
    }
}

static void list_devices(void)
{
    int i;
    printf("\n");
    for (i = 0; i < device_count; i++)
        printf("    %d) %s  (%s, %d slots)\n", i, devs[i].name,
               devs[i].path, devs[i].slots);
}

static struct dev *cur(void)
{
    if (device_count <= 0) return NULL;
    if (device < 0 || device >= device_count) return NULL;
    if (devs[device].fd < 0) return NULL;
    return &devs[device];
}

static void close_devices(void)
{
    int i;
    for (i = 0; i < device_count; i++)
        if (devs[i].fd >= 0) { close(devs[i].fd); devs[i].fd = -1; }
}

static int open_device(int idx)
{
    if (device_count <= 0) {
        printf("\n  No haptic devices found. Plug one in and restart.\n");
        printf("  On MiSTer: set rumble=1 in MiSTer.ini, put the pad in USB\n");
        printf("  (XInput) mode, and run this as root.\n");
        if (denied)
            printf("  %d device(s) were refused (permission) - run as root.\n",
                   denied);
        printf("  Full report:  ./rumbletest --diag\n");
        return -1;
    }
    if (idx < 0) idx = device_count - 1;
    if (idx >= device_count) idx = 0;
    if (devs[idx].fd < 0) {
        printf("\n  Cannot open device %d: %s\n", idx, strerror(errno));
        return -1;
    }
    device = idx;
    return 0;
}

/* --- diagnostics --------------------------------------------------------- */

static const struct { int bit; const char *name; } ff_names[] = {
    { FF_RUMBLE, "rumble" },     { FF_PERIODIC, "periodic" },
    { FF_CONSTANT, "constant" }, { FF_SINE, "sine" },
    { FF_SQUARE, "square" },     { FF_TRIANGLE, "triangle" },
    { FF_SAW_UP, "saw_up" },     { FF_SAW_DOWN, "saw_down" },
    { FF_RAMP, "ramp" },         { FF_SPRING, "spring" },
    { FF_FRICTION, "friction" }, { FF_DAMPER, "damper" },
    { FF_INERTIA, "inertia" },   { FF_CUSTOM, "custom" },
    { FF_GAIN, "gain" },         { FF_AUTOCENTER, "autocenter" },
};

static int bit_set(const unsigned long *bits, int bit)
{
    return (int)((bits[bit / (8 * sizeof(unsigned long))] >>
                  (bit % (8 * sizeof(unsigned long)))) & 1UL);
}

static int count_bits(const unsigned long *bits, int maxbit)
{
    int i, n = 0;
    for (i = 0; i < maxbit; i++) if (bit_set(bits, i)) n++;
    return n;
}

static int diag(void)
{
    struct utsname u;
    int i, any = 0, ff_seen = 0;

    printf("\n  ==========================================\n");
    printf("   rumbletest diagnostics\n");
    printf("  ==========================================\n");

    if (uname(&u) == 0)
        printf("  kernel: %s %s (%s)\n", u.sysname, u.release, u.machine);
    printf("  user:   uid=%d euid=%d %s\n", (int)getuid(), (int)geteuid(),
           geteuid() == 0 ? "root" : "NOT root - FF access may be refused");
    printf("  think:  MiSTer menus disable rumble with rumble=0 in MiSTer.ini,\n");
    printf("          and LLAPI-mode BlisSTer ports are not /dev/input devices\n");
    printf("          at all (only USB mode shows up below).\n");

    printf("\n  input nodes:\n");
    for (i = 0; i < 32; i++) {
        char path[32], name[80] = "", phys[80] = "";
        unsigned long ffbits[8], keybits[8], absbits[8];
        struct stat st;
        int fd, err, slots = -1, ver = -1;
        int keys, axes, have;

        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        if (stat(path, &st) != 0) continue;      /* no such node */
        any++;

        printf("\n  %s\n", path);
        printf("    perms:  %c%c%c%c%c%c  uid=%d gid=%d\n",
               (st.st_mode & S_IRUSR) ? 'r' : '-',
               (st.st_mode & S_IWUSR) ? 'w' : '-',
               (st.st_mode & S_IRGRP) ? 'r' : '-',
               (st.st_mode & S_IWGRP) ? 'w' : '-',
               (st.st_mode & S_IROTH) ? 'r' : '-',
               (st.st_mode & S_IWOTH) ? 'w' : '-',
               (int)st.st_uid, (int)st.st_gid);

        memset(ffbits, 0, sizeof(ffbits));
        memset(keybits, 0, sizeof(keybits));
        memset(absbits, 0, sizeof(absbits));

        fd = open(path, O_RDWR | O_NONBLOCK);
        if (fd < 0) {
            err = errno;
            printf("    open:   FAILED - %s (errno %d)", strerror(err), err);
            if (err == EACCES || err == EPERM) printf(" - run as root");
            printf("\n");
            continue;
        }
        printf("    open:   ok (O_RDWR)\n");

        if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) >= 0 && name[0])
            printf("    name:   %s\n", name);
        if (ioctl(fd, EVIOCGPHYS(sizeof(phys) - 1), phys) >= 0 && phys[0])
            printf("    phys:   %s\n", phys);
        if (ioctl(fd, EVIOCGVERSION, &ver) >= 0)
            printf("    driver: %d.%d.%d\n", ver >> 16, (ver >> 8) & 0xff,
                   ver & 0xff);

        keys = ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keybits)), keybits) >= 0;
        axes = ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absbits)), absbits) >= 0;
        printf("    input:  %d key bits, %d abs bits%s\n",
               keys ? count_bits(keybits, sizeof(keybits) * 8) : -1,
               axes ? count_bits(absbits, sizeof(absbits) * 8) : -1,
               (keys && bit_set(keybits, BTN_GAMEPAD)) ? " (gamepad buttons)" : "");

        have = ioctl(fd, EVIOCGBIT(EV_FF, sizeof(ffbits)), ffbits) >= 0;
        printf("    ff:     ");
        if (!have) {
            printf("query failed\n");
        } else {
            int n = 0, k;
            for (k = 0; k < (int)(sizeof(ff_names) / sizeof(ff_names[0])); k++)
                if (bit_set(ffbits, ff_names[k].bit)) {
                    printf("%s%s", n++ ? " " : "", ff_names[k].name);
                }
            if (!n) printf("none - this device cannot rumble at all");
            printf("\n");
            if (n) ff_seen = 1;
        }

        if (ioctl(fd, EVIOCGEFFECTS, &slots) >= 0)
            printf("    slots:  %d free effect slots\n", slots);

        if (have && (bit_set(ffbits, FF_RUMBLE) || bit_set(ffbits, FF_CONSTANT))) {
            struct ff_effect e;
            memset(&e, 0, sizeof(e));
            e.type = bit_set(ffbits, FF_RUMBLE) ? FF_RUMBLE : FF_CONSTANT;
            e.id = -1;
            e.replay.length = 200;
            if (e.type == FF_RUMBLE) {
                e.u.rumble.strong_magnitude = 0x8000;
                e.u.rumble.weak_magnitude = 0x8000;
            } else {
                e.u.constant.level = 0x4000;
            }
            if (ioctl(fd, EVIOCSFF, &e) < 0) {
                err = errno;
                printf("    test:   upload FAILED - %s (errno %d)", strerror(err), err);
                {
                    const char *h = hint_for(err);
                    if (h) printf(" - %s", h);
                }
                printf("\n");
            } else {
                printf("    test:   effect upload ok (id %d), removed again\n",
                       (int)e.id);
                ioctl(fd, EVIOCRMFF, e.id);
            }
        }
        close(fd);
    }

    if (!any)
        printf("\n  no /dev/input/event* nodes exist at all\n");

    printf("\n  ------------------------------------------\n");
    if (!any)
        printf("  Nothing under /dev/input => no controller is in USB mode.\n");
    else if (!ff_seen)
        printf("  No device advertises any FF effect => the pad/driver cannot\n"
               "  rumble, no program can fix that.\n");
    else
        printf("  A device above advertises FF. If upload failed, the reason is\n"
               "  printed on its 'test:' line.\n");
    printf("  Menu check without any tool: hold L and press X (motor 1) or Y\n"
           "  (motor 2) on the MiSTer main menu. If that is silent too, the\n"
           "  problem is below this program (pad, port, mode, MiSTer.ini).\n");
    flush_out();
    return 0;
}

/* --- playing ------------------------------------------------------------- */

static int ff_event(int fd, int code, int value)
{
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = EV_FF;
    ev.code = (unsigned short)code;
    ev.value = value;
    return write(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev) ? 0 : -1;
}

static void stop_all(void)
{
    struct dev *d = cur();
    if (!d) return;
    if (last_id >= 0) {
        ff_event(d->fd, last_id, 0);
        ioctl(d->fd, EVIOCRMFF, last_id);
        last_id = -1;
    }
}

static int upload_and_play(struct ff_effect *e, const char *what)
{
    struct dev *d = cur();
    if (!d) return 0;
    e->id = -1;
    if (ioctl(d->fd, EVIOCSFF, e) < 0) {
        int err = errno;
        printf("  %s: ", what);
        fail("upload", err);
        return 0;
    }
    last_id = e->id;
    if (ff_event(d->fd, e->id, 1) < 0) {
        int err = errno;
        printf("  %s: ", what);
        fail("start (EV_FF write)", err);
        stop_all();
        return 0;
    }
    printf("  %s: uploaded as id %d, playing\n", what, last_id);
    flush_out();
    return 1;
}

static int run_constant(unsigned ms)
{
    struct ff_effect e;
    struct dev *d = cur();
    int stopped;

    if (!d || !FF_HAS(d, FF_CONSTANT)) {
        printf("  constant is not supported by this device.\n");
        return 0;
    }
    memset(&e, 0, sizeof(e));
    e.type = FF_CONSTANT;
    e.replay.length = (unsigned short)ms;
    e.replay.delay = 0;
    e.u.constant.level = (short)(strength * 32767.0f);
    e.direction = 0;

    if (!upload_and_play(&e, "constant")) return 0;
    stopped = wait_or_key(ms);
    stop_all();
    return stopped;
}

static int run_periodic(unsigned ms, unsigned short waveform, const char *label)
{
    struct ff_effect e;
    struct dev *d = cur();
    int stopped;

    if (!d) return 0;
    memset(&e, 0, sizeof(e));
    e.type = FF_PERIODIC;
    e.replay.length = (unsigned short)ms;
    e.replay.delay = 0;
    e.u.periodic.waveform = waveform;
    e.u.periodic.period = (unsigned short)(period_ms < 10 ? 10 : period_ms);
    e.u.periodic.magnitude = (short)(strength * 32767.0f);
    e.u.periodic.offset = 0;
    e.u.periodic.phase = 0;
    e.direction = 0;

    if (!upload_and_play(&e, label)) return 0;
    stopped = wait_or_key(ms);
    stop_all();
    return stopped;
}

static int run_sine(unsigned ms)
{
    struct dev *d = cur();
    if (!d || !FF_HAS(d, FF_SINE)) {
        printf("  sine is not supported by this device.\n");
        return 0;
    }
    return run_periodic(ms, FF_SINE, "sine");
}

/* square: the kernel waveform if the device has it, else on/off rumble,
   else sine - same ladder the Windows build uses */
static int run_square(unsigned ms)
{
    struct dev *d = cur();
    unsigned half, elapsed;
    int stopped = 0;

    if (!d) return 0;
    if (FF_HAS(d, FF_SQUARE))
        return run_periodic(ms, FF_SQUARE, "square");

    if (!FF_HAS(d, FF_RUMBLE)) {
        printf("  this device cannot switch motors on/off; using sine.\n");
        return run_sine(ms);
    }

    half = period_ms / 2;
    if (half < 5) half = 5;
    for (elapsed = 0; elapsed < ms; ) {
        struct ff_effect e;
        memset(&e, 0, sizeof(e));
        e.type = FF_RUMBLE;
        e.replay.length = (unsigned short)half;
        e.u.rumble.strong_magnitude = (unsigned short)(strength * 65535.0f);
        e.u.rumble.weak_magnitude = (unsigned short)(strength * 65535.0f);
        if (!upload_and_play(&e, "square")) break;
        if (wait_or_key(half)) { stopped = 1; break; }
        stop_all();
        if (wait_or_key(half)) { stopped = 1; break; }
        elapsed += 2 * half;
    }
    stop_all();
    return stopped;
}

static int run_effect(int e)
{
    printf("\n  %s  %.0f%%  %lu ms\n", ename(e), strength * 100.0f,
           (unsigned long)length_ms);
    flush_out();

    switch (e) {
    case 's': return run_sine(length_ms);
    case 'q': return run_square(length_ms);
    default:  return run_constant(length_ms);
    }
}

/* --- the interface ------------------------------------------------------- */

static void show_screen(void)
{
    struct dev *d = cur();
    printf("\n");
    printf("  ============================================\n");
    printf("   MiSTer rumble tester    device %d: %s\n", device,
           d ? d->name : "none");
    if (d)
        printf("   %s, %d effect slots\n", d->path, d->slots);
    printf("  ============================================\n");
    printf("   settings: %s  %.0f%%  %lu ms", ename(effect), strength * 100.0f,
           (unsigned long)length_ms);
    if (effect != 'c') printf("  period %lu ms", (unsigned long)period_ms);
    printf("\n\n");
    printf("   effect:  1 constant   2 sine   3 square\n");
    printf("   quick:   4 const      5 sine      6 square      (100%%, 1 s)\n");
    printf("            0 quit       d next device   x diag\n");
    flush_out();
}

int main(int argc, char *argv[])
{
    char buf[64];
    int c;

    if (argc > 1) {
        const char *a = argv[1];
        if (!strcmp(a, "--diag") || !strcmp(a, "-d") || !strcmp(a, "diag") ||
            !strcmp(a, "--diagnose")) {
            return diag();
        }
    }

    scan();
    if (open_device(argc > 1 ? atoi(argv[1]) : 0) != 0) {
        close_devices();
        return 2;
    }
    atexit(raw_off);

    for (;;) {
        show_screen();
        if (ask("   choose effect: ", buf, sizeof(buf)) == 0) break;

        c = buf[0];
        if (c == '0' || c == 'q' || c == 'Q') break;
        if (c == 'x' || c == 'X') {
            int saved = device_count;
            close_devices();
            diag();
            scan();
            if (open_device(device) != 0) {
                device_count = saved;
                break;
            }
            continue;
        }
        if (c == 'd' || c == 'D') {
            list_devices();
            open_device(device + 1);
            continue;
        }
        if (c >= '4' && c <= '6') {          /* quick full-power 1 s test */
            int saved_effect = effect;
            float saved_strength = strength;
            unsigned saved_length = length_ms;

            effect = (c == '4') ? 'c' : (c == '5') ? 's' : 'q';
            strength = 1.0f;
            length_ms = 1000;
            printf("\n   quick test: %s 100%%  1000 ms\n", ename(effect));
            printf("\n   playing - press any key to stop\n");
            flush_out();
            if (run_effect(effect)) printf("   stopped\n");
            else                     printf("   done\n");
            stop_all();

            effect = saved_effect;
            strength = saved_strength;
            length_ms = saved_length;
            continue;
        }
        if (c == '1') effect = 'c';
        else if (c == '2') effect = 's';
        else if (c == '3') effect = 'q';
        /* anything else (just Enter) repeats the last effect */

        strength = clampf(ask_int("   strength %  (10-100, Enter = keep): ",
                                  (int)(strength * 100.0f + 0.5f)) / 100.0f, 0.1f, 1.0f);
        length_ms = clampu(ask_int("   length ms   (100-30000, Enter = keep): ",
                                   (int)length_ms), 100, 30000);
        if (effect != 'c')
            period_ms = clampu(ask_int("   period ms   (10-500, Enter = keep): ",
                                       (int)period_ms), 10, 500);

        printf("\n   playing - press any key to stop\n");
        flush_out();
        if (run_effect(effect)) printf("   stopped\n");
        else                    printf("   done\n");
        stop_all();
        flush_out();
    }

    stop_all();
    close_devices();
    printf("\n  bye.\n");
    return 0;
}
