/*
 * feather_gui.c - Feather Linux 0.1 framebuffer desktop
 *
 * A self-contained "GUI" for the framebuffer: no X11, no Wayland, no libraries
 * besides libc. Draws a desktop with a top bar, a dock, a clock, a file viewer,
 * a system info window and a real terminal window (pty + built-in VT parser).
 *
 * Input : /dev/input/eventX (evdev keyboard) + /dev/input/mice (PS/2 mouse)
 * Output: /dev/fb0 (32 bpp linear framebuffer), console switched to KD_GRAPHICS
 *
 * Keyboard: F1 Terminal  F2 Clock  F3 Files  F4 System  F10 Exit GUI
 *           Esc exits GUI (when focus is not the terminal), or sends ESC to the
 *           terminal. Closing the GUI restores the text console.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "font8x16.h"

/* ------------------------------------------------------------------ colors */
#define C_BG0      0x0b1a28u
#define C_BG1      0x16323fu
#define C_BG2      0x244e5au
#define C_BAR      0x0d141bu
#define C_BARLINE  0x28414eu
#define C_ACCENT   0x8fe3d0u
#define C_TEXT     0xd7e0e8u
#define C_DIM      0x6b8494u
#define C_WINBG    0x0f151bu
#define C_SHADOW   0x05080bu
#define C_TITLE    0x1f6f78u
#define C_TITLE2   0x2a3644u
#define C_EDGE     0x060a0eu
#define C_SEL      0x1f4a52u
#define C_CLOSE    0xb8433fu

/* --------------------------------------------------------------- framebuffer */
static int W = 1024, H = 768;
static uint32_t *back;
static uint32_t *fbmem;
static int fb_stride;
static struct fb_var_screeninfo vinfo;
static struct fb_fix_screeninfo finfo;
static int clip_x0, clip_y0, clip_x1, clip_y1;
static int quit_flag;
static int dirty = 1;
static int tty_fd = -1;
static struct termios save_termios;
static int kbd_fd = -1, mouse_fd = -1;

static void clip_reset(void) { clip_x0 = 0; clip_y0 = 0; clip_x1 = W; clip_y1 = H; }
static void clip_set(int x, int y, int w, int h)
{
    clip_x0 = x; clip_y0 = y; clip_x1 = x + w; clip_y1 = y + h;
}

static void fill_rect(int x, int y, int w, int h, uint32_t c)
{
    int xa = x < clip_x0 ? clip_x0 : x;
    int ya = y < clip_y0 ? clip_y0 : y;
    int xb = x + w; if (xb > clip_x1) xb = clip_x1;
    int yb = y + h; if (yb > clip_y1) yb = clip_y1;
    if (xa >= xb || ya >= yb) return;
    for (int yy = ya; yy < yb; yy++) {
        uint32_t *row = back + (size_t)yy * W;
        for (int xx = xa; xx < xb; xx++) row[xx] = c;
    }
}

static void frame_rect(int x, int y, int w, int h, uint32_t c)
{
    fill_rect(x, y, w, 1, c);
    fill_rect(x, y + h - 1, w, 1, c);
    fill_rect(x, y, 1, h, c);
    fill_rect(x + w - 1, y, 1, h, c);
}

static void draw_text_scaled(int x, int y, const char *s, uint32_t c, int scale)
{
    for (; *s; s++, x += 8 * scale) {
        unsigned char ch = (unsigned char)*s;
        if (ch < 32 || ch > 126) ch = '?';
        const unsigned char *g = font8x16[ch - 32];
        for (int r = 0; r < 16; r++) {
            unsigned char bits = g[r];
            if (!bits) continue;
            for (int b = 0; b < 8; b++) {
                if (bits & (0x80 >> b)) {
                    fill_rect(x + b * scale, y + r * scale, scale, scale, c);
                }
            }
        }
    }
}

static void draw_text(int x, int y, const char *s, uint32_t c)
{
    draw_text_scaled(x, y, s, c, 1);
}

static int text_w(const char *s) { return (int)strlen(s) * 8; }

static void draw_text_max(int x, int y, const char *s, int maxw, uint32_t c)
{
    char tmp[192];
    int maxc = maxw / 8;
    if (maxc > 191) maxc = 191;
    if (maxc <= 0) return;
    snprintf(tmp, sizeof tmp, "%.*s", maxc, s);
    draw_text(x, y, tmp, c);
}

/* ------------------------------------------------------------------ windows */
enum { APP_TERM = 0, APP_CLOCK, APP_FILES, APP_SYS, APP_COUNT };

typedef struct {
    int open, x, y, w, h;
    const char *title;
} Win;

static Win wins[APP_COUNT] = {
    {1, 24, 48, 736, 418, "Terminal - /bin/sh"},
    {1, 772, 48, 224, 190, "Clock"},
    {0, 190, 110, 580, 430, "Files"},
    {0, 250, 140, 520, 372, "System"},
};
static int zorder[APP_COUNT];
static int nz;
static int focus = -1;
static int drag_win = -1, drag_dx = 0, drag_dy = 0;

static void clamp_window(int a)
{
    Win *w = &wins[a];
    if (w->y < 28) w->y = 28;
    if (w->y + w->h > H - 44) w->y = H - 44 - w->h;
    if (w->x + 80 > W) w->x = W - 80;
    if (w->x < 80 - w->w) w->x = 80 - w->w;
}

static void raise_win(int a)
{
    int i, pos = -1;
    for (i = 0; i < nz; i++) if (zorder[i] == a) { pos = i; break; }
    if (pos >= 0) {
        for (i = pos; i < nz - 1; i++) zorder[i] = zorder[i + 1];
        nz--;
    }
    zorder[nz++] = a;
}

/* ------------------------------------------------------------- terminal app */
#define TCOLS 90
#define TROWS 24
#define THIST 400

