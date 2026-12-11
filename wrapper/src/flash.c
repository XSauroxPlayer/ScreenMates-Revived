/* The Shockwave Flash ActiveX control, played by Ruffle (ruffle_flash.dll next to the mate).

   The 2002-2011 AdTools/ThinkDesktop mates host Flash with ATL (AtlAxWin "ShockwaveFlash.ShockwaveFlash.6"):
   CLSIDFromProgID, CoCreateInstance, the OLE embedding interfaces, IShockwaveFlash (put_Movie, Play...) and the
   _IShockwaveFlashEvents (FSCommand) through the type library. Windows 11 has no Flash, so all of them come from
   here, nothing registered: CLSIDFromProgID and LoadRegTypeLib are hooked, CoCreateInstance comes through
   guard.c, the type library is resource 1 of this DLL (flash.idl).

   The control is windowless when the host allows it (drawn by IViewObject::Draw, mouse through OnWindowMessage),
   else a child window of its own. A timer advances the movie at its frame rate and asks for a repaint. Every call
   is logged at level 2, so a mate that wants more shows it in screenmates_log.txt. */
#define COBJMACROS
#include "common.h"
#include <ole2.h>
#include <olectl.h>
#include <ocidl.h>
#include <string.h>
#include <stdio.h>
#include "flash_h.h"

/* ---- ruffle_flash.dll ---- */

typedef void(__cdecl *FsCommandFn)(void *user, const char *command, const char *args);
typedef void(__cdecl *LogFn)(const char *line);
typedef struct RfFlash RfFlash;
static struct {
    HMODULE dll;
    BOOL tried;
    RfFlash *(__cdecl *new_)(const BYTE *, size_t, const char *, UINT, UINT, int, FsCommandFn, void *);
    void(__cdecl *free_)(RfFlash *);
    void(__cdecl *tick)(RfFlash *, double);
    int(__cdecl *render)(RfFlash *, BYTE *, size_t);
    void(__cdecl *resize)(RfFlash *, UINT, UINT);
    int(__cdecl *mouse)(RfFlash *, int, double, double, int);
    void(__cdecl *set_playing)(RfFlash *, int);
    int(__cdecl *is_playing)(RfFlash *);
    void(__cdecl *movie_info)(RfFlash *, double *, double *, double *);
    void(__cdecl *set_log)(LogFn);
    void(__cdecl *use_gpu)(int);
    INT_PTR(__cdecl *inflate)(const BYTE *, size_t, BYTE *, size_t);
    void(__cdecl *set_variable)(RfFlash *, const char *, const char *);
    INT_PTR(__cdecl *get_variable)(RfFlash *, const char *, char *, size_t);
    void(__cdecl *set_scale_mode)(RfFlash *, int);
    void(__cdecl *set_align)(RfFlash *, const char *);
} rf;

static void __cdecl ruffle_log(const char *line)
{
    if (!strncmp(line, "trace: ", 7)) log_debug("ruffle: %s", line); /* the movie's own trace(): many */
    else log_line("ruffle: %s", line);
}

static BOOL load_ruffle(void)
{
    if (rf.tried) return rf.dll != NULL;
    rf.tried = TRUE;
    char path[MAX_PATH];
    shared_path(path, "ruffle_flash.dll");
    /* its vcruntime140.dll may sit next to it */
    rf.dll = LoadLibraryExA(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!rf.dll) {
        log_line("flash: %s not loaded (%lu): Flash movies stay blank", path, GetLastError());
        return FALSE;
    }
#define RF(name, sym) *(FARPROC *)&rf.name = GetProcAddress(rf.dll, sym)
    RF(new_, "rf_new");
    RF(free_, "rf_free");
    RF(tick, "rf_tick");
    RF(render, "rf_render");
    RF(resize, "rf_resize");
    RF(mouse, "rf_mouse");
    RF(set_playing, "rf_set_playing");
    RF(is_playing, "rf_is_playing");
    RF(movie_info, "rf_movie_info");
    RF(set_log, "rf_set_log");
    RF(use_gpu, "rf_use_gpu");
    RF(inflate, "rf_inflate");
    RF(set_variable, "rf_set_variable");
    RF(get_variable, "rf_get_variable");
    RF(set_scale_mode, "rf_set_scale_mode");
    RF(set_align, "rf_set_align");
#undef RF
    if (!rf.new_ || !rf.free_ || !rf.tick || !rf.render || !rf.resize || !rf.mouse || !rf.set_playing ||
        !rf.is_playing || !rf.movie_info || !rf.set_log || !rf.use_gpu || !rf.inflate || !rf.set_variable ||
        !rf.get_variable || !rf.set_scale_mode || !rf.set_align) {
        log_line("flash: ruffle_flash.dll lacks its functions");
        FreeLibrary(rf.dll);
        rf.dll = NULL;
        return FALSE;
    }
    rf.set_log(ruffle_log);
    /* the graphics card's driver keeps a shader cache in the user's profile: software rendering unless asked */
    int gpu = setting_int("Flash", "GPU", 0);
    rf.use_gpu(gpu);
    log_line("flash: Ruffle loaded, drawing with %s", gpu ? "the graphics card ([Flash] GPU=1)" : "the software renderer");
    return TRUE;
}

/* ---- the type library (resource of this DLL) ---- */

static ITypeLib *g_tlb;
static ITypeInfo *g_flash_info;

static ITypeLib *our_typelib(void)
{
    if (g_tlb) return g_tlb;
    WCHAR path[MAX_PATH];
    HMODULE self = NULL;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       (LPCWSTR)our_typelib, &self);
    GetModuleFileNameW(self, path, MAX_PATH);
    HRESULT hr = LoadTypeLibEx(path, REGKIND_NONE, &g_tlb);
    if (FAILED(hr)) log_line("flash: our type library not loaded: 0x%08lx", hr);
    else ITypeLib_GetTypeInfoOfGuid(g_tlb, &IID_IShockwaveFlash, &g_flash_info);
    return g_tlb;
}

/* ---- the control ---- */

#define MAX_SINKS 4

#define FLASH_MAGIC 0x48534C46            /* "FLSH": a live control */

typedef struct Flash {
    IShockwaveFlash flash;               /* also IDispatch and IUnknown */
    DWORD magic;
    IOleObject ole;
    IOleInPlaceObjectWindowless inplace;
    IOleControl control;
    IViewObjectEx view;
    IPersistStreamInit persist;
    IPersistPropertyBag bag;
    IConnectionPointContainer cpc;
    IConnectionPoint cp;
    IProvideClassInfo2 classinfo;
    LONG refs;

    IOleClientSite *site;
    IOleInPlaceSite *ipsite;
    IOleInPlaceSiteWindowless *wlsite;
    IAdviseSink *view_sink;
    IOleAdviseHolder *advise_holder;
    IDispatch *sinks[MAX_SINKS];
    BOOL active, windowless;
    HWND hwnd, parent;
    RECT rc;
    SIZEL extent;                         /* HIMETRIC */

    WCHAR movie[MAX_PATH * 2], wmode[32], base[MAX_PATH];
    LONG bgcolor;                         /* 0x00BBGGRR or -1 */
    BOOL loop, menu, playing;
    int quality, scale_mode, align;      /* align: the AlignMode bits, 1 left 2 right 4 top 8 bottom */

    RfFlash *player;
    UINT pw, ph;                          /* player size */
    double fps;
    HDC dib_dc;
    HBITMAP dib;
    HGDIOBJ dib_old;
    BYTE *bits;
    BOOL fresh;                           /* bits hold the player's current picture */
    RECT drawn;                           /* where that picture has visible pixels (character layers) */
    DWORD last_tick;
    BOOL timer;
    struct FsCommand *commands;           /* FSCommands to send once Ruffle has returned (fs_commands_send) */
    BOOL sending;
} Flash;

#define FROM(iface, p) ((Flash *)((BYTE *)(p) - offsetof(Flash, iface)))

static HWND g_timer_hwnd;

static BOOL transparent(const Flash *f)
{
    return !_wcsicmp(f->wmode, L"transparent");
}

/* the AdTools mates' character layer: a transparent movie as big as the screen, unscaled, from which the mate cuts
   the character's "dirtyrect" for its layered window */
static BOOL character_layer(const Flash *f)
{
    return f->windowless && transparent(f) && f->scale_mode == 3;
}

/* the movie's file: an absolute path or a file: URL, or a name relative to Base or the mate's folder; files the
   mate wrote outside its folder are in redirected\ */
static BYTE *read_movie(const Flash *f, size_t *len, char *url, size_t url_len)
{
    WCHAR w[MAX_PATH * 2];
    const WCHAR *m = f->movie;
    log_debug("flash %p: reading movie \"%ls\", base \"%ls\"", (void *)f, f->movie, f->base);
    if (!_wcsnicmp(m, L"file:///", 8)) m += 8;
    else if (!_wcsnicmp(m, L"file://", 7)) m += 7;
    lstrcpynW(w, m, MAX_PATH * 2);
    for (WCHAR *p = w; *p; p++)
        if (*p == '/') *p = '\\';
    char a[MAX_PATH * 2], full[MAX_PATH], buf[MAX_PATH];
    WideCharToMultiByte(CP_ACP, 0, w, -1, a, sizeof a, NULL, NULL);
    if (!strchr(a, ':') && a[0] != '\\') {
        char b[MAX_PATH] = "";
        if (f->base[0]) WideCharToMultiByte(CP_ACP, 0, f->base, -1, b, sizeof b, NULL, NULL);
        if (b[0]) snprintf(full, sizeof full, "%s\\%s", b, a);
        else game_path(full, a);
    } else {
        lstrcpynA(full, a, MAX_PATH);
    }
    const char *path = file_read_path(full, buf);
    snprintf(url, url_len, "file:///%s", full);
    for (char *p = url; *p; p++)
        if (*p == '\\') *p = '/';
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        log_line("flash: movie %s not found", path);
        return NULL;
    }
    DWORD size = GetFileSize(h, NULL), got = 0;
    BYTE *data = size != INVALID_FILE_SIZE ? HeapAlloc(GetProcessHeap(), 0, size ? size : 1) : NULL;
    if (data && !ReadFile(h, data, size, &got, NULL)) got = 0;
    CloseHandle(h);
    if (!data || got != size) {
        if (data) HeapFree(GetProcessHeap(), 0, data);
        return NULL;
    }
    *len = size;
    log_line("flash: movie %s, %lu bytes", path, size);
    return data;
}

static void fire(Flash *f, DISPID id, VARIANTARG *args, UINT n)
{
    DISPPARAMS dp = { args, NULL, n, 0 };
    for (int i = 0; i < MAX_SINKS; i++)
        if (f->sinks[i]) {
            HRESULT hr = IDispatch_Invoke(f->sinks[i], id, &IID_NULL, 0, DISPATCH_METHOD, &dp, NULL, NULL, NULL);
            log_debug("flash %p: event %ld to sink %d -> 0x%08lx", (void *)f, id, i + 1, hr);
        }
}

/* Ruffle calls on_fs_command while it holds the player; the mate answers an FSCommand at once (SetVariable...),
   so the commands wait in f->commands until the Ruffle call has returned */
