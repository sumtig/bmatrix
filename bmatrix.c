/*
 * bmatrix.c — a "matrix rain" screensaver for Linux terminals.
 *
 * Classic green raining letters with smooth fading trails, white heads,
 * a brightness ramp, and per-cell characters that stay fixed while they
 * fade. Cells are drawn row-by-row in runs, so only changed cells are
 * written to the terminal, keeping it fast and flicker-free even on large
 * windows.
 *
 * It is a pure animation: launch it, watch it, press Ctrl-C to quit.
 * The terminal is restored (cursor shown, colors reset) when it exits.
 * The last frame is left on screen (the screen is not cleared on exit).
 *
 * Usage:
 *   bmatrix                     default green rain
 *   bmatrix -s 2.0              twice as fast (0.1 - 10.0)
 *   bmatrix -r                  rainbow colors (each row a fixed hue)
 *   bmatrix -c <color>          fixed droplet color: red blue white yellow cyan
 *                               magenta lime black green (default green)
 *   bmatrix -j                  japanese katakana characters
 *   bmatrix -b                  braille dot patterns
 *   bmatrix -d <value>          drop density, 0.1 - 5.0 (default 1.0)
 *   bmatrix -S                  screensaver mode: exits on the first keystroke
 *   bmatrix -v                  print version and exit
 *   bmatrix -h                  show this help and exit
 *
 * -c and -r are mutually exclusive.
 * Japanese (-j) and braille (-b) are mutually exclusive.
 *
 * Known issues:
 *  - Terminal resize (SIGWINCH) is handled by reinitializing the effect,
 *    which causes a brief flash. This is unavoidable without complex
 *    buffer remapping.
 *  - Japanese (-j) characters are double-width; on some terminals they
 *    may appear to scroll or stutter when trails fade.
 *
 * On exit the terminal settings are restored (cursor, colors, termios),
 * but the last frame is left visible on screen.
 */
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define BMATRIX_VERSION "1.2.0"

#define DEFAULT_BASE_FPS 20     /* frames per second at speed 1.0      */
#define MIN_SPEED        0.1f
#define MAX_SPEED        10.0f
#define MIN_INTERVAL_MS  10     /* never render faster than 100 fps    */
#define DECAY_NUM        85     /* brightness multiplier per frame     */
#define DECAY_DEN        100
#define MIN_BRIGHT       6      /* below this, a cell is considered dead */
#define NUMBER_BRIGHT    50     /* frozen brightness for permanent numbers */
#define MIN_DENSITY      0.1f
#define MAX_DENSITY      5.0f

/* ------------------------------------------------------------------ */
/* Character ladders (dim to bright)                                 */
/* ------------------------------------------------------------------ */

/* Normal (latin) ladder. */
static const char *LADDER_NORMAL =
    "0123456789"
    "abcdefghijklmnopqrstuvwxyz"
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
    "!#$%&*+=;?@";

/* Japanese katakana ladder (UTF-8). Dim-to-bright ordering is
 * arbitrary; the brightness ramp still picks an index into it. */
static const char *LADDER_KATAKANA =
    "\xE3\x82\xA2\xE3\x82\xA4\xE3\x82\xA6\xE3\x82\xA8\xE3\x82\xAA"
    "\xE3\x82\xAB\xE3\x82\xAD\xE3\x82\xAF\xE3\x82\xB1\xE3\x82\xB3"
    "\xE3\x82\xB5\xE3\x82\xB7\xE3\x82\xB9\xE3\x82\xBB\xE3\x82\xBD"
    "\xE3\x82\xBF\xE3\x82\xC1\xE3\x82\xC3\xE3\x82\xC5\xE3\x82\xC7"
    "\xE3\x82\xC9\xE3\x82\xCB\xE3\x82\xCD\xE3\x82\xCF\xE3\x82\xD1"
    "\xE3\x82\xD3\xE3\x82\xD5\xE3\x82\xD7\xE3\x82\xD9\xE3\x82\xDB"
    "\xE3\x82\xDD\xE3\x82\xDF\xE3\x82\xE1\xE3\x82\xE3\xE3\x82\xE5"
    "\xE3\x82\xE7\xE3\x82\xE9\xE3\x82\xEB\xE3\x82\xED\xE3\x82\xEF"
    "\xE3\x82\xF2\xE3\x82\xF3\xE3\x82\xF4\xE3\x83\x81\xE3\x83\x83"
    "\xE3\x83\x85\xE3\x83\x87\xE3\x83\x89\xE3\x83\x8B\xE3\x83\x8D"
    "\xE3\x83\x8F\xE3\x83\x91\xE3\x83\x93\xE3\x83\x95\xE3\x83\x97"
    "\xE3\x83\x99\xE3\x83\x9B\xE3\x83\x9D\xE3\x83\x9F\xE3\x83\xA1"
    "\xE3\x83\xA3\xE3\x83\xA5\xE3\x83\xA7\xE3\x83\xA9\xE3\x83\xAB"
    "\xE3\x83\xAD\xE3\x83\xAF\xE3\x83\xB1\xE3\x83\xB2\xE3\x83\xB3";