static char tbuf[THIST][TCOLS];
static int ttop, tcx, tcy;
static int tfd = -1;
static pid_t tpid = -1;
static int t_dead;

static char *trow(int r) { return tbuf[(ttop + r) % THIST]; }

static void term_clear(void)
{
    memset(tbuf, ' ', sizeof tbuf);
    ttop = tcx = tcy = 0;
}

static void term_newline(void)
{
    if (tcy == TROWS - 1) {
        ttop = (ttop + 1) % THIST;
        memset(tbuf[(ttop + TROWS - 1) % THIST], ' ', TCOLS);
    } else {
        tcy++;
    }
}

static int esc_state, csi_len;
static char csi_buf[40];
static int saved_cx, saved_cy;   /* ESC 7 / ESC 8, CSI s / CSI u */

static void term_putc(unsigned char ch)
{
    if (esc_state == 0) {
        if (ch == 27) { esc_state = 1; return; }
        if (ch == '\r') { tcx = 0; }
        else if (ch == '\n') { tcx = 0; term_newline(); }
        else if (ch == '\b') { if (tcx > 0) tcx--; }
        else if (ch == '\t') {
            int nx = (tcx / 8 + 1) * 8;
            tcx = nx < TCOLS ? nx : TCOLS - 1;
        } else if (ch >= 32 && ch < 127) {
            if (tcx >= TCOLS) { tcx = 0; term_newline(); }
            trow(tcy)[tcx++] = (char)ch;
        }
        return;
    }
    if (esc_state == 1) {
        if (ch == '7') { saved_cx = tcx; saved_cy = tcy; esc_state = 0; return; }
        if (ch == '8') { tcx = saved_cx; tcy = saved_cy; esc_state = 0; return; }
        if (ch == '[') { esc_state = 2; csi_len = 0; csi_buf[0] = 0; }
        else if (ch == ']') esc_state = 3;
        else if (ch == '(' || ch == ')') esc_state = 4;
        else if (ch != 27) esc_state = 0;
        return;
    }
    if (esc_state == 4) { esc_state = 0; return; }
    if (esc_state == 3) {
        if (ch == 7) esc_state = 0;
        else if (ch == 27) esc_state = 5;
        return;
    }
    if (esc_state == 5) {
        if (ch == '\\') esc_state = 0;
        else if (ch != 27) esc_state = 3;
        return;
    }
    /* esc_state == 2 : CSI */
    if (ch >= 0x40 && ch <= 0x7e) {
        csi_buf[csi_len] = 0;
        int p1 = atoi(csi_buf);
        int p2 = 0;
        char *semi = strchr(csi_buf, ';');
        if (semi) p2 = atoi(semi + 1);
        char *row = trow(tcy);
        switch (ch) {
        case 'K':
            if (tcx < 0) tcx = 0;
            if (tcx >= TCOLS) tcx = TCOLS - 1;
            if (p1 == 0) { memset(row + tcx, ' ', TCOLS - tcx); }
            else if (p1 == 1) { int e = tcx + 1; if (e > TCOLS) e = TCOLS; memset(row, ' ', e); }
            else memset(row, ' ', TCOLS);
            break;
        case 'J':
            if (p1 == 2 || p1 == 3) { term_clear(); }
            break;
        case 'H': case 'f': {
            int r = p1 ? p1 - 1 : 0, c = p2 ? p2 - 1 : 0;
            tcy = r < TROWS ? r : TROWS - 1;
            tcx = c < TCOLS ? c : TCOLS - 1;
            break;
        }
        case 'A': tcy -= p1 ? p1 : 1; if (tcy < 0) tcy = 0; break;
        case 'B': tcy += p1 ? p1 : 1; if (tcy >= TROWS) tcy = TROWS - 1; break;
        case 'C': tcx += p1 ? p1 : 1; if (tcx >= TCOLS) tcx = TCOLS - 1; break;
        case 'D': tcx -= p1 ? p1 : 1; if (tcx < 0) tcx = 0; break;
        case 'G': tcx = (p1 ? p1 : 1) - 1; if (tcx >= TCOLS) tcx = TCOLS - 1; break;
        case 's': saved_cx = tcx; saved_cy = tcy; break;
        case 'u': tcx = saved_cx; tcy = saved_cy; break;
        case 'd': tcy = (p1 ? p1 : 1) - 1; if (tcy >= TROWS) tcy = TROWS - 1; break;
        case 'P': {
            int n = p1 ? p1 : 1;
            if (tcx < TCOLS) {
                if (tcx + n > TCOLS) n = TCOLS - tcx;
                memmove(row + tcx, row + tcx + n, TCOLS - tcx - n);
                memset(row + TCOLS - n, ' ', n);
            }
            break;
        }
        case 'X': {
            int n = p1 ? p1 : 1;
            if (tcx < TCOLS) {
                if (tcx + n > TCOLS) n = TCOLS - tcx;
                memset(row + tcx, ' ', n);
            }
            break;
        }
        default: break;
        }
        esc_state = 0;
    } else if (csi_len < 38) {
        csi_buf[csi_len++] = (char)ch;
    }
}

static void term_feed(const char *s, int n)
{
    for (int i = 0; i < n; i++) term_putc((unsigned char)s[i]);
    dirty = 1;
}