typedef struct FsCommand { struct FsCommand *next; WCHAR *command, *args; } FsCommand;

static WCHAR *wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    WCHAR *w = HeapAlloc(GetProcessHeap(), 0, n * sizeof *w);
    if (w) MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    return w;
}

static void __cdecl on_fs_command(void *user, const char *command, const char *args)
{
    Flash *f = user;
    log_line("flash: FSCommand \"%s\" \"%s\"", command, args);
    FsCommand *c = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *c);
    if (!c || !(c->command = wide(command)) || !(c->args = wide(args))) return;
    FsCommand **end = &f->commands;
    while (*end) end = &(*end)->next;
    *end = c;
}

static void fs_command_free(FsCommand *c)
{
    HeapFree(GetProcessHeap(), 0, c->command);
    HeapFree(GetProcessHeap(), 0, c->args);
    HeapFree(GetProcessHeap(), 0, c);
}

/* after a Ruffle call: the FSCommands it gave, to the mate (which may release the control meanwhile) */
/* a character layer's dirtyrect -> where the frame really has pixels: Ruffle's getBounds, from which the movie
   computes it, is off for some clips (My Felix: half a character width to the right and below the screen) */
static void fix_dirtyrect(const Flash *f, FsCommand *c)
{
    if (!character_layer(f) || !f->fresh || !wcsstr(c->command, L"action=\"dirtyrect\"")) return;
    WCHAR *arg = wcsstr(c->command, L"arg1=\""), *end = arg ? wcschr(arg + 6, L'"') : NULL;
    if (!end) return;
    WCHAR rect[64];
    const RECT *r = &f->drawn;
    swprintf(rect, 64, L"%ld,%ld,%ld,%ld", r->left, r->top, r->right, r->bottom);
    size_t head = (size_t)(arg + 6 - c->command), tail = wcslen(end);
    WCHAR *text = HeapAlloc(GetProcessHeap(), 0, (head + wcslen(rect) + tail + 1) * sizeof(WCHAR));
    if (!text) return;
    memcpy(text, c->command, head * sizeof(WCHAR));
    lstrcpyW(text + head, rect);
    lstrcatW(text, end);
    HeapFree(GetProcessHeap(), 0, c->command);
    c->command = text;
}

static void fs_commands_send(Flash *f)
{
    if (!f->commands || f->sending) return;
    f->sending = TRUE;
    IShockwaveFlash_AddRef(&f->flash);
    FsCommand *c;
    while (f->magic == FLASH_MAGIC && (c = f->commands)) {
        f->commands = c->next;
        fix_dirtyrect(f, c);
        VARIANTARG v[2];
        v[1].vt = VT_BSTR;                    /* arguments in reverse order */
        v[1].bstrVal = SysAllocString(c->command);
        v[0].vt = VT_BSTR;
        v[0].bstrVal = SysAllocString(c->args);
        fire(f, 0x96, v, 2);
        SysFreeString(v[0].bstrVal);
        SysFreeString(v[1].bstrVal);
        fs_command_free(c);
    }
    f->sending = FALSE;
    IShockwaveFlash_Release(&f->flash);
}

static void apply_stage(Flash *f);

static void ready_state(Flash *f, long state)
{
    VARIANTARG v;
    v.vt = VT_I4;
    v.lVal = state;
    fire(f, DISPID_READYSTATECHANGE, &v, 1);
}

static void free_dib(Flash *f)
{
    if (!f->dib_dc) return;
    SelectObject(f->dib_dc, f->dib_old);
    DeleteObject(f->dib);
    DeleteDC(f->dib_dc);
    f->dib_dc = NULL;
    f->bits = NULL;
}

static BOOL make_dib(Flash *f, UINT w, UINT h)
{
    free_dib(f);
    BITMAPINFO bi = { { sizeof bi.bmiHeader, (LONG)w, -(LONG)h, 1, 32, BI_RGB } };
    f->dib_dc = CreateCompatibleDC(NULL);
    f->dib = CreateDIBSection(NULL, &bi, DIB_RGB_COLORS, (void **)&f->bits, NULL, 0);
    if (!f->dib_dc || !f->dib) {
        if (f->dib) DeleteObject(f->dib);
        if (f->dib_dc) DeleteDC(f->dib_dc);
        f->dib_dc = NULL;
        return FALSE;
    }
    f->dib_old = SelectObject(f->dib_dc, f->dib);
    return TRUE;
}

static void stop_timer(Flash *f)
{
    if (f->timer) KillTimer(g_timer_hwnd, (UINT_PTR)f);
    f->timer = FALSE;
}

static LRESULT CALLBACK timer_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

static void start_timer(Flash *f)
{
    if (f->timer || !f->player) return;
    if (!g_timer_hwnd) {
        WNDCLASSA wc = { 0 };
        wc.lpfnWndProc = timer_proc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.lpszClassName = "ScreenMatesRevivedFlashTimer";
        RegisterClassA(&wc);
        g_timer_hwnd = CreateWindowExA(0, wc.lpszClassName, "", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, wc.hInstance, NULL);
    }
    UINT ms = f->fps > 0 ? (UINT)(1000.0 / f->fps) : 40;
    if (ms < 10) ms = 10;
    f->last_tick = GetTickCount();
    f->timer = SetTimer(g_timer_hwnd, (UINT_PTR)f, ms, NULL) != 0;
}

/* the player at w x h, made when the movie and a size are known */
static BOOL ensure_player(Flash *f, UINT w, UINT h)
{
    if (!w || !h || !f->movie[0]) return FALSE;
    if (f->player) {
        if (w != f->pw || h != f->ph) {
            rf.resize(f->player, w, h);
            f->fresh = FALSE;
            f->pw = w;
            f->ph = h;
            make_dib(f, w, h);
        }
        return f->dib_dc != NULL;
    }
    if (!load_ruffle()) return FALSE;
    size_t len;
    char url[MAX_PATH * 3];
    BYTE *data = read_movie(f, &len, url, sizeof url);
    if (!data) return FALSE;
    f->player = rf.new_(data, len, url, w, h, transparent(f), on_fs_command, f);
    HeapFree(GetProcessHeap(), 0, data);
    if (!f->player) {
        log_line("flash: Ruffle refused the movie");
        f->movie[0] = 0;
        return FALSE;
    }
    double mw = 0, mh = 0;
    rf.movie_info(f->player, &mw, &mh, &f->fps);
    log_line("flash: playing %.0fx%.0f at %.1f fps in %ux%u, wmode \"%ls\"", mw, mh, f->fps, w, h, f->wmode);
    f->pw = w;
    f->ph = h;
    make_dib(f, w, h);
    apply_stage(f);
    /* the first frame runs at once, as in Flash: its code (a watch() the host's SetVariable must find, My Felix's
       gScreenInfo) is in place when the host hears that the movie is loaded */
    rf.tick(f->player, 1000.0 / (f->fps > 0 ? f->fps : 12.0));
    if (!f->playing) rf.set_playing(f->player, 0);
    ready_state(f, 4);
    /* the first frame's FSCommands go with the next tick: the host first handles the "loaded" message it posts
       itself on ReadyState 4 (My Felix answers the widget's mainflashloaded only after it) */
    start_timer(f);
    return f->dib_dc != NULL;
}

static void drop_player(Flash *f)
{
    stop_timer(f);
    if (f->player) rf.free_(f->player);
    f->player = NULL;
    free_dib(f);
}

static void repaint(Flash *f)
{
    if (f->windowless && f->wlsite) IOleInPlaceSiteWindowless_InvalidateRect(f->wlsite, NULL, FALSE);
    else if (f->hwnd) InvalidateRect(f->hwnd, NULL, FALSE);
    if (f->view_sink) IAdviseSink_OnViewChange(f->view_sink, DVASPECT_CONTENT, -1);
}

/* the player's picture into bits, once per change; for a character layer also where it has pixels */
static BOOL render(Flash *f)
{
    if (f->fresh) return TRUE;
    if (!rf.render(f->player, f->bits, f->pw * 4)) return FALSE;
    GdiFlush();
    f->fresh = TRUE;
    if (character_layer(f)) {
        const DWORD *px = (const DWORD *)f->bits;
        RECT r = { (LONG)f->pw, (LONG)f->ph, 0, 0 };
        for (UINT y = 0; y < f->ph; y++, px += f->pw)
            for (UINT x = 0; x < f->pw; x++)
                if (px[x] >> 24) {
                    if ((LONG)x < r.left) r.left = (LONG)x;
                    if ((LONG)x >= r.right) r.right = (LONG)x + 1;
                    if ((LONG)y < r.top) r.top = (LONG)y;
                    r.bottom = (LONG)y + 1;
                }
        if (r.right <= r.left) SetRectEmpty(&r);
        f->drawn = r;
    }
    return TRUE;
}

