/* How the mate reaches the screen.

   The original: each visible piece of the mate is a rectangular popup window of class "CHsmate". Before painting,
   the game moves the window away, has every other window repaint (EnumWindows + UpdateWindow), copies
   the screen under the window into a "background" bitmap (BitBlt from GetDC(NULL)), moves the window back and paints
   the sprites over that background. With DWM the copy is taken from a desktop that has not been composed
   yet, and it goes stale as soon as anything under the mate changes: boxes of old screen around the mate, trails.

   Here:
   - "CHsmate" windows are layered (WS_EX_LAYERED). Every copy from the screen yields the key colour instead, so the
     game composes its sprites over the key colour; its WM_PAINT draws into a bitmap of ours, which becomes the
     window's content through UpdateLayeredWindow with the key colour fully transparent.
   - The game sees a screen smaller by the scale factor (Scale in ScreenMates.ini): the screen size, the work
     area, window rectangles, the cursor and mouse messages are divided, its window positions and the popup menu
     position are multiplied, and the mate's pictures are enlarged when they are presented.
   - The process is per-monitor DPI aware, so the scale is ours alone (no blurry DWM stretching).
   - Windows that DWM cloaks (suspended store apps, windows on other virtual desktops) are invisible to the game, and
     other programs' windows are measured by their visible frame, without the invisible resize borders, so the mate
     stands on title bars that are really there.
   - The hidden "trail" window (shown under the mate for an instant to make the windows below repaint) stays hidden,
     and UpdateWindow / RedrawWindow on other programs' windows do nothing.
   - Dialogs: a picture dialog (one without controls, like the goodbye picture shown on Exit: the game sizes it to its
     picture and paints the picture in WM_PAINT) is painted into a logical bitmap and enlarged like the mate, with its mouse positions divided. The
     other dialogs (About) are centred on the screen instead of at the hidden owner's corner, and close with Esc or
     their X button (the About dialog only knew its Close button). */
#include "common.h"
#include <dwmapi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KEY_RGB RGB(255, 0, 254)        /* not in the game's palette (IDB_PAL): never part of a sprite */
#define KEY_BGRX 0x00ff00feu            /* the same colour as a 32-bit DIB pixel */
#define MAX_MATES 64
#define MAX_SCREEN_DCS 16
#define PROP_PROC "ScreenMatesRevivedProc"
#define PROP_PICTURE "ScreenMatesRevivedPicture"

typedef struct {
    HWND hwnd;
    RECT rc;                            /* the game's (logical) window rectangle */
    BOOL moved;                         /* rc changed since the window was last placed on the screen */
    BOOL presented;                     /* UpdateLayeredWindow has given it content */
    BOOL dirty;                         /* invalidated: layered windows get no WM_PAINT, we send it */
    BOOL drawn;                         /* GetDC gave the game our bitmap: presented after the message (otvdm
                                           releases DCs late, so ReleaseDC does not mark the end of a frame) */
    PAINTSTRUCT ps;                     /* the real BeginPaint, until EndPaint */
    HDC dc;                             /* what the game paints into: logical size */
    HBITMAP dib;
    HGDIOBJ dib_old;
    DWORD *bits;
    int w, h;
    HDC pdc;                            /* the presented picture: physical size, premultiplied alpha */
    HBITMAP pdib;
    HGDIOBJ pdib_old;
    DWORD *pbits;
    int pw, ph;
} Mate;

static Mate g_mates[MAX_MATES];

/* the goodbye picture dialog's paint bitmap (logical size) */
static struct {
    HWND hwnd;
    PAINTSTRUCT ps;
    HDC dc;
    HBITMAP dib;
    HGDIOBJ dib_old;
    DWORD *bits;
    int w, h;
} g_pic;
/* Panels: the mate's other windows of its own classes (the AdTools launcher "Play / Settings", option windows).
   They are ordinary windows, scaled: the game paints into a logical bitmap that is enlarged into the window. */
#define MAX_PANELS 64
#define MAX_PANEL_CLASSES 32
typedef struct {
    HWND hwnd;
    HDC dc;                 /* logical bitmap, kept between paints */
    HBITMAP dib;
    HGDIOBJ dib_old;
    DWORD *bits;
    int w, h;
    PAINTSTRUCT ps;         /* the real BeginPaint */
    BOOL keyed;             /* a window that paints the screen behind it (16-bit mates): see screen_copy */
    BOOL held;              /* GetDC without ReleaseDC yet (a CS_OWNDC window's DC is never given back) */
    BOOL own_copy;          /* reads its own window as the background (see own_copy) */
} Panel;
static Panel g_panels[MAX_PANELS];
static struct { char name[64]; WNDPROC proc; ATOM atom; } g_panel_classes[MAX_PANEL_CLASSES];
static DLGPROC g_pending_dlgproc;
static BOOL g_pending_picture;
static HDC g_screen_dcs[MAX_SCREEN_DCS];
static double g_scale = 1.0;
static BOOL g_smooth;
static HBRUSH g_key_brush;
static DWORD g_pid;
static BOOL g_creating;                 /* inside CreateWindowEx of a mate window */
static RECT g_create_rc;
static WNDPROC g_mate_proc, g_trail_proc;
static DWORD g_shots_every, g_shots_last, g_shots_max = 200;
static int g_shots_n;

static HWND (WINAPI *real_CreateWindowExA)(DWORD, LPCSTR, LPCSTR, DWORD, int, int, int, int, HWND, HMENU, HINSTANCE, LPVOID);
static ATOM (WINAPI *real_RegisterClassA)(const WNDCLASSA *);
static BOOL (WINAPI *real_GetWindowRect)(HWND, LPRECT);
static BOOL (WINAPI *real_GetClientRect)(HWND, LPRECT);
static BOOL (WINAPI *real_MoveWindow)(HWND, int, int, int, int, BOOL);
static BOOL (WINAPI *real_SetWindowPos)(HWND, HWND, int, int, int, int, UINT);
static HDC (WINAPI *real_BeginPaint)(HWND, LPPAINTSTRUCT);
static BOOL (WINAPI *real_EndPaint)(HWND, const PAINTSTRUCT *);
static HDC (WINAPI *real_GetDC)(HWND);
static int (WINAPI *real_ReleaseDC)(HWND, HDC);
static BOOL (WINAPI *real_BitBlt)(HDC, int, int, int, int, HDC, int, int, DWORD);
static BOOL (WINAPI *real_StretchBlt)(HDC, int, int, int, int, HDC, int, int, int, int, DWORD);
static BOOL (WINAPI *real_IsWindowVisible)(HWND);
static BOOL (WINAPI *real_GetCursorPos)(LPPOINT);
static int (WINAPI *real_GetDeviceCaps)(HDC, int);
static BOOL (WINAPI *real_SystemParametersInfoA)(UINT, UINT, PVOID, UINT);
static BOOL (WINAPI *real_TrackPopupMenu)(HMENU, UINT, int, int, int, HWND, const RECT *);
static BOOL (WINAPI *real_InvalidateRect)(HWND, const RECT *, BOOL);
static BOOL (WINAPI *real_GetUpdateRect)(HWND, LPRECT, BOOL);
static BOOL (WINAPI *real_UpdateWindow)(HWND);
static INT_PTR (WINAPI *real_DialogBoxParamA)(HINSTANCE, LPCSTR, HWND, DLGPROC, LPARAM);

/* ---- coordinates: logical (what the game sees) <-> physical (the screen) ---- */

static int to_phys(int v) { return (int)floor(v * g_scale + 0.5); }
static int to_log(int v) { return (int)floor(v / g_scale + 0.5); }

static void rect_to_log(RECT *r)
{
    SetRect(r, to_log(r->left), to_log(r->top), to_log(r->right), to_log(r->bottom));
}

/* The engines' window classes, with or without the "_<hex>" suffix the later builds add (essemm_8c40):
   the mate's pieces ("CHsmate" CodeHammer 1998-2000, "screenmatey" 1999, "essemm" AdTools 2000-2001) and the
   hidden trail window ("trail", "DSMTrail"). */
static BOOL class_is(const char *cls, const char *const *names)
{
    if (!HIWORD(cls)) return FALSE;
    /* otvdm names a 16-bit program's classes WIN16<instance, 4 hex digits><name> */
    if (!_strnicmp(cls, "WIN16", 5) && strlen(cls) > 9 && strspn(cls + 5, "0123456789ABCDEFabcdef") >= 4) cls += 9;
    for (; *names; names++) {
        size_t n = strlen(*names);
        if (!_strnicmp(cls, *names, n) && (cls[n] == 0 || cls[n] == '_')) return TRUE;
    }
    return FALSE;
}

/* RSPCA (16-bit CodeHammer engine) has one class per animal */
static const char *const MATE_CLASSES[] = { "CHsmate", "screenmatey", "essemm", "ScreenMatePoo", "foxy", "badgery",
                                            "cubby", "cubhousey", "rabbity", "scrappy", NULL };
static const char *const TRAIL_CLASSES[] = { "trail", "DSMTrail", NULL };

static BOOL window_is(HWND hwnd, const char *const *names)
{
    char cls[64];
    return hwnd && GetClassNameA(hwnd, cls, sizeof cls) && class_is(cls, names);
}

static BOOL is_foreign(HWND hwnd)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid != g_pid;
}

/* ---- the mate's windows ---- */

static Mate *find_mate(HWND hwnd)
{
    if (!hwnd) return NULL;
    for (int i = 0; i < MAX_MATES; i++)
        if (g_mates[i].hwnd == hwnd) return &g_mates[i];
    return NULL;
}