static void term_spawn(void)
{
    int m = posix_openpt(O_RDWR | O_NOCTTY);
    if (m < 0) { fprintf(stderr, "feather-gui: posix_openpt failed: %s\n", strerror(errno)); return; }
    if (grantpt(m) != 0 || unlockpt(m) != 0) { fprintf(stderr, "feather-gui: grantpt/unlockpt failed: %s\n", strerror(errno)); close(m); return; }
    char *sl = ptsname(m);
    if (!sl) { fprintf(stderr, "feather-gui: ptsname failed\n"); close(m); return; }
    pid_t p = fork();
    if (p == 0) {
        setsid();
        int f = open(sl, O_RDWR);
        if (f < 0) _exit(1);
        ioctl(f, TIOCSCTTY, 0);
        dup2(f, 0); dup2(f, 1); dup2(f, 2);
        if (f > 2) close(f);
        close(m);
        setenv("TERM", "linux", 1);
        setenv("HOME", "/root", 1);
        setenv("PATH", "/bin:/sbin:/usr/bin:/usr/sbin", 1);
        execl("/bin/sh", "-sh", (char *)NULL);
        _exit(127);
    }
    if (p < 0) { fprintf(stderr, "feather-gui: fork failed\n"); close(m); return; }
    fcntl(m, F_SETFL, fcntl(m, F_GETFL) | O_NONBLOCK);
    tfd = m; tpid = p; t_dead = 0;
    esc_state = 0; csi_len = 0;
}

static void term_kill(void)
{
    if (tpid > 0) kill(-tpid, SIGHUP);
    if (tfd >= 0) close(tfd);
    tfd = -1; tpid = -1;
}

static void term_write_all(const char *s, int n)
{
    if (tfd >= 0) {
        ssize_t r = write(tfd, s, n);
        (void)r;
    }
}

static void draw_term(int ix, int iy, int iw, int ih)
{
    (void)iw; (void)ih;
    fill_rect(ix, iy, TCOLS * 8, TROWS * 16, 0x0b1014);
    clip_set(ix, iy, TCOLS * 8, TROWS * 16);
    for (int r = 0; r < TROWS; r++) {
        const char *row = trow(r);
        for (int c = 0; c < TCOLS; c++) {
            unsigned char ch = (unsigned char)row[c];
            if (!ch || ch == ' ') continue;
            draw_text(ix + c * 8, iy + r * 16, (const char[]){(char)ch, 0}, 0xc9d6df);
        }
    }
    if (t_dead) {
        draw_text(ix + 8, iy + 8, "[shell exited - press F1 to restart]", 0xf2b55c);
    } else if ((time(NULL) & 1) == 0) {
        /* block cursor (blinking once per second) */
        int px = ix + tcx * 8, py = iy + tcy * 16;
        if (tcx >= 0 && tcx < TCOLS && tcy >= 0 && tcy < TROWS) {
            fill_rect(px, py, 8, 16, C_ACCENT);
            unsigned char ch = (unsigned char)trow(tcy)[tcx];
            if (ch > 32 && ch < 127)
                draw_text(px, py, (const char[]){(char)ch, 0}, 0x0b1014);
        }
    }
    clip_reset();
}

/* ---------------------------------------------------------------- clock app */
static void draw_clock(int ix, int iy, int iw, int ih)
{
    (void)ih;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char big[16], sec[16], date[48], up[48];
    strftime(big, sizeof big, "%H:%M", &tm);
    strftime(sec, sizeof sec, ":%S", &tm);
    strftime(date, sizeof date, "%A, %d %b %Y", &tm);

    double upt = 0;
    FILE *f = fopen("/proc/uptime", "r");
    if (f) { if (fscanf(f, "%lf", &upt) != 1) upt = 0; fclose(f); }
    int us = (int)upt;
    snprintf(up, sizeof up, "up  %02d:%02d:%02d", us / 3600, (us / 60) % 60, us % 60);

    draw_text_scaled(ix + (iw - 5 * 40) / 2, iy + 4, big, C_ACCENT, 5);
    draw_text(ix + (iw - text_w(sec)) / 2, iy + 90, sec, 0x9fb5c4);
    draw_text(ix + (iw - text_w(date)) / 2, iy + 110, date, C_TEXT);
    draw_text(ix + (iw - text_w(up)) / 2, iy + 130, up, C_DIM);
}

/* ---------------------------------------------------------------- files app */
typedef struct { char name[64]; int isdir; long size; } FEnt;
static char f_cwd[256] = "/";
static FEnt f_ents[128];
static int f_n, f_sel, f_scroll;
static int f_mode;                 /* 0 = list, 1 = text view */
static char f_view[200][128];
static int f_view_n, f_view_scroll;
static char f_view_name[256];

static int f_cmp(const void *a, const void *b)
{
    const FEnt *x = a, *y = b;
    if (x->isdir != y->isdir) return y->isdir - x->isdir;
    return strcasecmp(x->name, y->name);
}

static void f_load_dir(const char *path)
{
    DIR *d = opendir(path);
    if (!d) return;
    snprintf(f_cwd, sizeof f_cwd, "%s", path);
    f_n = 0;
    struct dirent *de;
    while ((de = readdir(d)) && f_n < 128) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        FEnt *e = &f_ents[f_n];
        snprintf(e->name, sizeof e->name, "%s", de->d_name);
        char full[600];
        snprintf(full, sizeof full, "%s%s%s", f_cwd, strcmp(f_cwd, "/") ? "/" : "", de->d_name);
        struct stat st;
        e->isdir = 0; e->size = 0;
        if (stat(full, &st) == 0) {
            e->isdir = S_ISDIR(st.st_mode);
            e->size = (long)st.st_size;
        }
        f_n++;
    }
    closedir(d);
    qsort(f_ents, f_n, sizeof f_ents[0], f_cmp);
    f_sel = 0; f_scroll = 0; f_mode = 0;
}

static void f_path(FEnt *e, char *out, size_t osz)
{
    snprintf(out, osz, "%s%s%s", f_cwd, strcmp(f_cwd, "/") ? "/" : "", e->name);
}