static LRESULT CALLBACK timer_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_TIMER) {
        Flash *f = (Flash *)wp;
        if (f->magic != FLASH_MAGIC) {
            log_line("flash %p: timer after its end", (void *)f);
            KillTimer(hwnd, wp);
            return 0;
        }
        if (f->player) {
            DWORD now = GetTickCount();
            rf.tick(f->player, (double)(now - f->last_tick));
            f->fresh = FALSE;
            f->last_tick = now;
            if (character_layer(f) && f->bits) render(f); /* before its dirtyrect goes to the mate */
            repaint(f);
            fs_commands_send(f);
        }
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

/* where the movie is drawn: its rectangle in the host (windowless), or all of its own window, which fills the host
   window (that one may be scaled up, so it is not the size the host asked for) */
static RECT draw_rect(const Flash *f)
{
    RECT r = f->rc;
    if (f->hwnd) GetClientRect(f->hwnd, &r);
    return r;
}

/* the current frame into dc at r: blended in transparent mode, copied else */
static void draw(Flash *f, HDC dc, const RECT *r)
{
    if (f->magic != FLASH_MAGIC) {
        log_line("flash %p: drawn after its end (magic %08lx)", (void *)f, f->magic);
        return;
    }
    log_trace("flash %p: draw %ldx%ld, player %p %ux%u", (void *)f, r->right - r->left, r->bottom - r->top,
              (void *)f->player, f->pw, f->ph);
    UINT w = (UINT)(r->right - r->left), h = (UINT)(r->bottom - r->top);
    if (!ensure_player(f, w, h) || !render(f)) return;
    if (f->windowless) { /* test aid: the whole movie, to compare with what the host takes from it */
        static ShotSeries shots = { "flash" };
        screen_shot(&shots, (const DWORD *)f->bits, (int)w, (int)h);
    }
    if (transparent(f)) {
        BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        GdiAlphaBlend(dc, r->left, r->top, (int)w, (int)h, f->dib_dc, 0, 0, (int)w, (int)h, bf);
    } else {
        BitBlt(dc, r->left, r->top, (int)w, (int)h, f->dib_dc, 0, 0, SRCCOPY);
    }
}

/* mouse messages in container coordinates -> the movie */
static BOOL mouse(Flash *f, UINT msg, LPARAM lp, BOOL container)
{
    if (!f->player) return FALSE;
    double x = (short)LOWORD(lp), y = (short)HIWORD(lp);
    if (container) x -= f->rc.left, y -= f->rc.top;
    int kind, button = 0;
    switch (msg) {
    case WM_MOUSEMOVE: kind = 0; break;
    case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: kind = 1; break;
    case WM_LBUTTONUP: kind = 2; break;
    case WM_RBUTTONDOWN: kind = 1, button = 1; break;
    case WM_RBUTTONUP: kind = 2, button = 1; break;
    case WM_MOUSELEAVE: kind = 3; break;
    default: return FALSE;
    }
    rf.mouse(f->player, kind, x, y, button);
    f->fresh = FALSE;
    fs_commands_send(f);
    return TRUE;
}

/* ---- the windowed control's window ---- */

/* the control of its window: a property, as the mates put their own data in GWLP_USERDATA of their host's children */
#define PROP_FLASH "ScreenMatesRevivedFlash"

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Flash *f = (Flash *)GetPropA(hwnd, PROP_FLASH);
    if (!f) return DefWindowProcA(hwnd, msg, wp, lp);
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT r;
        GetClientRect(hwnd, &r);
        if (transparent(f) || !f->player) FillRect(dc, &r, GetSysColorBrush(COLOR_WINDOW));
        draw(f, dc, &r);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_DESTROY:
        RemovePropA(hwnd, PROP_FLASH);
        break;
    default:
        if (mouse(f, msg, lp, FALSE)) return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static HWND make_window(Flash *f)
{
    static ATOM cls;
    if (!cls) {
        WNDCLASSA wc = { 0 };
        wc.lpfnWndProc = window_proc;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.hCursor = LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = "ScreenMatesRevivedFlash";
        cls = RegisterClassA(&wc);
    }
    RECT r;
    GetClientRect(f->parent, &r);
    HWND hwnd = CreateWindowExA(0, "ScreenMatesRevivedFlash", "", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0,
                                r.right, r.bottom, f->parent, NULL, GetModuleHandleA(NULL), NULL);
    if (hwnd) SetPropA(hwnd, PROP_FLASH, f);
    return hwnd;
}

/* ---- IUnknown, shared by all the interfaces ---- */

static void destroy(Flash *f)
{
    log_debug("flash %p: destroyed", (void *)f);
    f->magic = 0;
    drop_player(f);
    if (f->hwnd) DestroyWindow(f->hwnd);
    for (int i = 0; i < MAX_SINKS; i++)
        if (f->sinks[i]) IDispatch_Release(f->sinks[i]);
    if (f->view_sink) IAdviseSink_Release(f->view_sink);
    if (f->advise_holder) IOleAdviseHolder_Release(f->advise_holder);
    if (f->wlsite) IOleInPlaceSiteWindowless_Release(f->wlsite);
    if (f->ipsite) IOleInPlaceSite_Release(f->ipsite);
    if (f->site) IOleClientSite_Release(f->site);
    while (f->commands) {
        FsCommand *c = f->commands;
        f->commands = c->next;
        fs_command_free(c);
    }
    HeapFree(GetProcessHeap(), 0, f);
}

static void guid_name(REFIID iid, char *out)
{
    sprintf(out, "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", iid->Data1, iid->Data2, iid->Data3,
            iid->Data4[0], iid->Data4[1], iid->Data4[2], iid->Data4[3], iid->Data4[4], iid->Data4[5], iid->Data4[6],
            iid->Data4[7]);
}

static HRESULT query(Flash *f, REFIID iid, void **out)
{
    void *p = NULL;
    if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IDispatch) || IsEqualIID(iid, &IID_IShockwaveFlash))
        p = &f->flash;
    else if (IsEqualIID(iid, &IID_IOleObject)) p = &f->ole;
    else if (IsEqualIID(iid, &IID_IOleWindow) || IsEqualIID(iid, &IID_IOleInPlaceObject) ||
             IsEqualIID(iid, &IID_IOleInPlaceObjectWindowless))
        p = &f->inplace;
    else if (IsEqualIID(iid, &IID_IOleControl)) p = &f->control;
    else if (IsEqualIID(iid, &IID_IViewObject) || IsEqualIID(iid, &IID_IViewObject2) ||
             IsEqualIID(iid, &IID_IViewObjectEx))
        p = &f->view;
    else if (IsEqualIID(iid, &IID_IPersistStreamInit) || IsEqualIID(iid, &IID_IPersist)) p = &f->persist;
    else if (IsEqualIID(iid, &IID_IPersistPropertyBag)) p = &f->bag;
    else if (IsEqualIID(iid, &IID_IConnectionPointContainer)) p = &f->cpc;
    else if (IsEqualIID(iid, &IID_IProvideClassInfo) || IsEqualIID(iid, &IID_IProvideClassInfo2)) p = &f->classinfo;
    if (!p) {
        char name[48];
        guid_name(iid, name);
        log_debug("flash: QueryInterface %s: no", name);
        *out = NULL;
        return E_NOINTERFACE;
    }
    InterlockedIncrement(&f->refs);
    *out = p;
    return S_OK;
}

static ULONG addref(Flash *f)
{
    return (ULONG)InterlockedIncrement(&f->refs);
}

static ULONG release(Flash *f)
{
    LONG n = InterlockedDecrement(&f->refs);
    if (!n) destroy(f);
    return (ULONG)n;
}

#define UNKNOWN_METHODS(iface, Type)                                                                                  \
    static HRESULT STDMETHODCALLTYPE iface##_QueryInterface(Type *This, REFIID iid, void **out)                      \
    {                                                                                                                 \
        return query(FROM(iface, This), iid, out);                                                                    \
    }                                                                                                                 \
    static ULONG STDMETHODCALLTYPE iface##_AddRef(Type *This) { return addref(FROM(iface, This)); }                  \
    static ULONG STDMETHODCALLTYPE iface##_Release(Type *This) { return release(FROM(iface, This)); }

#define TRACE(...) log_debug("flash: " __VA_ARGS__)

/* ---- IShockwaveFlash (dual) ---- */

UNKNOWN_METHODS(flash, IShockwaveFlash)