/* the entry of a mate window, made on first use (its WM_CREATE already asks for its rectangle) */
static Mate *mate_of(HWND hwnd)
{
    Mate *m = find_mate(hwnd);
    if (m || !window_is(hwnd, MATE_CLASSES)) return m;
    for (int i = 0; i < MAX_MATES; i++) {
        if (g_mates[i].hwnd) continue;
        m = &g_mates[i];
        memset(m, 0, sizeof *m);
        m->hwnd = hwnd;
        if (g_creating) {
            m->rc = g_create_rc;
        } else {
            real_GetWindowRect(hwnd, &m->rc);
            rect_to_log(&m->rc);
        }
        log_debug("mate window %p at %ld,%ld %ldx%ld", (void *)hwnd, m->rc.left, m->rc.top,
                  m->rc.right - m->rc.left, m->rc.bottom - m->rc.top);
        return m;
    }
    log_line("more than %d mate windows: %p not handled", MAX_MATES, (void *)hwnd);
    return NULL;
}

static void free_dib(HDC *dc, HBITMAP *bmp, HGDIOBJ *old)
{
    if (*dc) {
        SelectObject(*dc, *old);
        DeleteDC(*dc);
    }
    if (*bmp) DeleteObject(*bmp);
    *dc = NULL;
    *bmp = NULL;
}

static void mate_free(Mate *m)
{
    free_dib(&m->dc, &m->dib, &m->dib_old);
    free_dib(&m->pdc, &m->pdib, &m->pdib_old);
    memset(m, 0, sizeof *m);
}

/* a top-down 32-bit DIB selected into a new memory DC */
static BOOL make_dib(int w, int h, HDC *dc, HBITMAP *bmp, HGDIOBJ *old, DWORD **bits)
{
    free_dib(dc, bmp, old);
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB } };
    *dc = CreateCompatibleDC(NULL);
    *bmp = CreateDIBSection(*dc, &bi, DIB_RGB_COLORS, (void **)bits, NULL, 0);
    if (!*dc || !*bmp) {
        log_line("CreateDIBSection %dx%d failed", w, h);
        free_dib(dc, bmp, old);
        return FALSE;
    }
    *old = SelectObject(*dc, *bmp);
    return TRUE;
}

/* the paint bitmap at the window's logical size, key colour where the game paints nothing */
static BOOL mate_paint_target(Mate *m)
{
    int w = m->rc.right - m->rc.left, h = m->rc.bottom - m->rc.top;
    if (w <= 0 || h <= 0) return FALSE;
    if (!m->dc || w != m->w || h != m->h) {
        if (!make_dib(w, h, &m->dc, &m->dib, &m->dib_old, &m->bits)) return FALSE;
        m->w = w;
        m->h = h;
        for (int i = 0; i < w * h; i++) m->bits[i] = KEY_BGRX;
    }
    return TRUE;
}

static inline DWORD premul(DWORD px)
{
    return (px & 0xffffff) == KEY_BGRX ? 0 : (px | 0xff000000u);
}

/* logical picture -> physical picture with alpha: nearest neighbour, or bilinear on premultiplied pixels. Keyed:
   the game's opaque picture with the key colour as hole; else already premultiplied alpha. */
static inline DWORD pixel_in(DWORD px, BOOL keyed) { return keyed ? premul(px) : px; }

static void scale_pixels(const DWORD *src, int w, int h, DWORD *dst, int pw, int ph, BOOL keyed, BOOL smooth)
{
    if (!smooth || (pw == w && ph == h)) {
        int *xs = (int *)malloc(sizeof(int) * pw);
        for (int x = 0; x < pw; x++) xs[x] = (int)((long long)x * w / pw);
        for (int y = 0; y < ph; y++) {
            const DWORD *row = src + (size_t)((long long)y * h / ph) * w;
            DWORD *out = dst + (size_t)y * pw;
            for (int x = 0; x < pw; x++) out[x] = pixel_in(row[xs[x]], keyed);
        }
        free(xs);
        return;
    }
    for (int y = 0; y < ph; y++) {
        double fy = (y + 0.5) * h / ph - 0.5;
        int y0 = (int)floor(fy), ty = (int)((fy - y0) * 256);
        int y1 = y0 + 1;
        if (y0 < 0) y0 = 0;
        if (y1 > h - 1) y1 = h - 1;
        if (y0 > h - 1) y0 = h - 1;
        DWORD *out = dst + (size_t)y * pw;
        for (int x = 0; x < pw; x++) {
            double fx = (x + 0.5) * w / pw - 0.5;
            int x0 = (int)floor(fx), tx = (int)((fx - x0) * 256);
            int x1 = x0 + 1;
            if (x0 < 0) x0 = 0;
            if (x1 > w - 1) x1 = w - 1;
            if (x0 > w - 1) x0 = w - 1;
            DWORD p[4] = { pixel_in(src[y0 * w + x0], keyed), pixel_in(src[y0 * w + x1], keyed),
                           pixel_in(src[y1 * w + x0], keyed), pixel_in(src[y1 * w + x1], keyed) };
            int wt[4] = { (256 - tx) * (256 - ty), tx * (256 - ty), (256 - tx) * ty, tx * ty };
            DWORD r = 0;
            for (int s = 0; s < 32; s += 8) {
                unsigned v = 0;
                for (int k = 0; k < 4; k++) v += ((p[k] >> s) & 0xff) * wt[k];
                r |= ((v + 32768) >> 16) << s;
            }
            out[x] = r;
        }
    }
}

static void scale_picture(const Mate *m)
{
    scale_pixels(m->bits, m->w, m->h, m->pbits, m->pw, m->ph, TRUE, g_smooth);
}

static void write_bmp(const char *path, const DWORD *px, int w, int h)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    BITMAPINFOHEADER bh = { sizeof bh, w, -h, 1, 32, BI_RGB };
    BITMAPFILEHEADER fh = { 0x4D42, (DWORD)(sizeof fh + sizeof bh + (size_t)w * h * 4), 0, 0, sizeof fh + sizeof bh };
    fwrite(&fh, sizeof fh, 1, f);
    fwrite(&bh, sizeof bh, 1, f);
    fwrite(px, 4, (size_t)w * h, f);
    fclose(f);
}

/* a premultiplied picture over a checkerboard, as shots\<name> */
static void dump_picture(const char *name, const DWORD *bits, int w, int h)
{
    char path[MAX_PATH];
    DWORD *pic = (DWORD *)malloc((size_t)w * h * 4);
    if (!pic) return;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            DWORD p = bits[y * w + x], a = p >> 24;
            DWORD bg = ((x >> 3) + (y >> 3)) & 1 ? 0x60 : 0xa0, r = 0;
            for (int s = 0; s < 24; s += 8) r |= (((p >> s) & 0xff) + bg * (255 - a) / 255) << s;
            pic[y * w + x] = r;
        }
    game_path(path, name);
    write_bmp(path, pic, w, h);
    free(pic);
}

/* Test aid: a premultiplied picture as shots\<kind>_NNNN.bmp, at most every SMATE_SHOTS ms per series */
void screen_shot(ShotSeries *series, const DWORD *bits, int w, int h)
{
    DWORD now = GetTickCount();
    if (!g_shots_every || series->count >= (int)g_shots_max || (series->count && now - series->last < g_shots_every))
        return;
    char name[64];
    series->last = now;
    sprintf(name, "shots\\%s_%04d.bmp", series->kind, series->count++);
    dump_picture(name, bits, w, h);
    log_debug("shot %s", name);
}

/* Test aid (SMATE_SHOTS=<ms>): the logical screen with every mate window on a grey checkerboard, so the frames
   show what the user would see even on the hidden test desktop; and the physical picture of the window just
   presented, its transparent parts as checkerboard. Files go to shots\ in the game folder. */
static void dump_frame(const Mate *cur)
{
    DWORD now = GetTickCount();
    if (!g_shots_every || g_shots_n >= (int)g_shots_max || now - g_shots_last < g_shots_every) return;
    g_shots_last = now;
    int sw = to_log(GetSystemMetrics(SM_CXSCREEN)), sh = to_log(GetSystemMetrics(SM_CYSCREEN));
    DWORD *img = (DWORD *)malloc((size_t)sw * sh * 4);
    if (!img) return;
    for (int y = 0; y < sh; y++)
        for (int x = 0; x < sw; x++) img[y * sw + x] = ((x >> 4) + (y >> 4)) & 1 ? 0x909090 : 0xb0b0b0;
    for (int i = 0; i < MAX_MATES; i++) {
        const Mate *m = &g_mates[i];
        if (!m->hwnd || !m->bits || !m->presented || !real_IsWindowVisible(m->hwnd)) continue;
        for (int y = 0; y < m->h; y++) {
            int sy = m->rc.top + y;
            if (sy < 0 || sy >= sh) continue;
            for (int x = 0; x < m->w; x++) {
                int sx = m->rc.left + x;
                DWORD px = m->bits[y * m->w + x];
                if (sx >= 0 && sx < sw && (px & 0xffffff) != KEY_BGRX) img[sy * sw + sx] = px & 0xffffff;
            }
        }
    }
    char path[MAX_PATH], name[64];
    sprintf(name, "shots\\frame_%04d.bmp", g_shots_n);
    game_path(path, name);
    write_bmp(path, img, sw, sh);
    free(img);

    sprintf(name, "shots\\window_%04d.bmp", g_shots_n);
    dump_picture(name, cur->pbits, cur->pw, cur->ph);
    g_shots_n++;
}

/* the game's picture of the window -> the layered window, placed at its (scaled) position */
static void mate_present(Mate *m)
{
    if (!m->bits) return;
    int px = to_phys(m->rc.left), py = to_phys(m->rc.top);
    int pw = to_phys(m->rc.right) - px, ph = to_phys(m->rc.bottom) - py;
    if (pw <= 0 || ph <= 0) return;
    if (!m->pdc || pw != m->pw || ph != m->ph) {
        if (!make_dib(pw, ph, &m->pdc, &m->pdib, &m->pdib_old, &m->pbits)) return;
        m->pw = pw;
        m->ph = ph;
    }
    scale_picture(m);
    POINT dst = { px, py }, src = { 0, 0 };
    SIZE size = { pw, ph };
    BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    if (!UpdateLayeredWindow(m->hwnd, NULL, &dst, &size, m->pdc, &src, 0, &blend, ULW_ALPHA))
        log_line("UpdateLayeredWindow %p failed: %lu", (void *)m->hwnd, GetLastError());
    log_debug("present %p at %ld,%ld %ldx%ld", (void *)m->hwnd, m->rc.left, m->rc.top, m->rc.right - m->rc.left,
              m->rc.bottom - m->rc.top);
    m->moved = FALSE;
    m->presented = TRUE;
    dump_frame(m);
}