static void f_open_file(FEnt *e)
{
    char full[600];
    f_path(e, full, sizeof full);
    int fd = open(full, O_RDONLY);
    if (fd < 0) return;
    static char buf[32768];
    ssize_t r = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (r <= 0) return;
    buf[r] = 0;
    for (ssize_t i = 0; i < r; i++) if (buf[i] == 0) { f_mode = 2; snprintf(f_view_name, sizeof f_view_name, "%s", full); f_view_n = 0; return; }
    snprintf(f_view_name, sizeof f_view_name, "%s", full);
    f_view_n = 0; f_view_scroll = 0;
    char *p = buf, *end = buf + r;
    while (p < end && f_view_n < 200) {
        char *nl = memchr(p, '\n', (size_t)(end - p));
        size_t len = nl ? (size_t)(nl - p) : (size_t)(end - p);
        if (len > 127) len = 127;
        char *dst = f_view[f_view_n++];
        size_t o = 0;
        for (size_t i = 0; i < len && o < 126; i++) {
            unsigned char c = (unsigned char)p[i];
            if (c == '\t') { dst[o++] = ' '; if (o < 126) dst[o++] = ' '; }
            else if (c == '\r') continue;
            else if (c < 32 || c > 126) dst[o++] = ' ';
            else dst[o++] = (char)c;
        }
        dst[o] = 0;
        if (!nl) break;
        p = nl + 1;
    }
    f_mode = 1;
}

static void f_back(void)
{
    if (f_mode) { f_mode = 0; return; }
    if (!strcmp(f_cwd, "/")) return;
    char up[256];
    snprintf(up, sizeof up, "%s", f_cwd);
    char *sl = strrchr(up, '/');
    if (sl && sl != up) *sl = 0; else strcpy(up, "/");
    f_load_dir(up);
}

static void f_enter(void)
{
    if (f_mode || f_n == 0) return;
    FEnt *e = &f_ents[f_sel];
    if (e->isdir) { char full[600]; f_path(e, full, sizeof full); f_load_dir(full); }
    else f_open_file(e);
}

static void f_key(int code)
{
    if (f_mode == 0) {
        if (code == KEY_UP) { if (f_sel > 0) f_sel--; }
        else if (code == KEY_DOWN) { if (f_sel < f_n - 1) f_sel++; }
        else if (code == KEY_ENTER) { f_enter(); }
        else if (code == KEY_BACKSPACE || code == KEY_LEFT) { f_back(); }
        else if (code == KEY_PAGEUP) { f_sel -= 20; if (f_sel < 0) f_sel = 0; }
        else if (code == KEY_PAGEDOWN) { f_sel += 20; if (f_sel > f_n - 1) f_sel = f_n - 1; }
    } else {
        if (code == KEY_UP) { if (f_view_scroll > 0) f_view_scroll--; }
        else if (code == KEY_DOWN) { f_view_scroll++; }
        else if (code == KEY_PAGEUP) { f_view_scroll -= 20; if (f_view_scroll < 0) f_view_scroll = 0; }
        else if (code == KEY_PAGEDOWN) { f_view_scroll += 20; }
        else if (code == KEY_BACKSPACE || code == KEY_LEFT || code == KEY_ENTER) { f_back(); }
        if (f_view_scroll > (f_view_n > 20 ? f_view_n - 20 : 0)) f_view_scroll = f_view_n > 20 ? f_view_n - 20 : 0;
    }
    if (f_sel < f_scroll) f_scroll = f_sel;
    dirty = 1;
}

static void draw_files(int ix, int iy, int iw, int ih)
{
    int vis = (ih - 18) / 16;
    if (vis < 1) return;
    char hdr[320];
    if (f_mode == 0) {
        snprintf(hdr, sizeof hdr, "%s  (%d items)  Enter:open  Backspace:up", f_cwd, f_n);
        draw_text_max(ix + 2, iy, hdr, iw - 4, C_ACCENT);
        if (f_sel >= f_scroll + vis) f_scroll = f_sel - vis + 1;
        if (f_sel < f_scroll) f_scroll = f_sel;
        for (int k = 0; k < vis; k++) {
            int idx = f_scroll + k;
            if (idx >= f_n) break;
            int y = iy + 18 + k * 16;
            FEnt *e = &f_ents[idx];
            if (idx == f_sel && focus == APP_FILES) fill_rect(ix, y, iw, 16, C_SEL);
            char name[80];
            snprintf(name, sizeof name, "%s%s", e->name, e->isdir ? "/" : "");
            draw_text_max(ix + 6, y, name, iw - 90, e->isdir ? C_ACCENT : C_TEXT);
            if (!e->isdir) {
                char sz[32];
                snprintf(sz, sizeof sz, "%ld", e->size);
                draw_text(ix + iw - text_w(sz) - 6, y, sz, C_DIM);
            }
        }
        if (f_n == 0) draw_text(ix + 6, iy + 18, "(empty)", C_DIM);
    } else if (f_mode == 1) {
        snprintf(hdr, sizeof hdr, "%s   [PgUp/PgDn scroll  Backspace back]", f_view_name);
        draw_text_max(ix + 2, iy, hdr, iw - 4, C_ACCENT);
        for (int k = 0; k < vis; k++) {
            int idx = f_view_scroll + k;
            if (idx >= f_view_n) break;
            draw_text_max(ix + 4, iy + 18 + k * 16, f_view[idx], iw - 8, C_TEXT);
        }
        if (f_view_n == 0) draw_text(ix + 6, iy + 18, "(empty file)", C_DIM);
    } else {
        snprintf(hdr, sizeof hdr, "%s   [binary file - Backspace back]", f_view_name);
        draw_text_max(ix + 2, iy, hdr, iw - 4, C_ACCENT);
        draw_text(ix + 6, iy + 24, "(binary content not shown)", C_DIM);
    }
}