/* ------------------------------------------------------------------ */
/* Global options                                                     */
/* ------------------------------------------------------------------ */

typedef enum {
    COLOR_GREEN = 0,
    COLOR_RED,
    COLOR_BLUE,
    COLOR_WHITE,
    COLOR_YELLOW,
    COLOR_CYAN,
    COLOR_MAGENTA,
    COLOR_LIME,
    COLOR_BLACK,
} color_t;

static bool g_rainbow   = false;
static bool g_numbers   = false;
static bool g_japanese  = false;
static bool g_braille   = false;
static bool g_lambda    = false;
static bool g_async     = false;   /* asynchronous per-column speeds */
static bool g_screensaver = false;
static color_t  g_color = COLOR_GREEN;
static float    g_density = 1.0f;   /* spawn probability multiplier */

/* Last color we emitted, so we only write an SGR escape when the color
 * actually changes between consecutive rendered cells. */
static int cur_r = -1, cur_g = -1, cur_b = -1;

/* Terminal resize flag: set by SIGWINCH handler, checked in main loop. */
static volatile sig_atomic_t g_resize = 0;

/* ------------------------------------------------------------------ */
/* Tiny helpers                                                       */
/* ------------------------------------------------------------------ */

static uint32_t rng_state = 0x12345678u;
static void rng_init(void)
{
    rng_state = 0x9e3779b9u ^ (uint32_t)time(NULL);
    if (rng_state == 0)
        rng_state = 1;
}

static uint32_t rng_next(void)
{
    uint32_t x = rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return rng_state = x;
}

static int rng_int(int n)
{
    return (int)(rng_next() % (uint32_t)n);
}

static float rng_float(void)
{
    return (float)rng_next() / (float)UINT32_MAX;
}

static void out_str(const char *s)
{
    fputs(s, stdout);
}

static void out_len(const char *s, size_t n)
{
    fwrite(s, 1, n, stdout);
}

static void out_esc(const char *s)
{
    out_len(s, strlen(s));
}

static void move_cursor(int row, int col) /* 1-based */
{
    char buf[64];
    snprintf(buf, sizeof buf, "\x1b[%d;%dH", row, col);
    out_esc(buf);
}

static void hide_cursor(void)
{
    out_esc("\x1b[?25l");
}

static void show_cursor(void)
{
    out_esc("\x1b[?25h");
}

static void reset_sgr(void)
{
    out_esc("\x1b[0m");
}

static void clear_screen(void)
{
    out_esc("\x1b[2J");
    move_cursor(1, 1);
}

static void print_help(const char *prog)
{
    printf("bmatrix - matrix rain terminal effect\n");
    printf("\n");
    printf("Usage: %s [-s|--speed <value>] [-r|--rainbow] [-c|--color <name>]\n", prog);
    printf("       %s [-j|--japanese] [-b|--braille] [-l|--lambda] [-a|--async] [-d|--density <value>]\n", prog);
    printf("       %s [-S|--screensaver] [-v|--version] [-h|--help]\n", prog);
    printf("\n");
    printf("  -s, --speed <value>   animation speed, 0.1 - 10.0 (default 1.0)\n");
    printf("  -r, --rainbow         rainbow colors instead of green\n");
    printf("  -c, --color <name>    fixed droplet color: red blue white yellow cyan\n");
    printf("                        magenta lime black green (default green)\n");
    printf("  -j, --japanese        japanese katakana characters\n");
    printf("  -b, --braille         braille dot-matrix characters\n");
    printf("  -l, --lambda          lambda mode: every character becomes λ\n");
    printf("  -a, --async           asynchronous scrolling: each column moves at its\n");
    printf("                        own random speed\n");
    printf("  -d, --density <value> drop density, 0.1 - 5.0 (default 1.0)\n");
    printf("  -S, --screensaver     exits on the first keystroke\n");
    printf("  -v, --version         print version and exit\n");
    printf("  -h, --help            show this help and exit\n");
    printf("\n");
    printf("-c and -r are mutually exclusive.\n");
    printf("-j and -b are mutually exclusive.\n");
    printf("-l cannot be combined with -j or -b.\n");
    printf("\n");
    printf("Press Ctrl-C to quit. Terminal settings are restored on exit;\n");
    printf("the last frame is left visible on screen.\n");
}