/* windows the game invalidated without UpdateWindow: paint them; windows it moved without repainting them: move
   them on the screen as they are */
static void panel_present(Panel *p, HDC dc);
static BOOL panel_bitmap(Panel *p);

static void flush_moves(void)
{
    for (int i = 0; i < MAX_MATES; i++) {
        Mate *m = &g_mates[i];
        if (m->hwnd && m->dirty) {
            m->dirty = FALSE;
            SendMessageA(m->hwnd, WM_PAINT, 0, 0);
        }
        if (m->hwnd && m->drawn) {
            m->drawn = FALSE;
            GdiFlush();
            mate_present(m);
        }
        if (!m->hwnd || !m->moved || !m->presented) continue;
        /* cleared first: SetWindowPos sends messages to the mate, whose procedure flushes again (endless) */
        m->moved = FALSE;
        log_debug("move without paint %p to %ld,%ld", (void *)m->hwnd, m->rc.left, m->rc.top);
        real_SetWindowPos(m->hwnd, NULL, to_phys(m->rc.left), to_phys(m->rc.top), 0, 0,
                          SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
    }
    /* panels drawn through a DC still held: shown after each message, the drawing may have changed */
    for (int i = 0; i < MAX_PANELS; i++) {
        Panel *p = &g_panels[i];
        if (!p->hwnd || !p->held || !IsWindowVisible(p->hwnd) || !panel_bitmap(p)) continue;
        HDC wdc = real_GetDC(p->hwnd);
        if (wdc) {
            panel_present(p, wdc);
            real_ReleaseDC(p->hwnd, wdc);
        }
    }
}

/* ---- window procedures: mouse positions in, moves out ---- */

/* client-area mouse messages carry client coordinates: physical -> logical */
static LPARAM mouse_to_log(UINT msg, LPARAM lp)
{
    if (msg < WM_MOUSEFIRST || msg > WM_MOUSELAST || msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL) return lp;
    int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
    return MAKELPARAM(to_log(x), to_log(y));
}

static LRESULT CALLBACK mate_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    lp = mouse_to_log(msg, lp);
    LRESULT r = CallWindowProcA(g_mate_proc, hwnd, msg, wp, lp);
    if (msg == WM_NCDESTROY) {
        Mate *m = find_mate(hwnd);
        if (m) mate_free(m);
    }
    flush_moves();
    return r;
}

/* the animation tick (100 ms timer on "trail"): late ticks are logged, a summary every minute */
static void tick_stats(void)
{
    static DWORD last, minute_start, n, late, worst;
    DWORD now = GetTickCount();
    if (last) {
        DWORD gap = now - last;
        n++;
        if (gap > 250) late++;
        if (gap > worst) worst = gap;
        if (gap > 500) log_line("animation tick late: %lu ms", gap);
    } else {
        minute_start = now;
    }
    last = now;
    if (now - minute_start >= 60000) {
        log_line("animation ticks in the last minute: %lu, %lu over 250 ms, longest gap %lu ms", n, late, worst);
        minute_start = now;
        n = late = worst = 0;
    }
}

static LRESULT CALLBACK trail_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_TIMER) {
        tick_stats();
        log_debug("tick");
    }
    LRESULT r = CallWindowProcA(g_trail_proc, hwnd, msg, wp, lp);
    flush_moves();
    return r;
}

static WNDPROC panel_class_proc(HWND hwnd)
{
    char cls[64];
    if (!GetClassNameA(hwnd, cls, sizeof cls)) return NULL;
    for (int i = 0; i < MAX_PANEL_CLASSES && g_panel_classes[i].proc; i++)
        if (!lstrcmpiA(g_panel_classes[i].name, cls)) return g_panel_classes[i].proc;
    return NULL;
}

/* a panel class, by name or by the atom RegisterClass gave it (ATL creates its windows by atom) */
static BOOL panel_class_name(LPCSTR cls)
{
    for (int i = 0; i < MAX_PANEL_CLASSES && g_panel_classes[i].proc; i++)
        if (HIWORD(cls) ? !lstrcmpiA(g_panel_classes[i].name, cls) : g_panel_classes[i].atom == LOWORD(cls))
            return TRUE;
    return FALSE;
}

static Panel *find_panel(HWND hwnd)
{
    for (int i = 0; hwnd && i < MAX_PANELS; i++)
        if (g_panels[i].hwnd == hwnd) return &g_panels[i];
    return NULL;
}

/* the panel entry of a window of a panel class, made on first use */
static Panel *panel_of(HWND hwnd)
{
    Panel *p = find_panel(hwnd);
    if (p || !hwnd || !panel_class_proc(hwnd)) return p;
    for (int i = 0; i < MAX_PANELS; i++)
        if (!g_panels[i].hwnd) {
            g_panels[i].hwnd = hwnd;
            return &g_panels[i];
        }
    log_line("panel %p: no room, not scaled", (void *)hwnd);
    return NULL;
}

/* the panel's logical bitmap, at its current logical client size; content kept while the size stays */
static BOOL panel_bitmap(Panel *p)
{
    RECT rc;
    real_GetClientRect(p->hwnd, &rc);
    int w = to_log(rc.right), h = to_log(rc.bottom);
    if (w <= 0 || h <= 0) return FALSE;
    if (p->dc && w == p->w && h == p->h) return TRUE;
    if (p->dc) {
        /* a new bitmap in the same DC: a program may keep the DC it got (16-bit VB forms are CS_OWNDC) */
        BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB } };
        DWORD *bits;
        HBITMAP dib = CreateDIBSection(p->dc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
        if (!dib) return FALSE;
        if (p->keyed)
            for (int i = 0; i < w * h; i++) bits[i] = KEY_BGRX;
        for (int y = 0; y < min(h, p->h); y++)              /* what it drew stays */
            memcpy(bits + (size_t)y * w, p->bits + (size_t)y * p->w, (size_t)min(w, p->w) * 4);
        SelectObject(p->dc, dib);
        DeleteObject(p->dib);
        p->dib = dib;
        p->bits = bits;
    } else if (!make_dib(w, h, &p->dc, &p->dib, &p->dib_old, &p->bits)) return FALSE;
    p->w = w;
    p->h = h;
    return TRUE;
}

/* the panel or the window it is part of became colour keyed (key_panel) */
static BOOL panel_keyed(const Panel *p)
{
    const Panel *root = p->keyed ? p : find_panel(GetAncestor(p->hwnd, GA_ROOT));
    return root && root->keyed;
}

/* the logical bitmap, enlarged into the window */
static void panel_present(Panel *p, HDC dc)
{
    BOOL keyed = panel_keyed(p);
    RECT rc;
    real_GetClientRect(p->hwnd, &rc);
    GdiFlush();
    SetStretchBltMode(dc, g_smooth && !keyed ? HALFTONE : COLORONCOLOR);  /* the key colour stays exact */
    SetBrushOrgEx(dc, 0, 0, NULL);
    StretchBlt(dc, 0, 0, rc.right, rc.bottom, p->dc, 0, 0, p->w, p->h, SRCCOPY);
    /* test aid: keyed panels drawn through a held DC, and top-level panels (PrintWindow misses what is drawn
       outside WM_PAINT) */
    if (g_shots_every && (keyed ? p->held : !(GetWindowLongA(p->hwnd, GWL_STYLE) & WS_CHILD))) {
        static ShotSeries shots[MAX_PANELS];
        static char kinds[MAX_PANELS][16];
        int i = (int)(p - g_panels);
        if (!shots[i].kind) sprintf(kinds[i], "%s%d", keyed ? "keyed" : "panel", i), shots[i].kind = kinds[i];
        DWORD *pic = (DWORD *)malloc((size_t)p->w * p->h * 4);   /* key colour -> transparent, the rest opaque */
        if (pic) {
            for (int k = 0; k < p->w * p->h; k++)
                pic[k] = (p->bits[k] & 0xffffff) == KEY_BGRX ? 0 : p->bits[k] | 0xff000000u;
            screen_shot(&shots[i], pic, p->w, p->h);
            free(pic);
        }
    }
}

/* messages with coordinates, physical -> logical, for the game's window procedures */
static LPARAM msg_to_log(UINT msg, LPARAM lp)
{
    if (msg == WM_NCHITTEST || (msg >= WM_NCMOUSEMOVE && msg <= WM_NCXBUTTONDBLCLK) || msg == WM_SIZE ||
        msg == WM_MOVE || msg == WM_CONTEXTMENU) {
        if (msg == WM_CONTEXTMENU && lp == -1) return lp;
        return MAKELPARAM(to_log((short)LOWORD(lp)), to_log((short)HIWORD(lp)));
    }
    return mouse_to_log(msg, lp);
}

/* and back, when the game hands them to DefWindowProc (dragging by HTCAPTION, sizing) */
static LPARAM msg_to_phys(UINT msg, LPARAM lp)
{
    if (msg == WM_NCHITTEST || (msg >= WM_NCMOUSEMOVE && msg <= WM_NCXBUTTONDBLCLK) || msg == WM_CONTEXTMENU ||
        (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST && msg != WM_MOUSEWHEEL && msg != WM_MOUSEHWHEEL)) {
        if (msg == WM_CONTEXTMENU && lp == -1) return lp;
        return MAKELPARAM(to_phys((short)LOWORD(lp)), to_phys((short)HIWORD(lp)));
    }
    return lp;
}

/* the class's own procedure comes from the slot, not from the window's class name: a class the mate derives from a
   wrapped one (ATL superclassing: AxFlashWindow from AtlAxWin) gets our procedure of the base class as its base,
   and that must go on to the base class's procedure, not back to the derived one */