/* ------------------------------------------------------------------ sys app */
#define SYS_ROWS 9
static void sys_rows(char keys[SYS_ROWS][16], char vals[SYS_ROWS][96], int *n)
{
    int k = 0;
    struct utsname u;
    uname(&u);
    char host[64] = "feather";
    gethostname(host, sizeof host);
    host[63] = 0;

    strcpy(keys[k], "Host");    snprintf(vals[k], 96, "%s", host); k++;
    strcpy(keys[k], "Kernel");  snprintf(vals[k], 96, "%s %s", u.sysname, u.release); k++;

    struct sysinfo si;
    if (sysinfo(&si) == 0) {
        long up = si.uptime;
        strcpy(keys[k], "Uptime");
        snprintf(vals[k], 96, "%ld:%02ld:%02ld", up / 3600, (up / 60) % 60, up % 60); k++;
        unsigned long tot = si.totalram * si.mem_unit >> 20;
        unsigned long fr = si.freeram * si.mem_unit >> 20;
        strcpy(keys[k], "Memory");
        snprintf(vals[k], 96, "%lu MiB total, %lu MiB free", tot, fr); k++;
    }

    char cpu[96] = "unknown";
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof line, f)) {
            if (!strncmp(line, "model name", 10)) {
                char *c = strchr(line, ':');
                if (c) { c++; while (*c == ' ') c++; snprintf(cpu, sizeof cpu, "%s", c); char *nl = strchr(cpu, '\n'); if (nl) *nl = 0; }
                break;
            }
        }
        fclose(f);
    }
    strcpy(keys[k], "CPU"); snprintf(vals[k], 96, "%s", cpu); k++;

    strcpy(keys[k], "Display");
    snprintf(vals[k], 96, "%dx%d, 32 bpp fbdev", W, H); k++;

    char net[96] = "offline - run: netup";
    struct ifaddrs *ifa, *it;
    if (getifaddrs(&ifa) == 0) {
        for (it = ifa; it; it = it->ifa_next) {
            if (it->ifa_addr && it->ifa_addr->sa_family == AF_INET && strcmp(it->ifa_name, "lo")) {
                struct sockaddr_in *s = (struct sockaddr_in *)it->ifa_addr;
                snprintf(net, sizeof net, "%s  %s", it->ifa_name, inet_ntoa(s->sin_addr));
                break;
            }
        }
        freeifaddrs(ifa);
    }
    strcpy(keys[k], "Network"); snprintf(vals[k], 96, "%s", net); k++;

    strcpy(keys[k], "GUI"); snprintf(vals[k], 96, "feather-gui (no X11 / Wayland)"); k++;
    *n = k;
}

static void draw_sys(int ix, int iy, int iw, int ih)
{
    (void)iw; (void)ih;
    char keys[SYS_ROWS][16], vals[SYS_ROWS][96];
    int n = 0;
    sys_rows(keys, vals, &n);
    for (int i = 0; i < n && i < SYS_ROWS; i++) {
        int y = iy + i * 26;
        draw_text(ix + 4, y, keys[i], C_ACCENT);
        draw_text_max(ix + 90, y, vals[i], (wins[APP_SYS].w - 12) - 94, C_TEXT);
    }
}

/* ----------------------------------------------------------------- drawing */
static void draw_wallpaper(void)
{
    uint32_t c0 = C_BG0, c1 = C_BG1, c2 = C_BG2;
    for (int y = 0; y < H; y++) {
        float t = (float)y / (float)(H - 1);
        uint32_t a, b;
        float u;
        if (t < 0.5f) { a = c0; b = c1; u = t * 2.0f; }
        else { a = c1; b = c2; u = (t - 0.5f) * 2.0f; }
        uint32_t r = (uint32_t)(((a >> 16) & 255) + ((((b >> 16) & 255) - ((a >> 16) & 255)) * u));
        uint32_t g = (uint32_t)(((a >> 8) & 255) + ((((b >> 8) & 255) - ((a >> 8) & 255)) * u));
        uint32_t bl = (uint32_t)((a & 255) + (((b & 255) - (a & 255)) * u));
        uint32_t col = (r << 16) | (g << 8) | bl;
        uint32_t *row = back + (size_t)y * W;
        for (int x = 0; x < W; x++) row[x] = col;
    }
}

static void draw_topbar(void)
{
    fill_rect(0, 0, W, 26, C_BAR);
    fill_rect(0, 26, W, 1, C_BARLINE);
    draw_text(8, 5, "Feather Linux 0.1", C_ACCENT);
    const char *hint = "[F1] Terminal  [F2] Clock  [F3] Files  [F4] System  [F10] Exit";
    draw_text((W - text_w(hint)) / 2, 5, hint, C_DIM);
    char ts[64];
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    strftime(ts, sizeof ts, "%a %d %b %Y  %H:%M:%S", &tm);
    draw_text(W - text_w(ts) - 8, 5, ts, C_TEXT);
}

static const char *dock_labels[5] = {"Terminal", "Clock", "Files", "System", "Quit"};

static void dock_rect(int i, int *x, int *y, int *w, int *h)
{
    int bw = 118, gap = 10, total = 5 * bw + 4 * gap, sx = (W - total) / 2;
    *x = sx + i * (bw + gap); *y = H - 38; *w = bw; *h = 30;
}

static void draw_dock(void)
{
    fill_rect(0, H - 44, W, 44, C_BAR);
    fill_rect(0, H - 44, W, 1, C_BARLINE);
    for (int i = 0; i < 5; i++) {
        int x, y, w, h;
        dock_rect(i, &x, &y, &w, &h);
        int active = (i < 4 && wins[i].open);
        uint32_t bg = i == 4 ? 0x3a1f24 : active ? 0x1c4a52 : 0x1a2530;
        uint32_t br = i == 4 ? 0x6e3a40 : active ? 0x2e7a86 : 0x2a3a4a;
        uint32_t fg = i == 4 ? 0xf0a0a0 : active ? C_ACCENT : C_TEXT;
        fill_rect(x, y, w, h, bg);
        frame_rect(x, y, w, h, br);
        draw_text(x + (w - text_w(dock_labels[i])) / 2, y + 7, dock_labels[i], fg);
    }
}