/* ------------------------------------------------------------------ */
/* Screen state                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
    int w, h;
    unsigned char *bright;   /* per-cell brightness 0..255            */
    unsigned char *last;     /* brightness last rendered (0 = none)   */
    char *glyph;             /* flat array: glyph[idx*4 .. idx*4+3]   */
    int *head_row;           /* current drop head row, -1 if idle     */
    float *speed;            /* per-column drop speed (cells/tick)    */
    float *acc;              /* per-column sub-cell movement acc.     */
} Screen;

static Screen scr;
static size_t ladder_len;
static const char *ladder;  /* pointer into one of the LADDER_* arrays */

/* ------------------------------------------------------------------ */
/* Color helpers                                                      */
/* ------------------------------------------------------------------ */

/* Convert HSV (h in 0..1, s/v in 0..1) to 8-bit RGB. */
static void hsv_to_rgb(float h, float s, float v, unsigned *r, unsigned *g, unsigned *b)
{
    int i = (int)(h * 6.0f);
    float f = h * 6.0f - i;
    float p = v * (1.0f - s);
    float q = v * (1.0f - f * s);
    float t = v * (1.0f - (1.0f - f) * s);
    float rf, gf, bf;
    switch (i % 6) {
        case 0: rf = v; gf = t; bf = p; break;
        case 1: rf = q; gf = v; bf = p; break;
        case 2: rf = p; gf = v; bf = t; break;
        case 3: rf = p; gf = q; bf = v; break;
        case 4: rf = t; gf = p; bf = v; break;
        default: rf = v; gf = p; bf = q; break;
    }
    *r = (unsigned)(rf * 255.0f);
    *g = (unsigned)(gf * 255.0f);
    *b = (unsigned)(bf * 255.0f);
}

/* Base RGB for each fixed color. */
static void color_base(color_t c, unsigned *r, unsigned *g, unsigned *b)
{
    switch (c) {
        case COLOR_RED:    *r = 255; *g = 0;   *b = 0;   break;
        case COLOR_BLUE:   *r = 0;   *g = 0;   *b = 255; break;
        case COLOR_WHITE:  *r = 255; *g = 255; *b = 255; break;
        case COLOR_YELLOW: *r = 255; *g = 255; *b = 0;   break;
        case COLOR_CYAN:   *r = 0;   *g = 255; *b = 255; break;
        case COLOR_MAGENTA:*r = 255; *g = 0;   *b = 255; break;
        case COLOR_LIME:   *r = 0;   *g = 255; *b = 0;   break;
        case COLOR_BLACK:  *r = 20;  *g = 20;  *b = 20;  break; /* dark gray */
        case COLOR_GREEN:  *r = 0;   *g = 220; *b = 90;  break;
        default:           *r = 0;   *g = 220; *b = 90;  break;
    }
}

/* Emit an SGR color for a cell. Heads are full brightness; trails are
 * the same hue dimmed by brightness. In rainbow mode each row is a
 * fixed rainbow shade. */
