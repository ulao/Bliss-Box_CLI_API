/*
  rumbletestSDL.c - SDL2 build of the rumble tester (Linux)

  Same screen and the same effect ladder as VisualC/rumbletest/rumbletest.c,
  but it goes through SDL2's haptic API instead of talking to
  /dev/input/event* and EVIOCSFF itself. Handy for finding out whether the
  kernel force-feedback path works at all: if this one rumbles and the plain
  rumbletest does not, the problem is below SDL; if neither does, SDL is not
  the difference.

  One SDL2 limit worth knowing: SDL 2 has no square waveform
  (SDL_HAPTIC_SQUARE was dropped before 2.0.0), so option 3 plays left/right
  rumble pulses - the same fallback the Windows tool uses when the device
  reports no square. SDL also has no "sine" switch beyond SDL_HAPTIC_SINE.

  build:  ./buildSDL.sh
  or:     cc -O2 -Wall -Wextra $(sdl2-config --cflags) \
             -o rumbletestSDL rumbletestSDL.c $(sdl2-config --libs)
*/

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <termios.h>
#include <sys/select.h>
#include <SDL.h>

#define MAXDEV 32

struct sdev {
    int  joy;                       /* SDL joystick index */
    char name[128];
};

static struct sdev devs[MAXDEV];
static int  device_count = 0;
static int  device = 0;

static SDL_Joystick *joy = NULL;
static SDL_Haptic   *hapt = NULL;

static char effect = 'c';           /* 'c' constant, 's' sine, 'q' square */
static float strength = 0.6f;       /* 0.1 .. 1.0 */
static unsigned length_ms = 2000;
static unsigned period_ms = 100;

static void flush_out(void) { fflush(stdout); }

static const char *ename(int e)
{
    switch (e) {
    case 's': return "sine";
    case 'q': return "square";
    default:  return "constant";
    }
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
            s.tv_nsec = 10L * 1000000L;
            nanosleep(&s, NULL);
        }
    }
    return 0;
}

/* --- devices ------------------------------------------------------------- */

static void close_devices(void)
{
    if (hapt) { SDL_HapticClose(hapt); hapt = NULL; }
    if (joy)  { SDL_JoystickClose(joy); joy = NULL; }
}

static void scan(void)
{
    int i, n;

    close_devices();
    device_count = 0;
    if (SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_HAPTIC) < 0) return;

    n = SDL_NumJoysticks();
    for (i = 0; i < n && device_count < MAXDEV; i++) {
        /* SDL2 only has a haptic test on an open joystick, not on an index */
        SDL_Joystick *j = SDL_JoystickOpen(i);
        if (!j) continue;
        if (SDL_JoystickIsHaptic(j)) {
            const char *nm = SDL_JoystickName(j);
            devs[device_count].joy = i;
            snprintf(devs[device_count].name, sizeof(devs[device_count].name),
                     "%s", nm ? nm : "(no name)");
            device_count++;
        }
        SDL_JoystickClose(j);
    }
}

static void list_devices(void)
{
    int i;
    printf("\n");
    for (i = 0; i < device_count; i++)
        printf("    %d) %s\n", i, devs[i].name);
}

static int open_device(int idx)
{
    if (device_count <= 0) {
        printf("\n  No haptic devices found. Plug one in and restart.\n");
        printf("  (SDL2 sees none; with SDL2 older than the pad it can help"
               " to set SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS=1)\n");
        return -1;
    }
    if (idx < 0) idx = device_count - 1;
    if (idx >= device_count) idx = 0;

    close_devices();
    joy = SDL_JoystickOpen(devs[idx].joy);
    if (!joy) {
        printf("\n  Cannot open %s: %s\n", devs[idx].name, SDL_GetError());
        return -1;
    }
    if (!SDL_JoystickIsHaptic(joy)) {
        printf("\n  %s is not a haptic device.\n", devs[idx].name);
        SDL_JoystickClose(joy);
        joy = NULL;
        return -1;
    }
    hapt = SDL_HapticOpenFromJoystick(joy);
    if (!hapt) {
        printf("\n  Cannot open haptics on %s: %s\n", devs[idx].name,
               SDL_GetError());
        SDL_JoystickClose(joy);
        joy = NULL;
        return -1;
    }
    /* pads have no autocenter; asking for "off" also exercises the same
       device-control path that logs "unknown autocenter control method" */
    SDL_HapticSetAutocenter(hapt, 0);
    device = idx;
    return 0;
}

/* --- effects ------------------------------------------------------------- */

static int caps(void)
{
    return hapt ? SDL_HapticQuery(hapt) : 0;
}