static LRESULT panel_proc(int slot, HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    WNDPROC proc = g_panel_classes[slot].proc;
    panel_of(hwnd);
    LRESULT r = proc ? CallWindowProcA(proc, hwnd, msg, wp, msg_to_log(msg, lp)) : DefWindowProcA(hwnd, msg, wp, lp);
    if (msg == WM_NCDESTROY) {
        Panel *p = find_panel(hwnd);
        if (p) {
            if (p->dc) free_dib(&p->dc, &p->dib, &p->dib_old);
            memset(p, 0, sizeof *p);
        }
    }
    flush_moves();
    return r;
}

/* UpdateLayeredWindow of a window the mate draws itself (the AdTools mates take it through GetProcAddress and
   draw their Flash character with it): the picture is logical, so position, size and pixels go physical */
static BOOL(WINAPI *real_UpdateLayeredWindow)(HWND, HDC, POINT *, SIZE *, HDC, POINT *, COLORREF, BLENDFUNCTION *,
                                               DWORD);
static struct {
    HDC dc, pdc;
    HBITMAP dib, pdib;
    HGDIOBJ old, pold;
    DWORD *bits, *pbits;
    int w, h, pw, ph;
} g_ulw;

BOOL WINAPI screen_UpdateLayeredWindow(HWND hwnd, HDC dst_dc, POINT *dst, SIZE *size, HDC src_dc, POINT *src,
                                       COLORREF key, BLENDFUNCTION *blend, DWORD flags)
{
    if (g_scale == 1.0 || !find_panel(hwnd))
        return real_UpdateLayeredWindow(hwnd, dst_dc, dst, size, src_dc, src, key, blend, flags);
    POINT pdst = { 0, 0 };
    if (dst) pdst.x = to_phys(dst->x), pdst.y = to_phys(dst->y);
    if (!size || !src_dc)
        return real_UpdateLayeredWindow(hwnd, dst_dc, dst ? &pdst : NULL, size, src_dc, src, key, blend, flags);
    int w = size->cx, h = size->cy, pw = to_phys(w), ph = to_phys(h);
    if (w <= 0 || h <= 0) return real_UpdateLayeredWindow(hwnd, dst_dc, dst ? &pdst : NULL, size, src_dc, src, key, blend, flags);
    if ((w != g_ulw.w || h != g_ulw.h) && !make_dib(w, h, &g_ulw.dc, &g_ulw.dib, &g_ulw.old, &g_ulw.bits)) return FALSE;
    g_ulw.w = w, g_ulw.h = h;
    if ((pw != g_ulw.pw || ph != g_ulw.ph) && !make_dib(pw, ph, &g_ulw.pdc, &g_ulw.pdib, &g_ulw.pold, &g_ulw.pbits))
        return FALSE;
    g_ulw.pw = pw, g_ulw.ph = ph;
    BitBlt(g_ulw.dc, 0, 0, w, h, src_dc, src ? src->x : 0, src ? src->y : 0, SRCCOPY);
    GdiFlush();
    BOOL alpha = (flags & ULW_ALPHA) != 0;
    scale_pixels(g_ulw.bits, w, h, g_ulw.pbits, pw, ph, FALSE, g_smooth && alpha);
    POINT origin = { 0, 0 };
    SIZE psize = { pw, ph };
    static ShotSeries shots = { "layered" };
    screen_shot(&shots, g_ulw.pbits, pw, ph);
    log_trace("UpdateLayeredWindow %p at %ld,%ld %dx%d", (void *)hwnd, dst ? dst->x : -1, dst ? dst->y : -1, w, h);
    return real_UpdateLayeredWindow(hwnd, dst_dc, dst ? &pdst : NULL, &psize, g_ulw.pdc, &origin, key, blend, flags);
}

static LRESULT (WINAPI *real_DefWindowProcA)(HWND, UINT, WPARAM, LPARAM);

static LRESULT WINAPI my_DefWindowProcA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (find_panel(hwnd) || find_mate(hwnd)) lp = msg_to_phys(msg, lp);
    return real_DefWindowProcA(hwnd, msg, wp, lp);
}

#define PANEL_PROC(n) \
    static LRESULT CALLBACK panel_proc_##n(HWND h, UINT m, WPARAM w, LPARAM l) { return panel_proc(n, h, m, w, l); }
PANEL_PROC(0) PANEL_PROC(1) PANEL_PROC(2) PANEL_PROC(3) PANEL_PROC(4) PANEL_PROC(5) PANEL_PROC(6) PANEL_PROC(7)
PANEL_PROC(8) PANEL_PROC(9) PANEL_PROC(10) PANEL_PROC(11) PANEL_PROC(12) PANEL_PROC(13) PANEL_PROC(14) PANEL_PROC(15)
PANEL_PROC(16) PANEL_PROC(17) PANEL_PROC(18) PANEL_PROC(19) PANEL_PROC(20) PANEL_PROC(21) PANEL_PROC(22)
PANEL_PROC(23) PANEL_PROC(24) PANEL_PROC(25) PANEL_PROC(26) PANEL_PROC(27) PANEL_PROC(28) PANEL_PROC(29)
PANEL_PROC(30) PANEL_PROC(31)
static const WNDPROC g_panel_procs[MAX_PANEL_CLASSES] = {
    panel_proc_0, panel_proc_1, panel_proc_2, panel_proc_3, panel_proc_4, panel_proc_5, panel_proc_6, panel_proc_7,
    panel_proc_8, panel_proc_9, panel_proc_10, panel_proc_11, panel_proc_12, panel_proc_13, panel_proc_14,
    panel_proc_15, panel_proc_16, panel_proc_17, panel_proc_18, panel_proc_19, panel_proc_20, panel_proc_21,
    panel_proc_22, panel_proc_23, panel_proc_24, panel_proc_25, panel_proc_26, panel_proc_27, panel_proc_28,
    panel_proc_29, panel_proc_30, panel_proc_31,
};

/* our window procedure for a class the mate registers: mates, trails, and panels (every other class) */
static WNDPROC wrap_class(const char *name, WNDPROC proc)
{
    if (class_is(name, MATE_CLASSES)) {
        g_mate_proc = proc;
        return mate_proc;
    }
    if (class_is(name, TRAIL_CLASSES)) {
        g_trail_proc = proc;
        return trail_proc;
    }
    if (!HIWORD(name)) return proc;
    for (int i = 0; i < MAX_PANEL_CLASSES; i++)
        if (!g_panel_classes[i].proc || !lstrcmpiA(g_panel_classes[i].name, name)) {
            lstrcpynA(g_panel_classes[i].name, name, sizeof g_panel_classes[i].name);
            g_panel_classes[i].proc = proc;
            log_debug("panel class %s", name);
            return g_panel_procs[i];
        }
    log_line("panel class %s: no room, not scaled", name);
    return proc;
}

static ATOM class_registered(WNDPROC proc, ATOM atom)
{
    for (int i = 0; i < MAX_PANEL_CLASSES; i++)
        if (g_panel_procs[i] == proc) g_panel_classes[i].atom = atom;
    return atom;
}

static ATOM WINAPI my_RegisterClassA(const WNDCLASSA *wc)
{
    WNDCLASSA c = *wc;
    c.lpfnWndProc = wrap_class(c.lpszClassName, c.lpfnWndProc);
    return class_registered(c.lpfnWndProc, real_RegisterClassA(&c));
}

static ATOM (WINAPI *real_RegisterClassExA)(const WNDCLASSEXA *);

static ATOM WINAPI my_RegisterClassExA(const WNDCLASSEXA *wc)
{
    WNDCLASSEXA c = *wc;
    c.lpfnWndProc = wrap_class(c.lpszClassName, c.lpfnWndProc);
    return class_registered(c.lpfnWndProc, real_RegisterClassExA(&c));
}

/* ---- dialogs ---- */

static INT_PTR CALLBACK dialog_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    DLGPROC proc = (DLGPROC)GetPropA(hwnd, PROP_PROC);
    if (!proc) {
        proc = g_pending_dlgproc;
        SetPropA(hwnd, PROP_PROC, (HANDLE)proc);
        if (g_pending_picture) SetPropA(hwnd, PROP_PICTURE, (HANDLE)1);
    }
    BOOL picture = GetPropA(hwnd, PROP_PICTURE) != NULL;
    if (picture) lp = mouse_to_log(msg, lp);
    INT_PTR r = proc ? proc(hwnd, msg, wp, lp) : FALSE;
    if (msg == WM_INITDIALOG && !picture) {
        RECT wa, rc;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        real_GetWindowRect(hwnd, &rc);
        int w = rc.right - rc.left, h = rc.bottom - rc.top;
        real_SetWindowPos(hwnd, NULL, wa.left + (wa.right - wa.left - w) / 2, wa.top + (wa.bottom - wa.top - h) / 2,
                          0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    } else if (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL && !r && !picture) {
        EndDialog(hwnd, IDCANCEL);
        r = TRUE;
    } else if (msg == WM_NCDESTROY) {
        RemovePropA(hwnd, PROP_PROC);
        RemovePropA(hwnd, PROP_PICTURE);
        if (g_pic.hwnd == hwnd) {
            free_dib(&g_pic.dc, &g_pic.dib, &g_pic.dib_old);
            g_pic.hwnd = NULL;
        }
    }
    return r;
}

/* the number of controls in a dialog template (DLGTEMPLATE or DLGTEMPLATEEX), -1 when unknown */
static int template_controls(const WORD *t)
{
    if (!t) return -1;
    if (t[0] == 1 && t[1] == 0xFFFF) return t[8]; /* DLGTEMPLATEEX: dlgVer, signature, helpID, exStyle, style, cDlgItems */
    return ((const DLGTEMPLATE *)t)->cdit;
}

static int dialog_controls(HINSTANCE inst, LPCSTR tmpl)
{
    HRSRC res = FindResourceA(inst, tmpl, (LPCSTR)RT_DIALOG);
    return template_controls(res ? (const WORD *)LockResource(LoadResource(inst, res)) : NULL);
}