static void emit_color(int row, unsigned brightness)
{
    unsigned r, g, b;
    if (brightness > 220) {
        r = 255; g = 255; b = 255; /* white head */
    } else if (g_rainbow) {
        /* Each row gets a fixed rainbow shade. */
        float hue = (float)row * 0.03f;
        while (hue >= 1.0f) hue -= 1.0f;
        while (hue < 0.0f) hue += 1.0f;
        float val = (float)brightness / 255.0f;
        hsv_to_rgb(hue, 1.0f, val, &r, &g, &b);
    } else if (g_color != COLOR_GREEN) {
        unsigned br, bg, bb;
        color_base(g_color, &br, &bg, &bb);
        r = br * brightness / 255;
        g = bg * brightness / 255;
        b = bb * brightness / 255;
    } else {
        r = brightness * 100u / 255u;
        g = brightness * 220u / 255u;
        b = brightness * 90u / 255u;
    }
    if (r != (unsigned)cur_r || g != (unsigned)cur_g || b != (unsigned)cur_b) {
        char buf[64];
        snprintf(buf, sizeof buf, "\x1b[38;2;%u;%u;%um", r, g, b);
        out_esc(buf);
        cur_r = (int)r;
        cur_g = (int)g;
        cur_b = (int)b;
    }
}

/* ------------------------------------------------------------------ */
/* Screen init / resize                                               */
/* ------------------------------------------------------------------ */

static void screen_free(void)
{
    free(scr.bright);
    free(scr.last);
    free(scr.glyph);
    free(scr.head_row);
    free(scr.speed);
    free(scr.acc);
    scr.bright = NULL;
    scr.last = NULL;
    scr.glyph = NULL;
    scr.head_row = NULL;
    scr.speed = NULL;
    scr.acc = NULL;
}

static void screen_init(int w, int h)
{
    screen_free();

    memset(&scr, 0, sizeof scr);
    scr.w = w;
    scr.h = h;

    size_t n = (size_t)w * (size_t)h;
    scr.bright = calloc(n, sizeof *scr.bright);
    scr.last = calloc(n, sizeof *scr.last);
    scr.glyph = calloc(n * 4, sizeof *scr.glyph);
    scr.head_row = calloc(w, sizeof *scr.head_row);
    scr.speed = calloc(w, sizeof *scr.speed);
    scr.acc = calloc(w, sizeof *scr.acc);

    /* Everything starts dead. No drops at startup — they appear one at a
     * time, randomly, as the ticks go by (no whole-row barrage). */
    for (size_t i = 0; i < n; i++) {
        scr.bright[i] = 0;
        scr.last[i] = 0;
        scr.glyph[i * 4] = ' ';
        scr.glyph[i * 4 + 1] = '\0';
    }
    for (int c = 0; c < w; c++) {
        scr.head_row[c] = -1;
        /* With async mode (-a), each column gets its own random speed.
         * Without it, every column moves at exactly 1 cell per tick. */
        if (g_async) {
            scr.speed[c] = 0.5f + rng_float() * 1.5f; /* 0.5 - 2.0 */
        } else {
            scr.speed[c] = 1.0f;
        }
        scr.acc[c] = 0.0f;
    }

    ladder = g_japanese ? LADDER_KATAKANA : LADDER_NORMAL;
}

/* ------------------------------------------------------------------ */
/* Drop logic                                                         */
/* ------------------------------------------------------------------ */

/* Write a new drop head into a cell: bright, random bright glyph that
 * will stay in the cell while the cell fades. */
static void mark_cell(int row, int col)
{
    size_t idx = (size_t)row * (size_t)scr.w + (size_t)col;
    size_t gidx = idx * 4;
    scr.bright[idx] = 255;

    if (g_lambda) {
        /* Lambda mode: every character becomes λ (U+03BB, UTF-8 CE BB). */
        scr.glyph[gidx]     = 0xCE;
        scr.glyph[gidx + 1] = 0xBB;
        scr.glyph[gidx + 2] = '\0';
    } else if (!g_japanese && !g_braille) {
        size_t li = ladder_len / 2 + (size_t)rng_int((int)(ladder_len - ladder_len / 2));
        scr.glyph[gidx] = ladder[li];
        scr.glyph[gidx + 1] = '\0';
    } else if (g_braille) {
        size_t li = ladder_len / 2 + (size_t)rng_int((int)(ladder_len - ladder_len / 2));
        /* Braille patterns U+2800–U+28FF, UTF-8: E2 A[0-3] XX. */
        uint16_t cp = 0x2800 + (uint16_t)li;
        scr.glyph[gidx]     = 0xE2;
        scr.glyph[gidx + 1] = (unsigned char)(0x80 | ((cp >> 6) & 0x3F));
        scr.glyph[gidx + 2] = (unsigned char)(0x80 | (cp & 0x3F));
        scr.glyph[gidx + 3] = '\0';
    } else {
        size_t li = ladder_len / 2 + (size_t)rng_int((int)(ladder_len - ladder_len / 2));
        memcpy(scr.glyph + gidx, &ladder[li * 3], 3);
        scr.glyph[gidx + 3] = '\0';
    }
}