static HRESULT STDMETHODCALLTYPE flash_GetTypeInfoCount(IShockwaveFlash *This, UINT *n)
{
    *n = our_typelib() && g_flash_info ? 1 : 0;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE flash_GetTypeInfo(IShockwaveFlash *This, UINT i, LCID lcid, ITypeInfo **out)
{
    if (!our_typelib() || !g_flash_info) return E_FAIL;
    ITypeInfo_AddRef(g_flash_info);
    *out = g_flash_info;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE flash_GetIDsOfNames(IShockwaveFlash *This, REFIID iid, LPOLESTR *names, UINT n,
                                                     LCID lcid, DISPID *ids)
{
    if (!our_typelib() || !g_flash_info) return E_FAIL;
    return DispGetIDsOfNames(g_flash_info, names, n, ids);
}

static HRESULT STDMETHODCALLTYPE flash_Invoke(IShockwaveFlash *This, DISPID id, REFIID iid, LCID lcid, WORD flags,
                                              DISPPARAMS *dp, VARIANT *result, EXCEPINFO *ei, UINT *argerr)
{
    TRACE("Invoke %ld flags %u", id, flags);
    if (!our_typelib() || !g_flash_info) return E_FAIL;
    return DispInvoke(This, g_flash_info, id, flags, dp, result, ei, argerr);
}

static HRESULT bstr_out(BSTR *out, const WCHAR *s)
{
    *out = SysAllocString(s);
    return *out ? S_OK : E_OUTOFMEMORY;
}

static HRESULT STDMETHODCALLTYPE flash_get_ReadyState(IShockwaveFlash *This, long *v)
{
    Flash *f = FROM(flash, This);
    *v = f->player ? 4 : f->movie[0] ? 3 : 0;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE flash_get_TotalFrames(IShockwaveFlash *This, long *v)
{
    TRACE("get_TotalFrames");
    *v = 1;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE flash_get_Playing(IShockwaveFlash *This, VARIANT_BOOL *v)
{
    Flash *f = FROM(flash, This);
    *v = (f->player ? rf.is_playing(f->player) : f->playing) ? VARIANT_TRUE : VARIANT_FALSE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE flash_put_Playing(IShockwaveFlash *This, VARIANT_BOOL v)
{
    Flash *f = FROM(flash, This);
    TRACE("put_Playing %d", v);
    f->playing = v != VARIANT_FALSE;
    if (f->player) rf.set_playing(f->player, f->playing), f->fresh = FALSE, fs_commands_send(f);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE flash_get_Quality(IShockwaveFlash *This, int *v) { *v = FROM(flash, This)->quality; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_put_Quality(IShockwaveFlash *This, int v) { FROM(flash, This)->quality = v; return S_OK; }
/* scale mode and alignment -> the player; the movie's own Stage.scaleMode and Stage.align may still change them */
static void apply_stage(Flash *f)
{
    if (!f->player) return;
    char a[5], *p = a;
    if (f->align & 1) *p++ = 'L';
    if (f->align & 2) *p++ = 'R';
    if (f->align & 4) *p++ = 'T';
    if (f->align & 8) *p++ = 'B';
    /* no scaling and no alignment: the AdTools mates take the movie's coordinates as their window's (their
       character's "dirtyrect"), so the movie's origin is the window's top left corner, not centred */
    if (f->scale_mode == 3 && !f->align) *p++ = 'L', *p++ = 'T';
    *p = 0;
    rf.set_scale_mode(f->player, f->scale_mode);
    rf.set_align(f->player, a);
    f->fresh = FALSE;
}

static HRESULT STDMETHODCALLTYPE flash_get_ScaleMode(IShockwaveFlash *This, int *v) { *v = FROM(flash, This)->scale_mode; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_put_ScaleMode(IShockwaveFlash *This, int v)
{
    TRACE("put_ScaleMode %d", v);
    FROM(flash, This)->scale_mode = v;
    apply_stage(FROM(flash, This));
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE flash_get_AlignMode(IShockwaveFlash *This, int *v) { *v = FROM(flash, This)->align; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_put_AlignMode(IShockwaveFlash *This, int v)
{
    TRACE("put_AlignMode %d", v);
    FROM(flash, This)->align = v & 15;
    apply_stage(FROM(flash, This));
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE flash_get_BackgroundColor(IShockwaveFlash *This, long *v) { *v = FROM(flash, This)->bgcolor; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_put_BackgroundColor(IShockwaveFlash *This, long v) { TRACE("put_BackgroundColor %06lx", v); FROM(flash, This)->bgcolor = v; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_Loop(IShockwaveFlash *This, VARIANT_BOOL *v) { *v = FROM(flash, This)->loop ? VARIANT_TRUE : VARIANT_FALSE; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_put_Loop(IShockwaveFlash *This, VARIANT_BOOL v) { FROM(flash, This)->loop = v != VARIANT_FALSE; return S_OK; }

static HRESULT STDMETHODCALLTYPE flash_get_Movie(IShockwaveFlash *This, BSTR *v)
{
    return bstr_out(v, FROM(flash, This)->movie);
}

static HRESULT STDMETHODCALLTYPE flash_put_Movie(IShockwaveFlash *This, BSTR v)
{
    Flash *f = FROM(flash, This);
    log_line("flash %p: Movie = %ls", (void *)f, v ? v : L"");
    drop_player(f);
    lstrcpynW(f->movie, v ? v : L"", MAX_PATH * 2);
    f->playing = TRUE;
    if (f->active) {
        RECT r = draw_rect(f);
        ensure_player(f, (UINT)(r.right - r.left), (UINT)(r.bottom - r.top));
        repaint(f);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE flash_get_FrameNum(IShockwaveFlash *This, long *v) { *v = 0; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_put_FrameNum(IShockwaveFlash *This, long v) { TRACE("put_FrameNum %ld", v); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_SetZoomRect(IShockwaveFlash *This, long l, long t, long r, long b) { TRACE("SetZoomRect"); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_Zoom(IShockwaveFlash *This, int z) { TRACE("Zoom %d", z); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_Pan(IShockwaveFlash *This, long x, long y, int m) { TRACE("Pan"); return S_OK; }

static HRESULT STDMETHODCALLTYPE flash_Play(IShockwaveFlash *This)
{
    return flash_put_Playing(This, VARIANT_TRUE);
}

static HRESULT STDMETHODCALLTYPE flash_Stop(IShockwaveFlash *This)
{
    return flash_put_Playing(This, VARIANT_FALSE);
}

static HRESULT STDMETHODCALLTYPE flash_Back(IShockwaveFlash *This) { TRACE("Back"); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_Forward(IShockwaveFlash *This) { TRACE("Forward"); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_Rewind(IShockwaveFlash *This) { TRACE("Rewind"); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_StopPlay(IShockwaveFlash *This) { return flash_Stop(This); }
static HRESULT STDMETHODCALLTYPE flash_GotoFrame(IShockwaveFlash *This, long n) { log_line("flash: GotoFrame %ld (not yet)", n); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_CurrentFrame(IShockwaveFlash *This, long *n) { *n = 0; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_IsPlaying(IShockwaveFlash *This, VARIANT_BOOL *v) { return flash_get_Playing(This, v); }
static HRESULT STDMETHODCALLTYPE flash_PercentLoaded(IShockwaveFlash *This, long *v) { *v = 100; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_FrameLoaded(IShockwaveFlash *This, long n, VARIANT_BOOL *v) { *v = VARIANT_TRUE; return S_OK; }

/* Flash Player 9 (0x00090000 = 9.0): new enough for every mate's version check */
static HRESULT STDMETHODCALLTYPE flash_FlashVersion(IShockwaveFlash *This, long *v)
{
    *v = 0x00090000;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE flash_get_WMode(IShockwaveFlash *This, BSTR *v) { return bstr_out(v, FROM(flash, This)->wmode); }

static HRESULT STDMETHODCALLTYPE flash_put_WMode(IShockwaveFlash *This, BSTR v)
{
    log_line("flash: WMode = %ls", v ? v : L"");
    lstrcpynW(FROM(flash, This)->wmode, v ? v : L"window", 32);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE flash_get_SAlign(IShockwaveFlash *This, BSTR *v)
{
    Flash *f = FROM(flash, This);
    WCHAR a[5], *p = a;
    if (f->align & 1) *p++ = L'L';
    if (f->align & 4) *p++ = L'T';
    if (f->align & 2) *p++ = L'R';
    if (f->align & 8) *p++ = L'B';
    *p = 0;
    return bstr_out(v, a);
}
static HRESULT STDMETHODCALLTYPE flash_put_SAlign(IShockwaveFlash *This, BSTR v)
{
    TRACE("put_SAlign %ls", v ? v : L"");
    Flash *f = FROM(flash, This);
    f->align = 0;
    for (const WCHAR *c = v; c && *c; c++)
        f->align |= *c == 'L' || *c == 'l' ? 1 : *c == 'R' || *c == 'r' ? 2 : *c == 'T' || *c == 't' ? 4
                  : *c == 'B' || *c == 'b' ? 8 : 0;
    apply_stage(f);
    return S_OK;
}
static HRESULT STDMETHODCALLTYPE flash_get_Menu(IShockwaveFlash *This, VARIANT_BOOL *v) { *v = FROM(flash, This)->menu ? VARIANT_TRUE : VARIANT_FALSE; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_put_Menu(IShockwaveFlash *This, VARIANT_BOOL v) { FROM(flash, This)->menu = v != VARIANT_FALSE; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_Base(IShockwaveFlash *This, BSTR *v) { return bstr_out(v, FROM(flash, This)->base); }

static HRESULT STDMETHODCALLTYPE flash_put_Base(IShockwaveFlash *This, BSTR v)
{
    log_line("flash: Base = %ls", v ? v : L"");
    lstrcpynW(FROM(flash, This)->base, v ? v : L"", MAX_PATH);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE flash_get_Scale(IShockwaveFlash *This, BSTR *v) { return bstr_out(v, L"ShowAll"); }
static HRESULT STDMETHODCALLTYPE flash_put_Scale(IShockwaveFlash *This, BSTR v) { TRACE("put_Scale %ls", v ? v : L""); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_DeviceFont(IShockwaveFlash *This, VARIANT_BOOL *v) { *v = VARIANT_FALSE; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_put_DeviceFont(IShockwaveFlash *This, VARIANT_BOOL v) { return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_EmbedMovie(IShockwaveFlash *This, VARIANT_BOOL *v) { *v = VARIANT_FALSE; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_put_EmbedMovie(IShockwaveFlash *This, VARIANT_BOOL v) { TRACE("put_EmbedMovie %d", v); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_BGColor(IShockwaveFlash *This, BSTR *v) { return bstr_out(v, L""); }
static HRESULT STDMETHODCALLTYPE flash_put_BGColor(IShockwaveFlash *This, BSTR v) { TRACE("put_BGColor %ls", v ? v : L""); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_Quality2(IShockwaveFlash *This, BSTR *v) { return bstr_out(v, L"High"); }
static HRESULT STDMETHODCALLTYPE flash_put_Quality2(IShockwaveFlash *This, BSTR v) { return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_LoadMovie(IShockwaveFlash *This, int layer, BSTR url)
{
    log_line("flash: LoadMovie %d %ls", layer, url ? url : L"");
    return layer == 0 ? flash_put_Movie(This, url) : S_OK;
}

#define NOT_YET(fmt, ...) log_line("flash: " fmt " (not yet)", __VA_ARGS__)
static HRESULT STDMETHODCALLTYPE flash_TGotoFrame(IShockwaveFlash *This, BSTR t, long n) { NOT_YET("TGotoFrame %ls %ld", t, n); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_TGotoLabel(IShockwaveFlash *This, BSTR t, BSTR l) { NOT_YET("TGotoLabel %ls %ls", t, l); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_TCurrentFrame(IShockwaveFlash *This, BSTR t, long *n) { *n = 0; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_TCurrentLabel(IShockwaveFlash *This, BSTR t, BSTR *v) { return bstr_out(v, L""); }
static HRESULT STDMETHODCALLTYPE flash_TPlay(IShockwaveFlash *This, BSTR t) { NOT_YET("TPlay %ls", t); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_TStopPlay(IShockwaveFlash *This, BSTR t) { NOT_YET("TStopPlay %ls", t); return S_OK; }
/* UTF-8 of a BSTR, on the heap */
static char *utf8(BSTR s)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, s ? s : L"", -1, NULL, 0, NULL, NULL);
    char *out = HeapAlloc(GetProcessHeap(), 0, n);
    if (out) WideCharToMultiByte(CP_UTF8, 0, s ? s : L"", -1, out, n, NULL, NULL);
    return out;
}

static HRESULT STDMETHODCALLTYPE flash_SetVariable(IShockwaveFlash *This, BSTR n, BSTR v)
{
    Flash *f = FROM(flash, This);
    if (!f->player) {
        log_line("flash %p: SetVariable %ls before the movie plays: dropped", (void *)f, n);
        return S_OK;
    }
    log_debug("flash %p: SetVariable %ls = %ls", (void *)f, n, v);
    char *name = utf8(n), *value = utf8(v);
    if (name && value) rf.set_variable(f->player, name, value), f->fresh = FALSE;
    HeapFree(GetProcessHeap(), 0, name);
    HeapFree(GetProcessHeap(), 0, value);
    /* FSCommands the movie sent while taking the variable wait for the next frame: the ThinkDesktop mates send
       their commands in a batch and empty the batch after SetVariable returns, so an answer added from inside
       it would be lost (My Felix's getsavedlocalsettings) */
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE flash_GetVariable(IShockwaveFlash *This, BSTR n, BSTR *v)
{
    Flash *f = FROM(flash, This);
    if (!v) return E_POINTER;
    *v = NULL;
    char *name = utf8(n);
    INT_PTR len = f->player && name ? rf.get_variable(f->player, name, NULL, 0) : -1;
    char *value = len >= 0 ? HeapAlloc(GetProcessHeap(), 0, len + 1) : NULL;
    if (value) rf.get_variable(f->player, name, value, len + 1);
    HeapFree(GetProcessHeap(), 0, name);
    log_debug("flash %p: GetVariable %ls -> %s", (void *)f, n, value ? value : "(none)");
    if (!value) return E_FAIL;   /* as Flash does for a variable the movie lacks */
    int wn = MultiByteToWideChar(CP_UTF8, 0, value, -1, NULL, 0);
    *v = SysAllocStringLen(NULL, wn - 1);
    if (*v) MultiByteToWideChar(CP_UTF8, 0, value, -1, *v, wn);
    HeapFree(GetProcessHeap(), 0, value);
    return *v ? S_OK : E_OUTOFMEMORY;
}
static HRESULT STDMETHODCALLTYPE flash_TSetProperty(IShockwaveFlash *This, BSTR t, int p, BSTR v) { NOT_YET("TSetProperty %ls %d %ls", t, p, v); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_TGetProperty(IShockwaveFlash *This, BSTR t, int p, BSTR *v) { NOT_YET("TGetProperty %ls %d", t, p); return bstr_out(v, L""); }
static HRESULT STDMETHODCALLTYPE flash_TCallFrame(IShockwaveFlash *This, BSTR t, int n) { NOT_YET("TCallFrame %ls %d", t, n); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_TCallLabel(IShockwaveFlash *This, BSTR t, BSTR l) { NOT_YET("TCallLabel %ls %ls", t, l); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_TSetPropertyNum(IShockwaveFlash *This, BSTR t, int p, double v) { NOT_YET("TSetPropertyNum %ls %d %g", t, p, v); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_TGetPropertyNum(IShockwaveFlash *This, BSTR t, int p, double *v) { NOT_YET("TGetPropertyNum %ls %d", t, p); *v = 0; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_TGetPropertyAsNumber(IShockwaveFlash *This, BSTR t, int p, double *v) { NOT_YET("TGetPropertyAsNumber %ls %d", t, p); *v = 0; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_SWRemote(IShockwaveFlash *This, BSTR *v) { return bstr_out(v, L""); }
static HRESULT STDMETHODCALLTYPE flash_put_SWRemote(IShockwaveFlash *This, BSTR v) { return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_FlashVars(IShockwaveFlash *This, BSTR *v) { return bstr_out(v, L""); }
static HRESULT STDMETHODCALLTYPE flash_put_FlashVars(IShockwaveFlash *This, BSTR v) { NOT_YET("FlashVars %ls", v); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_AllowScriptAccess(IShockwaveFlash *This, BSTR *v) { return bstr_out(v, L"always"); }
static HRESULT STDMETHODCALLTYPE flash_put_AllowScriptAccess(IShockwaveFlash *This, BSTR v) { return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_MovieData(IShockwaveFlash *This, BSTR *v) { return bstr_out(v, L""); }
static HRESULT STDMETHODCALLTYPE flash_put_MovieData(IShockwaveFlash *This, BSTR v) { NOT_YET("put_MovieData%s", ""); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_InlineData(IShockwaveFlash *This, IUnknown **v) { *v = NULL; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_put_InlineData(IShockwaveFlash *This, IUnknown *v) { NOT_YET("put_InlineData%s", ""); return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_SeamlessTabbing(IShockwaveFlash *This, VARIANT_BOOL *v) { *v = VARIANT_TRUE; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_put_SeamlessTabbing(IShockwaveFlash *This, VARIANT_BOOL v) { return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_EnforceLocalSecurity(IShockwaveFlash *This) { return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_Profile(IShockwaveFlash *This, VARIANT_BOOL *v) { *v = VARIANT_FALSE; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_put_Profile(IShockwaveFlash *This, VARIANT_BOOL v) { return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_ProfileAddress(IShockwaveFlash *This, BSTR *v) { return bstr_out(v, L""); }
static HRESULT STDMETHODCALLTYPE flash_put_ProfileAddress(IShockwaveFlash *This, BSTR v) { return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_ProfilePort(IShockwaveFlash *This, long *v) { *v = 0; return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_put_ProfilePort(IShockwaveFlash *This, long v) { return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_CallFunction(IShockwaveFlash *This, BSTR r, BSTR *v) { NOT_YET("CallFunction %ls", r); return bstr_out(v, L""); }
static HRESULT STDMETHODCALLTYPE flash_SetReturnValue(IShockwaveFlash *This, BSTR v) { return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_DisableLocalSecurity(IShockwaveFlash *This) { return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_AllowNetworking(IShockwaveFlash *This, BSTR *v) { return bstr_out(v, L"none"); }
static HRESULT STDMETHODCALLTYPE flash_put_AllowNetworking(IShockwaveFlash *This, BSTR v) { return S_OK; }
static HRESULT STDMETHODCALLTYPE flash_get_AllowFullScreen(IShockwaveFlash *This, BSTR *v) { return bstr_out(v, L"false"); }
static HRESULT STDMETHODCALLTYPE flash_put_AllowFullScreen(IShockwaveFlash *This, BSTR v) { return S_OK; }

static IShockwaveFlashVtbl g_flash_vtbl = {
    .QueryInterface = flash_QueryInterface, .AddRef = flash_AddRef, .Release = flash_Release,
    .GetTypeInfoCount = flash_GetTypeInfoCount, .GetTypeInfo = flash_GetTypeInfo,
    .GetIDsOfNames = flash_GetIDsOfNames, .Invoke = flash_Invoke, .get_ReadyState = flash_get_ReadyState,
    .get_TotalFrames = flash_get_TotalFrames, .get_Playing = flash_get_Playing, .put_Playing = flash_put_Playing,
    .get_Quality = flash_get_Quality, .put_Quality = flash_put_Quality, .get_ScaleMode = flash_get_ScaleMode,
    .put_ScaleMode = flash_put_ScaleMode, .get_AlignMode = flash_get_AlignMode, .put_AlignMode = flash_put_AlignMode,
    .get_BackgroundColor = flash_get_BackgroundColor, .put_BackgroundColor = flash_put_BackgroundColor,
    .get_Loop = flash_get_Loop, .put_Loop = flash_put_Loop, .get_Movie = flash_get_Movie,
    .put_Movie = flash_put_Movie, .get_FrameNum = flash_get_FrameNum, .put_FrameNum = flash_put_FrameNum,
    .SetZoomRect = flash_SetZoomRect, .Zoom = flash_Zoom, .Pan = flash_Pan, .Play = flash_Play, .Stop = flash_Stop,
    .Back = flash_Back, .Forward = flash_Forward, .Rewind = flash_Rewind, .StopPlay = flash_StopPlay,
    .GotoFrame = flash_GotoFrame, .CurrentFrame = flash_CurrentFrame, .IsPlaying = flash_IsPlaying,
    .PercentLoaded = flash_PercentLoaded, .FrameLoaded = flash_FrameLoaded, .FlashVersion = flash_FlashVersion,
    .get_WMode = flash_get_WMode, .put_WMode = flash_put_WMode, .get_SAlign = flash_get_SAlign,
    .put_SAlign = flash_put_SAlign, .get_Menu = flash_get_Menu, .put_Menu = flash_put_Menu,
    .get_Base = flash_get_Base, .put_Base = flash_put_Base, .get_Scale = flash_get_Scale,
    .put_Scale = flash_put_Scale, .get_DeviceFont = flash_get_DeviceFont, .put_DeviceFont = flash_put_DeviceFont,
    .get_EmbedMovie = flash_get_EmbedMovie, .put_EmbedMovie = flash_put_EmbedMovie, .get_BGColor = flash_get_BGColor,
    .put_BGColor = flash_put_BGColor, .get_Quality2 = flash_get_Quality2, .put_Quality2 = flash_put_Quality2,
    .LoadMovie = flash_LoadMovie, .TGotoFrame = flash_TGotoFrame, .TGotoLabel = flash_TGotoLabel,
    .TCurrentFrame = flash_TCurrentFrame, .TCurrentLabel = flash_TCurrentLabel, .TPlay = flash_TPlay,
    .TStopPlay = flash_TStopPlay, .SetVariable = flash_SetVariable, .GetVariable = flash_GetVariable,
    .TSetProperty = flash_TSetProperty, .TGetProperty = flash_TGetProperty, .TCallFrame = flash_TCallFrame,
    .TCallLabel = flash_TCallLabel, .TSetPropertyNum = flash_TSetPropertyNum,
    .TGetPropertyNum = flash_TGetPropertyNum, .TGetPropertyAsNumber = flash_TGetPropertyAsNumber,
    .get_SWRemote = flash_get_SWRemote, .put_SWRemote = flash_put_SWRemote, .get_FlashVars = flash_get_FlashVars,
    .put_FlashVars = flash_put_FlashVars, .get_AllowScriptAccess = flash_get_AllowScriptAccess,
    .put_AllowScriptAccess = flash_put_AllowScriptAccess, .get_MovieData = flash_get_MovieData,
    .put_MovieData = flash_put_MovieData, .get_InlineData = flash_get_InlineData,
    .put_InlineData = flash_put_InlineData, .get_SeamlessTabbing = flash_get_SeamlessTabbing,
    .put_SeamlessTabbing = flash_put_SeamlessTabbing, .EnforceLocalSecurity = flash_EnforceLocalSecurity,
    .get_Profile = flash_get_Profile, .put_Profile = flash_put_Profile,
    .get_ProfileAddress = flash_get_ProfileAddress, .put_ProfileAddress = flash_put_ProfileAddress,
    .get_ProfilePort = flash_get_ProfilePort, .put_ProfilePort = flash_put_ProfilePort,
    .CallFunction = flash_CallFunction, .SetReturnValue = flash_SetReturnValue,
    .DisableLocalSecurity = flash_DisableLocalSecurity, .get_AllowNetworking = flash_get_AllowNetworking,
    .put_AllowNetworking = flash_put_AllowNetworking, .get_AllowFullScreen = flash_get_AllowFullScreen,
    .put_AllowFullScreen = flash_put_AllowFullScreen,
};

/* ---- IOleObject ---- */

UNKNOWN_METHODS(ole, IOleObject)

static HRESULT STDMETHODCALLTYPE ole_SetClientSite(IOleObject *This, IOleClientSite *site)
{
    Flash *f = FROM(ole, This);
    TRACE("SetClientSite %p", (void *)site);
    if (f->site) IOleClientSite_Release(f->site);
    f->site = site;
    if (site) IOleClientSite_AddRef(site);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ole_GetClientSite(IOleObject *This, IOleClientSite **site)
{
    Flash *f = FROM(ole, This);
    *site = f->site;
    if (f->site) IOleClientSite_AddRef(f->site);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ole_SetHostNames(IOleObject *This, LPCOLESTR app, LPCOLESTR obj) { return S_OK; }

static HRESULT STDMETHODCALLTYPE ole_Close(IOleObject *This, DWORD save)
{
    Flash *f = FROM(ole, This);
    TRACE("Close");
    drop_player(f);
    if (f->hwnd) DestroyWindow(f->hwnd);
    f->hwnd = NULL;
    if (f->active && f->ipsite) {
        if (f->windowless && f->wlsite) IOleInPlaceSiteWindowless_OnInPlaceDeactivateEx(f->wlsite, TRUE);
        else IOleInPlaceSite_OnInPlaceDeactivate(f->ipsite);
    }
    f->active = FALSE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ole_SetMoniker(IOleObject *This, DWORD w, IMoniker *m) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ole_GetMoniker(IOleObject *This, DWORD a, DWORD w, IMoniker **m) { *m = NULL; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ole_InitFromData(IOleObject *This, IDataObject *d, BOOL c, DWORD r) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ole_GetClipboardData(IOleObject *This, DWORD r, IDataObject **d) { *d = NULL; return E_NOTIMPL; }

/* in-place activation: windowless when the site allows it and the movie is not "window" */
static HRESULT activate(Flash *f, IOleClientSite *site, HWND parent, LPCRECT pos)
{
    if (f->active) return S_OK;
    if (!site) site = f->site;
    if (!site) return E_UNEXPECTED;
    if (!f->ipsite && FAILED(IOleClientSite_QueryInterface(site, &IID_IOleInPlaceSite, (void **)&f->ipsite)))
        return E_NOINTERFACE;
    if (IOleInPlaceSite_CanInPlaceActivate(f->ipsite) != S_OK) return E_FAIL;
    BOOL want_windowless = _wcsicmp(f->wmode, L"window") != 0;
    if (want_windowless && !f->wlsite)
        IOleClientSite_QueryInterface(site, &IID_IOleInPlaceSiteWindowless, (void **)&f->wlsite);
    f->windowless = f->wlsite && IOleInPlaceSiteWindowless_CanWindowlessActivate(f->wlsite) == S_OK;
    if (f->windowless) {
        BOOL no_redraw = FALSE;
        IOleInPlaceSiteWindowless_OnInPlaceActivateEx(f->wlsite, &no_redraw, ACTIVATE_WINDOWLESS);
    } else {
        IOleInPlaceSite_OnInPlaceActivate(f->ipsite);
    }
    IOleInPlaceFrame *frame = NULL;
    IOleInPlaceUIWindow *doc = NULL;
    RECT rpos = { 0 }, rclip = { 0 };
    OLEINPLACEFRAMEINFO info = { sizeof info };
    IOleInPlaceSite_GetWindowContext(f->ipsite, &frame, &doc, &rpos, &rclip, &info);
    if (frame) IOleInPlaceFrame_Release(frame);
    if (doc) IOleInPlaceUIWindow_Release(doc);
    f->rc = pos ? *pos : rpos;
    f->parent = parent;
    if (!f->parent) IOleInPlaceSite_GetWindow(f->ipsite, &f->parent);
    if (!f->windowless) f->hwnd = make_window(f);
    f->active = TRUE;
    log_line("flash: active %s at %ld,%ld %ldx%ld", f->windowless ? "windowless" : "in a window", f->rc.left, f->rc.top,
             f->rc.right - f->rc.left, f->rc.bottom - f->rc.top);
    RECT r = draw_rect(f);
    ensure_player(f, (UINT)(r.right - r.left), (UINT)(r.bottom - r.top));
    repaint(f);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ole_DoVerb(IOleObject *This, LONG verb, LPMSG msg, IOleClientSite *site, LONG index,
                                           HWND parent, LPCRECT pos)
{
    Flash *f = FROM(ole, This);
    TRACE("DoVerb %ld", verb);
    switch (verb) {
    case OLEIVERB_INPLACEACTIVATE: case OLEIVERB_UIACTIVATE: case OLEIVERB_SHOW: case OLEIVERB_PRIMARY:
        return activate(f, site, parent, pos);
    case OLEIVERB_HIDE:
        if (f->hwnd) ShowWindow(f->hwnd, SW_HIDE);
        return S_OK;
    }
    return OLEOBJ_S_INVALIDVERB;
}

static HRESULT STDMETHODCALLTYPE ole_EnumVerbs(IOleObject *This, IEnumOLEVERB **e) { *e = NULL; return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE ole_Update(IOleObject *This) { return S_OK; }
static HRESULT STDMETHODCALLTYPE ole_IsUpToDate(IOleObject *This) { return S_OK; }
static HRESULT STDMETHODCALLTYPE ole_GetUserClassID(IOleObject *This, CLSID *c) { *c = CLSID_ShockwaveFlash; return S_OK; }
static HRESULT STDMETHODCALLTYPE ole_GetUserType(IOleObject *This, DWORD form, LPOLESTR *t) { return OLE_S_USEREG; }

static HRESULT STDMETHODCALLTYPE ole_SetExtent(IOleObject *This, DWORD aspect, SIZEL *s)
{
    FROM(ole, This)->extent = *s;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ole_GetExtent(IOleObject *This, DWORD aspect, SIZEL *s)
{
    *s = FROM(ole, This)->extent;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ole_Advise(IOleObject *This, IAdviseSink *sink, DWORD *cookie)
{
    Flash *f = FROM(ole, This);
    if (!f->advise_holder && FAILED(CreateOleAdviseHolder(&f->advise_holder))) return E_OUTOFMEMORY;
    return IOleAdviseHolder_Advise(f->advise_holder, sink, cookie);
}

static HRESULT STDMETHODCALLTYPE ole_Unadvise(IOleObject *This, DWORD cookie)
{
    Flash *f = FROM(ole, This);
    return f->advise_holder ? IOleAdviseHolder_Unadvise(f->advise_holder, cookie) : E_FAIL;
}

static HRESULT STDMETHODCALLTYPE ole_EnumAdvise(IOleObject *This, IEnumSTATDATA **e) { *e = NULL; return E_NOTIMPL; }

static HRESULT STDMETHODCALLTYPE ole_GetMiscStatus(IOleObject *This, DWORD aspect, DWORD *status)
{
    *status = OLEMISC_RECOMPOSEONRESIZE | OLEMISC_CANTLINKINSIDE | OLEMISC_INSIDEOUT | OLEMISC_ACTIVATEWHENVISIBLE |
              OLEMISC_SETCLIENTSITEFIRST;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ole_SetColorScheme(IOleObject *This, LOGPALETTE *p) { return E_NOTIMPL; }

static IOleObjectVtbl g_ole_vtbl = {
    .QueryInterface = ole_QueryInterface, .AddRef = ole_AddRef, .Release = ole_Release,
    .SetClientSite = ole_SetClientSite, .GetClientSite = ole_GetClientSite, .SetHostNames = ole_SetHostNames,
    .Close = ole_Close, .SetMoniker = ole_SetMoniker, .GetMoniker = ole_GetMoniker, .InitFromData = ole_InitFromData,
    .GetClipboardData = ole_GetClipboardData, .DoVerb = ole_DoVerb, .EnumVerbs = ole_EnumVerbs, .Update = ole_Update,
    .IsUpToDate = ole_IsUpToDate, .GetUserClassID = ole_GetUserClassID, .GetUserType = ole_GetUserType,
    .SetExtent = ole_SetExtent, .GetExtent = ole_GetExtent, .Advise = ole_Advise, .Unadvise = ole_Unadvise,
    .EnumAdvise = ole_EnumAdvise, .GetMiscStatus = ole_GetMiscStatus, .SetColorScheme = ole_SetColorScheme,
};

/* ---- IOleInPlaceObjectWindowless ---- */

UNKNOWN_METHODS(inplace, IOleInPlaceObjectWindowless)

static HRESULT STDMETHODCALLTYPE inplace_GetWindow(IOleInPlaceObjectWindowless *This, HWND *h)
{
    Flash *f = FROM(inplace, This);
    *h = f->hwnd;
    return f->hwnd ? S_OK : E_FAIL;
}

static HRESULT STDMETHODCALLTYPE inplace_ContextSensitiveHelp(IOleInPlaceObjectWindowless *This, BOOL b) { return E_NOTIMPL; }

static HRESULT STDMETHODCALLTYPE inplace_InPlaceDeactivate(IOleInPlaceObjectWindowless *This)
{
    return ole_Close(&FROM(inplace, This)->ole, OLECLOSE_NOSAVE);
}

static HRESULT STDMETHODCALLTYPE inplace_UIDeactivate(IOleInPlaceObjectWindowless *This) { return S_OK; }

static HRESULT STDMETHODCALLTYPE inplace_SetObjectRects(IOleInPlaceObjectWindowless *This, LPCRECT pos, LPCRECT clip)
{
    Flash *f = FROM(inplace, This);
    TRACE("SetObjectRects %ld,%ld %ldx%ld", pos->left, pos->top, pos->right - pos->left, pos->bottom - pos->top);
    f->rc = *pos;
    if (f->hwnd) {
        RECT r;
        GetClientRect(f->parent, &r);
        MoveWindow(f->hwnd, 0, 0, r.right, r.bottom, TRUE);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE inplace_ReactivateAndUndo(IOleInPlaceObjectWindowless *This) { return E_NOTIMPL; }

static HRESULT STDMETHODCALLTYPE inplace_OnWindowMessage(IOleInPlaceObjectWindowless *This, UINT msg, WPARAM wp,
                                                         LPARAM lp, LRESULT *result)
{
    Flash *f = FROM(inplace, This);
    if (result) *result = 0;
    if (msg == WM_SETCURSOR) {
        SetCursor(LoadCursor(NULL, IDC_ARROW));
        if (result) *result = TRUE;
        return S_OK;
    }
    return mouse(f, msg, lp, TRUE) ? S_OK : S_FALSE;
}

static HRESULT STDMETHODCALLTYPE inplace_GetDropTarget(IOleInPlaceObjectWindowless *This, IDropTarget **d)
{
    *d = NULL;
    return E_NOTIMPL;
}

static IOleInPlaceObjectWindowlessVtbl g_inplace_vtbl = {
    .QueryInterface = inplace_QueryInterface, .AddRef = inplace_AddRef, .Release = inplace_Release,
    .GetWindow = inplace_GetWindow, .ContextSensitiveHelp = inplace_ContextSensitiveHelp,
    .InPlaceDeactivate = inplace_InPlaceDeactivate, .UIDeactivate = inplace_UIDeactivate,
    .SetObjectRects = inplace_SetObjectRects, .ReactivateAndUndo = inplace_ReactivateAndUndo,
    .OnWindowMessage = inplace_OnWindowMessage, .GetDropTarget = inplace_GetDropTarget,
};

/* ---- IOleControl ---- */

UNKNOWN_METHODS(control, IOleControl)
static HRESULT STDMETHODCALLTYPE control_GetControlInfo(IOleControl *This, CONTROLINFO *ci) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE control_OnMnemonic(IOleControl *This, MSG *m) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE control_OnAmbientPropertyChange(IOleControl *This, DISPID id) { return S_OK; }
static HRESULT STDMETHODCALLTYPE control_FreezeEvents(IOleControl *This, BOOL freeze) { return S_OK; }

static IOleControlVtbl g_control_vtbl = {
    .QueryInterface = control_QueryInterface, .AddRef = control_AddRef, .Release = control_Release,
    .GetControlInfo = control_GetControlInfo, .OnMnemonic = control_OnMnemonic,
    .OnAmbientPropertyChange = control_OnAmbientPropertyChange, .FreezeEvents = control_FreezeEvents,
};

/* ---- IViewObjectEx ---- */

UNKNOWN_METHODS(view, IViewObjectEx)

static HRESULT STDMETHODCALLTYPE view_Draw(IViewObjectEx *This, DWORD aspect, LONG index, void *pv,
                                           DVTARGETDEVICE *td, HDC tdc, HDC dc, LPCRECTL bounds, LPCRECTL wbounds,
                                           BOOL(STDMETHODCALLTYPE *cont)(ULONG_PTR), ULONG_PTR arg)
{
    Flash *f = FROM(view, This);
    RECT r = bounds ? (RECT){ bounds->left, bounds->top, bounds->right, bounds->bottom } : f->rc;
    log_trace("flash: Draw %ld,%ld %ldx%ld", r.left, r.top, r.right - r.left, r.bottom - r.top);
    draw(f, dc, &r);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE view_GetColorSet(IViewObjectEx *This, DWORD a, LONG i, void *pv, DVTARGETDEVICE *td,
                                                  HDC dc, LOGPALETTE **p)
{
    *p = NULL;
    return S_FALSE;
}

static HRESULT STDMETHODCALLTYPE view_Freeze(IViewObjectEx *This, DWORD a, LONG i, void *pv, DWORD *f) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE view_Unfreeze(IViewObjectEx *This, DWORD f) { return E_NOTIMPL; }

static HRESULT STDMETHODCALLTYPE view_SetAdvise(IViewObjectEx *This, DWORD aspects, DWORD flags, IAdviseSink *sink)
{
    Flash *f = FROM(view, This);
    if (f->view_sink) IAdviseSink_Release(f->view_sink);
    f->view_sink = sink;
    if (sink) IAdviseSink_AddRef(sink);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE view_GetAdvise(IViewObjectEx *This, DWORD *a, DWORD *fl, IAdviseSink **sink)
{
    Flash *f = FROM(view, This);
    if (a) *a = DVASPECT_CONTENT;
    if (fl) *fl = 0;
    if (sink) {
        *sink = f->view_sink;
        if (f->view_sink) IAdviseSink_AddRef(f->view_sink);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE view_GetExtent(IViewObjectEx *This, DWORD a, LONG i, DVTARGETDEVICE *td, LPSIZEL s)
{
    *s = FROM(view, This)->extent;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE view_GetRect(IViewObjectEx *This, DWORD a, LPRECTL r)
{
    Flash *f = FROM(view, This);
    r->left = f->rc.left, r->top = f->rc.top, r->right = f->rc.right, r->bottom = f->rc.bottom;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE view_GetViewStatus(IViewObjectEx *This, DWORD *s)
{
    *s = transparent(FROM(view, This)) ? VIEWSTATUS_DVASPECTTRANSPARENT : VIEWSTATUS_OPAQUE | VIEWSTATUS_SOLIDBKGND;
    return S_OK;
}

/* transparent movies are hit only where they are drawn */
static HRESULT STDMETHODCALLTYPE view_QueryHitPoint(IViewObjectEx *This, DWORD a, LPCRECT bounds, POINT pt, LONG close,
                                                    DWORD *hit)
{
    Flash *f = FROM(view, This);
    *hit = PtInRect(bounds, pt) ? HITRESULT_HIT : HITRESULT_OUTSIDE;
    if (*hit == HITRESULT_HIT && transparent(f) && f->bits) {
        int x = pt.x - bounds->left, y = pt.y - bounds->top;
        if (x >= 0 && y >= 0 && (UINT)x < f->pw && (UINT)y < f->ph && !f->bits[((size_t)y * f->pw + x) * 4 + 3])
            *hit = HITRESULT_OUTSIDE;
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE view_QueryHitRect(IViewObjectEx *This, DWORD a, LPCRECT b, LPCRECT r, LONG c, DWORD *hit)
{
    RECT x;
    *hit = IntersectRect(&x, b, r) ? HITRESULT_HIT : HITRESULT_OUTSIDE;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE view_GetNaturalExtent(IViewObjectEx *This, DWORD a, LONG i, DVTARGETDEVICE *td,
                                                       HDC dc, DVEXTENTINFO *ei, LPSIZEL s)
{
    return E_NOTIMPL;
}

static IViewObjectExVtbl g_view_vtbl = {
    .QueryInterface = view_QueryInterface, .AddRef = view_AddRef, .Release = view_Release, .Draw = view_Draw,
    .GetColorSet = view_GetColorSet, .Freeze = view_Freeze, .Unfreeze = view_Unfreeze, .SetAdvise = view_SetAdvise,
    .GetAdvise = view_GetAdvise, .GetExtent = view_GetExtent, .GetRect = view_GetRect,
    .GetViewStatus = view_GetViewStatus, .QueryHitPoint = view_QueryHitPoint, .QueryHitRect = view_QueryHitRect,
    .GetNaturalExtent = view_GetNaturalExtent,
};

/* ---- IPersistStreamInit, IPersistPropertyBag ---- */

UNKNOWN_METHODS(persist, IPersistStreamInit)
static HRESULT STDMETHODCALLTYPE persist_GetClassID(IPersistStreamInit *This, CLSID *c) { *c = CLSID_ShockwaveFlash; return S_OK; }
static HRESULT STDMETHODCALLTYPE persist_IsDirty(IPersistStreamInit *This) { return S_FALSE; }

static HRESULT STDMETHODCALLTYPE persist_Load(IPersistStreamInit *This, LPSTREAM s)
{
    log_line("flash: IPersistStreamInit::Load (stream properties not read yet)");
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE persist_Save(IPersistStreamInit *This, LPSTREAM s, BOOL clear) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE persist_GetSizeMax(IPersistStreamInit *This, ULARGE_INTEGER *n) { return E_NOTIMPL; }
static HRESULT STDMETHODCALLTYPE persist_InitNew(IPersistStreamInit *This) { TRACE("InitNew"); return S_OK; }

static IPersistStreamInitVtbl g_persist_vtbl = {
    .QueryInterface = persist_QueryInterface, .AddRef = persist_AddRef, .Release = persist_Release,
    .GetClassID = persist_GetClassID, .IsDirty = persist_IsDirty, .Load = persist_Load, .Save = persist_Save,
    .GetSizeMax = persist_GetSizeMax, .InitNew = persist_InitNew,
};

UNKNOWN_METHODS(bag, IPersistPropertyBag)
static HRESULT STDMETHODCALLTYPE bag_GetClassID(IPersistPropertyBag *This, CLSID *c) { *c = CLSID_ShockwaveFlash; return S_OK; }
static HRESULT STDMETHODCALLTYPE bag_InitNew(IPersistPropertyBag *This) { return S_OK; }

static void bag_read(IPropertyBag *bag, const WCHAR *name, WCHAR *out, size_t n)
{
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_BSTR;
    if (SUCCEEDED(IPropertyBag_Read(bag, name, &v, NULL)) && v.vt == VT_BSTR && v.bstrVal)
        lstrcpynW(out, v.bstrVal, (int)n);
    VariantClear(&v);
}

/* <PARAM NAME="Movie"...> and friends */
static HRESULT STDMETHODCALLTYPE bag_Load(IPersistPropertyBag *This, IPropertyBag *bag, IErrorLog *log)
{
    Flash *f = FROM(bag, This);
    WCHAR movie[MAX_PATH * 2] = L"";
    bag_read(bag, L"Movie", movie, MAX_PATH * 2);
    if (!movie[0]) bag_read(bag, L"Src", movie, MAX_PATH * 2);
    bag_read(bag, L"WMode", f->wmode, 32);
    bag_read(bag, L"Base", f->base, MAX_PATH);
    log_line("flash: property bag: Movie %ls, WMode %ls", movie, f->wmode);
    if (movie[0]) lstrcpynW(f->movie, movie, MAX_PATH * 2);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE bag_Save(IPersistPropertyBag *This, IPropertyBag *bag, BOOL clear, BOOL all) { return E_NOTIMPL; }

static IPersistPropertyBagVtbl g_bag_vtbl = {
    .QueryInterface = bag_QueryInterface, .AddRef = bag_AddRef, .Release = bag_Release, .GetClassID = bag_GetClassID,
    .InitNew = bag_InitNew, .Load = bag_Load, .Save = bag_Save,
};

/* ---- events: IConnectionPointContainer with its one connection point ---- */

UNKNOWN_METHODS(cpc, IConnectionPointContainer)
static HRESULT STDMETHODCALLTYPE cpc_EnumConnectionPoints(IConnectionPointContainer *This, IEnumConnectionPoints **e) { *e = NULL; return E_NOTIMPL; }

static HRESULT STDMETHODCALLTYPE cpc_FindConnectionPoint(IConnectionPointContainer *This, REFIID iid, IConnectionPoint **cp)
{
    Flash *f = FROM(cpc, This);
    if (!IsEqualIID(iid, &DIID__IShockwaveFlashEvents) && !IsEqualIID(iid, &IID_IPropertyNotifySink)) {
        *cp = NULL;
        return CONNECT_E_NOCONNECTION;
    }
    addref(f);
    *cp = &f->cp;
    return S_OK;
}

static IConnectionPointContainerVtbl g_cpc_vtbl = {
    .QueryInterface = cpc_QueryInterface, .AddRef = cpc_AddRef, .Release = cpc_Release,
    .EnumConnectionPoints = cpc_EnumConnectionPoints, .FindConnectionPoint = cpc_FindConnectionPoint,
};

static HRESULT STDMETHODCALLTYPE cp_QueryInterface(IConnectionPoint *This, REFIID iid, void **out)
{
    if (IsEqualIID(iid, &IID_IUnknown) || IsEqualIID(iid, &IID_IConnectionPoint)) {
        addref(FROM(cp, This));
        *out = This;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE cp_AddRef(IConnectionPoint *This) { return addref(FROM(cp, This)); }
static ULONG STDMETHODCALLTYPE cp_Release(IConnectionPoint *This) { return release(FROM(cp, This)); }
static HRESULT STDMETHODCALLTYPE cp_GetConnectionInterface(IConnectionPoint *This, IID *iid) { *iid = DIID__IShockwaveFlashEvents; return S_OK; }

static HRESULT STDMETHODCALLTYPE cp_GetConnectionPointContainer(IConnectionPoint *This, IConnectionPointContainer **c)
{
    Flash *f = FROM(cp, This);
    addref(f);
    *c = &f->cpc;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE cp_Advise(IConnectionPoint *This, IUnknown *sink, DWORD *cookie)
{
    Flash *f = FROM(cp, This);
    IDispatch *d = NULL;
    if (FAILED(IUnknown_QueryInterface(sink, &DIID__IShockwaveFlashEvents, (void **)&d)) &&
        FAILED(IUnknown_QueryInterface(sink, &IID_IDispatch, (void **)&d)))
        return CONNECT_E_CANNOTCONNECT;
    for (int i = 0; i < MAX_SINKS; i++)
        if (!f->sinks[i]) {
            f->sinks[i] = d;
            *cookie = (DWORD)i + 1;
            TRACE("event sink %d", i + 1);
            return S_OK;
        }
    IDispatch_Release(d);
    return CONNECT_E_ADVISELIMIT;
}

static HRESULT STDMETHODCALLTYPE cp_Unadvise(IConnectionPoint *This, DWORD cookie)
{
    Flash *f = FROM(cp, This);
    if (cookie < 1 || cookie > MAX_SINKS || !f->sinks[cookie - 1]) return CONNECT_E_NOCONNECTION;
    IDispatch_Release(f->sinks[cookie - 1]);
    f->sinks[cookie - 1] = NULL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE cp_EnumConnections(IConnectionPoint *This, IEnumConnections **e) { *e = NULL; return E_NOTIMPL; }

static IConnectionPointVtbl g_cp_vtbl = {
    .QueryInterface = cp_QueryInterface, .AddRef = cp_AddRef, .Release = cp_Release,
    .GetConnectionInterface = cp_GetConnectionInterface,
    .GetConnectionPointContainer = cp_GetConnectionPointContainer, .Advise = cp_Advise, .Unadvise = cp_Unadvise,
    .EnumConnections = cp_EnumConnections,
};

/* ---- IProvideClassInfo2 (event sinks ask it for the source interface) ---- */

UNKNOWN_METHODS(classinfo, IProvideClassInfo2)

static HRESULT STDMETHODCALLTYPE classinfo_GetClassInfo(IProvideClassInfo2 *This, ITypeInfo **ti)
{
    ITypeLib *tlb = our_typelib();
    return tlb ? ITypeLib_GetTypeInfoOfGuid(tlb, &CLSID_ShockwaveFlash, ti) : E_FAIL;
}

static HRESULT STDMETHODCALLTYPE classinfo_GetGUID(IProvideClassInfo2 *This, DWORD kind, GUID *g)
{
    if (kind != GUIDKIND_DEFAULT_SOURCE_DISP_IID) return E_INVALIDARG;
    *g = DIID__IShockwaveFlashEvents;
    return S_OK;
}

static IProvideClassInfo2Vtbl g_classinfo_vtbl = {
    .QueryInterface = classinfo_QueryInterface, .AddRef = classinfo_AddRef, .Release = classinfo_Release,
    .GetClassInfo = classinfo_GetClassInfo, .GetGUID = classinfo_GetGUID,
};

/* ---- creation and the hooks ---- */

HRESULT flash_create(const CLSID *clsid, void *outer, const IID *iid, void **out)
{
    if (!clsid || !IsEqualCLSID(clsid, &CLSID_ShockwaveFlash)) return CLASS_E_CLASSNOTAVAILABLE;
    if (out) *out = NULL;
    if (outer) return CLASS_E_NOAGGREGATION;
    Flash *f = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof *f);
    if (!f) return E_OUTOFMEMORY;
    f->flash.lpVtbl = &g_flash_vtbl;
    f->ole.lpVtbl = &g_ole_vtbl;
    f->inplace.lpVtbl = &g_inplace_vtbl;
    f->control.lpVtbl = &g_control_vtbl;
    f->view.lpVtbl = &g_view_vtbl;
    f->persist.lpVtbl = &g_persist_vtbl;
    f->bag.lpVtbl = &g_bag_vtbl;
    f->cpc.lpVtbl = &g_cpc_vtbl;
    f->cp.lpVtbl = &g_cp_vtbl;
    f->classinfo.lpVtbl = &g_classinfo_vtbl;
    f->refs = 1;
    f->magic = FLASH_MAGIC;
    f->bgcolor = -1;
    f->loop = f->menu = f->playing = TRUE;
    f->quality = 1;
    lstrcpyW(f->wmode, L"window");
    f->extent.cx = f->extent.cy = 2540;   /* 96 px */
    HRESULT hr = query(f, iid ? iid : &IID_IUnknown, out);
    release(f);
    log_line("flash: Shockwave Flash created (Ruffle) -> 0x%08lx", hr);
    return hr;
}

static HRESULT (WINAPI *real_CLSIDFromProgID)(LPCOLESTR, LPCLSID);
static HRESULT (WINAPI *real_LoadRegTypeLib)(REFGUID, WORD, WORD, LCID, ITypeLib **);

static HRESULT WINAPI my_CLSIDFromProgID(LPCOLESTR progid, LPCLSID clsid)
{
    if (progid && !_wcsnicmp(progid, L"ShockwaveFlash.ShockwaveFlash", 29)) {
        log_debug("flash: CLSIDFromProgID %ls: ours", progid);
        *clsid = CLSID_ShockwaveFlash;
        return S_OK;
    }
    return real_CLSIDFromProgID(progid, clsid);
}

static HRESULT WINAPI my_LoadRegTypeLib(REFGUID lib, WORD major, WORD minor, LCID lcid, ITypeLib **out)
{
    if (lib && IsEqualGUID(lib, &LIBID_ShockwaveFlashObjects)) {
        ITypeLib *tlb = our_typelib();
        log_debug("flash: LoadRegTypeLib ShockwaveFlashObjects %u.%u: ours", major, minor);
        if (!tlb) return TYPE_E_LIBNOTREGISTERED;
        ITypeLib_AddRef(tlb);
        *out = tlb;
        return S_OK;
    }
    return real_LoadRegTypeLib(lib, major, minor, lcid, out);
}

/* ---- AdTools packages ----
   The AdTools mates keep their files in an XML resource: <RESL><RESE><NAME>n</NAME><TYPE>t</TYPE><DATA LEN=k>bytes
   </DATA></RESE>...</RESL>. A Flash player object (FLASHP) takes its movie only from an entry of type movie/flash; some
   mates point it at a .swf of another type, which then never plays (Aladdin's screensaver: type activedesktop,
   stored as its size and zlib data). The package the mate loads gets a movie/flash copy of each such .swf. */

typedef struct { HRSRC res; BYTE *data; DWORD size; } Package;
static Package g_packages[8];
static int g_package_count;

static HRSRC(WINAPI *real_FindResourceA)(HMODULE, LPCSTR, LPCSTR);
static DWORD(WINAPI *real_SizeofResource)(HMODULE, HRSRC);
static HGLOBAL(WINAPI *real_LoadResource)(HMODULE, HRSRC);

/* the next entry from p: its name, type and data; NULL at the end */
static const BYTE *package_entry(const BYTE *p, const BYTE *end, const char **name, int *name_len, const char **type,
                                 int *type_len, const BYTE **data, DWORD *size)
{
    static const char open[] = "<RESE><NAME>";
    for (; p + sizeof open < end; p++) {
        if (memcmp(p, open, sizeof open - 1)) continue;
        const char *n = (const char *)p + sizeof open - 1, *ne = strstr(n, "</NAME>");
        const char *t = ne ? strstr(ne, "<TYPE>") : NULL, *te = t ? strstr(t, "</TYPE>") : NULL;
        const char *d = te ? strstr(te, "<DATA LEN=") : NULL;
        if (!d || (const BYTE *)d > end) return NULL;
        char *after;
        unsigned long len = strtoul(d + 10, &after, 10);
        if (*after != '>' || (const BYTE *)after + 1 + len > end) return NULL;
        *name = n, *name_len = (int)(ne - n);
        *type = t + 6, *type_len = (int)(te - t - 6);
        *data = (const BYTE *)after + 1, *size = len;
        return *data + len;
    }
    return NULL;
}

/* the movie of an entry: as it is, or unpacked from its size and zlib data; NULL if neither */
static BYTE *package_movie(const BYTE *data, DWORD size, DWORD *movie_size)
{
    if (size > 3 && (!memcmp(data, "FWS", 3) || !memcmp(data, "CWS", 3) || !memcmp(data, "ZWS", 3))) {
        BYTE *copy = HeapAlloc(GetProcessHeap(), 0, size);
        if (copy) memcpy(copy, data, size), *movie_size = size;
        return copy;
    }
    DWORD full = size > 6 ? *(const DWORD *)data : 0;
    if (data[4] != 0x78 || !full || full > 64u << 20 || !load_ruffle()) return NULL;
    BYTE *movie = HeapAlloc(GetProcessHeap(), 0, full);
    INT_PTR got = movie ? rf.inflate(data + 4, size - 4, movie, full) : -1;
    if (got != (INT_PTR)full || memcmp(movie + 1, "WS", 2)) {
        if (movie) HeapFree(GetProcessHeap(), 0, movie);
        return NULL;
    }
    *movie_size = full;
    return movie;
}

static BOOL package_append(BYTE **buf, DWORD *len, DWORD *cap, const void *add, DWORD n)
{
    if (*len + n > *cap) {
        DWORD grown = max(*cap * 2, *len + n);
        BYTE *bigger = *buf ? HeapReAlloc(GetProcessHeap(), 0, *buf, grown) : HeapAlloc(GetProcessHeap(), 0, grown);
        if (!bigger) return FALSE;
        *buf = bigger, *cap = grown;
    }
    memcpy(*buf + *len, add, n);
    *len += n;
    return TRUE;
}

/* the package with its movie copies, or NULL when it needs none */
static BYTE *package_with_movies(const BYTE *pkg, DWORD size, DWORD *out_size)
{
    static const char close[] = "</RESL>";
    if (size < 16 || memcmp(pkg, "<RESL>", 6)) return NULL;
    const BYTE *end = pkg + size, *tail = end - (sizeof close - 1);
    while (tail > pkg && memcmp(tail, close, sizeof close - 1)) tail--;
    if (tail == pkg) return NULL;
    BYTE *out = NULL;
    DWORD len = 0, cap = 0;
    const char *name, *type;
    int name_len, type_len;
    const BYTE *data, *p = pkg;
    DWORD data_size;
    while ((p = package_entry(p, tail, &name, &name_len, &type, &type_len, &data, &data_size))) {
        if (name_len < 5 || _strnicmp(name + name_len - 4, ".swf", 4) ||
            (type_len == 11 && !_strnicmp(type, "movie/flash", 11)))
            continue;
        DWORD movie_size;
        BYTE *movie = package_movie(data, data_size, &movie_size);
        if (!movie) {
            log_line("flash: package entry %.*s (%.*s) is not a movie", name_len, name, type_len, type);
            continue;
        }
        if (!out && !package_append(&out, &len, &cap, pkg, (DWORD)(tail - pkg))) break;
        char head[MAX_PATH + 80];
        int head_len = snprintf(head, sizeof head, "<RESE><NAME>%.*s</NAME>\n<TYPE>movie/flash</TYPE>\n<DATA LEN=%lu>",
                                name_len, name, (unsigned long)movie_size);
        BOOL ok = package_append(&out, &len, &cap, head, head_len) &&
                  package_append(&out, &len, &cap, movie, movie_size) &&
                  package_append(&out, &len, &cap, "</DATA>\n</RESE>\n", 16);
        HeapFree(GetProcessHeap(), 0, movie);
        if (!ok) break;
        log_line("flash: package entry %.*s (%.*s) also given as movie/flash, %lu bytes", name_len, name, type_len, type,
                 (unsigned long)movie_size);
    }
    if (out && !package_append(&out, &len, &cap, tail, (DWORD)(end - tail))) {
        HeapFree(GetProcessHeap(), 0, out);
        return NULL;
    }
    *out_size = len;
    return out;
}

static Package *package_of(HRSRC res)
{
    for (int i = 0; i < g_package_count; i++)
        if (g_packages[i].res == res) return &g_packages[i];
    return NULL;
}

static HRSRC WINAPI my_FindResourceA(HMODULE mod, LPCSTR name, LPCSTR type)
{
    HRSRC res = real_FindResourceA(mod, name, type);
    if (!res || IS_INTRESOURCE(type) || lstrcmpiA(type, "XML") || package_of(res) ||
        g_package_count == ARRAYSIZE(g_packages))
        return res;
    HGLOBAL h = real_LoadResource(mod, res);
    const BYTE *pkg = h ? LockResource(h) : NULL;
    DWORD size = real_SizeofResource(mod, res), out_size = 0;
    BYTE *out = pkg ? package_with_movies(pkg, size, &out_size) : NULL;
    g_packages[g_package_count++] = (Package){ res, out, out_size };   /* out NULL: looked at, left as it is */
    return res;
}

static DWORD WINAPI my_SizeofResource(HMODULE mod, HRSRC res)
{
    Package *p = package_of(res);
    return p && p->data ? p->size : real_SizeofResource(mod, res);
}

static HGLOBAL WINAPI my_LoadResource(HMODULE mod, HRSRC res)
{
    Package *p = package_of(res);
    return p && p->data ? (HGLOBAL)p->data : real_LoadResource(mod, res);   /* LockResource gives it back as it is */
}

void flash_install_hooks(HMODULE exe)
{
    HMODULE ole32 = LoadLibraryA("ole32.dll"), oleaut32 = LoadLibraryA("oleaut32.dll");
    real_CLSIDFromProgID = (void *)GetProcAddress(ole32, "CLSIDFromProgID");
    real_LoadRegTypeLib = (void *)GetProcAddress(oleaut32, "LoadRegTypeLib");
    hook_iat(exe, "ole32.dll", "CLSIDFromProgID", my_CLSIDFromProgID, NULL);
    hook_iat(exe, "oleaut32.dll", "LoadRegTypeLib", my_LoadRegTypeLib, NULL);
    HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
    real_FindResourceA = (void *)GetProcAddress(kernel32, "FindResourceA");
    real_SizeofResource = (void *)GetProcAddress(kernel32, "SizeofResource");
    real_LoadResource = (void *)GetProcAddress(kernel32, "LoadResource");
    hook_iat(exe, "kernel32.dll", "FindResourceA", my_FindResourceA, NULL);
    hook_iat(exe, "kernel32.dll", "SizeofResource", my_SizeofResource, NULL);
    hook_iat(exe, "kernel32.dll", "LoadResource", my_LoadResource, NULL);
}