static INT_PTR WINAPI my_DialogBoxParamA(HINSTANCE inst, LPCSTR tmpl, HWND owner, DLGPROC proc, LPARAM param)
{
    int controls = dialog_controls(inst, tmpl);
    log_debug("dialog %u, %d controls", (unsigned)(ULONG_PTR)tmpl, controls);
    g_pending_dlgproc = proc;
    g_pending_picture = controls == 0;
    return real_DialogBoxParamA(inst, tmpl, owner, dialog_proc, param);
}

/* otvdm's DialogBox16 and CreateDialog16, with the template made in memory */
static INT_PTR (WINAPI *real_DialogBoxIndirectParamA)(HINSTANCE, LPCDLGTEMPLATEA, HWND, DLGPROC, LPARAM);
static HWND (WINAPI *real_CreateDialogIndirectParamA)(HINSTANCE, LPCDLGTEMPLATEA, HWND, DLGPROC, LPARAM);

static INT_PTR WINAPI my_DialogBoxIndirectParamA(HINSTANCE inst, LPCDLGTEMPLATEA tmpl, HWND owner, DLGPROC proc,
                                                 LPARAM param)
{
    int controls = template_controls((const WORD *)tmpl);
    log_debug("dialog in memory, %d controls", controls);
    g_pending_dlgproc = proc;
    g_pending_picture = controls == 0;
    return real_DialogBoxIndirectParamA(inst, tmpl, owner, dialog_proc, param);
}

static HWND WINAPI my_CreateDialogIndirectParamA(HINSTANCE inst, LPCDLGTEMPLATEA tmpl, HWND owner, DLGPROC proc,
                                                 LPARAM param)
{
    int controls = template_controls((const WORD *)tmpl);
    log_debug("modeless dialog in memory, %d controls", controls);
    if (controls) return real_CreateDialogIndirectParamA(inst, tmpl, owner, proc, param);  /* only pictures */
    g_pending_dlgproc = proc;
    g_pending_picture = controls == 0;
    return real_CreateDialogIndirectParamA(inst, tmpl, owner, dialog_proc, param);
}

/* ---- window geometry ---- */

static HWND WINAPI my_CreateWindowExA(DWORD ex, LPCSTR cls, LPCSTR title, DWORD style, int x, int y, int w, int h,
                                      HWND parent, HMENU menu, HINSTANCE inst, LPVOID param)
{
    if (!class_is(cls, MATE_CLASSES)) {
        /* a panel, or a control on a panel: logical position and size -> physical */
        if (panel_class_name(cls) || find_panel(parent)) {
            if (x != CW_USEDEFAULT) x = to_phys(x), y = to_phys(y);
            if (w != CW_USEDEFAULT) w = to_phys(w), h = to_phys(h);
        }
        HWND hwnd = real_CreateWindowExA(ex, cls, title, style, x, y, w, h, parent, menu, inst, param);
        log_debug("CreateWindowEx %s \"%s\" at %d,%d %dx%d style 0x%lx parent %p -> %p%s", HIWORD(cls) ? cls : "#atom",
                  title ? title : "", x, y, w, h, style, (void *)parent, (void *)hwnd, find_panel(hwnd) ? " (panel)" : "");
        panel_of(hwnd);
        return hwnd;
    }
    SetRect(&g_create_rc, x, y, x + w, y + h);
    g_creating = TRUE;
    HWND hwnd = real_CreateWindowExA(ex | WS_EX_LAYERED, cls, title, style, to_phys(x), to_phys(y),
                                     to_phys(x + w) - to_phys(x), to_phys(y + h) - to_phys(y), parent, menu, inst, param);
    if (hwnd) mate_of(hwnd);
    g_creating = FALSE;
    return hwnd;
}

static BOOL WINAPI my_GetWindowRect(HWND hwnd, LPRECT r)
{
    Mate *m = mate_of(hwnd);
    if (m) {
        *r = m->rc;
        return TRUE;
    }
    BOOL ok = FALSE;
    if (is_foreign(hwnd))
        ok = SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, r, sizeof *r));
    if (!ok) ok = real_GetWindowRect(hwnd, r);
    if (ok) rect_to_log(r);
    return ok;
}

static BOOL WINAPI my_GetClientRect(HWND hwnd, LPRECT r)
{
    Mate *m = mate_of(hwnd);
    if (m) {
        SetRect(r, 0, 0, m->rc.right - m->rc.left, m->rc.bottom - m->rc.top);
        return TRUE;
    }
    BOOL ok = real_GetClientRect(hwnd, r);
    if (ok) rect_to_log(r);
    return ok;
}

/* a window that copies its own picture (own_copy) shows the desktop again where it went */
static void panel_moved(HWND hwnd)
{
    Panel *p = find_panel(hwnd);
    if (p && p->own_copy && panel_bitmap(p))
        for (int k = 0; k < p->w * p->h; k++) p->bits[k] = KEY_BGRX;
}

static BOOL WINAPI my_SetWindowPos(HWND hwnd, HWND after, int x, int y, int cx, int cy, UINT flags)
{
    if (find_panel(hwnd)) log_debug("SetWindowPos panel %d,%d %dx%d flags 0x%x", x, y, cx, cy, flags);
    log_trace("SetWindowPos %p after %p %d,%d %dx%d flags 0x%x", (void *)hwnd, (void *)after, x, y, cx, cy, flags);
    if (window_is(hwnd, TRAIL_CLASSES)) return TRUE;
    /* Windows 3.x neither moved nor sized a window it hid: Maria "parks" hers far away so at each step and shows it
       again without a move. (A move with SWP_SHOWWINDOW stays: the CodeHammer mates place themselves so.) */
    if (g_vdm_dir[0] && (flags & SWP_HIDEWINDOW)) flags |= SWP_NOMOVE | SWP_NOSIZE;
    Mate *m = mate_of(hwnd);
    if (!m) {
        if (!(flags & SWP_NOMOVE)) x = to_phys(x), y = to_phys(y);
        if (!(flags & SWP_NOSIZE)) cx = to_phys(cx), cy = to_phys(cy);
        BOOL ok = real_SetWindowPos(hwnd, after, x, y, cx, cy, flags);
        if (~flags & (SWP_NOMOVE | SWP_NOSIZE)) panel_moved(hwnd);
        return ok;
    }
    RECT rc = m->rc;
    if (!(flags & SWP_NOMOVE)) OffsetRect(&rc, x - rc.left, y - rc.top);
    if (!(flags & SWP_NOSIZE)) rc.right = rc.left + cx, rc.bottom = rc.top + cy;
    if (!EqualRect(&rc, &m->rc)) {
        m->rc = rc;
        m->moved = TRUE;
    }
    /* the position reaches the screen with the next picture (or flush_moves); order and visibility now */
    if (!(flags & SWP_NOZORDER) || (flags & (SWP_SHOWWINDOW | SWP_HIDEWINDOW)))
        return real_SetWindowPos(hwnd, after, 0, 0, 0, 0, flags | SWP_NOMOVE | SWP_NOSIZE);
    return TRUE;
}

static BOOL WINAPI my_MoveWindow(HWND hwnd, int x, int y, int w, int h, BOOL repaint)
{
    log_trace("MoveWindow %p %d,%d %dx%d", (void *)hwnd, x, y, w, h);
    if (window_is(hwnd, TRAIL_CLASSES)) return TRUE;
    if (mate_of(hwnd))
        return my_SetWindowPos(hwnd, NULL, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE | (repaint ? 0 : SWP_NOREDRAW));
    BOOL ok = real_MoveWindow(hwnd, to_phys(x), to_phys(y), to_phys(w), to_phys(h), repaint);
    panel_moved(hwnd);
    return ok;
}

static BOOL WINAPI my_InvalidateRect(HWND hwnd, const RECT *r, BOOL erase)
{
    Mate *m = find_mate(hwnd);
    if (m) m->dirty = TRUE;
    if (r && hwnd) {
        RECT p = { to_phys(r->left), to_phys(r->top), to_phys(r->right), to_phys(r->bottom) };
        return real_InvalidateRect(hwnd, &p, erase);
    }
    return real_InvalidateRect(hwnd, r, erase);
}

static BOOL WINAPI my_UpdateWindow(HWND hwnd)
{
    if (is_foreign(hwnd)) return TRUE; /* the old "repaint everything under me" before a screen copy */
    Mate *m = find_mate(hwnd);
    if (!m || !m->dirty) return real_UpdateWindow(hwnd);
    m->dirty = FALSE;
    SendMessageA(hwnd, WM_PAINT, 0, 0);
    return TRUE;
}

static BOOL WINAPI my_GetUpdateRect(HWND hwnd, LPRECT r, BOOL erase)
{
    BOOL res = real_GetUpdateRect(hwnd, r, erase);
    if (r) rect_to_log(r);
    return res;
}

static BOOL WINAPI my_IsWindowVisible(HWND hwnd)
{
    if (!real_IsWindowVisible(hwnd)) return FALSE;
    if (!is_foreign(hwnd)) return TRUE;
    DWORD cloaked = 0;
    return !(SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof cloaked)) && cloaked);
}

/* ---- painting ---- */