/* Advance every column's drop head by exactly one cell and age the
 * trails one step. Characters never change; only brightness fades. */
static void advance_tick(void)
{
    /* Age existing trails first, then drop the new heads on top so a
     * head renders at full brightness for at least one frame. */
    for (size_t i = 0; i < (size_t)scr.w * (size_t)scr.h; i++) {
        if (scr.bright[i] > 0) {
            /* Permanent numbers never decay further. */
            if (scr.bright[i] == NUMBER_BRIGHT)
                continue;
            scr.bright[i] = (unsigned char)((scr.bright[i] * DECAY_NUM) / DECAY_DEN);
            if (scr.bright[i] < MIN_BRIGHT) {
                if (g_numbers) {
                    /* Turn the faded cell into a permanent dim number. */
                    scr.bright[i] = NUMBER_BRIGHT;
                    const char *d = "0123456789";
                    scr.glyph[i * 4] = d[rng_int(10)];
                    scr.glyph[i * 4 + 1] = '\0';
                } else {
                    scr.bright[i] = 0;
                }
            }
        }
    }

    for (int c = 0; c < scr.w; c++) {
        if (scr.head_row[c] < 0)
            continue;
        /* Advance the head by speed cells per tick, using the
         * accumulator for sub-cell precision. */
        scr.acc[c] += scr.speed[c];
        while (scr.acc[c] >= 1.0f) {
            mark_cell(scr.head_row[c], c);
            scr.head_row[c]++;
            scr.acc[c] -= 1.0f;
            if (scr.head_row[c] >= scr.h) {
                scr.head_row[c] = -1;
                break;
            }
        }
    }

    /* Randomize each spawn: every tick, try to spawn a handful of new
     * droplets at random idle lanes. Each spawn is independent, so drops
     * appear one at a time across the screen instead of a whole row at
     * once. Attempts scale with width and density. */
    int attempts = (int)((float)scr.w * g_density / 12.0f) + 1;
    if (attempts < 1) attempts = 1;
    if (attempts > 12) attempts = 12;
    float chance = 55.0f * g_density;
    if (chance > 95.0f) chance = 95.0f;
    for (int a = 0; a < attempts; a++) {
        int lane = rng_int(scr.w);
        if (scr.head_row[lane] < 0 && rng_int(100) < (int)chance)
            scr.head_row[lane] = 0;
    }
}

/* ------------------------------------------------------------------ */
/* Rendering                                                          */
/* ------------------------------------------------------------------ */

/* Render every cell whose brightness changed since the last frame.
 *
 * Cells are written row by row; a run of changed cells is emitted after a
 * single cursor move, and the color escape is only emitted when the color
 * actually changes between consecutive cells.  This keeps the amount of
 * terminal output small (no per-cell cursor moves), which avoids both the
 * lag and the flicker of naive implementations. */
static void emit_run(int row, int c0, int c1)
{
    move_cursor(row + 1, c0 + 1);
    for (int c = c0; c < c1; c++) {
        size_t idx = (size_t)row * (size_t)scr.w + (size_t)c;
        unsigned bright = scr.bright[idx];
        emit_color(row, bright);
        if (bright == 0) {
            if (g_japanese)
                out_len("  ", 2); /* CJK chars are double-width; clear both cols */
            else
                out_len(" ", 1);
        } else
            out_str(scr.glyph + idx * 4);
        scr.last[idx] = (unsigned char)bright;
    }
}

