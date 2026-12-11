/* ScreenMates Revived: our winmm.dll, loaded from its own folder by an unchanged CodeHammer / AdTools screen mate
   (1998-2001). */
#pragma once
#include <windows.h>

/* log.c: screenmates_log.txt next to the mate. SMATE_LOG_LEVEL=0 off, 1 (default) important, 2 debug, 3 trace. */
extern int g_log_level;
void log_open(void);
void log_line(const char *fmt, ...);
void log_stack(const char *what, const DWORD *sp);   /* what, then the code addresses on the stack */
#define log_debug(...) do { if (g_log_level >= 2) log_line(__VA_ARGS__); } while (0)
#define log_trace(...) do { if (g_log_level >= 3) log_line(__VA_ARGS__); } while (0)

/* main.c. The hooks of the *_install_hooks functions go in every module that runs the mate's code: the mate's
   exe, or otvdm's modules (krnl386.exe16, user.exe16...), so each may be called more than once. */
extern char g_dir[MAX_PATH];            /* the mate's folder, with a trailing backslash */
extern char g_ini[MAX_PATH];            /* our settings: ScreenMates.ini in the mate's folder */
/* 16-bit mates run in otvdm (winevdm): its folder, with a trailing backslash; empty for a 32-bit mate */
extern char g_vdm_dir[MAX_PATH];
BOOL hook_iat(HMODULE mod, const char *dll, const char *fn, void *repl, void **orig);
void game_path(char *out, const char *name);  /* name relative to the mate's folder -> full path */
/* a file of the collection: in the mate's folder, else one or two folders up (the release puts one copy of
   ScreenMates.ini and ruffle_flash.dll at its top); FALSE (out = the mate's folder's) when there is none */
BOOL shared_path(char *out, const char *name);
/* settings: the mate's own ScreenMates.ini, then the collection's */
DWORD setting_str(const char *section, const char *key, const char *def, char *out, DWORD n);
int setting_int(const char *section, const char *key, int def);
BOOL in_game_dir(const char *path);           /* the path (made absolute) is inside the mate's folder */
/* where the mate's own read of path goes: its copy under redirected\ when it wrote one (buf: MAX_PATH) */
const char *file_read_path(const char *path, char *buf);
/* the file is the redirected copy of the mate's own exe (its "installation"); run as that copy from now on */
BOOL file_is_own_copy(const char *path);
void file_set_run_as(const char *path);
BOOL file_is_screensaver_stub(const char *path);   /* an AdTools screensaver stub the mate wrote */

/* winmm_fwd.c (generated) */
void winmm_forward_init(HMODULE sys);

/* guard.c: no network, mail, dial-up hang-ups, other programs, other processes, system settings; also for
   functions the mate looks up with GetProcAddress */
void guard_install_hooks(HMODULE exe);
void *guard_lookup(HMODULE mod, const char *name);  /* our replacement for mod!name, or NULL */

/* registry.c: registry writes go to registry.ini in the mate's folder; reads see them over the real registry */
void registry_install_hooks(HMODULE exe);

/* system.c: files and settings stay in the mate's folder (Program Files, Start menu, Windows folder,
   VirtualStore are never written) */
void system_install_hooks(HMODULE exe);
void system_end(void);   /* the process ends: its temporary files go */

/* screen.c: the mate's windows become per-pixel transparent layered windows, and the mate sees a screen made
   smaller by the scale factor, so it is drawn larger on high resolution screens */
void screen_install_hooks(HMODULE exe);
typedef struct { const char *kind; DWORD last; int count; } ShotSeries;
void screen_shot(ShotSeries *series, const DWORD *bits, int w, int h);   /* test aid, SMATE_SHOTS */
BOOL WINAPI screen_UpdateLayeredWindow(HWND hwnd, HDC dst_dc, POINT *dst, SIZE *size, HDC src_dc, POINT *src,
                                       COLORREF key, BLENDFUNCTION *blend, DWORD flags);
void audio_install_hooks(HMODULE exe);   /* SMATE_NOSOUND=1: no sound card (tests) */
void flash_install_hooks(HMODULE exe);   /* the Flash Player ActiveX, played by Ruffle */
/* CLASS_E_CLASSNOTAVAILABLE when clsid is not Flash's */
HRESULT flash_create(const CLSID *clsid, void *outer, const IID *iid, void **out);