static HDC WINAPI my_BeginPaint(HWND hwnd, LPPAINTSTRUCT ps)
{
    Mate *m = mate_of(hwnd);
    log_trace("BeginPaint %p%s", (void *)hwnd, m ? " (mate)" : "");
    if (!m && GetPropA(hwnd, PROP_PICTURE)) {
        if (!real_BeginPaint(hwnd, &g_pic.ps)) return NULL;
        RECT rc;
        real_GetClientRect(hwnd, &rc);
        int w = to_log(rc.right), h = to_log(rc.bottom);
        *ps = g_pic.ps;
        if (w <= 0 || h <= 0) return ps->hdc;
        if (!g_pic.dc || w != g_pic.w || h != g_pic.h) {
            if (!make_dib(w, h, &g_pic.dc, &g_pic.dib, &g_pic.dib_old, &g_pic.bits)) return ps->hdc;
            g_pic.w = w;
            g_pic.h = h;
        }
        g_pic.hwnd = hwnd;
        FillRect(g_pic.dc, &(RECT){ 0, 0, w, h }, GetSysColorBrush(COLOR_3DFACE));
        ps->hdc = g_pic.dc;
        ps->fErase = FALSE;
        SetRect(&ps->rcPaint, 0, 0, w, h);
        return g_pic.dc;
    }
    Panel *p = m ? NULL : find_panel(hwnd);
    if (p) {
        if (!real_BeginPaint(hwnd, &p->ps)) return NULL;
        *ps = p->ps;
        if (!panel_bitmap(p)) return ps->hdc;
        ps->hdc = p->dc;
        ps->fErase = FALSE;
        SetRect(&ps->rcPaint, to_log(p->ps.rcPaint.left), to_log(p->ps.rcPaint.top), to_log(p->ps.rcPaint.right) + 1,
                to_log(p->ps.rcPaint.bottom) + 1);
        return p->dc;
    }
    if (!m) return real_BeginPaint(hwnd, ps);
    m->dirty = FALSE;                   /* BeginPaint validates the window, as in Windows */
    if (!real_BeginPaint(hwnd, &m->ps)) return NULL;
    if (!mate_paint_target(m)) {
        *ps = m->ps;
        return ps->hdc;
    }
    *ps = m->ps;
    ps->hdc = m->dc;
    ps->fErase = FALSE;
    SetRect(&ps->rcPaint, 0, 0, m->w, m->h);
    return m->dc;
}

static BOOL WINAPI my_EndPaint(HWND hwnd, const PAINTSTRUCT *ps)
{
    if (hwnd == g_pic.hwnd && g_pic.dc && ps->hdc == g_pic.dc) {
        RECT rc;
        real_GetClientRect(hwnd, &rc);
        GdiFlush();
        HDC dc = g_pic.ps.hdc;
        SetStretchBltMode(dc, g_smooth ? HALFTONE : COLORONCOLOR);
        SetBrushOrgEx(dc, 0, 0, NULL);
        StretchBlt(dc, 0, 0, rc.right, rc.bottom, g_pic.dc, 0, 0, g_pic.w, g_pic.h, SRCCOPY);
        return real_EndPaint(hwnd, &g_pic.ps);
    }
    Panel *p = find_panel(hwnd);
    if (p && p->dc && ps->hdc == p->dc) {
        panel_present(p, p->ps.hdc);
        return real_EndPaint(hwnd, &p->ps);
    }
    Mate *m = find_mate(hwnd);
    if (!m || ps->hdc != m->dc) return real_EndPaint(hwnd, ps);
    GdiFlush();
    mate_present(m);
    return real_EndPaint(hwnd, &m->ps);
}

static HDC screen_dc_got(HWND hwnd, HDC dc);

static HDC WINAPI my_GetDC(HWND hwnd)
{
    return screen_dc_got(hwnd, real_GetDC(hwnd));
}

/* otvdm's GetDC16 */
static HDC (WINAPI *real_GetDCEx)(HWND, HRGN, DWORD);

static HDC WINAPI my_GetDCEx(HWND hwnd, HRGN clip, DWORD flags)
{
    HDC dc = real_GetDCEx(hwnd, clip, flags);
    return (!hwnd || hwnd == GetDesktopWindow() || find_mate(hwnd) || find_panel(hwnd)) ? screen_dc_got(hwnd, dc) : dc;
}

/* a DC the mate got: the screen's is remembered (copies from it give the key colour), a panel's is its bitmap's */
static HDC screen_dc_got(HWND hwnd, HDC dc)
{
    log_trace("GetDC %p -> %p", (void *)hwnd, (void *)dc);
    if (dc && (!hwnd || hwnd == GetDesktopWindow())) {
        for (int i = 0; i < MAX_SCREEN_DCS; i++)
            if (!g_screen_dcs[i]) {
                g_screen_dcs[i] = dc;
                break;
            }
    } else if (dc && find_mate(hwnd)) {
        /* drawing on a mate outside WM_PAINT (Screen Mate Poo does all its drawing so): into its logical bitmap,
           presented at ReleaseDC */
        Mate *m = find_mate(hwnd);
        if (m->drawn) {                 /* the previous frame */
            GdiFlush();
            mate_present(m);
        }
        if (mate_paint_target(m)) {
            log_trace("GetDC %p: the mate's bitmap %p", (void *)hwnd, (void *)m->dc);
            real_ReleaseDC(hwnd, dc);
            m->drawn = TRUE;
            return m->dc;
        }
        log_debug("GetDC on mate window %p: no bitmap", (void *)hwnd);
    } else if (dc) {
        /* drawing on a panel outside WM_PAINT: into the logical bitmap, shown at ReleaseDC */
        Panel *p = find_panel(hwnd);
        if (p && panel_bitmap(p)) {
            real_ReleaseDC(hwnd, dc);
            p->held = TRUE;
            return p->dc;
        }
    }
    return dc;
}

static int WINAPI my_ReleaseDC(HWND hwnd, HDC dc)
{
    Mate *m = find_mate(hwnd);
    log_trace("ReleaseDC %p %p%s", (void *)hwnd, (void *)dc, m && dc == m->dc ? " (mate's bitmap)" : "");
    if (m && m->drawn) {
        m->drawn = FALSE;
        GdiFlush();
        mate_present(m);
    }
    if (m && dc && dc == m->dc) return 1;
    Panel *p = find_panel(hwnd);
    if (p && dc && dc == p->dc) {
        p->held = FALSE;
        HDC wdc = real_GetDC(hwnd);
        if (wdc) {
            panel_present(p, wdc);
            real_ReleaseDC(hwnd, wdc);
        }
        return 1;
    }
    for (int i = 0; i < MAX_SCREEN_DCS; i++)
        if (g_screen_dcs[i] == dc) g_screen_dcs[i] = NULL;
    return real_ReleaseDC(hwnd, dc);
}

static BOOL is_screen_dc(HDC dc)
{
    for (int i = 0; i < MAX_SCREEN_DCS; i++)
        if (dc && g_screen_dcs[i] == dc) return TRUE;
    return FALSE;
}

/* ---- the screen as a canvas: the 16-bit Mole draws itself on a CreateDC("DISPLAY") DC, over a copy of what was
   under it that it puts back after. Windows composes the desktop, so such drawing is not seen (or not kept): it
   goes to a click-through, colour-keyed window over the whole screen instead, and copies from that DC come from
   the same picture (the key colour where nothing was drawn, so putting it back leaves no trace). ---- */
#define MAX_DISPLAY_DCS 8
static HDC g_display_dcs[MAX_DISPLAY_DCS];
static struct { HWND hwnd; HDC dc; HBITMAP dib; HGDIOBJ old; DWORD *bits; int w, h; } g_overlay;
static HDC (WINAPI *real_CreateDCA)(LPCSTR, LPCSTR, LPCSTR, const DEVMODEA *);
static BOOL (WINAPI *real_DeleteDC)(HDC);

static BOOL is_display_dc(HDC dc)
{
    for (int i = 0; i < MAX_DISPLAY_DCS; i++)
        if (dc && g_display_dcs[i] == dc) return TRUE;
    return FALSE;
}

static HDC WINAPI my_CreateDCA(LPCSTR driver, LPCSTR device, LPCSTR output, const DEVMODEA *dm)
{
    HDC dc = real_CreateDCA(driver, device, output, dm);
    if (dc && driver && !lstrcmpiA(driver, "DISPLAY") && !device)
        for (int i = 0; i < MAX_DISPLAY_DCS; i++)
            if (!g_display_dcs[i]) {
                g_display_dcs[i] = dc;
                break;
            }
    return dc;
}

static BOOL WINAPI my_DeleteDC(HDC dc)
{
    for (int i = 0; i < MAX_DISPLAY_DCS; i++)
        if (g_display_dcs[i] == dc) g_display_dcs[i] = NULL;
    return real_DeleteDC(dc);
}

static LRESULT CALLBACK overlay_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        GdiFlush();
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchBlt(dc, 0, 0, rc.right, rc.bottom, g_overlay.dc, 0, 0, g_overlay.w, g_overlay.h, SRCCOPY);
        EndPaint(hwnd, &ps);
        static ShotSeries shots = { "canvas" };
        if (g_shots_every) {                        /* test aid: the drawn part opaque, the rest transparent */
            DWORD *pic = (DWORD *)malloc((size_t)g_overlay.w * g_overlay.h * 4);
            if (pic) {
                for (int k = 0; k < g_overlay.w * g_overlay.h; k++)
                    pic[k] = (g_overlay.bits[k] & 0xffffff) == KEY_BGRX ? 0 : g_overlay.bits[k] | 0xff000000u;
                screen_shot(&shots, pic, g_overlay.w, g_overlay.h);
                free(pic);
            }
        }
        return 0;
    }
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* the canvas window, made on the thread that first draws on the screen (its messages go through that program's
   message loop) */
static BOOL overlay_ready(void)
{
    if (g_overlay.hwnd) return TRUE;
    int pw = GetSystemMetrics(SM_CXSCREEN), ph = GetSystemMetrics(SM_CYSCREEN), w = to_log(pw), h = to_log(ph);
    if (!g_overlay.dc) {
        if (!make_dib(w, h, &g_overlay.dc, &g_overlay.dib, &g_overlay.old, &g_overlay.bits)) return FALSE;
        for (int i = 0; i < w * h; i++) g_overlay.bits[i] = KEY_BGRX;
        g_overlay.w = w;
        g_overlay.h = h;
    }
    HINSTANCE inst = GetModuleHandleA(NULL);
    WNDCLASSA wc = { 0, overlay_proc, 0, 0, inst, NULL, NULL, NULL, NULL, "ScreenMatesCanvas" };
    RegisterClassA(&wc);
    g_overlay.hwnd = CreateWindowExA(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST |
                                     WS_EX_NOACTIVATE, wc.lpszClassName, "", WS_POPUP, 0, 0, pw, ph, NULL, NULL, inst,
                                     NULL);
    if (!g_overlay.hwnd) {
        log_line("canvas window: error %lu", GetLastError());
        return FALSE;
    }
    SetLayeredWindowAttributes(g_overlay.hwnd, KEY_RGB, 0, LWA_COLORKEY);
    ShowWindow(g_overlay.hwnd, SW_SHOWNOACTIVATE);
    log_line("the mate draws on the screen: canvas window %p, %dx%d", (void *)g_overlay.hwnd, w, h);
    return TRUE;
}