static void draw_window(int a)
{
    Win *w = &wins[a];
    if (!w->open) return;
    fill_rect(w->x + 4, w->y + 4, w->w, w->h, C_SHADOW);
    int focused = (focus == a && zorder[nz - 1] == a);
    fill_rect(w->x, w->y, w->w, w->h, C_WINBG);
    fill_rect(w->x, w->y, w->w, 24, focused ? C_TITLE : C_TITLE2);
    draw_text(w->x + 8, w->y + 4, w->title, 0xf0f6fa);
    fill_rect(w->x + w->w - 22, w->y + 4, 16, 16, C_CLOSE);
    draw_text(w->x + w->w - 18, w->y + 4, "x", 0xffffff);
    frame_rect(w->x, w->y, w->w, w->h, C_EDGE);

    int ix = w->x + 6, iy = w->y + 28, iw = w->w - 12, ih = w->h - 32;
    clip_set(ix, iy, iw, ih);
    switch (a) {
    case APP_TERM:  draw_term(ix, iy, iw, ih);  break;
    case APP_CLOCK: draw_clock(ix, iy, iw, ih); break;
    case APP_FILES: draw_files(ix, iy, iw, ih); break;
    case APP_SYS:   draw_sys(ix, iy, iw, ih);   break;
    }
    clip_reset();
}

/* mouse cursor bitmap: 'X' = outline, '.' = white */
static const char *cursor_bits[19] = {
    "X           ",
    "XX          ",
    "X.X         ",
    "X..X        ",
    "X...X       ",
    "X....X      ",
    "X.....X     ",
    "X......X    ",
    "X.......X   ",
    "X........X  ",
    "X.........X ",
    "X......XXXXX",
    "X...X..X    ",
    "X..XX..X    ",
    "X.X  X..X   ",
    "XX   X..X   ",
    "X     X..X  ",
    "       X..X ",
    "        XX  ",
};

static int mouse_x = 512, mouse_y = 384, mouse_btn;

static void draw_cursor(void)
{
    if (mouse_fd < 0) return;
    clip_reset();
    for (int r = 0; r < 19; r++) {
        for (int c = 0; c < 12; c++) {
            char ch = cursor_bits[r][c];
            if (ch == 'X') fill_rect(mouse_x + c, mouse_y + r, 1, 1, 0x000000);
            else if (ch == '.') fill_rect(mouse_x + c, mouse_y + r, 1, 1, 0xffffff);
        }
    }
}

static void render_all(void)
{
    clip_reset();
    draw_wallpaper();
    for (int i = 0; i < nz; i++) draw_window(zorder[i]);
    draw_topbar();
    draw_dock();
    draw_cursor();
}

static void present(void)
{
    for (int y = 0; y < H; y++) {
        memcpy(fbmem + (size_t)(y + vinfo.yoffset) * fb_stride + vinfo.xoffset,
               back + (size_t)y * W, (size_t)W * 4);
    }
}

/* ---------------------------------------------------------------- keyboard */
static int shift_down, ctrl_down;

static const char key_plain[128] = {
    [KEY_1] = '1', [KEY_2] = '2', [KEY_3] = '3', [KEY_4] = '4', [KEY_5] = '5',
    [KEY_6] = '6', [KEY_7] = '7', [KEY_8] = '8', [KEY_9] = '9', [KEY_0] = '0',
    [KEY_MINUS] = '-', [KEY_EQUAL] = '=',
    [KEY_Q] = 'q', [KEY_W] = 'w', [KEY_E] = 'e', [KEY_R] = 'r', [KEY_T] = 't',
    [KEY_Y] = 'y', [KEY_U] = 'u', [KEY_I] = 'i', [KEY_O] = 'o', [KEY_P] = 'p',
    [KEY_LEFTBRACE] = '[', [KEY_RIGHTBRACE] = ']',
    [KEY_A] = 'a', [KEY_S] = 's', [KEY_D] = 'd', [KEY_F] = 'f', [KEY_G] = 'g',
    [KEY_H] = 'h', [KEY_J] = 'j', [KEY_K] = 'k', [KEY_L] = 'l',
    [KEY_SEMICOLON] = ';', [KEY_APOSTROPHE] = '\'', [KEY_GRAVE] = '`',
    [KEY_BACKSLASH] = '\\',
    [KEY_Z] = 'z', [KEY_X] = 'x', [KEY_C] = 'c', [KEY_V] = 'v', [KEY_B] = 'b',
    [KEY_N] = 'n', [KEY_M] = 'm',
    [KEY_COMMA] = ',', [KEY_DOT] = '.', [KEY_SLASH] = '/', [KEY_SPACE] = ' ',
};

static const char key_shift[128] = {
    [KEY_1] = '!', [KEY_2] = '@', [KEY_3] = '#', [KEY_4] = '$', [KEY_5] = '%',
    [KEY_6] = '^', [KEY_7] = '&', [KEY_8] = '*', [KEY_9] = '(', [KEY_0] = ')',
    [KEY_MINUS] = '_', [KEY_EQUAL] = '+',
    [KEY_Q] = 'Q', [KEY_W] = 'W', [KEY_E] = 'E', [KEY_R] = 'R', [KEY_T] = 'T',
    [KEY_Y] = 'Y', [KEY_U] = 'U', [KEY_I] = 'I', [KEY_O] = 'O', [KEY_P] = 'P',
    [KEY_LEFTBRACE] = '{', [KEY_RIGHTBRACE] = '}',
    [KEY_A] = 'A', [KEY_S] = 'S', [KEY_D] = 'D', [KEY_F] = 'F', [KEY_G] = 'G',
    [KEY_H] = 'H', [KEY_J] = 'J', [KEY_K] = 'K', [KEY_L] = 'L',
    [KEY_SEMICOLON] = ':', [KEY_APOSTROPHE] = '"', [KEY_GRAVE] = '~',
    [KEY_BACKSLASH] = '|',
    [KEY_Z] = 'Z', [KEY_X] = 'X', [KEY_C] = 'C', [KEY_V] = 'V', [KEY_B] = 'B',
    [KEY_N] = 'N', [KEY_M] = 'M',
    [KEY_COMMA] = '<', [KEY_DOT] = '>', [KEY_SLASH] = '?', [KEY_SPACE] = ' ',
};