static void render(void)
{
    for (int row = 0; row < scr.h; row++) {
        int c0 = -1;
        for (int c = 0; c <= scr.w; c++) {
            bool changed = (c < scr.w) &&
                           scr.bright[(size_t)row * (size_t)scr.w + (size_t)c] !=
                           scr.last[(size_t)row * (size_t)scr.w + (size_t)c];
            if (changed && c0 < 0)
                c0 = c;
            if ((!changed || c == scr.w) && c0 >= 0) {
                emit_run(row, c0, c);
                c0 = -1;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Terminal setup / restore                                           */
/* ------------------------------------------------------------------ */

static struct termios saved_termios;
static bool termios_saved = false;

static void prepare_terminal(void)
{
    struct termios t;
    if (tcgetattr(STDIN_FILENO, &t) == 0) {
        saved_termios = t;
        termios_saved = true;
        t.c_lflag &= ~(tcflag_t)(ECHO | ICANON);
        t.c_cc[VMIN] = 0;
        t.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSANOW, &t);
    }
}

/* Put everything back exactly as we found it.
 * We do NOT clear the screen here so the terminal is left in its
 * normal state without erasing whatever was on screen. */
static void restore_terminal(void)
{
    show_cursor();
    reset_sgr();

    if (termios_saved) {
        tcsetattr(STDIN_FILENO, TCSANOW, &saved_termios);
        termios_saved = false;
    }

    /* Drain any input typed while echo was off, without blocking, so the
     * shell doesn't suddenly execute it after we exit. */
    char junk[512];
    struct pollfd pfd;
    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;
    pfd.revents = 0;
    while (poll(&pfd, 1, 0) > 0) {
        ssize_t n = read(STDIN_FILENO, junk, sizeof junk);
        if (n <= 0)
            break;
    }
}

/* Check whether any key has been pressed (used by screensaver mode). */
static bool key_pending(void)
{
    struct pollfd pfd;
    pfd.fd = STDIN_FILENO;
    pfd.events = POLLIN;
    pfd.revents = 0;
    if (poll(&pfd, 1, 0) <= 0)
        return false;
    char junk[16];
    return read(STDIN_FILENO, junk, sizeof junk) > 0;
}

/* ------------------------------------------------------------------ */
/* Signal handlers                                                    */
/* ------------------------------------------------------------------ */

static volatile sig_atomic_t g_quit = 0;

static void on_signal(int sig)
{
    (void)sig;
    g_quit = 1;
}

static void on_resize(int sig)
{
    (void)sig;
    g_resize = 1;
}

/* ------------------------------------------------------------------ */
/* Main loop                                                          */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv)
{
    float speed = 1.0f;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            print_help(argv[0]);
            return 0;
        }
        if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--version") == 0) {
            printf("bmatrix %s\n", BMATRIX_VERSION);
            return 0;
        }
        if (strcmp(argv[i], "-r") == 0 || strcmp(argv[i], "--rainbow") == 0) {
            g_rainbow = true;
        } else if (strcmp(argv[i], "-n") == 0 || strcmp(argv[i], "--numbers") == 0) {
            g_numbers = true;
        } else if (strcmp(argv[i], "-j") == 0 || strcmp(argv[i], "--japanese") == 0) {
            g_japanese = true;
        } else if (strcmp(argv[i], "-b") == 0 || strcmp(argv[i], "--braille") == 0) {
            g_braille = true;
        } else if (strcmp(argv[i], "-l") == 0 || strcmp(argv[i], "--lambda") == 0) {
            g_lambda = true;
        } else if (strcmp(argv[i], "-a") == 0 || strcmp(argv[i], "--async") == 0) {
            g_async = true;
        } else if (strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "--speed") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "bmatrix: %s requires a value\n", argv[i]);
                return 1;
            }
            char *end = NULL;
            speed = strtof(argv[++i], &end);
            if (end == NULL || *end != '\0' || speed < MIN_SPEED || speed > MAX_SPEED) {
                fprintf(stderr, "bmatrix: bad speed value '%s' (use 0.1 - 10.0)\n", argv[i]);
                return 1;
            }
        } else if (strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--density") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "bmatrix: %s requires a value\n", argv[i]);
                return 1;
            }
            char *end = NULL;
            g_density = strtof(argv[++i], &end);
            if (end == NULL || *end != '\0' || g_density < MIN_DENSITY || g_density > MAX_DENSITY) {
                fprintf(stderr, "bmatrix: bad density value '%s' (use 0.1 - 5.0)\n", argv[i]);
                return 1;
            }
        } else if (strcmp(argv[i], "-S") == 0 || strcmp(argv[i], "--screensaver") == 0) {
            g_screensaver = true;
        } else if (strcmp(argv[i], "-c") == 0 || strcmp(argv[i], "--color") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "bmatrix: %s requires a value\n", argv[i]);
                return 1;
            }
            const char *name = argv[++i];
            if (strcasecmp(name, "green") == 0)
                g_color = COLOR_GREEN;
            else if (strcasecmp(name, "red") == 0)
                g_color = COLOR_RED;
            else if (strcasecmp(name, "blue") == 0)
                g_color = COLOR_BLUE;
            else if (strcasecmp(name, "white") == 0)
                g_color = COLOR_WHITE;
            else if (strcasecmp(name, "yellow") == 0)
                g_color = COLOR_YELLOW;
            else if (strcasecmp(name, "cyan") == 0)
                g_color = COLOR_CYAN;
            else if (strcasecmp(name, "magenta") == 0)
                g_color = COLOR_MAGENTA;
            else if (strcasecmp(name, "lime") == 0)
                g_color = COLOR_LIME;
            else if (strcasecmp(name, "black") == 0)
                g_color = COLOR_BLACK;
            else {
                fprintf(stderr, "bmatrix: bad color '%s'\n", name);
                fprintf(stderr, "Try '%s -h' for help.\n", argv[0]);
                return 1;
            }
        } else {
            fprintf(stderr, "bmatrix: unknown argument '%s'\nTry '%s -h' for help.\n",
                    argv[i], argv[0]);
            return 1;
        }
    }

    if (g_rainbow && g_color != COLOR_GREEN) {
        fprintf(stderr, "bmatrix: -c and -r are mutually exclusive\n");
        return 1;
    }
    if (g_japanese && g_braille) {
        fprintf(stderr, "bmatrix: -j and -b are mutually exclusive\n");
        return 1;
    }
    if (g_lambda && (g_japanese || g_braille)) {
        fprintf(stderr, "bmatrix: -l cannot be combined with -j or -b\n");
        return 1;
    }

    signal(SIGPIPE, SIG_IGN);
    {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = on_signal;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGINT, &sa, NULL);
        sigaction(SIGTERM, &sa, NULL);
        sigaction(SIGHUP, &sa, NULL);
    }
    {
        struct sigaction sa;
        memset(&sa, 0, sizeof sa);
        sa.sa_handler = on_resize;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGWINCH, &sa, NULL);
    }

    rng_init();
    ladder_len = g_japanese
        ? strlen(LADDER_KATAKANA) / 3
        : g_braille ? 256
        : strlen(LADDER_NORMAL);

    /* Terminal size. */
    struct winsize ws;
    int w = 80, h = 24;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        w = (int)ws.ws_col;
        h = (int)ws.ws_row;
    }
    if (w < 10)
        w = 10;
    if (h < 5)
        h = 5;
    screen_init(w, h);

    setvbuf(stdout, NULL, _IONBF, 0);
    hide_cursor();
    clear_screen();
    prepare_terminal();

    double interval_ms = 1000.0 / ((double)DEFAULT_BASE_FPS * (double)speed);
    if (interval_ms < MIN_INTERVAL_MS)
        interval_ms = MIN_INTERVAL_MS;

    for (;;) {
        if (g_quit)
            break;

        /* Handle terminal resize. */
        if (g_resize) {
            g_resize = 0;
            struct winsize nws;
            int nw = scr.w, nh = scr.h;
            if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &nws) == 0 && nws.ws_col > 0 && nws.ws_row > 0) {
                nw = (int)nws.ws_col;
                nh = (int)nws.ws_row;
            }
            if (nw < 10) nw = 10;
            if (nh < 5) nh = 5;
            if (nw != scr.w || nh != scr.h) {
                clear_screen();
                screen_init(nw, nh);
            }
        }

        advance_tick();
        render();
        if (g_quit)
            break;

        /* Screensaver mode: exit on first keystroke. */
        if (g_screensaver && key_pending()) {
            g_quit = 1;
            break;
        }

        struct timespec req, rem;
        req.tv_sec = (time_t)(interval_ms / 1000.0);
        req.tv_nsec = (long)((interval_ms - req.tv_sec * 1000.0) * 1e6);
        while (nanosleep(&req, &rem) == -1 && errno == EINTR && !g_quit)
            req = rem;
    }

    /* Everything back to normal. */
    restore_terminal();
    return 0;
}
