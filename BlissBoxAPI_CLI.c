/*
  Bliss-Box API CLI  -  menu driven command line tool for Bliss-Box adapters

  Written for Bliss-Box LLC.  Protocol taken from the official API tool
  (BBAPI.cs) and the Device Buddy web API tool.  No external libraries:
  Windows uses SetupAPI / hid.dll, Linux and MiSTer use /dev/hidraw.

  What it does
    - status monitor (controller, firmware, player, modes, pressure)
    - modes (hotswap disable, UDLR, analog to dpad / combos, autopause, dpad only)
    - rumble test (large / small motor, strength, duration)
    - stick range (N64 / GameCube / Wii / Atari 5200 / custom)
    - button mapping (presets, per button editing, apply or save)
    - native "talk to controller" transfers
    - PSX pressure (live bars + which 4 analogs go over HID)
    - EEPROM dump / decode
    - Dreamcast VMU LCD image (view, save BMP, upload)
    - player ID
    - save / restore defaults / reset
    - firmware update from an Intel HEX file
    - PSX memory card probe (experimental)
    - raw feature report read / write

  Build: build.bat (Windows), build-linux.sh, build-mister.sh.
  Run BlissBoxAPI_CLI --help for switches.

  Report IDs used by the API
    0x11 info (5)  0x12 command (8)  0x13 mapper (28)  0x14 LCD write (192)
    0x15 pressure (12+player)        0x16 native reply 0x17 eeprom (48)
    0x18 LCD read (193)
*/

#if defined(_WIN32)
#  define _CRT_SECURE_NO_WARNINGS
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <setupapi.h>
#  include <hidsdi.h>
#  include <conio.h>
#  include <io.h>
#  pragma comment(lib, "setupapi.lib")
#  pragma comment(lib, "hid.lib")
typedef HANDLE bb_handle;
#  define BB_BAD_HANDLE INVALID_HANDLE_VALUE
#  define bb_sleep(ms) (Sleep)(ms)
#else
#  include <unistd.h>
#  include <fcntl.h>
#  include <dirent.h>
#  include <termios.h>
#  include <strings.h>
#  include <sys/ioctl.h>
#  include <sys/select.h>
#  include <linux/hidraw.h>
#  include <errno.h>
#  include <time.h>
typedef int bb_handle;
#  define BB_BAD_HANDLE (-1)
#  define _stricmp strcasecmp
static void bb_sleep(int ms)
{
    struct timespec ts;

    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>

#define BB_VID        0x16D0
#define MAX_REPORT    600
#define MAX_MAP       24

/* console colours (Win32 attribute values) */
#define C_DEF   7
#define C_HDR   11
#define C_KEY   14
#define C_OK    10
#define C_WARN  14
#define C_ERR   12
#define C_DIM   8

/* ------------------------------------------------------------------ */
/* globals                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
    bb_handle     h;
    int           player;
    unsigned      pid;
    char          product[128];
    int           open;
} DEVICE;

typedef struct {
    int controller;
    int modes;
    int major;
    int minor;
    int player;      /* raw byte, usually port + 3 */
    int valid;
} INFO;

static DEVICE g_dev;
static INFO   g_info;
static int    g_color = 1;
#if defined(_WIN32)
static HANDLE g_con;
static WORD   g_attr = 7;
#endif
static int    g_gpa = 0;          /* major version 4 = Gamer-Pro Advanced */

/* ------------------------------------------------------------------ */
/* small console helpers                                              */
/* ------------------------------------------------------------------ */

#if defined(_WIN32)
static void con_init(void)
{
    CONSOLE_SCREEN_BUFFER_INFO ci;

    g_con = GetStdHandle(STD_OUTPUT_HANDLE);
    if (GetConsoleScreenBufferInfo(g_con, &ci)) g_attr = ci.wAttributes;
    g_color = _isatty(_fileno(stdout));
}
#else
static void con_init(void)
{
    g_color = isatty(STDOUT_FILENO);
}
#endif

static void col(int c)
{
    if (!g_color) return;
#if defined(_WIN32)
    SetConsoleTextAttribute(g_con, (WORD)c);
#else
    switch (c) {
    case C_HDR:  fputs("\033[96m", stdout); break;
    case C_KEY:  fputs("\033[93m", stdout); break;
    case C_OK:   fputs("\033[92m", stdout); break;
    case C_ERR:  fputs("\033[91m", stdout); break;
    case C_DIM:  fputs("\033[90m", stdout); break;
    default:     fputs("\033[0m", stdout);  break;
    }
#endif
}

static void cls(void)
{
#if defined(_WIN32)
    CONSOLE_SCREEN_BUFFER_INFO ci;
    COORD home;
    DWORD n;
    DWORD cells;

    if (!GetConsoleScreenBufferInfo(g_con, &ci)) return;
    home.X = 0;
    home.Y = 0;
    cells = (DWORD)ci.dwSize.X * (DWORD)ci.dwSize.Y;
    FillConsoleOutputCharacterA(g_con, ' ', cells, home, &n);
    FillConsoleOutputAttribute(g_con, g_attr, cells, home, &n);
    SetConsoleCursorPosition(g_con, home);
#else
    if (g_color) fputs("\033[2J\033[H", stdout);
#endif
}

#if defined(_WIN32)
static void gotoxy(int x, int y)
{
    COORD p;
    p.X = (SHORT)x;
    p.Y = (SHORT)y;
    SetConsoleCursorPosition(g_con, p);
}

static int cursor_row(void)
{
    CONSOLE_SCREEN_BUFFER_INFO ci;

    if (!GetConsoleScreenBufferInfo(g_con, &ci)) return 0;
    return ci.dwCursorPosition.Y;
}

static void erase_rows(int row, int lines)
{
    COORD p;
    DWORD n;

    if (row < 0) row = 0;
    p.X = 0;
    p.Y = (SHORT)row;
    FillConsoleOutputCharacterA(g_con, ' ', (DWORD)(78 * lines), p, &n);
}
#endif

/* Live blocks redraw in place: Windows erases a fixed row range, terminals
   rewind over the number of lines the block printed. */
#if defined(_WIN32)
static int g_live_top;
#endif
static int g_live_rows;
static int g_live_drawn;

static void live_begin(int rows)
{
    g_live_rows = rows;
    g_live_drawn = 0;
#if defined(_WIN32)
    g_live_top = cursor_row();
#endif
}

static void live_prepare(void)
{
#if defined(_WIN32)
    erase_rows(g_live_top, g_live_rows);
    gotoxy(0, g_live_top);
#else
    if (g_live_drawn) printf("\033[%dA", g_live_rows);
#endif
    g_live_drawn = 1;
}

/* ------------------------------------------------------------------ */
/* keyboard                                                           */
/* ------------------------------------------------------------------ */

#if defined(_WIN32)
static int bb_kbhit(void)
{
    return _kbhit();
}

static int bb_getch(void)
{
    return _getch();
}

static void raw_mode(int on)
{
    (void)on;
}
#else
static struct termios g_tio;
static int g_raw;

static int bb_kbhit(void)
{
    fd_set r;
    struct timeval tv;

    FD_ZERO(&r);
    FD_SET(STDIN_FILENO, &r);
    tv.tv_sec = 0;
    tv.tv_usec = 0;
    return select(STDIN_FILENO + 1, &r, NULL, NULL, &tv) > 0;
}

static int bb_getch(void)
{
    unsigned char c;

    if (read(STDIN_FILENO, &c, 1) != 1) return -1;
    if (c == 27) {
        int k;
        for (k = 0; k < 2; k++) {
            fd_set r;
            struct timeval tv;
            FD_ZERO(&r);
            FD_SET(STDIN_FILENO, &r);
            tv.tv_sec = 0;
            tv.tv_usec = 20000;
            if (select(STDIN_FILENO + 1, &r, NULL, NULL, &tv) <= 0) break;
            if (read(STDIN_FILENO, &c, 1) != 1) break;
        }
        return 27;
    }
    return c;
}

static void raw_mode(int on)
{
    struct termios t;

    if (on == g_raw) return;
    if (on) {
        if (tcgetattr(STDIN_FILENO, &g_tio) != 0) return;
        t = g_tio;
        t.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
        t.c_cc[VMIN] = 0;
        t.c_cc[VTIME] = 0;
        if (tcsetattr(STDIN_FILENO, TCSANOW, &t) == 0) g_raw = 1;
    } else {
        tcsetattr(STDIN_FILENO, TCSANOW, &g_tio);
        g_raw = 0;
    }
}
#endif

static void rule(void)
{
    col(C_HDR);
    printf("================================================================\n");
    col(C_DEF);
}

static int ask(const char *prompt, char *buf, int len)
{
    size_t l;

    col(C_KEY);
    printf("%s", prompt);
    col(C_DEF);
    fflush(stdout);
    if (!fgets(buf, len, stdin)) return 0;
    l = strlen(buf);
    while (l > 0 && (buf[l - 1] == '\n' || buf[l - 1] == '\r')) buf[--l] = 0;
    return 1;
}

/* returns 0 on EOF */
static int ask_int(const char *prompt, int def, int *out)
{
    char b[64];

    if (!ask(prompt, b, sizeof(b))) return 0;
    if (b[0] == 0) { *out = def; return 1; }
    *out = atoi(b);
    return 1;
}

static int ask_hex_int(const char *prompt, int def, int *out)
{
    char b[64];

    if (!ask(prompt, b, sizeof(b))) return 0;
    if (b[0] == 0) { *out = def; return 1; }
    *out = (int)strtol(b, NULL, 16);
    return 1;
}

static void pause_any(void)
{
    col(C_DIM);
    printf("\n  Press Enter to continue...");
    col(C_DEF);
    fflush(stdout);
    while (getchar() != '\n' && !feof(stdin)) { }
}

static int yesno(const char *q)
{
    char b[16];

    if (!ask(q, b, sizeof(b))) return 0;
    return (b[0] == 'y' || b[0] == 'Y');
}

static void item(const char *key, const char *label, const char *note)
{
    col(C_KEY);
    printf("  [%s]", key);
    col(C_DEF);
    printf(" %-31s", label);
    if (note && note[0]) {
        col(C_DIM);
        printf("%s", note);
        col(C_DEF);
    }
    printf("\n");
}

/* ------------------------------------------------------------------ */
/* names                                                              */
/* ------------------------------------------------------------------ */

typedef struct { int id; const char *name; } NAMEENT;