static void term_send_key(int code)
{
    if (code == KEY_ENTER) { term_write_all("\r", 1); return; }
    if (code == KEY_BACKSPACE) { term_write_all("\x7f", 1); return; }
    if (code == KEY_TAB) { term_write_all("\t", 1); return; }
    if (code == KEY_ESC) { term_write_all("\x1b", 1); return; }
    if (code == KEY_UP) { term_write_all("\x1b[A", 3); return; }
    if (code == KEY_DOWN) { term_write_all("\x1b[B", 3); return; }
    if (code == KEY_RIGHT) { term_write_all("\x1b[C", 3); return; }
    if (code == KEY_LEFT) { term_write_all("\x1b[D", 3); return; }
    if (code == KEY_HOME) { term_write_all("\x1b[H", 3); return; }
    if (code == KEY_END) { term_write_all("\x1b[F", 3); return; }
    if (code == KEY_DELETE) { term_write_all("\x1b[3~", 4); return; }
    if (code == KEY_PAGEUP) { term_write_all("\x1b[5~", 4); return; }
    if (code == KEY_PAGEDOWN) { term_write_all("\x1b[6~", 4); return; }
    if (code < 0 || code >= 128) return;
    int ch = shift_down ? key_shift[code] : key_plain[code];
    if (!ch) return;
    if (ctrl_down) {
        if (ch >= 'a' && ch <= 'z') ch = ch - 'a' + 1;
        else if (ch >= 'A' && ch <= 'Z') ch = ch - 'A' + 1;
        else if (ch == ' ') ch = 0;
    }
    char b = (char)ch;
    term_write_all(&b, 1);
}

static void open_app(int a)
{
    if (!wins[a].open) {
        wins[a].open = 1;
        if (a == APP_FILES) f_load_dir(f_cwd);
    }
    raise_win(a);
    focus = a;
    dirty = 1;
}

static void on_key(int code, int val)
{
    if (code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT) { shift_down = val != 0; return; }
    if (code == KEY_LEFTCTRL || code == KEY_RIGHTCTRL) { ctrl_down = val != 0; return; }
    if (val == 0) return;
    if (code == KEY_LEFTALT || code == KEY_RIGHTALT) return;

    if (code == KEY_F1) { open_app(APP_TERM); return; }
    if (code == KEY_F2) { open_app(APP_CLOCK); return; }
    if (code == KEY_F3) { open_app(APP_FILES); return; }
    if (code == KEY_F4) { open_app(APP_SYS); return; }
    if (code == KEY_F10) { quit_flag = 1; return; }
    if (code == KEY_ESC) {
        if (focus == APP_TERM && tfd >= 0) term_send_key(code);
        else quit_flag = 1;
        return;
    }
    if (focus == APP_TERM) { term_send_key(code); return; }
    if (focus == APP_FILES) { f_key(code); return; }
}

static void on_sig(int sig)
{
    (void)sig;
    quit_flag = 1;
}

/* -------------------------------------------------------------------- mouse */
static void mouse_press(int x, int y)
{
    if (y >= H - 44) {
        for (int i = 0; i < 5; i++) {
            int bx, by, bw, bh;
            dock_rect(i, &bx, &by, &bw, &bh);
            if (x >= bx && x < bx + bw && y >= by && y < by + bh) {
                if (i == 4) quit_flag = 1;
                else open_app(i);
                return;
            }
        }
        return;
    }
    for (int k = nz - 1; k >= 0; k--) {
        int a = zorder[k];
        Win *w = &wins[a];
        if (!w->open) continue;
        if (x >= w->x && x < w->x + w->w && y >= w->y && y < w->y + w->h) {
            raise_win(a);
            focus = a;
            if (y < w->y + 24) {
                if (x >= w->x + w->w - 22 && x < w->x + w->w - 6) {
                    w->open = 0;
                    focus = -1;
                } else {
                    drag_win = a; drag_dx = x - w->x; drag_dy = y - w->y;
                }
            }
            dirty = 1;
            return;
        }
    }
    focus = -1;
    dirty = 1;
}

static void on_mouse(int dx, int dy, int btn)
{
    mouse_x += dx; mouse_y -= dy;
    if (mouse_x < 0) mouse_x = 0;
    if (mouse_x > W - 1) mouse_x = W - 1;
    if (mouse_y < 0) mouse_y = 0;
    if (mouse_y > H - 1) mouse_y = H - 1;
    int left = btn & 1, was = mouse_btn & 1;
    if (left && !was) {
        mouse_press(mouse_x, mouse_y);
    } else if (left && was && drag_win >= 0) {
        wins[drag_win].x = mouse_x - drag_dx;
        wins[drag_win].y = mouse_y - drag_dy;
        clamp_window(drag_win);
    } else if (!left && was) {
        drag_win = -1;
    }
    mouse_btn = btn;
    dirty = 1;
}

/* ------------------------------------------------------------ device setup */
static int open_keyboard(void)
{
    char path[64], name[256];
    int fallback = -1;
    for (int i = 0; i < 10; i++) {
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) continue;
        unsigned char bits[(KEY_MAX / 8) + 2];
        memset(bits, 0, sizeof bits);
        int has_keys = 0;
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof bits), bits) >= 0)
            has_keys = (bits[KEY_A / 8] >> (KEY_A % 8)) & 1;
        memset(name, 0, sizeof name);
        ioctl(fd, EVIOCGNAME(sizeof name - 1), name);
        if (has_keys && strstr(name, "eyboard")) {
            if (fallback >= 0) close(fallback);
            return fd;
        }
        if (has_keys) {
            if (fallback < 0) fallback = fd; else close(fd);
            continue;
        }
        close(fd);
    }
    return fallback;
}