/* upload, run, wait for the length or a keypress, then clean up */
static int play(SDL_HapticEffect *e, unsigned ms)
{
    int id, stopped;

    if (!hapt) return 0;
    id = SDL_HapticNewEffect(hapt, e);
    if (id < 0) {
        printf("  failed: %s\n", SDL_GetError());
        return 0;
    }
    if (SDL_HapticRunEffect(hapt, id, 1) < 0) {
        printf("  failed: %s\n", SDL_GetError());
        SDL_HapticDestroyEffect(hapt, id);
        return 0;
    }
    stopped = wait_or_key(ms);
    SDL_HapticStopEffect(hapt, id);
    SDL_HapticDestroyEffect(hapt, id);
    return stopped;
}

static void stop_all(void)
{
    if (hapt) SDL_HapticStopAll(hapt);
}

static int run_constant(unsigned ms)
{
    SDL_HapticEffect e;

    if (!(caps() & SDL_HAPTIC_CONSTANT)) {
        printf("  constant is not supported by this device.\n");
        return 0;
    }
    memset(&e, 0, sizeof(e));
    e.type = SDL_HAPTIC_CONSTANT;
    e.constant.length = ms;
    e.constant.level = (Sint16)(strength * 32767.0f);
    return play(&e, ms);
}

static int run_sine(unsigned ms)
{
    SDL_HapticEffect e;

    if (!(caps() & SDL_HAPTIC_SINE)) {
        printf("  sine is not supported by this device.\n");
        return 0;
    }
    memset(&e, 0, sizeof(e));
    e.type = SDL_HAPTIC_SINE;
    e.periodic.length = ms;
    e.periodic.period = (Uint16)(period_ms < 10 ? 10 : period_ms);
    e.periodic.magnitude = (Sint16)(strength * 32767.0f);
    return play(&e, ms);
}

/* SDL 2 has no FF_SQUARE waveform, so this switches the motors on/off at the
   period - the Windows tool's rumble fallback - and drops to sine if the
   device cannot do left/right at all */