/* a copy to or from the screen (a DISPLAY DC, or GetDC(NULL)'s), logical coordinates, on the canvas */
static BOOL overlay_blt(HDC dst, int x, int y, int w, int h, HDC src, int sx, int sy, int sw, int sh, DWORD rop)
{
    BOOL to = is_display_dc(dst) || is_screen_dc(dst);
    if (!to && !g_overlay.hwnd) {                   /* a copy from the screen before any drawing on it */
        RECT r = { x, y, x + w, y + h };
        FillRect(dst, &r, g_key_brush);
        return TRUE;
    }
    if (!overlay_ready()) return FALSE;
    if (to) dst = g_overlay.dc;
    if (src && (is_display_dc(src) || is_screen_dc(src))) src = g_overlay.dc;
    BOOL ok = sw == w && sh == h ? real_BitBlt(dst, x, y, w, h, src, sx, sy, rop)
                                 : real_StretchBlt(dst, x, y, w, h, src, sx, sy, sw, sh, rop);
    if (to) {
        RECT r = { to_phys(min(x, x + w)) - 1, to_phys(min(y, y + h)) - 1, to_phys(max(x, x + w)) + 1,
                   to_phys(max(y, y + h)) + 1 };
        InvalidateRect(g_overlay.hwnd, &r, FALSE);
    }
    return ok;
}

/* a copy of the screen becomes the key colour; nothing is drawn on the screen itself */
/* a copy from the screen: for a mate, the key colour (it composes its sprites over what it copied); for a program
   without mate windows (Get Saddam plays on a picture of the desktop) the screen itself, at the logical size */
/* a panel that shows the desktop through the key colour */
static void key_window(Panel *p, const char *why)
{
    if (p->keyed) return;
    p->keyed = TRUE;
    SetWindowLongA(p->hwnd, GWL_EXSTYLE, GetWindowLongA(p->hwnd, GWL_EXSTYLE) | WS_EX_LAYERED);
    SetLayeredWindowAttributes(p->hwnd, KEY_RGB, 0, LWA_COLORKEY);
    log_line("panel %p %dx%d %s: colour keyed", (void *)p->hwnd, p->w, p->h, why);
}

/* the top-level panel of the copy's size: a mate that fakes transparency (the 16-bit VB mates Maria and Tsubaki
   hide their form, copy the screen where it goes and draw their sprite over the copy). It becomes colour keyed and
   gets the key colour instead of the screen, so it is transparent for real and follows what is behind it. */
static BOOL key_panel(int sw, int sh)
{
    for (int i = 0; i < MAX_PANELS; i++) {
        Panel *p = &g_panels[i];
        RECT rc;
        if (!p->hwnd || GetParent(p->hwnd) || (GetWindowLongA(p->hwnd, GWL_STYLE) & WS_CHILD) ||
            !real_GetClientRect(p->hwnd, &rc) || to_log(rc.right) != sw || to_log(rc.bottom) != sh) continue;
        key_window(p, "copies the screen behind it");
        return TRUE;
    }
    return FALSE;
}

/* A 16-bit window without a background brush that copies its own picture, draws over it and puts it back (Fred):
   under Windows 3.x a window not painted yet shows what was on the screen there, so that copy was the desktop
   behind it. Here it becomes colour keyed, its picture the key colour, again at each move. */
static void own_copy(HDC dst, HDC src)
{
    if (!g_vdm_dir[0] || !src || dst == src) return;
    for (int i = 0; i < MAX_PANELS; i++) {
        Panel *p = &g_panels[i];
        if (!p->hwnd || p->dc != src) continue;
        if (!p->own_copy && !(GetWindowLongA(p->hwnd, GWL_STYLE) & WS_CHILD) &&
            !GetClassLongPtrA(p->hwnd, GCLP_HBRBACKGROUND)) {
            p->own_copy = TRUE;
            for (int k = 0; k < p->w * p->h; k++) p->bits[k] = KEY_BGRX;
            key_window(p, "copies its own window");
        }
        return;
    }
}

static BOOL any_mate(void)
{
    for (int i = 0; i < MAX_MATES; i++)
        if (g_mates[i].hwnd) return TRUE;
    return FALSE;
}

static BOOL screen_copy(HDC dst, int x, int y, int w, int h, int sx, int sy, int sw, int sh, DWORD rop)
{
    if (any_mate() || key_panel(sw, sh)) {
        RECT r = { x, y, x + w, y + h };
        FillRect(dst, &r, g_key_brush);
        return TRUE;
    }
    /* a sprite-sized copy: the background a program saves before it draws on the screen and puts back after
       (Kilroy); it comes from the canvas, the key colour before there is one. A copy of (most of) the screen is a
       picture of the desktop. */
    if (abs(sw) * 2 < to_log(GetSystemMetrics(SM_CXSCREEN)) && abs(sh) * 2 < to_log(GetSystemMetrics(SM_CYSCREEN))) {
        if (g_overlay.hwnd) return real_StretchBlt(dst, x, y, w, h, g_overlay.dc, sx, sy, sw, sh, rop);
        RECT r = { x, y, x + w, y + h };
        FillRect(dst, &r, g_key_brush);
        return TRUE;
    }
    HDC screen = real_GetDC(NULL);
    if (!screen) return FALSE;
    int mode = SetStretchBltMode(dst, g_smooth ? HALFTONE : COLORONCOLOR);
    BOOL ok = real_StretchBlt(dst, x, y, w, h, screen, to_phys(sx), to_phys(sy), to_phys(sx + sw) - to_phys(sx),
                              to_phys(sy + sh) - to_phys(sy), rop);
    SetStretchBltMode(dst, mode);
    real_ReleaseDC(NULL, screen);
    return ok;
}

static BOOL WINAPI my_BitBlt(HDC dst, int x, int y, int w, int h, HDC src, int sx, int sy, DWORD rop)
{
    own_copy(dst, src);
    if (is_display_dc(dst) || (src && is_display_dc(src))) return overlay_blt(dst, x, y, w, h, src, sx, sy, w, h, rop);
    if (is_screen_dc(dst)) return any_mate() || overlay_blt(dst, x, y, w, h, src, sx, sy, w, h, rop);
    log_trace("BitBlt %p <- %p%s", (void *)dst, (void *)src, src && is_screen_dc(src) ? " (screen)" : "");
    if (src && is_screen_dc(src)) return screen_copy(dst, x, y, w, h, sx, sy, w, h, rop);
    return real_BitBlt(dst, x, y, w, h, src, sx, sy, rop);
}

/* otvdm's BitBlt16 */

static BOOL WINAPI my_StretchBlt(HDC dst, int x, int y, int w, int h, HDC src, int sx, int sy, int sw, int sh, DWORD rop)
{
    own_copy(dst, src);
    if (is_display_dc(dst) || (src && is_display_dc(src)))
        return overlay_blt(dst, x, y, w, h, src, sx, sy, sw, sh, rop);
    if (is_screen_dc(dst)) return any_mate() || overlay_blt(dst, x, y, w, h, src, sx, sy, sw, sh, rop);
    if (src && is_screen_dc(src)) return screen_copy(dst, x, y, w, h, sx, sy, sw, sh, rop);
    return real_StretchBlt(dst, x, y, w, h, src, sx, sy, sw, sh, rop);
}

static BOOL (WINAPI *real_RedrawWindow)(HWND, const RECT *, HRGN, UINT);

static BOOL WINAPI my_RedrawWindow(HWND hwnd, const RECT *r, HRGN rgn, UINT flags)
{
    if (!hwnd || is_foreign(hwnd)) return TRUE; /* repainting other programs before a screen copy: not needed */
    /* a mate's window (16-bit mates invalidate this way: otvdm's InvalidateRect16): painted by us, as layered */
    Mate *m = find_mate(hwnd);
    if (m && (flags & RDW_INVALIDATE)) m->dirty = TRUE;
    BOOL ok;
    if (r) {
        RECT p = { to_phys(r->left), to_phys(r->top), to_phys(r->right), to_phys(r->bottom) };
        ok = real_RedrawWindow(hwnd, &p, rgn, flags);
    } else {
        ok = real_RedrawWindow(hwnd, r, rgn, flags);
    }
    if (m && m->dirty && (flags & RDW_UPDATENOW)) {
        m->dirty = FALSE;
        SendMessageA(hwnd, WM_PAINT, 0, 0);
    }
    return ok;
}

/* window shapes: the game's region is in logical client coordinates */
static int (WINAPI *real_SetWindowRgn)(HWND, HRGN, BOOL);

static int WINAPI my_SetWindowRgn(HWND hwnd, HRGN rgn, BOOL redraw)
{
    if (rgn && g_scale != 1.0 && !is_foreign(hwnd)) {
        DWORD size = GetRegionData(rgn, 0, NULL);
        RGNDATA *data = size ? (RGNDATA *)HeapAlloc(GetProcessHeap(), 0, size) : NULL;
        if (data && GetRegionData(rgn, size, data)) {
            XFORM xf = { (FLOAT)g_scale, 0, 0, (FLOAT)g_scale, 0, 0 };
            HRGN big = ExtCreateRegion(&xf, size, data);
            if (big) {
                DeleteObject(rgn);
                rgn = big;
            }
        }
        if (data) HeapFree(GetProcessHeap(), 0, data);
    }
    return real_SetWindowRgn(hwnd, rgn, redraw);
}