int main(void)
{
    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);
    signal(SIGHUP, on_sig);
    signal(SIGPIPE, SIG_IGN);

    int fbfd = open("/dev/fb0", O_RDWR);
    if (fbfd < 0) {
        fprintf(stderr, "feather-gui: cannot open /dev/fb0 (no framebuffer driver?)\n");
        return 1;
    }
    if (ioctl(fbfd, FBIOGET_VSCREENINFO, &vinfo) < 0 ||
        ioctl(fbfd, FBIOGET_FSCREENINFO, &finfo) < 0) {
        fprintf(stderr, "feather-gui: FBIOGET_* failed\n");
        return 1;
    }
    if (vinfo.bits_per_pixel != 32) {
        fprintf(stderr, "feather-gui: only 32 bpp framebuffers are supported (%d bpp)\n",
                vinfo.bits_per_pixel);
        return 1;
    }
    W = (int)vinfo.xres; H = (int)vinfo.yres;
    fb_stride = (int)(finfo.line_length / 4);
    fbmem = mmap(NULL, (size_t)finfo.line_length * vinfo.yres, PROT_READ | PROT_WRITE,
                 MAP_SHARED, fbfd, 0);
    if (fbmem == MAP_FAILED) {
        fprintf(stderr, "feather-gui: mmap framebuffer failed\n");
        return 1;
    }
    back = calloc((size_t)W * H, 4);
    if (!back) { fprintf(stderr, "feather-gui: out of memory\n"); return 1; }
    clip_reset();

    /* take over the virtual console */
    tty_fd = open("/dev/tty1", O_RDWR);
    if (tty_fd >= 0) ioctl(tty_fd, KDSETMODE, KD_GRAPHICS);
    if (isatty(0)) {
        tcgetattr(0, &save_termios);
        struct termios raw = save_termios;
        cfmakeraw(&raw);
        tcsetattr(0, TCSAFLUSH, &raw);
    }
    int pfd = open("/proc/sys/kernel/printk", O_WRONLY);
    if (pfd >= 0) { ssize_t r = write(pfd, "1 4 1 7\n", 8); (void)r; close(pfd); }

    FILE *pf = fopen("/tmp/gui.pid", "w");
    if (pf) { fprintf(pf, "%d\n", (int)getpid()); fclose(pf); }

    kbd_fd = open_keyboard();
    mouse_fd = open("/dev/input/mice", O_RDWR | O_NONBLOCK);
    if (mouse_fd < 0) mouse_fd = open("/dev/input/mouse0", O_RDWR | O_NONBLOCK);
    mouse_x = W / 2; mouse_y = H / 2;

    zorder[0] = APP_TERM; zorder[1] = APP_CLOCK; nz = 2;
    focus = APP_TERM;
    term_clear();
    f_load_dir("/");
    term_spawn();

    time_t last = 0;
    int last_blink = -1;
    unsigned char mbuf[3];
    int mlen = 0;

    while (!quit_flag) {
        struct pollfd pfds[3];
        int n = 0, ik = -1, im = -1, it = -1;
        if (kbd_fd >= 0) { ik = n; pfds[n].fd = kbd_fd; pfds[n].events = POLLIN; n++; }
        if (mouse_fd >= 0) { im = n; pfds[n].fd = mouse_fd; pfds[n].events = POLLIN; n++; }
        if (tfd >= 0) { it = n; pfds[n].fd = tfd; pfds[n].events = POLLIN; n++; }
        int pr = poll(pfds, (nfds_t)n, 100);
        (void)pr;
        if (pr > 0) {
            if (ik >= 0 && (pfds[ik].revents & POLLIN)) {
                struct input_event evs[64];
                ssize_t r = read(kbd_fd, evs, sizeof evs);
                if (r > 0) {
                    int cnt = (int)(r / (ssize_t)sizeof(struct input_event));
                    for (int i = 0; i < cnt; i++)
                        if (evs[i].type == EV_KEY) on_key(evs[i].code, evs[i].value);
                }
            }
            if (im >= 0 && (pfds[im].revents & POLLIN)) {
                unsigned char buf[64];
                ssize_t r = read(mouse_fd, buf, sizeof buf);
                for (ssize_t i = 0; i < r; i++) {
                    mbuf[mlen++] = buf[i];
                    if (mlen == 3) {
                        mlen = 0;
                        if (mbuf[0] & 0x08)
                            on_mouse((signed char)mbuf[1], (signed char)mbuf[2], mbuf[0] & 7);
                    }
                }
            }
            if (it >= 0 && (pfds[it].revents & (POLLIN | POLLHUP | POLLERR))) {
                char buf[2048];
                ssize_t r = read(tfd, buf, sizeof buf);
                if (r > 0) term_feed(buf, (int)r);
                else if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                    close(tfd);
                    tfd = -1;
                    t_dead = 1;
                    dirty = 1;
                }
            }
        }
        time_t nowt = time(NULL);
        if (nowt != last) { last = nowt; dirty = 1; }
        int bl = (int)(nowt & 1);
        if (bl != last_blink) { last_blink = bl; dirty = 1; }
        if (dirty) { render_all(); present(); dirty = 0; }
    }

    /* restore text console */
    term_kill();
    if (tty_fd >= 0) {
        ioctl(tty_fd, KDSETMODE, KD_TEXT);
        const char *clr = "\033[2J\033[H";
        ssize_t r = write(tty_fd, clr, strlen(clr));
        (void)r;
        close(tty_fd);
    }
    if (isatty(0)) {
        tcsetattr(0, TCSAFLUSH, &save_termios);
        tcflush(0, TCIFLUSH);
    }
    unlink("/tmp/gui.pid");
    return 0;
}