static const NAMEENT g_ctrl_names[] = {
    {0,   "None / Atari 2600"},   {1,   "ColecoVision"},
    {2,   "GX4000"},              {3,   "Saturn digital"},
    {4,   "Atari 7800"},          {5,   "Vectrex"},
    {6,   "Atari 5200"},          {7,   "HPD"},
    {8,   "Saturn analog"},       {9,   "GameCube"},
    {10,  "Atmark / Pippin"},     {11,  "Jaguar"},
    {12,  "Driving controller"},  {13,  "Wii Nunchuk"},
    {14,  "Intellivision"},       {15,  "Dreamcast (ASCII)"},
    {16,  "Dreamcast pad"},       {17,  "NES"},
    {18,  "GameCube wheel"},      {19,  "Nintendo 64"},
    {20,  "Genesis 3 button"},    {21,  "Genesis 6 button"},
    {22,  "Master System"},       {23,  "TurboGrafx 16"},
    {24,  "CD32"},                {25,  "3DO"},
    {26,  "PC-FX"},               {27,  "SNES"},
    {28,  "NES Zapper"},          {29,  "Virtual Boy"},
    {30,  "NES Arkanoid"},        {31,  "Wii Classic"},
    {32,  "Wii MotionPlus"},      {33,  "CD-i"},
    {34,  "SAC"},                 {35,  "Dreamcast twin stick"},
    {36,  "NES Power Pad"},       {37,  "3DO analog"},
    {38,  "Gravis Ex"},           {39,  "MSSW"},
    {40,  "Hammerhead"},          {41,  "Atari paddles"},
    {42,  "Bally"},               {43,  "Atari keypad"},
    {45,  "Speek"},               {46,  "PC gamepad"},
    {47,  "SNES NTT"},            {48,  "Coleco Flashback"},
    {49,  "Neo Geo"},             {50,  "Atari 5200 trackball"},
    {51,  "PSX Negcon"},          {52,  "Famicom NES"},
    {53,  "Famicom Arkanoid"},    {54,  "TurboGrafx 6 button"},
    {55,  "Wii Drum"},            {56,  "Arcade"},
    {57,  "SuperGun"},            {58,  "Saturn Gun"},
    {59,  "Master System Gun"},   {60,  "Dreamcast Gun"},
    {61,  "Gemini paddles"},      {62,  "Dreamcast RF pad"},
    {63,  "Famicom Power Pad"},   {64,  "Atari trackball"},
    {65,  "PSX digital"},         {66,  "Towns"},
    {67,  "Wii Guitar"},          {68,  "Wii DJ Hero"},
    {69,  "Wii Tablet"},          {70,  "Dreamcast Pop"},
    {71,  "Famicom NTT"},         {72,  "Fairchild"},
    {73,  "Dreamcast fishing"},   {74,  "Dreamcast maracas"},
    {75,  "PSX guitar"},          {76,  "Dreamcast Dego"},
    {77,  "Atari 7800 Flashback"},{78,  "XE1"},
    {79,  "Coleco wheel"},        {83,  "PSX Flight Stick"},
    {115, "PSX Dual Shock"},      {119, "PSX Dual Shock GS"},
    {121, "PSX Dual Shock 2"},    {127, "PSX Jogcon"},
    {0, NULL}
};

static const char *controller_name(int id)
{
    int i;
    for (i = 0; g_ctrl_names[i].name; i++)
        if (g_ctrl_names[i].id == id) return g_ctrl_names[i].name;
    if (id == 255) return "None / Atari 2600";
    return "unknown controller";
}

static const char *mapper_name(int v)
{
    static const char *btn[25] = {
        "no mapping",
        "square", "cross", "triangle", "circle",
        "start", "select", "L1", "R1", "L2", "R2",
        "up", "down", "left", "right",
        "L3", "R3", "star", "home",
        "button 19", "button 20", "button 21", "button 22", "button 23", "button 24"
    };
    if (v < 0 || v > 28) return "?";
    if (v <= 24) return btn[v];
    if (v == 25) return "pad up";
    if (v == 26) return "pad down";
    if (v == 27) return "pad left";
    return "pad right";
}

static const char *pressure_name(int v)
{
    static const char *n[12] = {
        "D-pad right", "D-pad left", "D-pad up", "D-pad down",
        "Triangle", "Circle", "Cross", "Square",
        "L1", "R1", "L2", "R2"
    };
    if (v < 0 || v > 11) return "?";
    return n[v];
}

static void mode_text(int m, char *out, int len)
{
    out[0] = 0;
    if (m & 0x08) strcat(out, "hotswap-off ");
    if (m & 0x10) strcat(out, "UDLR ");
    if (m & 0x20) strcat(out, "analog->dpad ");
    if (m & 0x40) strcat(out, "autopause-off ");
    if (m & 0x80) strcat(out, "dpad-only ");
    if (!out[0]) strncpy(out, "none", len);
    out[len - 1] = 0;
}

/* ------------------------------------------------------------------ */
/* HID access                                                         */
/* ------------------------------------------------------------------ */

#if defined(_WIN32)
static void wide_to_ascii(const wchar_t *w, char *out, int len)
{
    int i = 0;

    out[0] = 0;
    if (!w) return;
    while (w[i] && i < len - 1) {
        out[i] = (w[i] < 256) ? (char)w[i] : '?';
        i++;
    }
    out[i] = 0;
}