/* points the game converts are logical on both sides */
static BOOL (WINAPI *real_ScreenToClient)(HWND, LPPOINT);
static BOOL (WINAPI *real_ClientToScreen)(HWND, LPPOINT);
static HWND (WINAPI *real_WindowFromPoint)(POINT);
static int (WINAPI *real_MapWindowPoints)(HWND, HWND, LPPOINT, UINT);
static BOOL (WINAPI *real_SetCursorPos)(int, int);
static int (WINAPI *real_GetSystemMetrics)(int);

static BOOL WINAPI my_ScreenToClient(HWND hwnd, LPPOINT p)
{
    POINT q = { to_phys(p->x), to_phys(p->y) };
    BOOL ok = real_ScreenToClient(hwnd, &q);
    if (ok) p->x = to_log(q.x), p->y = to_log(q.y);
    return ok;
}

static BOOL WINAPI my_ClientToScreen(HWND hwnd, LPPOINT p)
{
    POINT q = { to_phys(p->x), to_phys(p->y) };
    BOOL ok = real_ClientToScreen(hwnd, &q);
    if (ok) p->x = to_log(q.x), p->y = to_log(q.y);
    return ok;
}

static HWND WINAPI my_WindowFromPoint(POINT p)
{
    POINT q = { to_phys(p.x), to_phys(p.y) };
    return real_WindowFromPoint(q);
}

static int WINAPI my_MapWindowPoints(HWND from, HWND to, LPPOINT pts, UINT n)
{
    for (UINT i = 0; i < n; i++) pts[i].x = to_phys(pts[i].x), pts[i].y = to_phys(pts[i].y);
    int r = real_MapWindowPoints(from, to, pts, n);
    for (UINT i = 0; i < n; i++) pts[i].x = to_log(pts[i].x), pts[i].y = to_log(pts[i].y);
    return MAKELONG(to_log((short)LOWORD(r)), to_log((short)HIWORD(r)));
}

static BOOL WINAPI my_SetCursorPos(int x, int y)
{
    return real_SetCursorPos(to_phys(x), to_phys(y));
}

static int WINAPI my_GetSystemMetrics(int i)
{
    int v = real_GetSystemMetrics(i);
    switch (i) {
    case SM_CXSCREEN: case SM_CYSCREEN: case SM_CXFULLSCREEN: case SM_CYFULLSCREEN: case SM_CXVIRTUALSCREEN:
    case SM_CYVIRTUALSCREEN: case SM_XVIRTUALSCREEN: case SM_YVIRTUALSCREEN: case SM_CXMAXIMIZED:
    case SM_CYMAXIMIZED:
        return to_log(v);
    }
    return v;
}

/* ---- the screen as the game sees it ---- */

static BOOL WINAPI my_GetCursorPos(LPPOINT p)
{
    BOOL ok = real_GetCursorPos(p);
    if (ok) p->x = to_log(p->x), p->y = to_log(p->y);
    return ok;
}

static int WINAPI my_GetDeviceCaps(HDC dc, int index)
{
    int v = real_GetDeviceCaps(dc, index);
    return index == HORZRES || index == VERTRES ? to_log(v) : v;
}

/* SPI_GET* actions: below 0x1000 a list, above it the even ones */
static BOOL spi_reads(UINT a)
{
    static const BYTE gets[] = { 0x01, 0x03, 0x05, 0x08, 0x0A, 0x0E, 0x10, 0x12, 0x16, 0x19, 0x1B, 0x1F, 0x20, 0x24,
                                 0x26, 0x29, 0x2B, 0x2D, 0x30, 0x32, 0x34, 0x36, 0x38, 0x3A, 0x3C, 0x3E, 0x40, 0x42,
                                 0x44, 0x46, 0x48, 0x4A, 0x4F, 0x50, 0x53, 0x54, 0x5E, 0x5F, 0x62, 0x64, 0x66, 0x68,
                                 0x6A, 0x6C, 0x6E, 0x70, 0x72, 0x73 };
    if (a >= 0x1000) return !(a & 1);
    for (size_t i = 0; i < sizeof gets; i++)
        if (gets[i] == a) return TRUE;
    return FALSE;
}

static BOOL WINAPI my_SystemParametersInfoA(UINT action, UINT param, PVOID data, UINT ini)
{
    if (!spi_reads(action)) {
        log_line("refused: SystemParametersInfo 0x%x (a system setting)", action);
        SetLastError(ERROR_ACCESS_DENIED);
        return FALSE;
    }
    BOOL ok = real_SystemParametersInfoA(action, param, data, ini);
    if (ok && action == SPI_GETWORKAREA && data) rect_to_log((RECT *)data);
    return ok;
}

static BOOL WINAPI my_TrackPopupMenu(HMENU menu, UINT flags, int x, int y, int res, HWND hwnd, const RECT *r)
{
    return real_TrackPopupMenu(menu, flags, to_phys(x), to_phys(y), res, hwnd, r);
}

/* ---- settings ---- */

static void read_settings(void)
{
    char v[32];
    int sh = GetSystemMetrics(SM_CYSCREEN);
    setting_str("Display", "Scale", "auto", v, sizeof v);
    double s = atof(v);
    if (s < 1.0 || s > 8.0) {
        /* auto: the mate as large as on the 1024x768 screens of 1999, in steps of a half */
        s = floor(sh / 768.0 * 2 + 0.5) / 2;
        if (s < 1.0) s = 1.0;
    }
    g_scale = s;
    setting_str("Display", "Filter", "auto", v, sizeof v);
    g_smooth = !lstrcmpiA(v, "smooth") || (lstrcmpiA(v, "nearest") && g_scale != floor(g_scale));
    log_line("screen %dx%d, scale %.2f (game sees %dx%d), %s filter", GetSystemMetrics(SM_CXSCREEN), sh, g_scale,
             to_log(GetSystemMetrics(SM_CXSCREEN)), to_log(sh), g_smooth ? "smooth" : "nearest");

    if (GetEnvironmentVariableA("SMATE_SHOTS", v, sizeof v)) {
        g_shots_every = (DWORD)atoi(v);
        if (GetEnvironmentVariableA("SMATE_SHOTS_MAX", v, sizeof v)) g_shots_max = (DWORD)atoi(v);
        char dir[MAX_PATH];
        game_path(dir, "shots");
        CreateDirectoryA(dir, NULL);
    }
}

void screen_install_hooks(HMODULE exe)
{
    static BOOL started;
    if (!started) {
        started = TRUE;
        /* before any window exists: our scale replaces Windows' DPI stretching */
        HMODULE user32 = GetModuleHandleA("user32.dll");
        BOOL (WINAPI *set_ctx)(HANDLE) =
            (BOOL (WINAPI *)(HANDLE))GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        if (!(set_ctx && set_ctx(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2))) SetProcessDPIAware();
        g_pid = GetCurrentProcessId();
        g_key_brush = CreateSolidBrush(KEY_RGB);
        read_settings();
    }

    /* the real functions come from the system DLLs, so our code can call them even where the mate does not import
       them */
    /* SMATE_SKIP=name,name: those functions are left unhooked (for finding which hook a mate dislikes) */
    char skip[512] = ",";
    GetEnvironmentVariableA("SMATE_SKIP", skip + 1, sizeof skip - 2);
    lstrcatA(skip, ",");
#define HOOK(dll, fn) \
    do { \
        real_##fn = (void *)GetProcAddress(GetModuleHandleA(dll), #fn); \
        if (strstr(skip, "," #fn ",")) log_line("not hooked: " #fn); \
        else hook_iat(exe, dll, #fn, my_##fn, NULL); \
    } while (0)
    real_UpdateLayeredWindow = (void *)GetProcAddress(GetModuleHandleA("user32.dll"), "UpdateLayeredWindow");
    hook_iat(exe, "user32.dll", "UpdateLayeredWindow", screen_UpdateLayeredWindow, NULL); /* also by GetProcAddress */
    HOOK("user32.dll", RegisterClassA);
    HOOK("user32.dll", RegisterClassExA);
    HOOK("user32.dll", CreateWindowExA);
    HOOK("user32.dll", GetWindowRect);
    HOOK("user32.dll", GetClientRect);
    HOOK("user32.dll", MoveWindow);
    HOOK("user32.dll", SetWindowPos);
    HOOK("user32.dll", InvalidateRect);
    HOOK("user32.dll", GetUpdateRect);
    HOOK("user32.dll", UpdateWindow);
    HOOK("user32.dll", DialogBoxParamA);
    if (g_vdm_dir[0]) {             /* otvdm's dialogs (32-bit programs: MFC makes its windows so) */
        HOOK("user32.dll", DialogBoxIndirectParamA);
        HOOK("user32.dll", CreateDialogIndirectParamA);
    }
    HOOK("user32.dll", IsWindowVisible);
    HOOK("user32.dll", BeginPaint);
    HOOK("user32.dll", EndPaint);
    HOOK("user32.dll", GetDC);
    HOOK("user32.dll", ReleaseDC);
    HOOK("user32.dll", RedrawWindow);
    HOOK("user32.dll", DefWindowProcA);
    HOOK("user32.dll", SetWindowRgn);
    HOOK("user32.dll", ScreenToClient);
    HOOK("user32.dll", ClientToScreen);
    HOOK("user32.dll", WindowFromPoint);
    HOOK("user32.dll", MapWindowPoints);
    HOOK("user32.dll", SetCursorPos);
    HOOK("user32.dll", GetSystemMetrics);
    HOOK("user32.dll", GetCursorPos);
    HOOK("user32.dll", SystemParametersInfoA);
    HOOK("user32.dll", TrackPopupMenu);
    HOOK("gdi32.dll", BitBlt);
    HOOK("gdi32.dll", StretchBlt);
    HOOK("user32.dll", GetDCEx);
    HOOK("gdi32.dll", GetDeviceCaps);
    HOOK("gdi32.dll", CreateDCA);
    HOOK("gdi32.dll", DeleteDC);
#undef HOOK
}