static int run_square(unsigned ms)
{
    unsigned half, elapsed;
    int stopped = 0, id;
    SDL_HapticEffect e;

    if (!(caps() & SDL_HAPTIC_LEFTRIGHT)) {
        printf("  this device cannot switch motors on/off; using sine.\n");
        return run_sine(ms);
    }

    half = period_ms / 2;
    if (half < 5) half = 5;
    memset(&e, 0, sizeof(e));
    e.type = SDL_HAPTIC_LEFTRIGHT;
    e.leftright.length = half;
    e.leftright.large_magnitude = (Uint16)(strength * 65535.0f);
    e.leftright.small_magnitude = (Uint16)(strength * 65535.0f);

    id = SDL_HapticNewEffect(hapt, &e);
    if (id < 0) {
        printf("  failed: %s\n", SDL_GetError());
        return 0;
    }
    for (elapsed = 0; elapsed < ms; ) {
        SDL_HapticRunEffect(hapt, id, 1);
        if (wait_or_key(half)) { stopped = 1; break; }
        elapsed += half;
        SDL_HapticStopEffect(hapt, id);
        if (wait_or_key(half)) { stopped = 1; break; }
        elapsed += half;
    }
    SDL_HapticStopEffect(hapt, id);
    SDL_HapticDestroyEffect(hapt, id);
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

/* --- diagnostics --------------------------------------------------------- */

struct capname { int bit; const char *name; };

static const struct capname capnames[] = {
    { SDL_HAPTIC_CONSTANT,   "constant" },
    { SDL_HAPTIC_SINE,       "sine" },
    { SDL_HAPTIC_LEFTRIGHT,  "rumble" },
    { SDL_HAPTIC_TRIANGLE,   "triangle" },
    { SDL_HAPTIC_SAWTOOTHUP, "saw_up" },
    { SDL_HAPTIC_SAWTOOTHDOWN, "saw_down" },
    { SDL_HAPTIC_RAMP,       "ramp" },
    { SDL_HAPTIC_SPRING,     "spring" },
    { SDL_HAPTIC_DAMPER,     "damper" },
    { SDL_HAPTIC_INERTIA,    "inertia" },
    { SDL_HAPTIC_FRICTION,   "friction" },
    { SDL_HAPTIC_CUSTOM,     "custom" },
    { SDL_HAPTIC_GAIN,       "gain" },
    { SDL_HAPTIC_AUTOCENTER, "autocenter" },
    { SDL_HAPTIC_PAUSE,      "pause" }
};
#define NCAP ((int)(sizeof(capnames) / sizeof(capnames[0])))

static void print_caps(int c)
{
    int i, first = 1;
    if (!c) { printf("none"); return; }
    for (i = 0; i < NCAP; i++)
        if (c & capnames[i].bit) {
            printf("%s%s", first ? "" : " ", capnames[i].name);
            first = 0;
        }
}

static int diag(void)
{
    SDL_version v;
    int i, n;

    SDL_GetVersion(&v);
    printf("rumbletestSDL --diag\n");
    printf("  sdl built against %d.%d.%d, linked %d.%d.%d\n",
           SDL_MAJOR_VERSION, SDL_MINOR_VERSION, SDL_PATCHLEVEL,
           v.major, v.minor, v.patch);

    if (SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_HAPTIC) < 0) {
        printf("  SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    n = SDL_NumJoysticks();
    printf("  joysticks: %d\n", n);

    for (i = 0; i < n; i++) {
        int c = 0, opened = 0;
        const char *nm = SDL_JoystickNameForIndex(i);

        printf("\n  [%d] %s\n", i, nm ? nm : "(no name)");
        joy = SDL_JoystickOpen(i);
        if (!joy) {
            printf("      joystick open failed: %s\n", SDL_GetError());
            continue;
        }
        if (!SDL_JoystickIsHaptic(joy)) {
            printf("      haptic: no\n");
            SDL_JoystickClose(joy);
            joy = NULL;
            continue;
        }
        printf("      haptic: yes\n");
        hapt = SDL_HapticOpenFromJoystick(joy);
        if (hapt) opened = 1;
        else printf("      haptic open failed: %s\n", SDL_GetError());

        if (opened) {
            c = SDL_HapticQuery(hapt);
            printf("      effects: ");
            print_caps(c);
            printf("\n      slots: %d\n", SDL_HapticNumEffects(hapt));
            printf("      autocenter off: %s\n",
                   SDL_HapticSetAutocenter(hapt, 0) == 0 ? "ok" : SDL_GetError());
            {
                SDL_HapticEffect e;
                int id;
                memset(&e, 0, sizeof(e));
                e.type = SDL_HAPTIC_CONSTANT;
                e.constant.length = 1000;
                e.constant.level = 16000;
                id = SDL_HapticNewEffect(hapt, &e);
                if (id >= 0) {
                    printf("      test: effect upload ok (id %d)\n", id);
                    SDL_HapticDestroyEffect(hapt, id);
                } else {
                    printf("      test: upload failed: %s\n", SDL_GetError());
                }
            }
            SDL_HapticClose(hapt);
            hapt = NULL;
        }
        SDL_JoystickClose(joy);
        joy = NULL;
    }

    return 0;
}

/* --- the interface ------------------------------------------------------- */

static void show_screen(void)
{
    printf("\n");
    printf("  ============================================\n");
    printf("   rumble tester (SDL2)    device %d: %s\n", device,
           device_count > 0 ? devs[device].name : "none");
    printf("  ============================================\n");
    printf("   settings: %s  %.0f%%  %lu ms", ename(effect), strength * 100.0f,
           (unsigned long)length_ms);
    if (effect != 'c') printf("  period %lu ms", (unsigned long)period_ms);
    printf("\n\n");
    printf("   effect:  1 constant   2 sine   3 square\n");
    printf("   quick:   4 const      5 sine      6 square      (100%%, 1 s)\n");
    printf("            0 quit       d next device\n");
    flush_out();
}

int main(int argc, char *argv[])
{
    char buf[64];
    int c;

    if (argc > 1 && (!strcmp(argv[1], "--diag") || !strcmp(argv[1], "-d") ||
                     !strcmp(argv[1], "diag") || !strcmp(argv[1], "--diagnose")))
        return diag();

    if (SDL_Init(SDL_INIT_JOYSTICK | SDL_INIT_HAPTIC) < 0) {
        printf("  SDL_Init failed: %s\n", SDL_GetError());
        return 2;
    }
    atexit(SDL_Quit);
    atexit(raw_off);

    scan();
    if (open_device(argc > 1 ? atoi(argv[1]) : 0) != 0) {
        close_devices();
        return 2;
    }

    for (;;) {
        show_screen();
        if (ask("   choose effect: ", buf, sizeof(buf)) == 0) break;

        c = buf[0];
        if (c == '0' || c == 'q' || c == 'Q' || c == 'x' || c == 'X') break;
        if (c == 'd' || c == 'D') {
            list_devices();
            open_device(device + 1);
            continue;
        }
        if (c >= '4' && c <= '6') {          /* quick full-power 1 s test */
            char saved_effect = effect;
            float saved_strength = strength;
            unsigned saved_length = length_ms;

            effect = (c == '4') ? 'c' : (c == '5') ? 's' : 'q';
            strength = 1.0f;
            length_ms = 1000;
            printf("\n   quick test: %s 100%%  1000 ms\n", ename(effect));
            printf("\n   playing - press any key to stop\n");
            flush_out();
            if (run_effect(effect)) printf("   stopped\n");
            else                    printf("   done\n");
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