static int hid_find(unsigned pid, HANDLE *out, char *product, int plen)
{
    GUID guid;
    HDEVINFO list;
    SP_DEVICE_INTERFACE_DATA did;
    PSP_DEVICE_INTERFACE_DETAIL_DATA_A detail;
    DWORD size;
    DWORD i;
    HIDD_ATTRIBUTES attr;
    HANDLE h;
    int found = 0;

    if (product && plen) product[0] = 0;
    HidD_GetHidGuid(&guid);
    list = SetupDiGetClassDevsA(&guid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (list == INVALID_HANDLE_VALUE) return 0;

    did.cbSize = sizeof(did);
    for (i = 0; SetupDiEnumDeviceInterfaces(list, NULL, &guid, i, &did); i++) {
        size = 0;
        SetupDiGetDeviceInterfaceDetailA(list, &did, NULL, 0, &size, NULL);
        if (size == 0) continue;
        detail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_A)malloc(size);
        if (!detail) break;
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A);
        if (!SetupDiGetDeviceInterfaceDetailA(list, &did, detail, size, NULL, NULL)) {
            free(detail);
            continue;
        }
        h = CreateFileA(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        free(detail);
        if (h == INVALID_HANDLE_VALUE) continue;
        attr.Size = sizeof(attr);
        if (HidD_GetAttributes(h, &attr) && attr.VendorID == BB_VID && attr.ProductID == pid) {
            wchar_t w[128];
            if (product && plen) {
                if (HidD_GetProductString(h, w, sizeof(w))) wide_to_ascii(w, product, plen);
            }
            *out = h;
            found = 1;
            break;
        }
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(list);
    return found;
}

static void list_devices(void)
{
    GUID guid;
    HDEVINFO list;
    SP_DEVICE_INTERFACE_DATA did;
    PSP_DEVICE_INTERFACE_DETAIL_DATA_A detail;
    DWORD size;
    DWORD i;
    HIDD_ATTRIBUTES attr;
    HANDLE h;
    int count = 0;

    HidD_GetHidGuid(&guid);
    list = SetupDiGetClassDevsA(&guid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (list == INVALID_HANDLE_VALUE) {
        printf("  Could not enumerate HID devices.\n");
        return;
    }
    did.cbSize = sizeof(did);
    for (i = 0; SetupDiEnumDeviceInterfaces(list, NULL, &guid, i, &did); i++) {
        size = 0;
        SetupDiGetDeviceInterfaceDetailA(list, &did, NULL, 0, &size, NULL);
        if (size == 0) continue;
        detail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_A)malloc(size);
        if (!detail) break;
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A);
        if (!SetupDiGetDeviceInterfaceDetailA(list, &did, detail, size, NULL, NULL)) {
            free(detail);
            continue;
        }
        h = CreateFileA(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        free(detail);
        if (h == INVALID_HANDLE_VALUE) continue;
        attr.Size = sizeof(attr);
        if (HidD_GetAttributes(h, &attr) && attr.VendorID == BB_VID) {
            wchar_t w[128];
            char name[128];
            name[0] = 0;
            if (HidD_GetProductString(h, w, sizeof(w))) wide_to_ascii(w, name, sizeof(name));
            col(C_OK);
            printf("  %04X:%04X", attr.VendorID, attr.ProductID);
            col(C_DEF);
            printf("  %-32s", name);
            if (attr.ProductID >= 0x0d04 && attr.ProductID <= 0x0d07)
                printf("player port %d", attr.ProductID - 0x0d03);
            else if (attr.ProductID == 0x04fb) printf("bootloader / GPA update");
            else if (attr.ProductID == 0x0a5f) printf("update mode");
            else if (attr.ProductID == 0x0a60) printf("4-Play v1.5");
            printf("\n");
            count++;
        }
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(list);
    if (!count) {
        col(C_WARN);
        printf("  No Bliss-Box HID devices found (VID %04X).\n", BB_VID);
        col(C_DEF);
    }
}

static int dev_find(unsigned pid, bb_handle *out, char *product, int plen)
{
    return hid_find(pid, out, product, plen);
}

static void dev_close(bb_handle h)
{
    CloseHandle(h);
}

static int dev_set_feature(bb_handle h, const unsigned char *data, int len)
{
    return HidD_SetFeature(h, (PVOID)data, (ULONG)len) ? 1 : 0;
}

static int dev_write(bb_handle h, const unsigned char *data, int len)
{
    DWORD wrote = 0;
    return WriteFile(h, data, (DWORD)len, &wrote, NULL) ? 1 : 0;
}

static int dev_get_feature(bb_handle h, unsigned char *data, int len)
{
    return HidD_GetFeature(h, data, (ULONG)(len + 1)) ? 1 : 0;
}

#else  /* Linux and MiSTer: hidraw */

static int dev_find(unsigned pid, bb_handle *out, char *product, int plen)
{
    DIR *d;
    struct dirent *e;
    int found = 0;

    if (product && plen) product[0] = 0;
    d = opendir("/sys/class/hidraw");
    if (!d) return 0;

    while (!found && (e = readdir(d)) != NULL) {
        char path[300];
        char line[256];
        char name[128];
        unsigned bus = 0, vid = 0, did = 0;
        FILE *f;
        int have = 0;

        if (strncmp(e->d_name, "hidraw", 6) != 0) continue;
        snprintf(path, sizeof(path), "/sys/class/hidraw/%s/device/uevent", e->d_name);
        f = fopen(path, "r");
        if (!f) continue;
        name[0] = 0;
        while (fgets(line, sizeof(line), f)) {
            if (sscanf(line, "HID_ID=%x:%x:%x", &bus, &vid, &did) == 3) {
                have = 1;
            } else if (strncmp(line, "HID_NAME=", 9) == 0) {
                size_t n;
                n = strlen(line + 9);
                if (n >= sizeof(name)) n = sizeof(name) - 1;
                memcpy(name, line + 9, n);
                name[n] = 0;
                while (n > 0 && (name[n - 1] == '\n' || name[n - 1] == '\r')) name[--n] = 0;
            }
        }
        fclose(f);
        (void)bus;
        if (!have || vid != BB_VID || did != pid) continue;

        snprintf(path, sizeof(path), "/dev/%s", e->d_name);
        {
            int fd = open(path, O_RDWR);
            if (fd < 0) continue;
            *out = fd;
            if (product && plen) snprintf(product, (size_t)plen, "%s", name);
            found = 1;
        }
    }
    closedir(d);
    return found;
}

static void list_devices(void)
{
    DIR *d;
    struct dirent *e;
    int count = 0;

    d = opendir("/sys/class/hidraw");
    if (!d) {
        printf("  Could not enumerate /sys/class/hidraw.\n");
        return;
    }
    while ((e = readdir(d)) != NULL) {
        char path[300];
        char line[256];
        char name[128];
        unsigned bus = 0, vid = 0, did = 0;
        FILE *f;
        int have = 0;

        if (strncmp(e->d_name, "hidraw", 6) != 0) continue;
        snprintf(path, sizeof(path), "/sys/class/hidraw/%s/device/uevent", e->d_name);
        f = fopen(path, "r");
        if (!f) continue;
        name[0] = 0;
        while (fgets(line, sizeof(line), f)) {
            if (sscanf(line, "HID_ID=%x:%x:%x", &bus, &vid, &did) == 3) {
                have = 1;
            } else if (strncmp(line, "HID_NAME=", 9) == 0) {
                size_t n;
                n = strlen(line + 9);
                if (n >= sizeof(name)) n = sizeof(name) - 1;
                memcpy(name, line + 9, n);
                name[n] = 0;
                while (n > 0 && (name[n - 1] == '\n' || name[n - 1] == '\r')) name[--n] = 0;
            }
        }
        fclose(f);
        (void)bus;
        if (!have || vid != BB_VID) continue;

        col(C_OK);
        printf("  %04X:%04X", vid, did);
        col(C_DEF);
        printf("  %-32s", name);
        if (did >= 0x0d04 && did <= 0x0d07)
            printf("player port %d", (int)(did - 0x0d03));
        else if (did == 0x04fb) printf("bootloader / GPA update");
        else if (did == 0x0a5f) printf("update mode");
        else if (did == 0x0a60) printf("4-Play v1.5");
        printf("  (/dev/%s)\n", e->d_name);
        count++;
    }
    closedir(d);
    if (!count) {
        col(C_WARN);
        printf("  No Bliss-Box HID devices found (VID %04X).\n", BB_VID);
        col(C_DEF);
    }
}

static void dev_close(bb_handle h)
{
    close(h);
}

static int dev_set_feature(bb_handle h, const unsigned char *data, int len)
{
    return ioctl(h, HIDIOCSFEATURE(len), (void *)data) >= 0;
}

static int dev_write(bb_handle h, const unsigned char *data, int len)
{
    int n = 0;

    while (n < len) {
        ssize_t w = write(h, data + n, (size_t)(len - n));
        if (w <= 0) return 0;
        n += (int)w;
    }
    return 1;
}

static int dev_get_feature(bb_handle h, unsigned char *data, int len)
{
    unsigned char tmp[MAX_REPORT];
    unsigned char id = data[0];

    if (len + 1 > (int)sizeof(tmp)) return 0;
    memset(tmp, 0, sizeof(tmp));
    tmp[0] = id;
    if (ioctl(h, HIDIOCGFEATURE(len + 1), tmp) < 0) return 0;
    if (tmp[0] == id) memmove(data, tmp + 1, (size_t)len);
    else memmove(data, tmp, (size_t)len);
    return 1;
}

#endif

static void bb_close(void)
{
    if (g_dev.open && g_dev.h != BB_BAD_HANDLE) dev_close(g_dev.h);
    g_dev.h = BB_BAD_HANDLE;
    g_dev.open = 0;
    g_info.valid = 0;
}

static int bb_open(int player)
{
    bb_handle h = BB_BAD_HANDLE;
    char product[128];
    unsigned pid;

    bb_close();
    pid = 0x0d03u + (unsigned)player;
    if (!dev_find(pid, &h, product, sizeof(product))) return 0;

    g_dev.h = h;
    g_dev.player = player;
    g_dev.pid = pid;
    g_dev.open = 1;
    snprintf(g_dev.product, sizeof(g_dev.product), "%s", product);
    return 1;
}

/* write one feature report, data[0] is the report id, len includes it */
static int feat_write(const unsigned char *data, int len)
{
    if (!g_dev.open) return 0;
    return dev_set_feature(g_dev.h, data, len);
}

/* read one feature report: payload (without report id) is copied to out */
static int feat_read(unsigned char id, unsigned char *out, int len)
{
    unsigned char buf[MAX_REPORT];

    if (!g_dev.open) return 0;
    if (len + 1 > (int)sizeof(buf)) return 0;
    memset(buf, 0, sizeof(buf));
    buf[0] = id;
    if (!dev_get_feature(g_dev.h, buf, len)) return 0;
    memcpy(out, buf, (size_t)len);
    return 1;
}

static int bb_refresh(void)
{
    unsigned char b[8];
    int i;

    memset(&g_info, 0, sizeof(g_info));
    if (!g_dev.open) return 0;
    for (i = 0; i < 6; i++) {
        if (feat_read(0x11, b, 5) && b[3] != 0 && b[3] != 0xff) {
            g_info.controller = b[0];
            g_info.modes      = b[1];
            g_info.major      = b[2];
            g_info.player     = b[3];
            g_info.minor      = b[4];
            g_info.valid      = 1;
            g_gpa = (b[2] == 4);
            return 1;
        }
        bb_sleep(15);
    }
    return 0;
}

/* 8 byte command report: report id 0x12, command, 2 blanks, 4 data bytes */
static int bb_cmd(unsigned char cmd, unsigned char a, unsigned char b,
                  unsigned char c, unsigned char d)
{
    unsigned char r[9];

    memset(r, 0, sizeof(r));
    r[0] = 0x12;
    r[1] = cmd;
    r[4] = a;
    r[5] = b;
    r[6] = c;
    r[7] = d;
    return feat_write(r, 9);
}

/* send a data block through command 0x25 (native / range) */
static int bb_send_data(const unsigned char *data, int len, int use)
{
    unsigned char r[9];
    unsigned char size;
    int c, pos, lines, s, i;

    if (len < 1) return 0;
    size = data[0];
    memset(r, 0, sizeof(r));
    r[0] = 0x12;
    r[1] = 0x25;
    r[2] = 0;                       /* header */
    r[3] = (unsigned char)(((int)size >> 8) & 0xff);
    r[4] = (unsigned char)(size & 0xff);
    r[5] = (unsigned char)use;
    if (len > 1) r[6] = data[1];
    if (len > 2) r[7] = data[2];
    if (!feat_write(r, 9)) return 0;

    /* the GP 3.x firmware expects an extra line here, the GPA does not */
    if (!g_gpa && len > 3) {
        memset(r, 0, sizeof(r));
        r[0] = 0x12;
        r[1] = 0x25;
        r[2] = 2;                   /* position */
        r[3] = data[3];
        feat_write(r, 9);
    }

    /* remaining bytes in blocks of five */
    c = 3;
    pos = 2;
    lines = (int)size - 2 + 1;
    lines = (lines + 4) / 5;
    if (lines < 1) lines = 1;
    for (s = 0; s < lines; s++) {
        memset(r, 0, sizeof(r));
        r[0] = 0x12;
        r[1] = 0x25;
        if (s == lines - 1) {
            r[2] = 0xff;
        } else {
            r[2] = (unsigned char)pos;
            pos += 5;
        }
        for (i = 0; i < 5; i++) {
            if (c < len) r[3 + i] = data[c];
            c++;
        }
        if (!feat_write(r, 9)) return 0;
        bb_sleep(1);
    }
    return 1;
}

/* read a native reply (report 0x16).  reply = [player][size][data...] */
static int bb_native(const unsigned char *data, int len, int use,
                     unsigned char *reply, int *reply_len)
{
    unsigned char b[260];
    int tries;

    *reply_len = 0;
    if (!bb_send_data(data, len, use)) return 0;

    for (tries = 0; tries < 30; tries++) {
        bb_sleep(20);
        if (feat_read(0x16, b, 256)) {
            if (b[1] == (unsigned char)use && b[2] > 0 &&
                b[0] == (unsigned char)(g_dev.player + 3)) {
                int n = b[2];
                if (n > 250) n = 250;
                reply[0] = b[0];
                reply[1] = (unsigned char)n;
                memcpy(reply + 2, b + 3, (size_t)n);
                *reply_len = n + 2;
                return 1;
            }
        }
    }
    return 0;
}

static int bb_eeprom(unsigned char *e)
{
    int i;

    for (i = 0; i < 6; i++) {
        if (feat_read(0x17, e, 48) && e[1] >= 3 && e[1] <= 7) return 1;
        bb_sleep(30);
    }
    /* still return what we got: the caller shows the raw bytes */
    return feat_read(0x17, e, 48);
}

/* ------------------------------------------------------------------ */
/* framing / headings                                                 */
/* ------------------------------------------------------------------ */

static void screen(const char *title)
{
    char modes[80];

    cls();
    rule();
    col(C_HDR);
    printf("  Bliss-Box API CLI");
    col(C_DIM);
    printf("   menu driven HID tool for Bliss-Box adapters\n");
    col(C_DEF);

    if (g_dev.open) {
        if (g_info.valid) {
            mode_text(g_info.modes, modes, sizeof(modes));
            printf("  Port %d   ", g_dev.player);
            col(C_OK);
            printf("%s", controller_name(g_info.controller));
            col(C_DEF);
            printf("   FW %d.%d   player %d\n", g_info.major, g_info.minor,
                   g_info.player >= 3 ? g_info.player - 3 : g_info.player);
            col(C_DIM);
            printf("  modes: %s\n", modes);
            col(C_DEF);
        } else {
            printf("  Port %d   ", g_dev.player);
            col(C_ERR);
            printf("adapter not answering\n");
            col(C_DEF);
        }
    } else {
        col(C_ERR);
        printf("  not connected\n");
        col(C_DEF);
    }

    rule();
    if (title && title[0]) {
        col(C_KEY);
        printf("  %s\n", title);
        col(C_DEF);
    }
    printf("\n");
}

static void hexdump(const unsigned char *b, int len, int base)
{
    int i, j;

    for (i = 0; i < len; i += 16) {
        col(C_DIM);
        printf("  %04X  ", base + i);
        col(C_DEF);
        for (j = 0; j < 16; j++) {
            if (i + j < len) printf("%02X ", b[i + j]);
            else printf("   ");
            if (j == 7) printf(" ");
        }
        printf(" ");
        for (j = 0; j < 16 && i + j < len; j++) {
            unsigned char c = b[i + j];
            putchar(c >= 32 && c < 127 ? c : '.');
        }
        printf("\n");
    }
}

/* parse "0x01,0x02, 3, ff" into bytes. returns count or -1 */
static int parse_hex(const char *s, unsigned char *out, int max)
{
    const char *p = s;
    int n = 0;

    while (*p && n < max) {
        char *end;
        long v;
        while (*p && !isxdigit((unsigned char)*p)) p++;
        if (!*p) break;
        v = strtol(p, &end, 16);
        if (end == p) break;
        if (v < 0) v = 0;
        if (v > 255) v = 255;
        out[n++] = (unsigned char)v;
        p = end;
    }
    return n;
}

/* ------------------------------------------------------------------ */
/* status monitor                                                     */
/* ------------------------------------------------------------------ */

static void menu_status(void)
{
    char line[160];
    int i;
    const int rows = 18;

    screen("Status monitor");
    col(C_DIM);
    printf("  Live view.  Press any key to return.\n\n");
    col(C_DEF);
    live_begin(rows);
    raw_mode(1);

    while (!bb_kbhit()) {
        unsigned char p[16];
        int drawn = 0;

        live_prepare();
        if (!bb_refresh()) {
            col(C_ERR);
            printf("  Adapter stopped answering.\n");
            col(C_DEF);
            for (i = 1; i < rows; i++) printf("                    \n");
            fflush(stdout);
            break;
        }

        mode_text(g_info.modes, line, sizeof(line));
        printf("  Controller ...... %-24s  id %3d      \n",
               controller_name(g_info.controller), g_info.controller);
        printf("  Firmware ........ %d.%-3d                        \n",
               g_info.major, g_info.minor);
        printf("  Player .......... %d                            \n",
               g_info.player >= 3 ? g_info.player - 3 : g_info.player);
        printf("  Modes ........... %-55s\n", line);
        printf("                                                          \n");

        if (g_info.controller == 121 || g_info.controller == 115 ||
            g_info.controller == 83 || g_info.controller == 13) {
            if (feat_read(0x15, p, 13)) {
                for (i = 0; i < 12; i++) {
                    int v = p[i + 1];
                    int k = v * 24 / 255;
                    int j;
                    printf("  %-10s [", pressure_name(i));
                    col(C_OK);
                    for (j = 0; j < 24; j++) putchar(j < k ? '#' : ' ');
                    col(C_DEF);
                    printf("] %3d   \n", v);
                    drawn++;
                }
            }
        } else {
            printf("  (pressure bars are shown for PSX Dual Shock pads)          \n");
        }
        for (; drawn < 12; drawn++) printf("                    \n");
        printf("                    \n");
        fflush(stdout);
        bb_sleep(180);
    }
    raw_mode(0);
    bb_getch();
    if (bb_kbhit()) bb_getch();
}

/* ------------------------------------------------------------------ */
/* adapter info                                                       */
/* ------------------------------------------------------------------ */

static void menu_info(void)
{
    unsigned char e[48];
    char modes[80];

    screen("Adapter info");
    if (!bb_refresh()) {
        col(C_ERR);
        printf("  The adapter is not answering. Try a reset (menu 12).\n");
        col(C_DEF);
        pause_any();
        return;
    }
    mode_text(g_info.modes, modes, sizeof(modes));

    printf("  Port .............. %d\n", g_dev.player);
    printf("  Product ........... %s\n", g_dev.product);
    printf("  VID:PID ........... %04X:%04X\n", BB_VID, g_dev.pid);
    printf("  Controller ........ %s  (id %d)\n",
           controller_name(g_info.controller), g_info.controller);
    printf("  Firmware .......... %d.%d\n", g_info.major, g_info.minor);
    printf("  Player ............ %d  (raw %d)\n",
           g_info.player >= 3 ? g_info.player - 3 : g_info.player, g_info.player);
    printf("  Mode byte ......... 0x%02X   %s\n", g_info.modes, modes);

    printf("\n  EEPROM snapshot\n");
    if (bb_eeprom(e)) {
        printf("  Player ............ %d\n", e[1] >= 3 ? e[1] - 3 : e[1]);
        printf("  Firmware .......... %d.%d\n", e[2], e[4]);
        printf("  Turbo speed ....... %d\n", e[9]);
        printf("  Product type ...... %d\n", e[10]);
        printf("  Range mask ........ 0x%02X\n", e[11]);
        printf("  PSX pressure ...... %d %d %d %d\n", e[12], e[13], e[14], e[15]);
        printf("  Mapper saved ...... %s\n", e[16] == 1 ? "yes" : "no");
    } else {
        col(C_WARN);
        printf("  EEPROM read did not answer.\n");
        col(C_DEF);
    }
    printf("\n");
    pause_any();
}

/* ------------------------------------------------------------------ */
/* modes                                                              */
/* ------------------------------------------------------------------ */

static void menu_modes(void)
{
    unsigned char modes;

    if (!bb_refresh()) {
        screen("Modes");
        col(C_ERR);
        printf("  The adapter is not answering.\n");
        col(C_DEF);
        pause_any();
        return;
    }
    modes = (unsigned char)g_info.modes;

    for (;;) {
        char key[8];
        char line[80];

        screen("Modes  (changes apply at once, S saves, D defaults)");
        mode_text(modes, line, sizeof(line));
        printf("  applied: 0x%02X   %s\n\n", modes, line);
        item(modes & 0x08 ? "*" : "1", "Hotswap disabled", "no auto controller search");
        item(modes & 0x10 ? "*" : "2", "UDLR mode", "analog stick as d-pad");
        item(modes & 0x20 ? "*" : "3", "Analog to d-pad / combos", "0x20");
        item(modes & 0x40 ? "*" : "4", "AutoPause disabled", "");
        item(modes & 0x80 ? "*" : "5", "D-pad only", "");
        printf("\n");
        item("S", "Save modes to flash", "writes EEPROM");
        item("D", "Restore factory defaults", "wipes settings");
        item("B", "Back", "");

        if (!ask("\n  choice: ", key, sizeof(key))) return;
        if (key[0] == 'b' || key[0] == 'B' || key[0] == 0) return;

        if (key[0] >= '1' && key[0] <= '5') {
            switch (key[0]) {
                case '1': modes ^= 0x08; break;
                case '2': modes ^= 0x10; break;
                case '3': modes ^= 0x20; break;
                case '4': modes ^= 0x40; break;
                case '5': modes ^= 0x80; break;
            }
            bb_cmd(0x01, modes, 0x00, 0, 0);
            bb_sleep(30);
            bb_refresh();
        } else if (key[0] == 's' || key[0] == 'S') {
            if (yesno("  Save these modes to flash? (y/n): ")) {
                bb_cmd(0x01, 0xff, 0x01, 0, 0);
                col(C_OK);
                printf("\n  Saved.  The adapter keeps these settings after a reset.\n");
                col(C_DEF);
                pause_any();
            }
        } else if (key[0] == 'd' || key[0] == 'D') {
            if (yesno("  Restore ALL settings to factory defaults? (y/n): ")) {
                bb_cmd(0x01, 0xff, 0x02, 0, 0);
                bb_sleep(300);
                col(C_OK);
                printf("\n  Defaults restored.  Resetting the adapter is recommended.\n");
                col(C_DEF);
                pause_any();
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* rumble                                                             */
/* ------------------------------------------------------------------ */

static void rumble_send(int motor, int strength, int length)
{
    unsigned char lo = (unsigned char)(length & 0xff);
    unsigned char hi = (unsigned char)((length >> 8) & 0xff);

    if (motor == 3) {
        bb_cmd(0x04, 0x02, (unsigned char)strength, lo, hi);
        bb_cmd(0x05, 0x02, (unsigned char)strength, lo, hi);
    } else {
        bb_cmd((unsigned char)motor, 0x02, (unsigned char)strength, lo, hi);
    }
}

static void rumble_stop(int motor)
{
    if (motor == 3) {
        bb_cmd(0x04, 0x00, 0, 0, 0);
        bb_cmd(0x05, 0x00, 0, 0, 0);
    } else {
        bb_cmd((unsigned char)motor, 0x00, 0, 0, 0);
    }
}

static void menu_rumble(void)
{
    int strength = 255;
    int length = 500;
    int motor = 4;

    for (;;) {
        char key[8];

        screen("Rumble test");
        printf("  Motor: %s      strength: %d      duration: %d ms\n\n",
               motor == 4 ? "large" : "small", strength, length);
        item("1", "Large motor", "");
        item("2", "Small motor", "");
        item("3", "Both motors", "large + small");
        item("4", "Send rumble", "");
        item("5", "Stop", "");
        item("6", "Strength", "0 - 255");
        item("7", "Duration", "milliseconds");
        item("B", "Back", "");

        if (!ask("\n  choice: ", key, sizeof(key))) return;
        if (key[0] == 'b' || key[0] == 'B' || key[0] == 0) return;

        switch (key[0]) {
            case '1':
            case '2':
            case '3':
                motor = (key[0] == '1') ? 4 : (key[0] == '2') ? 5 : 3;
                rumble_send(motor, strength, length);
                col(C_OK);
                printf("\n  Rumble sent to the %s motor.\n",
                       motor == 3 ? "large and small" : (motor == 4 ? "large" : "small"));
                col(C_DEF);
                bb_sleep(300);
                break;
            case '4':
                rumble_send(motor, strength, length);
                col(C_OK);
                printf("\n  Rumble sent.\n");
                col(C_DEF);
                bb_sleep(300);
                break;
            case '5':
                rumble_stop(motor);
                col(C_OK);
                printf("\n  Stop sent.\n");
                col(C_DEF);
                bb_sleep(300);
                break;
            case '6':
                ask_int("  Strength 0-255: ", strength, &strength);
                if (strength < 0) strength = 0;
                if (strength > 255) strength = 255;
                break;
            case '7':
                ask_int("  Duration ms: ", length, &length);
                if (length < 0) length = 0;
                if (length > 65535) length = 65535;
                break;
        }
    }
}

/* ------------------------------------------------------------------ */
/* stick range                                                        */
/* ------------------------------------------------------------------ */

static void range_apply(int low, int high)
{
    unsigned char data[257];
    int count;
    int division;

    if (low < -128) low = -128;
    if (high > 128) high = 128;
    if (low > 0) low = 0;
    if (high < 0) high = 0;

    memset(data, 0, sizeof(data));
    data[0] = 0xff;
    count = 1;
    for (division = 1; division < 257; division++) {
        if (division == 128) data[division] = 128;
        if (division < low + 128) {
            data[division] = 0;
        } else if (division > high + 128) {
            data[division] = 255;
        } else {
            double result = ((0.0 - 255.0) / (double)(low - high) * count) - 1;
            double test = (double)(int)(result + (result >= 0 ? 0.5 : -0.5));
            if (test > 255) result = 255;
            data[division] = (unsigned char)(int)result;
            count++;
        }
    }
    bb_send_data(data, 257, 2);
}

static void range_mask_menu(void)
{
    unsigned char e[48];
    unsigned char mask = 0;

    if (bb_eeprom(e)) mask = e[11];
    for (;;) {
        char key[8];
        screen("Stick range - which controllers use the custom range");
        printf("  mask 0x%02X\n\n", mask);
        item(mask & 0x01 ? "*" : "1", "N64", "");
        item(mask & 0x02 ? "*" : "2", "Wii nunchuk / classic", "");
        item(mask & 0x04 ? "*" : "3", "GameCube", "");
        item(mask & 0x08 ? "*" : "4", "Atari 5200", "");
        item("S", "Send mask", "");
        item("B", "Back", "");
        if (!ask("\n  choice: ", key, sizeof(key))) return;
        if (key[0] == 'b' || key[0] == 'B' || key[0] == 0) return;
        if (key[0] >= '1' && key[0] <= '4') {
            mask ^= (unsigned char)(1 << (key[0] - '1'));
        } else if (key[0] == 's' || key[0] == 'S') {
            bb_cmd(0x06, mask, 0, 0, 0);
            col(C_OK);
            printf("\n  Range mask sent: 0x%02X\n", mask);
            col(C_DEF);
            bb_sleep(400);
        }
    }
}

static void menu_range(void)
{
    for (;;) {
        char key[8];
        int low, high;

        screen("Stick range");
        col(C_DIM);
        printf("  Shrinks or widens the analog stick travel.  Each write goes to\n");
        printf("  EEPROM: do not repeat it more than necessary.\n\n");
        col(C_DEF);
        item("1", "Default range", "-128 .. 128");
        item("2", "N64", "-80 .. 80");
        item("3", "GameCube", "-95 .. 95");
        item("4", "Atari 5200", "-98 .. 98");
        item("5", "Wii", "-95 .. 95");
        item("6", "Custom range", "");
        item("7", "Controller mask", "which pads use the range");
        item("B", "Back", "");

        if (!ask("\n  choice: ", key, sizeof(key))) return;
        switch (key[0]) {
            case 'b': case 'B': case 0: return;
            case '1': low = -128; high = 128; break;
            case '2': low = -80;  high = 80;  break;
            case '3': low = -95;  high = 95;  break;
            case '4': low = -98;  high = 98;  break;
            case '5': low = -95;  high = 95;  break;
            case '6':
                low = -80; high = 80;
                ask_int("  left  (-128..0): ", low, &low);
                ask_int("  right (0..128): ", high, &high);
                if (low > 0) low = 0;
                if (high < 0) high = 0;
                if (low < -128) low = -128;
                if (high > 128) high = 128;
                break;
            case '7':
                range_mask_menu();
                continue;
            default:
                continue;
        }
        if (yesno("  Send this range now? (y/n): ")) {
            range_apply(low, high);
            col(C_OK);
            printf("\n  Range sent.  Test the stick in a game.\n");
            col(C_DEF);
            pause_any();
        }
    }
}

/* ------------------------------------------------------------------ */
/* button mapping                                                     */
/* ------------------------------------------------------------------ */

static const int MAP_DEFAULT[24] = {
    1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12,
    13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24
};
static const int MAP_PS3[24] = {
    1, 2, 3, 4, 9, 10, 5, 6, 7, 8, 25, 26,
    27, 28, 11, 12, 0, 13, 0, 0, 0, 0, 0, 0
};
static const int MAP_360[24] = {
    3, 1, 4, 2, 8, 7, 5, 6, 0, 0, 25, 26,
    27, 28, 9, 10, 0, 0, 0, 0, 0, 0, 0, 0
};

static void map_show(const int *m)
{
    int i;

    printf("  slot  maps to            slot  maps to\n");
    for (i = 0; i < 12; i++) {
        printf("  %2d    %-16s   %2d    %-16s\n",
               i + 1, mapper_name(m[i]),
               i + 13, mapper_name(m[i + 12]));
    }
}

static void map_write(const int *m, int save)
{
    unsigned char r[29];
    int i;

    memset(r, 0, sizeof(r));
    r[0] = 0x13;
    r[1] = 0x02;
    for (i = 0; i < 24; i++) r[4 + i] = (unsigned char)m[i];
    r[28] = (unsigned char)(save ? 1 : 0);
    feat_write(r, 29);
}

static void menu_mapper(void)
{
    int map[24];
    unsigned char e[48];
    int loaded_from_flash = 0;

    memcpy(map, MAP_DEFAULT, sizeof(map));
    if (bb_eeprom(e) && e[16] == 1) {
        int i;
        for (i = 0; i < 24; i++) map[i] = e[17 + i] & 0x1f;
        loaded_from_flash = 1;
    }

    for (;;) {
        char key[8];

        screen("Button mapping");
        printf("  source: %s\n\n", loaded_from_flash ? "saved mapping from flash"
                                                     : "default mapping");
        map_show(map);
        printf("\n");
        item("1", "Preset: default", "1 .. 24 straight through");
        item("2", "Preset: PS3", "");
        item("3", "Preset: Xbox 360", "");
        item("4", "Edit one button", "");
        item("5", "Apply (no save)", "test it first");
        item("6", "Apply and save", "writes EEPROM");
        item("B", "Back", "");

        if (!ask("\n  choice: ", key, sizeof(key))) return;
        if (key[0] == 'b' || key[0] == 'B' || key[0] == 0) return;

        if (key[0] >= '1' && key[0] <= '3') {
            if (key[0] == '1') memcpy(map, MAP_DEFAULT, sizeof(map));
            if (key[0] == '2') memcpy(map, MAP_PS3, sizeof(map));
            if (key[0] == '3') memcpy(map, MAP_360, sizeof(map));
            loaded_from_flash = 0;
        } else if (key[0] == '4') {
            int slot = 0, value = 0, i;
            ask_int("  slot 1-24: ", 1, &slot);
            if (slot < 1 || slot > 24) continue;
            printf("  values: 0 none, 1-24 buttons, 25 pad up, 26 pad down,\n");
            printf("          27 pad left, 28 pad right\n");
            printf("  current: %s\n", mapper_name(map[slot - 1]));
            ask_int("  new value: ", map[slot - 1], &value);
            if (value < 0) value = 0;
            if (value > 28) value = 28;
            map[slot - 1] = value;
            for (i = 0; i < 24; i++) if (map[i] > 28) map[i] = 0;
            loaded_from_flash = 0;
        } else if (key[0] == '5' || key[0] == '6') {
            int save = (key[0] == '6');
            if (save) {
                col(C_WARN);
                printf("\n  Flash has a limited number of writes.  Saving every\n");
                printf("  small change is not recommended.\n");
                col(C_DEF);
                if (!yesno("  Write the mapping and save it? (y/n): ")) continue;
            }
            map_write(map, save);
            col(C_OK);
            printf("\n  Mapping sent%s.  Test the controller now.\n",
                   save ? " and saved" : "");
            col(C_DEF);
            pause_any();
        }
    }
}

/* ------------------------------------------------------------------ */
/* talk to controller                                                 */
/* ------------------------------------------------------------------ */

static void menu_talk(void)
{
    char b[512];

    for (;;) {
        unsigned char data[300];
        unsigned char reply[300];
        int values, reply_len, i;

        screen("Talk to controller  (native transfer)");
        if (g_info.valid) {
            printf("  controller: %s  (id %d)\n",
                   controller_name(g_info.controller), g_info.controller);
        }
        if (g_info.controller == 65 || g_info.controller == 115 ||
            g_info.controller == 121 || g_info.controller == 83) {
            col(C_DIM);
            printf("  PSX example: 0x01,0x42,0x00,0x00,0x00,0x00,0x00,0x00,0x00\n");
            col(C_DEF);
        } else if (g_info.controller == 9 || g_info.controller == 18) {
            col(C_DIM);
            printf("  GC example:  0x40,0x03,0x00\n");
            col(C_DEF);
        } else if (g_info.controller == 19) {
            col(C_DIM);
            printf("  N64 example: 0x00\n");
            col(C_DEF);
        } else if (g_info.controller == 16 || g_info.controller == 73) {
            col(C_DIM);
            printf("  DC example:  0x02,0x00,0x01,0x0E,0x00,0x01,0x00,0x00\n");
            col(C_DEF);
        }
        printf("\n  Enter bytes as hex (0x01,0x02,...) or B to go back.\n");

        if (!ask("  send: ", b, sizeof(b))) return;
        if (b[0] == 'b' || b[0] == 'B' || b[0] == 0) return;

        values = parse_hex(b, data + 1, 250);
        if (values <= 0) {
            col(C_ERR);
            printf("  No bytes read.\n");
            col(C_DEF);
            pause_any();
            continue;
        }
        data[0] = (unsigned char)values;

        if (!bb_native(data, values + 1, 1, reply, &reply_len)) {
            col(C_ERR);
            printf("\n  No reply.  Check the controller and try again.\n");
            col(C_DEF);
            pause_any();
            continue;
        }

        col(C_OK);
        printf("\n  reply: %d byte%s\n", reply[1], reply[1] == 1 ? "" : "s");
        col(C_DEF);
        for (i = 0; i < reply[1]; i++) printf("0x%02X%s", reply[2 + i],
                                              i + 1 < reply[1] ? "," : "\n");
        printf("\n");
        hexdump(reply + 2, reply[1], 0);
        pause_any();
    }
}

/* ------------------------------------------------------------------ */
/* pressure                                                           */
/* ------------------------------------------------------------------ */

static void pressure_live(void)
{
    int i;
    const int rows = 13;

    screen("PSX pressure - live");
    col(C_DIM);
    printf("  Press any key to return.\n\n");
    col(C_DEF);
    live_begin(rows);
    raw_mode(1);

    while (!bb_kbhit()) {
        unsigned char p[16];
        int drawn = 0;

        live_prepare();
        if (feat_read(0x15, p, 13)) {
            for (i = 0; i < 12; i++) {
                int v = p[i + 1];
                int k = v * 30 / 255;
                int j;
                printf("  %-12s [", pressure_name(i));
                col(C_OK);
                for (j = 0; j < 30; j++) putchar(j < k ? '#' : ' ');
                col(C_DEF);
                printf("] %3d    \n", v);
                drawn++;
            }
        }
        for (; drawn < 12; drawn++) printf("                    \n");
        printf("                                                                \n");
        fflush(stdout);
        bb_sleep(90);
    }
    raw_mode(0);
    bb_getch();
    if (bb_kbhit()) bb_getch();
}

static void pressure_config(void)
{
    unsigned char e[48];
    int v[4];
    int i;
    char b[32];

    if (!bb_eeprom(e)) {
        col(C_ERR);
        printf("\n  Could not read the EEPROM.\n");
        col(C_DEF);
        pause_any();
        return;
    }
    for (i = 0; i < 4; i++) v[i] = (e[12 + i] >= 1 && e[12 + i] <= 12) ? e[12 + i] : 1;

    screen("Pressure analog defaults");
    printf("  These four are analog pressure channels, not buttons.\n");
    printf("  USB HID carries only 8 analog axes and the two sticks use 4,\n");
    printf("  so these 4 pressure channels are what a normal HID driver sees.\n");
    printf("  The API still reads all 12 at once (Live pressure).\n\n");
    for (i = 0; i < 4; i++) {
        int j;
        printf("  analog %d is now %-12s   pick 1-12 or Enter to keep\n", i + 1,
               pressure_name(v[i] - 1));
        printf("    ");
        for (j = 0; j < 6; j++) printf("%2d %-12s", j + 1, pressure_name(j));
        printf("\n    ");
        for (j = 6; j < 12; j++) printf("%2d %-12s", j + 1, pressure_name(j));
        printf("\n");
        if (!ask("    > ", b, sizeof(b))) return;
        if (b[0]) {
            int n = atoi(b);
            if (n >= 1 && n <= 12) v[i] = n;
        }
    }

    if (!yesno("\n  Send and save these defaults? (y/n): ")) return;
    bb_cmd(0x20, (unsigned char)(v[0] + 1), (unsigned char)(v[1] + 1),
           (unsigned char)(v[2] + 1), (unsigned char)(v[3] + 1));
    bb_sleep(50);
    bb_cmd(0x01, 0xff, 0x01, 0, 0);
    col(C_OK);
    printf("\n  Pressure analog defaults written.\n");
    col(C_DEF);
    pause_any();
}

static void menu_pressure(void)
{
    for (;;) {
        char key[8];
        screen("Pressure");
        printf("  Live levels, and which pressure analogs go over HID.\n\n");
        item("1", "Live pressure", "all 12 analogs, through the API");
        item("2", "Pressure analog defaults", "which 4 of the 12 go over HID");
        item("B", "Back", "");
        if (!ask("\n  choice: ", key, sizeof(key))) return;
        if (key[0] == '1') pressure_live();
        else if (key[0] == '2') pressure_config();
        else return;
    }
}

/* ------------------------------------------------------------------ */
/* EEPROM                                                             */
/* ------------------------------------------------------------------ */

static void eeprom_save(const unsigned char *e)
{
    char path[260];
    FILE *f;

    if (!ask("  file name (eeprom.bin): ", path, sizeof(path))) return;
    if (!path[0]) strcpy(path, "eeprom.bin");
    f = fopen(path, "wb");
    if (!f) {
        col(C_ERR);
        printf("  Cannot create %s\n", path);
        col(C_DEF);
        return;
    }
    fwrite(e, 1, 48, f);
    fclose(f);
    col(C_OK);
    printf("  Saved 48 bytes to %s\n", path);
    col(C_DEF);
}

static void menu_eeprom(void)
{
    unsigned char e[48];
    int i;

    screen("EEPROM");
    if (!bb_eeprom(e)) {
        col(C_ERR);
        printf("  No answer from the adapter.\n");
        col(C_DEF);
        pause_any();
        return;
    }

    hexdump(e, 48, 0);
    printf("\n  Decoded\n");
    printf("  Player ............ %d\n", e[1] >= 3 ? e[1] - 3 : e[1]);
    printf("  Firmware .......... %d.%d\n", e[2], e[4]);
    printf("  Forced ID ......... %d\n", e[3]);
    printf("  Turbo speed ....... %d\n", e[9]);
    printf("  Product type ...... %d\n", e[10]);
    printf("  Range mask ........ 0x%02X  (N64 %s, Wii %s, GC %s, A5200 %s)\n",
           e[11],
           (e[11] & 1) ? "on" : "off", (e[11] & 2) ? "on" : "off",
           (e[11] & 4) ? "on" : "off", (e[11] & 8) ? "on" : "off");
    printf("  PSX pressure ...... %d %d %d %d\n", e[12], e[13], e[14], e[15]);
    printf("  Mapper saved ...... %s\n", e[16] == 1 ? "yes" : "no");
    if (e[16] == 1) {
        printf("  Mapping ........... ");
        for (i = 0; i < 24; i++) printf("%d%s", e[17 + i], i < 23 ? "," : "\n");
    }
    printf("  Latency ........... %d\n", e[43]);
    printf("  Forced ID save .... %d\n", e[44]);
    printf("  DDR ............... %d\n", e[45]);
    printf("\n");
    if (yesno("  Save the raw 48 bytes to a file? (y/n): ")) eeprom_save(e);
    pause_any();
}

/* ------------------------------------------------------------------ */
/* VMU LCD                                                            */
/* ------------------------------------------------------------------ */

static unsigned char reverse_bits(unsigned char v)
{
    unsigned char r = 0;
    int i;
    for (i = 0; i < 8; i++) {
        r = (unsigned char)((r << 1) | (v & 1));
        v = (unsigned char)(v >> 1);
    }
    return r;
}

/* blob (as read from 0x18) to a 1bpp 48x32 scan, 1 = white */
static void lcd_blob_to_scan(const unsigned char *blob, unsigned char *scan)
{
    int i;
    for (i = 0; i < 192; i++) scan[i] = (unsigned char)~reverse_bits(blob[191 - i]);
}

static void lcd_scan_to_blob(const unsigned char *scan, unsigned char *blob)
{
    int i;
    for (i = 0; i < 192; i++) blob[191 - i] = (unsigned char)~reverse_bits(scan[i]);
}

static void lcd_draw(const unsigned char *scan)
{
    int y, x;

    col(C_DIM);
    printf("  +");
    for (x = 0; x < 48; x++) putchar('-');
    printf("+\n");
    col(C_DEF);
    for (y = 0; y < 32; y++) {
        printf("  |");
        for (x = 0; x < 48; x++) {
            int byte = y * 6 + x / 8;
            int bit = 7 - (x % 8);
            int white = (scan[byte] >> bit) & 1;
            if (white) putchar(' ');
            else {
                col(C_OK);
                putchar('#');
                col(C_DEF);
            }
        }
        printf("|\n");
    }
    col(C_DIM);
    printf("  +");
    for (x = 0; x < 48; x++) putchar('-');
    printf("+\n");
    col(C_DEF);
}

static int bmp_save(const char *path, const unsigned char *scan)
{
    FILE *f;
    unsigned char hdr[54];
    int y, x;
    unsigned char row[48 * 3 + 2];
    long file_size;
    long offset = 54;

    memset(hdr, 0, sizeof(hdr));
    file_size = offset + 48 * 3 * 32;
    hdr[0] = 'B';
    hdr[1] = 'M';
    hdr[2] = (unsigned char)(file_size);
    hdr[3] = (unsigned char)(file_size >> 8);
    hdr[4] = (unsigned char)(file_size >> 16);
    hdr[5] = (unsigned char)(file_size >> 24);
    hdr[10] = (unsigned char)offset;
    hdr[14] = 40;
    hdr[18] = 48;
    hdr[22] = 32;
    hdr[26] = 1;
    hdr[28] = 24;

    f = fopen(path, "wb");
    if (!f) return 0;
    fwrite(hdr, 1, sizeof(hdr), f);
    for (y = 31; y >= 0; y--) {
        memset(row, 0, sizeof(row));
        for (x = 0; x < 48; x++) {
            int byte = y * 6 + x / 8;
            int bit = 7 - (x % 8);
            int white = (scan[byte] >> bit) & 1;
            unsigned char v = white ? 255 : 0;
            row[x * 3 + 0] = v;
            row[x * 3 + 1] = v;
            row[x * 3 + 2] = v;
        }
        fwrite(row, 1, 144, f);
    }
    fclose(f);
    return 1;
}

static int lcd_upload(const char *path, unsigned char *blob)
{
    FILE *f;
    long size;
    unsigned char *buf;
    const char *ext;

    f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size <= 0 || size > 200000) { fclose(f); return 0; }
    buf = (unsigned char *)malloc((size_t)size);
    if (!buf) { fclose(f); return 0; }
    if (fread(buf, 1, (size_t)size, f) != (size_t)size) {
        free(buf);
        fclose(f);
        return 0;
    }
    fclose(f);

    ext = strrchr(path, '.');
    if (!ext) { free(buf); return 0; }

    memset(blob, 0, 192);
    if (_stricmp(ext, ".lcd") == 0) {
        int bit, b, ptr = 20;
        if (size < 20 + 192 * 8) { free(buf); return 0; }
        for (bit = 191; bit > -1; bit--) {
            for (b = 0; b < 8; b++)
                if (buf[ptr + b] == 0x08) blob[bit] |= (unsigned char)(1 << b);
            ptr += 8;
        }
    } else if (_stricmp(ext, ".vms") == 0) {
        int ptr, space, bit;
        if (size < 128) { free(buf); return 0; }
        ptr = buf[16];
        if (ptr == 0 || ptr + 128 > size) { free(buf); return 0; }
        space = 5;
        for (bit = 191; bit > 0; bit--) {
            if (space == 4) { blob[bit] = 0; space++; }
            else if (space == 5) { blob[bit] = 0; space = 0; }
            else {
                blob[bit] = reverse_bits(buf[ptr]);
                ptr++;
                space++;
            }
        }
    } else if (_stricmp(ext, ".bmp") == 0) {
        unsigned char scan[192];
        long off;
        int w, h, bpp, rowsize, y, x;

        if (size < 54 || buf[0] != 'B' || buf[1] != 'M') { free(buf); return 0; }
        off = buf[10] | (buf[11] << 8) | (buf[12] << 16) | (buf[13] << 24);
        w = buf[18] | (buf[19] << 8) | (buf[20] << 16) | (buf[21] << 24);
        h = buf[22] | (buf[23] << 8) | (buf[24] << 16) | (buf[25] << 24);
        bpp = buf[28] | (buf[29] << 8);
        if (w < 48 || h < 32 || (bpp != 1 && bpp != 24)) { free(buf); return 0; }
        if (h < 0) h = -h;
        rowsize = ((w * bpp + 31) / 32) * 4;
        memset(scan, 0xff, sizeof(scan));
        for (y = 0; y < 32; y++) {
            long row = off + (long)(h - 1 - y) * rowsize;
            if (row < 0 || row + rowsize > size) break;
            for (x = 0; x < 48; x++) {
                int lit;
                if (bpp == 1) {
                    int bit = 7 - (x % 8);
                    int v = (buf[row + x / 8] >> bit) & 1;
                    lit = (v == 0);          /* black = on */
                } else {
                    unsigned char r = buf[row + x * 3 + 0];
                    unsigned char g = buf[row + x * 3 + 1];
                    unsigned char bl = buf[row + x * 3 + 2];
                    lit = ((r + g + bl) / 3) < 128;
                }
                if (lit) scan[y * 6 + x / 8] &= (unsigned char)~(1 << (7 - (x % 8)));
            }
        }
        lcd_scan_to_blob(scan, blob);
    } else {
        free(buf);
        return 0;
    }
    free(buf);
    return 1;
}

static void lcd_send(const unsigned char *blob)
{
    unsigned char r[197];
    int i;

    memset(r, 0, sizeof(r));
    r[0] = 0x14;
    r[1] = 0x24;
    for (i = 0; i < 192; i++) r[4 + i] = blob[i];
    feat_write(r, 197);
}

static void menu_lcd(void)
{
    unsigned char payload[200];
    unsigned char blob[192];
    unsigned char scan[192];
    int have = 0;

    for (;;) {
        char key[8];

        screen("Dreamcast VMU LCD");
        if (have) {
            lcd_draw(scan);
        } else {
            printf("  Read the image stored in the adapter to see it here.\n");
        }
        printf("\n");
        item("1", "Read image", "from adapter 0x18");
        item("2", "Save image as BMP", "48 x 32");
        item("3", "Upload image", "bmp / lcd / vms");
        item("B", "Back", "");

        if (!ask("\n  choice: ", key, sizeof(key))) return;
        if (key[0] == 'b' || key[0] == 'B' || key[0] == 0) return;

        if (key[0] == '1') {
            if (!feat_read(0x18, payload, 193)) {
                col(C_ERR);
                printf("\n  No image read.  A Dreamcast pad must be connected.\n");
                col(C_DEF);
                pause_any();
                continue;
            }
            memcpy(blob, payload + 1, 192);
            lcd_blob_to_scan(blob, scan);
            have = 1;
        } else if (key[0] == '2') {
            char path[260];
            if (!have) {
                col(C_WARN);
                printf("\n  Read the image first.\n");
                col(C_DEF);
                pause_any();
                continue;
            }
            if (!ask("  file name (vmu.bmp): ", path, sizeof(path))) return;
            if (!path[0]) strcpy(path, "vmu.bmp");
            if (bmp_save(path, scan)) {
                col(C_OK);
                printf("\n  Saved %s\n", path);
                col(C_DEF);
            } else {
                col(C_ERR);
                printf("\n  Could not write the file.\n");
                col(C_DEF);
            }
            pause_any();
        } else if (key[0] == '3') {
            char path[260];
            if (!ask("  file (bmp/lcd/vms): ", path, sizeof(path))) return;
            if (!lcd_upload(path, blob)) {
                col(C_ERR);
                printf("\n  Could not read that file (needs 48x32 BMP, LCD or VMS).\n");
                col(C_DEF);
                pause_any();
                continue;
            }
            lcd_blob_to_scan(blob, scan);
            lcd_draw(scan);
            have = 1;
            if (!yesno("  Write this image to the adapter? (y/n): ")) continue;
            lcd_send(blob);
            col(C_OK);
            printf("\n  Image sent.  The Dreamcast LCD updates on the next poll.\n");
            col(C_DEF);
            pause_any();
        }
    }
}

/* ------------------------------------------------------------------ */
/* player id                                                          */
/* ------------------------------------------------------------------ */

static void menu_player(void)
{
    int n;
    char key[16];

    screen("Player ID");
    printf("  Current player: %d\n\n",
           g_info.valid && g_info.player >= 3 ? g_info.player - 3 : g_dev.player);
    col(C_WARN);
    printf("  Changing the player writes EEPROM.  The adapter must be reset\n");
    printf("  (or replugged) before the new ID is used.\n\n");
    col(C_DEF);
    item("1", "Set player 1", "");
    item("2", "Set player 2", "");
    item("3", "Set player 3", "");
    item("4", "Set player 4", "");
    item("B", "Back", "");

    if (!ask("\n  choice: ", key, sizeof(key))) return;
    if (key[0] < '1' || key[0] > '4') return;
    n = key[0] - '0';

    bb_cmd(0x08, (unsigned char)(3 + n), 0, 0, 0);
    col(C_OK);
    printf("\n  Player %d sent.  Reset the adapter now (menu 12).\n", n);
    col(C_DEF);
    pause_any();
}

/* ------------------------------------------------------------------ */
/* maintenance                                                        */
/* ------------------------------------------------------------------ */

static void menu_maintenance(void)
{
    char key[16];

    for (;;) {
        screen("Save / defaults / reset");
        col(C_DIM);
        printf("  Saving writes the current settings to EEPROM.\n");
        printf("  Restoring defaults clears the EEPROM and needs a reset.\n\n");
        col(C_DEF);
        item("1", "Save settings to flash", "modes, mapping, player...");
        item("2", "Restore factory defaults", "");
        item("3", "Reset adapter", "re-reads the controller");
        item("4", "Send hotkey", "same as the adapter hotkey press");
        item("B", "Back", "");

        if (!ask("\n  choice: ", key, sizeof(key))) return;
        if (key[0] == 'b' || key[0] == 'B' || key[0] == 0) return;

        if (key[0] == '1') {
            bb_cmd(0x01, 0xff, 0x01, 0, 0);
            col(C_OK);
            printf("\n  Saved.\n");
            col(C_DEF);
        } else if (key[0] == '2') {
            if (yesno("  Really restore factory defaults? (y/n): ")) {
                bb_cmd(0x01, 0xff, 0x02, 0, 0);
                bb_sleep(300);
                col(C_OK);
                printf("\n  Defaults restored.\n");
                col(C_DEF);
            }
        } else if (key[0] == '4') {
            bb_cmd(0x80, 0, 0, 0, 0);
            col(C_OK);
            printf("\n  Hotkey sent.\n");
            col(C_DEF);
        } else if (key[0] == '3') {
            int player = g_dev.player;
            bb_cmd(0x10, 0, 0, 0, 0);
            bb_sleep(1200);
            bb_close();
            if (bb_open(player)) bb_refresh();
            col(C_OK);
            printf("\n  Reset sent.  Adapter is %s.\n",
                   g_dev.open ? "back" : "not answering yet - replug it");
            col(C_DEF);
        }
        bb_sleep(200);
        pause_any();
    }
}

/* ------------------------------------------------------------------ */
/* advanced settings                                                  */
/* ------------------------------------------------------------------ */

static void menu_advanced(void)
{
    unsigned char e[48];
    int turbo = 0;
    int latency = 1;
    int alt = 0;

    if (bb_eeprom(e)) {
        turbo = e[9];
        latency = e[43];
        alt = e[44];
    }

    for (;;) {
        char key[16];

        screen("Advanced (applied now, use menu 12 to save)");
        printf("  turbo speed ....... %d\n", turbo);
        printf("  latency ........... %d ms\n", latency);
        printf("  alt map ........... %d\n\n", alt);
        item("1", "Turbo speed", "0 = off, 1 - 254");
        item("2", "Latency", "1, 2, 4, 8, 16, 32, 64, 128 ms");
        item("3", "Alt map / forced ID", "0 up, 1 right, 2 down, 3 left");
        item("B", "Back", "");

        if (!ask("\n  choice: ", key, sizeof(key))) return;
        if (key[0] == 'b' || key[0] == 'B' || key[0] == 0) return;

        if (key[0] == '1') {
            int v = turbo;
            ask_int("  turbo speed 0-254: ", turbo, &v);
            if (v < 0) v = 0;
            if (v > 254) v = 254;
            turbo = v;
            bb_cmd(0x03, (unsigned char)turbo, 0, 0, 0);
            col(C_OK);
            printf("\n  Turbo set to %d.\n", turbo);
            col(C_DEF);
            bb_sleep(300);
        } else if (key[0] == '2') {
            int v = latency;
            ask_int("  latency ms (1,2,4,8,16,32,64,128): ", latency, &v);
            if (v < 1) v = 1;
            if (v > 128) v = 128;
            latency = v;
            bb_cmd(0x02, (unsigned char)latency, 0, 0, 0);
            col(C_OK);
            printf("\n  Latency set to %d ms.\n", latency);
            col(C_DEF);
            bb_sleep(300);
        } else if (key[0] == '3') {
            int v = alt;
            ask_int("  alt map 0-3 (255 clears): ", alt, &v);
            if (v < 0) v = 0;
            if (v > 255) v = 255;
            alt = v;
            if (alt == 255) bb_cmd(0x02, 0xff, 1, 0, 0);
            else bb_cmd(0x02, (unsigned char)(alt << 1), 1, 0, 0);
            col(C_OK);
            printf("\n  Alt map set to %d.\n", alt);
            col(C_DEF);
            bb_sleep(300);
        }
    }
}

/* ------------------------------------------------------------------ */
/* firmware update                                                    */
/* ------------------------------------------------------------------ */

static int hex_load(const char *path, unsigned char *buf, int buflen,
                    int *start, int *end)
{
    FILE *f;
    char line[600];

    f = fopen(path, "r");
    if (!f) return 0;
    memset(buf, 0xff, (size_t)buflen);
    *start = buflen;
    *end = 0;
    while (fgets(line, sizeof(line), f)) {
        unsigned len, addr, type, i;
        if (line[0] != ':') continue;
        if (sscanf(line + 1, "%2x%4x%2x", &len, &addr, &type) != 3) continue;
        if (type != 0) continue;
        if ((int)(addr + len) > buflen) { fclose(f); return 0; }
        for (i = 0; i < len; i++) {
            unsigned v;
            if (sscanf(line + 9 + i * 2, "%2x", &v) != 1) break;
            buf[addr + i] = (unsigned char)v;
        }
        if ((int)addr < *start) *start = (int)addr;
        if ((int)(addr + len) > *end) *end = (int)(addr + len);
    }
    fclose(f);
    if (*end <= *start) return 0;
    *start &= ~127;
    *end = (*end + 127) & ~127;
    return 1;
}

static int flash_write65(bb_handle h, const unsigned char *buf, int len)
{
    return dev_write(h, buf, len);
}

static int gpa_cmd(bb_handle h, unsigned high, unsigned low, unsigned a1,
                   unsigned a2, unsigned count, const unsigned char *data,
                   int start)
{
    unsigned char r[65];
    int d;

    memset(r, 0, sizeof(r));
    r[0] = 0;
    r[1] = 3;
    r[2] = (unsigned char)high;
    r[3] = (unsigned char)low;
    r[4] = (unsigned char)a1;
    r[5] = (unsigned char)a2;
    r[6] = (unsigned char)count;
    if (a1 == 1) {
        for (d = 7; d < (int)count + 1; d++) r[d] = data[start + d - 7];
    }
    return flash_write65(h, r, 65);
}

static void menu_firmware(void)
{
    char key[16];
    char path[260];
    static unsigned char image[65792];
    int start, end;
    bb_handle h;
    char product[128];
    int gpa;
    int ok;

    screen("Firmware update");
    col(C_WARN);
    printf("  This writes the adapter bootloader.  Only use a HEX file made\n");
    printf("  for your Bliss-Box model, and keep the reset button held down\n");
    printf("  until the flash finishes.\n\n");
    col(C_DEF);
    item("1", "Gamer-Pro Advanced", "updater 0x04FB");
    item("2", "4-Play / Gamer-Pro", "updater 0x0A5F");
    item("B", "Back", "");

    if (!ask("\n  choice: ", key, sizeof(key))) return;
    if (key[0] == '1') gpa = 1;
    else if (key[0] == '2') gpa = 0;
    else return;

    if (!ask("  hex file: ", path, sizeof(path))) return;
    if (!path[0]) return;
    if (!hex_load(path, image, sizeof(image), &start, &end)) {
        col(C_ERR);
        printf("\n  Not a usable Intel HEX file (or data is too large).\n");
        col(C_DEF);
        pause_any();
        return;
    }
    printf("\n  image: %d bytes, 0x%04X - 0x%04X\n", end - start, start, end);
    if (end > 32768 - 2048) {
        col(C_ERR);
        printf("  File is larger than the safe flash area.  Use the GUI tool.\n");
        col(C_DEF);
        pause_any();
        return;
    }
    if (!ask("  Type FLASH to start: ", key, sizeof(key))) return;
    if (strcmp(key, "FLASH") != 0) return;

    if (!dev_find(gpa ? 0x04fb : 0x0a5f, &h, product, sizeof(product))) {
        col(C_ERR);
        printf("\n  Update device not found.  Hold the reset button and replug.\n");
        col(C_DEF);
        pause_any();
        return;
    }

    printf("\n  flashing...\n");
    ok = 1;
    if (gpa) {
        int marker = 0;
        ok = gpa_cmd(h, 0, 0, 3, 17, 7, image, 0);
        while (ok && start < end) {
            printf("\r  %3d%%", (int)((start - 0) * 100 / (end ? end : 1)));
            fflush(stdout);
            ok = gpa_cmd(h, start & 0xff, (start >> 8) & 0xff, 1, 0, 64, image, start);
            start += 58;
            if (!ok) break;
            ok = gpa_cmd(h, start & 0xff, (start >> 8) & 0xff, 1, 0, 64, image, start);
            start += 58;
            if (!ok) break;
            ok = gpa_cmd(h, start & 0xff, (start >> 8) & 0xff, 1, 0, 18, image, start);
            start += 12;
            if (!ok) break;
            ok = gpa_cmd(h, marker & 0xff, (marker >> 8) & 0xff, 5, 17, 7, image, 0);
            marker += 0x80;
            if (!ok) break;
            ok = gpa_cmd(h, marker & 0xff, (marker >> 8) & 0xff, 3, 17, 7, image, 0);
        }
        if (ok) {
            unsigned char r[65];
            memset(r, 0xff, sizeof(r));
            r[0] = 0;
            r[1] = 5;
            flash_write65(h, r, 65);
        }
    } else {
        while (ok && start < end) {
            unsigned char r[133];
            int d;
            printf("\r  %3d%%", (int)(start * 100 / (end ? end : 1)));
            fflush(stdout);
            memset(r, 0, sizeof(r));
            r[0] = 2;
            r[1] = (unsigned char)(start & 0xff);
            r[2] = (unsigned char)((start >> 8) & 0xff);
            for (d = 0; d < 128; d++) r[4 + d] = image[start + d];
            if (!dev_set_feature(h, r, 133)) { ok = 0; break; }
            start += 128;
            bb_sleep(2);
        }
    }
    dev_close(h);
    printf("\r        \r");
    if (ok) {
        col(C_OK);
        printf("  Flash complete.  Release the reset button, then replug.\n");
    } else {
        col(C_ERR);
        printf("  Flash stopped early.  Keep the button held and try again.\n");
    }
    col(C_DEF);
    pause_any();
}

/* ------------------------------------------------------------------ */
/* memory card probe                                                  */
/* ------------------------------------------------------------------ */

static void memcard_probe(void)
{
    unsigned char data[141];
    unsigned char reply[300];
    int len;
    char key[16];
    int frame = 0;

    screen("Memory card probe (PSX, experimental)");
    col(C_DIM);
    printf("  Uses the native transfer.  A Dual Shock adapter (4.x) and a\n");
    printf("  card in the controller are required.\n\n");
    col(C_DEF);

    if (!ask_int("  frame 0-15: ", 0, &frame)) return;
    if (frame < 0) frame = 0;
    if (frame > 15) frame = 15;

    memset(data, 0, sizeof(data));
    data[0] = 140;
    data[1] = 0x81;
    data[2] = 0x52;
    data[5] = (unsigned char)frame;
    data[6] = 0;

    if (!bb_native(data, 141, 1, reply, &len)) {
        col(C_ERR);
        printf("\n  No reply from the card.\n");
        col(C_DEF);
        pause_any();
        return;
    }
    printf("\n  %d bytes\n", reply[1]);
    hexdump(reply + 2, reply[1], 0);

    col(C_DIM);
    printf("\n  (raw frame - the GUI memory card manager is still in development)\n");
    col(C_DEF);
    (void)key;
    pause_any();
}

static void menu_memcard(void)
{
    char key[16];

    for (;;) {
        screen("Memory card");
        item("1", "Probe card", "read a frame");
        item("B", "Back", "");
        if (!ask("\n  choice: ", key, sizeof(key))) return;
        if (key[0] == '1') memcard_probe();
        else return;
    }
}

/* ------------------------------------------------------------------ */
/* raw feature report                                                 */
/* ------------------------------------------------------------------ */

static void menu_raw(void)
{
    char b[1024];

    for (;;) {
        char key[16];
        screen("Raw feature report");
        col(C_DIM);
        printf("  Report ids: 0x11 info, 0x12 command, 0x13 mapper, 0x14 LCD\n");
        printf("              0x15 pressure, 0x16 native, 0x17 eeprom, 0x18 LCD read\n\n");
        col(C_DEF);
        item("1", "Read report", "");
        item("2", "Write report", "advanced");
        item("B", "Back", "");

        if (!ask("\n  choice: ", key, sizeof(key))) return;
        if (key[0] == '1') {
            unsigned char out[300];
            int id = 0, n;
            ask_hex_int("  report id (hex, e.g. 11): ", 0x11, &id);
            n = 64;
            if (id == 0x11) n = 5;
            else if (id == 0x12) n = 8;
            else if (id == 0x13) n = 28;
            else if (id == 0x14) n = 196;
            else if (id == 0x15) n = 13;
            else if (id == 0x16) n = 256;
            else if (id == 0x17) n = 48;
            else if (id == 0x18) n = 193;
            if (id >= 0 && id <= 255 && feat_read((unsigned char)id, out, n)) {
                printf("\n");
                hexdump(out, n, 0);
            } else {
                col(C_ERR);
                printf("\n  read failed\n");
                col(C_DEF);
            }
            pause_any();
        } else if (key[0] == '2') {
            unsigned char data[300];
            int id = 0, n;
            ask_hex_int("  report id (hex): ", 0x12, &id);
            if (!ask("  bytes (hex, up to 200): ", b, sizeof(b))) return;
            n = parse_hex(b, data, 200);
            if (n <= 0) continue;
            if (id < 0 || id > 255) continue;
            {
                unsigned char r[300];
                int i;
                memset(r, 0, sizeof(r));
                r[0] = (unsigned char)id;
                for (i = 1; i <= n; i++) r[i] = data[i - 1];
                if (feat_write(r, n + 1)) {
                    col(C_OK);
                    printf("\n  written (%d bytes)\n", n + 1);
                } else {
                    col(C_ERR);
                    printf("\n  write failed\n");
                }
                col(C_DEF);
            }
            pause_any();
        } else {
            return;
        }
    }
}

/* ------------------------------------------------------------------ */
/* help                                                               */
/* ------------------------------------------------------------------ */

static void help_screen(void)
{
    screen("Help");
    printf("  Keys\n");
    printf("    number    choose a menu entry\n");
    printf("    B         back to the previous menu\n");
    printf("    Enter     keep the current value\n\n");

    printf("  Adapter support\n");
    printf("    Ports 1-4 are the four Gamer-Pro Advanced player ports\n");
    printf("    (VID 16D0, PID 0D04 - 0D07).  Some API calls need firmware\n");
    printf("    4.x; the tool tells you when an answer is missing.\n\n");

    printf("  Safety\n");
    printf("    - Save, player ID, range and mapping write EEPROM.  Flash has\n");
    printf("      a limited number of writes, so test before saving.\n");
    printf("    - Restore defaults clears every setting.\n");
    printf("    - Firmware update needs the reset button held down.\n\n");

    printf("  Command line\n");
    printf("    BlissBoxAPI_CLI.exe              start the menus\n");
    printf("    BlissBoxAPI_CLI.exe --port 2     start on player port 2\n");
    printf("    BlissBoxAPI_CLI.exe --diag       list devices and adapter info\n");
    printf("    BlissBoxAPI_CLI.exe --no-color   plain text output\n");
    printf("    BlissBoxAPI_CLI.exe --help       this text\n\n");
    pause_any();
}

/* ------------------------------------------------------------------ */
/* main                                                               */
/* ------------------------------------------------------------------ */

static int select_port(void)
{
    int found[5];
    int n = 0;
    int i;
    char b[32];

    cls();
    rule();
    col(C_HDR);
    printf("  Bliss-Box API CLI");
    col(C_DIM);
    printf("   looking for adapters\n");
    col(C_DEF);
    rule();
    col(C_KEY);
    printf("  Adapter scan\n\n");
    col(C_DEF);
    printf("  Scanning player ports 1-4...\n\n");
    for (i = 1; i <= 4; i++) {
        if (bb_open(i)) {
            found[n++] = i;
            col(C_OK);
            printf("  port %d", i);
            col(C_DEF);
            printf("  %s\n", g_dev.product[0] ? g_dev.product : "Bliss-Box adapter");
        }
    }
    bb_close();

    if (n == 0) {
        col(C_WARN);
        printf("\n  No adapter found on ports 1-4.\n\n");
        col(C_DEF);
        printf("  - check the USB cable and the adapter power\n");
        printf("  - close any other API / Device Buddy session using it\n");
        printf("  - Bliss-Box data ports appear as HID devices (VID 16D0)\n\n");
        list_devices();
        printf("\n  [R] rescan    [Q] quit\n");
        if (!ask("\n  choice: ", b, sizeof(b))) return 0;
        if (b[0] == 'r' || b[0] == 'R') return -1;
        return 0;
    }

    if (n == 1) {
        if (!bb_open(found[0])) return 0;
        bb_refresh();
        return 1;
    }

    printf("\n  Which port? ");
    if (!ask("", b, sizeof(b))) return 0;
    printf("\n");
    i = atoi(b);
    if (i < 1 || i > 4) return 0;
    if (!bb_open(i)) return 0;
    bb_refresh();
    return 1;
}

static void main_menu(void)
{
    for (;;) {
        char key[16];

        bb_refresh();
        screen("Main menu");
        item("1", "Status monitor", "live controller / pressure view");
        item("2", "Adapter info", "");
        item("3", "Modes", "hotswap, UDLR, combos, autopause");
        item("4", "Rumble test", "");
        item("5", "Stick range", "N64 / GC / Wii / Atari");
        item("6", "Button mapping", "");
        item("7", "Talk to controller", "native commands");
        item("8", "Pressure", "live bars, HID analog selection");
        item("9", "EEPROM", "dump and decode");
        item("10", "VMU LCD", "Dreamcast screen image");
        item("11", "Player ID", "");
        item("12", "Save / defaults / reset", "");
        item("13", "Firmware update", "hex file");
        item("14", "Memory card", "PSX probe");
        item("15", "Raw feature report", "advanced");
        item("16", "Change port / select adapter", "");
        item("17", "Advanced", "turbo, latency, alt map");
        item("H", "Help", "");
        item("0", "Exit", "");

        if (!ask("\n  choice: ", key, sizeof(key))) return;
        if (key[0] == 0) continue;

        if (key[0] == 'h' || key[0] == 'H') {
            help_screen();
            continue;
        }

        switch (atoi(key)) {
            case 1:  menu_status();        break;
            case 2:  menu_info();          break;
            case 3:  menu_modes();         break;
            case 4:  menu_rumble();        break;
            case 5:  menu_range();         break;
            case 6:  menu_mapper();        break;
            case 7:  menu_talk();          break;
            case 8:  menu_pressure();      break;
            case 9:  menu_eeprom();        break;
            case 10: menu_lcd();           break;
            case 11: menu_player();        break;
            case 12: menu_maintenance();   break;
            case 13: menu_firmware();      break;
            case 14: menu_memcard();       break;
            case 15: menu_raw();           break;
            case 17: menu_advanced();      break;
            case 16: {
                int r = select_port();
                if (r == 0) return;
                if (r == -1) return;
                break;
            }
            case 0:
                return;
            default:
                break;
        }
    }
}

static void diag(void)
{
    int i;
    int any = 0;

    printf("Bliss-Box API CLI diagnostics\n\n");
    printf("HID devices with VID %04X:\n", BB_VID);
    list_devices();

    printf("\nPlayer ports:\n");
    for (i = 1; i <= 4; i++) {
        if (bb_open(i)) {
            any = 1;
            printf("  port %d: %s\n", i, g_dev.product);
            if (bb_refresh()) {
                char modes[80];
                mode_text(g_info.modes, modes, sizeof(modes));
                printf("    controller %d (%s), firmware %d.%d, player %d\n",
                       g_info.controller, controller_name(g_info.controller),
                       g_info.major, g_info.minor,
                       g_info.player >= 3 ? g_info.player - 3 : g_info.player);
                printf("    modes 0x%02X (%s)\n", g_info.modes, modes);
            } else {
                printf("    no answer to the info request\n");
            }
            bb_close();
        }
    }
    if (!any) printf("  none found\n");
}

int main(int argc, char **argv)
{
    int i;
    int want_port = 0;
    int do_diag = 0;
    int no_color = 0;

    memset(&g_dev, 0, sizeof(g_dev));
    g_dev.h = BB_BAD_HANDLE;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--no-color") == 0) no_color = 1;
        else if (strcmp(argv[i], "--diag") == 0) do_diag = 1;
        else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) want_port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            printf("Bliss-Box API CLI\n");
            printf("  --port N     start on player port N (1-4)\n");
            printf("  --diag       list devices and adapter info, then exit\n");
            printf("  --no-color   plain text\n");
            printf("  --help       this text\n");
            printf("  With no switch the menu starts and finds the adapter.\n");
            return 0;
        }
    }

    con_init();
    if (no_color) g_color = 0;

    if (do_diag) {
        diag();
        return 0;
    }

    if (want_port >= 1 && want_port <= 4) {
        if (!bb_open(want_port)) {
            screen("Adapter");
            col(C_ERR);
            printf("  Port %d is not connected.\n\n", want_port);
            col(C_DEF);
            list_devices();
            pause_any();
            return 1;
        }
        bb_refresh();
    } else {
        int r;
        for (;;) {
            r = select_port();
            if (r != -1) break;
        }
        if (!r) {
            return 0;
        }
    }

    main_menu();
    bb_close();
    cls();
    return 0;
}
