/* Keeps the mate's files inside its folder.

   - Ini files and other files opened by bare name (DeskToppers.ini, mmates.ini) would resolve to the Windows
     folder: they are the mate's folder's.
   - Anything the mate writes outside its folder (files, new folders, copies, moves, deletions, attributes) happens
     in <mate>\redirected\<place>\... instead, the place being a name for the folder it asked for (AppData,
     Program Files, Windows, Desktop... or Drive_C): the data folders of the 2001 AdTools mates, "save to desktop",
     the copy for "run on startup". Reads, folder listings and attribute queries look there first, so the mate
     finds what it wrote; everything else outside is read where it is, never changed.
   - The "Run on Startup" menu item (found by its text) is removed.
   - Some mates lower themselves to IDLE_PRIORITY_CLASS: on a busy PC an idle process only runs when no other program
     wants the CPU, so the animation stutters and stops. The call is ignored (SMATE_IDLE_PRIORITY=1 keeps it). */
#include "common.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static DWORD (WINAPI *real_GetPrivateProfileStringA)(LPCSTR, LPCSTR, LPCSTR, LPSTR, DWORD, LPCSTR);
static UINT (WINAPI *real_GetPrivateProfileIntA)(LPCSTR, LPCSTR, INT, LPCSTR);
static BOOL (WINAPI *real_WritePrivateProfileStringA)(LPCSTR, LPCSTR, LPCSTR, LPCSTR);
static HANDLE (WINAPI *real_CreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static HFILE (WINAPI *real_OpenFile)(LPCSTR, LPOFSTRUCT, UINT);
static HFILE (WINAPI *real__lcreat)(LPCSTR, int);
static BOOL (WINAPI *real_CopyFileA)(LPCSTR, LPCSTR, BOOL);
static BOOL (WINAPI *real_DeleteFileA)(LPCSTR);
static BOOL (WINAPI *real_SetFileAttributesA)(LPCSTR, DWORD);
static HFILE (WINAPI *real__lopen)(LPCSTR, int);
static BOOL (WINAPI *real_RemoveDirectoryA)(LPCSTR);
static BOOL (WINAPI *real_MoveFileA)(LPCSTR, LPCSTR);
static DWORD (WINAPI *real_GetFileAttributesA)(LPCSTR);
static BOOL (WINAPI *real_GetFileAttributesExA)(LPCSTR, GET_FILEEX_INFO_LEVELS, LPVOID);
static HANDLE (WINAPI *real_FindFirstFileA)(LPCSTR, LPWIN32_FIND_DATAA);
static HMENU (WINAPI *real_LoadMenuA)(HINSTANCE, LPCSTR);

/* ---- the redirection ---- */

/* the folders a mate may name, longest first after sorting, with the name of their copy under redirected\ */
typedef struct { char path[MAX_PATH]; size_t len; const char *name; } Place;
static Place g_places[16];
static int g_nplaces;

static void add_place(const char *path, const char *name)
{
    if (g_nplaces >= 16 || !path || !path[0]) return;
    Place *p = &g_places[g_nplaces];
    if (!GetFullPathNameA(path, MAX_PATH, p->path, NULL)) return;
    size_t n = strlen(p->path);
    while (n > 3 && p->path[n - 1] == '\\') p->path[--n] = 0;
    p->len = n;
    p->name = name;
    g_nplaces++;
}

static void add_env_place(const char *var, const char *sub, const char *name)
{
    char v[MAX_PATH];
    DWORD n = GetEnvironmentVariableA(var, v, MAX_PATH);
    if (!n || n >= MAX_PATH) return;
    if (sub) {
        if (strlen(v) + strlen(sub) + 2 >= MAX_PATH) return;
        lstrcatA(v, "\\");
        lstrcatA(v, sub);
    }
    add_place(v, name);
}

static int by_length(const void *a, const void *b)
{
    return (int)((const Place *)b)->len - (int)((const Place *)a)->len;
}

static void init_places(void)
{
    add_env_place("APPDATA", NULL, "AppData");
    add_env_place("LOCALAPPDATA", NULL, "LocalAppData");
    add_env_place("USERPROFILE", "Desktop", "Desktop");
    add_env_place("USERPROFILE", "Documents", "Documents");
    add_env_place("USERPROFILE", NULL, "UserProfile");
    add_env_place("ProgramFiles(x86)", NULL, "Program Files");
    add_env_place("ProgramFiles", NULL, "Program Files");
    add_env_place("ProgramW6432", NULL, "Program Files");
    add_env_place("ProgramData", NULL, "ProgramData");
    add_env_place("PUBLIC", NULL, "Public");
    add_env_place("TEMP", NULL, "Temp");
    add_env_place("SystemRoot", NULL, "Windows");
    if (g_vdm_dir[0]) {                            /* the Windows folder otvdm shows 16-bit programs */
        char windows[MAX_PATH];
        snprintf(windows, sizeof windows, "%sWINDOWS", g_vdm_dir);
        add_place(windows, "Windows");
    }
    qsort(g_places, g_nplaces, sizeof g_places[0], by_length);
}

/* 8.3 names (16-bit programs see "SCREEN~1") -> long ones, as far as the path exists: a new file keeps its name */
static void long_path(char *full)
{
    if (!strchr(full, '~')) return;
    char head[MAX_PATH], out[MAX_PATH];
    lstrcpyA(head, full);
    for (char *cut = head + strlen(head); cut > head; ) {
        if (GetLongPathNameA(head, out, MAX_PATH) && strlen(out) + strlen(full + (cut - head)) < MAX_PATH) {
            lstrcatA(out, full + (cut - head));
            lstrcpyA(full, out);
            return;
        }
        char *slash = strrchr(head, '\\');
        if (!slash || slash <= head + 2) return;
        *slash = 0;
        cut = slash;
    }
}

/* the copy under redirected\ of a path outside the mate's folder; FALSE for paths inside it and for devices */
static BOOL redirected(LPCSTR path, char *out)
{
    char full[MAX_PATH];
    if (!path || !path[0] || !strncmp(path, "\\\\.\\", 4) || !strncmp(path, "\\\\?\\", 4) ||
        !_stricmp(path, "CON") || !_stricmp(path, "NUL") || !_stricmp(path, "PRN"))
        return FALSE;
    if (!GetFullPathNameA(path, MAX_PATH, full, NULL)) return FALSE;
    long_path(full);
    if (!_strnicmp(full, g_dir, strlen(g_dir))) return FALSE;
    const char *name = NULL, *rest = full;
    char drive[16];
    for (int i = 0; i < g_nplaces && !name; i++) {
        size_t n = g_places[i].len;
        if (!_strnicmp(full, g_places[i].path, n) && (full[n] == 0 || full[n] == '\\'))
            name = g_places[i].name, rest = full + n;
    }
    if (!name) {
        if (full[0] && full[1] == ':') {
            sprintf(drive, "Drive_%c", (char)toupper((unsigned char)full[0]));
            rest = full + 2;
        } else {
            lstrcpyA(drive, "Network");          /* \\server\share\... */
            rest = full + 1;
        }
        name = drive;
    }
    while (*rest == '\\') rest++;
    if (strlen(g_dir) + strlen("redirected\\") + strlen(name) + 1 + strlen(rest) >= MAX_PATH) return FALSE;
    sprintf(out, "%sredirected\\%s%s%s", g_dir, name, *rest ? "\\" : "", rest);
    size_t n = strlen(out);
    while (n > 0 && out[n - 1] == '\\') out[--n] = 0;
    return TRUE;
}

static BOOL exists(const char *path)
{
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

/* where a read goes: the redirected copy when there is one */
static LPCSTR read_path(LPCSTR path, char *buf)
{
    return redirected(path, buf) && exists(buf) ? buf : path;
}

const char *file_read_path(const char *path, char *buf)
{
    return read_path(path, buf);
}

/* ---- AdTools "installs": the mate copies itself to Program Files and starts the copy, which knows from its own
   path that it is installed. The copy is under redirected, so guard.c starts the mate's own exe again instead, and
   from then on the mate is told that its path is the copy's ([Install] RunAs in ScreenMates.ini). ---- */

static char g_run_as[MAX_PATH];

static BYTE *read_all(const char *path, DWORD *size)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD got = 0;
    *size = GetFileSize(h, NULL);
    BYTE *data = *size != INVALID_FILE_SIZE ? HeapAlloc(GetProcessHeap(), 0, *size + 1) : NULL;
    if (data && (!ReadFile(h, data, *size, &got, NULL) || got != *size)) {
        HeapFree(GetProcessHeap(), 0, data);
        data = NULL;
    }
    CloseHandle(h);
    return data;
}

BOOL file_is_own_copy(const char *path)
{
    char copy[MAX_PATH], own[MAX_PATH];
    if (!path || !redirected(path, copy) || !exists(copy)) return FALSE;
    GetModuleFileNameA(NULL, own, MAX_PATH);
    DWORD n1 = 0, n2 = 0;
    BYTE *a = read_all(copy, &n1), *b = a ? read_all(own, &n2) : NULL;
    BOOL same = a && b && n1 == n2 && !memcmp(a, b, n1);
    if (a) HeapFree(GetProcessHeap(), 0, a);
    if (b) HeapFree(GetProcessHeap(), 0, b);
    return same;
}

/* an AdTools screensaver stub the mate wrote (redirected): it would start the mate with -scrsvr */
BOOL file_is_screensaver_stub(const char *path)
{
    char copy[MAX_PATH];
    if (!path || !redirected(path, copy) || !exists(copy)) return FALSE;
    DWORD n = 0;
    BYTE *data = read_all(copy, &n);
    BOOL stub = FALSE;
    if (data && n < 4 << 20) {
        data[n] = 0;
        BOOL scrsvr = FALSE, saver = FALSE;
        for (DWORD i = 0; i + 24 < n && !(scrsvr && saver); i++) {
            if (!memcmp(data + i, " -scrsvr", 8)) scrsvr = TRUE;
            if (!memcmp(data + i, "WindowsScreenSaverClass", 23)) saver = TRUE;
        }
        stub = scrsvr && saver;
    }
    if (data) HeapFree(GetProcessHeap(), 0, data);
    return stub;
}

void file_set_run_as(const char *path)
{
    char full[MAX_PATH];
    if (!GetFullPathNameA(path, MAX_PATH, full, NULL)) return;
    WritePrivateProfileStringA("Install", "RunAs", full, g_ini);
    log_line("the mate installed itself as %s: from now on it runs as that copy", full);
}

static DWORD WINAPI my_GetModuleFileNameA(HMODULE mod, LPSTR out, DWORD n)
{
    log_trace("GetModuleFileName %p%s", (void *)mod, g_run_as[0] ? " (runs as its copy)" : "");
    if (!g_run_as[0] || (mod && mod != GetModuleHandleA(NULL))) return GetModuleFileNameA(mod, out, n);
    DWORD len = (DWORD)strlen(g_run_as);
    if (!n) return 0;
    lstrcpynA(out, g_run_as, (int)n);
    if (len < n) return len;
    SetLastError(ERROR_INSUFFICIENT_BUFFER);
    return n;
}

static void init_run_as(void)
{
    char path[MAX_PATH] = "";
    GetPrivateProfileStringA("Install", "RunAs", "", path, MAX_PATH, g_ini);
    if (!path[0]) return;
    if (!file_is_own_copy(path)) {
        log_line("[Install] RunAs %s: its copy is gone or different, the mate runs as itself", path);
        return;
    }
    lstrcpyA(g_run_as, path);
    log_line("the mate runs as its installed copy %s", path);
}

static BOOL (WINAPI *real_CreateDirectoryA)(LPCSTR, LPSECURITY_ATTRIBUTES);

/* where a write goes: the redirected copy, its folders made */
static LPCSTR write_path(LPCSTR path, char *buf, const char *what)
{
    if (!redirected(path, buf)) return path;
    char dir[MAX_PATH];
    lstrcpyA(dir, buf);
    for (char *p = dir + strlen(g_dir); *p; p++)
        if (*p == '\\') {
            *p = 0;
            real_CreateDirectoryA(dir, NULL);
            *p = '\\';
        }
    log_line("%s %s: in %s", what, path, buf + strlen(g_dir));
    return buf;
}

/* an ini: bare names are the folder's; elsewhere the redirected copy wins */
static LPCSTR ini_path(LPCSTR name, char *buf)
{
    if (!name) return name;
    if (!strpbrk(name, "\\/:")) {
        game_path(buf, name);
        return buf;
    }
    return read_path(name, buf);
}

static DWORD WINAPI my_GetPrivateProfileStringA(LPCSTR app, LPCSTR key, LPCSTR def, LPSTR out, DWORD n, LPCSTR file)
{
    char buf[MAX_PATH];
    return real_GetPrivateProfileStringA(app, key, def, out, n, ini_path(file, buf));
}

static UINT WINAPI my_GetPrivateProfileIntA(LPCSTR app, LPCSTR key, INT def, LPCSTR file)
{
    char buf[MAX_PATH];
    return real_GetPrivateProfileIntA(app, key, def, ini_path(file, buf));
}

static BOOL WINAPI my_WritePrivateProfileStringA(LPCSTR app, LPCSTR key, LPCSTR value, LPCSTR file)
{
    char buf[MAX_PATH];
    LPCSTR path = file && strpbrk(file, "\\/:") ? write_path(file, buf, "ini") : ini_path(file, buf);
    log_debug("WritePrivateProfileString [%s] %s=%s in %s", app ? app : "", key ? key : "", value ? value : "", path);
    return real_WritePrivateProfileStringA(app, key, value, path);
}

/* what a file call did: at level 2 outside the mate's folder, at level 3 everywhere */
static BOOL traced(const char *what, LPCSTR path, LPCSTR use, BOOL ok)
{
    if (g_log_level >= 3 || (g_log_level >= 2 && use != path))
        log_line("%s %s -> %d (%lu)", what, path ? path : "(null)", ok, ok ? 0 : GetLastError());
    return ok;
}

/* ---- temporary files ----
   They go to <mate>\redirected\Temp\. What this process makes there is deleted when it ends: another copy of the mate
   (a second start, or the one it restarts) keeps its own. */
static char g_temp[MAX_PATH];
static char *g_temp_files[512];
static LONG g_temp_count;

static const char *temp_dir(void)
{
    if (!g_temp[0]) {
        char dir[MAX_PATH];
        snprintf(dir, sizeof dir, "%sredirected", g_dir);
        CreateDirectoryA(dir, NULL);
        snprintf(g_temp, sizeof g_temp, "%s\\Temp\\", dir);
        CreateDirectoryA(g_temp, NULL);
    }
    return g_temp;
}

static void temp_made(const char *path)
{
    char full[MAX_PATH];
    if (!g_temp[0] || !GetFullPathNameA(path, MAX_PATH, full, NULL)) return;
    long_path(full);                    /* otvdm names it SCREEN~1\...: made now, so the long name exists */
    path = full;
    if (_strnicmp(path, g_temp, strlen(g_temp))) return;
    LONG i = InterlockedIncrement(&g_temp_count) - 1;
    if (i < (LONG)ARRAYSIZE(g_temp_files)) g_temp_files[i] = _strdup(path);
}

void system_end(void)
{
    char keep[8];
    if (GetEnvironmentVariableA("SMATE_KEEP_TEMP", keep, sizeof keep) && keep[0] == '1') return; /* tools */
    LONG n = min(g_temp_count, (LONG)ARRAYSIZE(g_temp_files));
    for (LONG i = 0; i < n; i++)
        if (g_temp_files[i]) DeleteFileA(g_temp_files[i]);
}

static HANDLE WINAPI my_CreateFileA(LPCSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp,
                                    DWORD flags, HANDLE tmpl)
{
    char buf[MAX_PATH];
    BOOL writes = (access & (GENERIC_WRITE | GENERIC_ALL | FILE_WRITE_DATA | FILE_APPEND_DATA | DELETE)) ||
                  disp == CREATE_ALWAYS || disp == CREATE_NEW || disp == TRUNCATE_EXISTING;
    if (!writes) {
        LPCSTR use = read_path(path, buf);
        HANDLE h = real_CreateFileA(use, access, share, sa, disp, flags, tmpl);
        traced("CreateFile (read)", path, use, h != INVALID_HANDLE_VALUE);
        return h;
    }
    /* a file opened for writing that exists outside: its copy is made first, so the mate edits the copy */
    if (redirected(path, buf) && !exists(buf) && exists(path) && disp != CREATE_ALWAYS && disp != TRUNCATE_EXISTING) {
        char copy[MAX_PATH];
        write_path(path, copy, "copied");
        CopyFileA(path, copy, TRUE);
    }
    LPCSTR use = write_path(path, buf, "CreateFile");
    HANDLE h = real_CreateFileA(use, access, share, sa, disp, flags, tmpl);
    traced("CreateFile (write)", path, use, h != INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE && disp != OPEN_EXISTING && disp != TRUNCATE_EXISTING) temp_made(use);
    return h;
}

static HFILE WINAPI my_OpenFile(LPCSTR path, LPOFSTRUCT of, UINT style)
{
    char buf[MAX_PATH];
    if (style & (OF_CREATE | OF_WRITE | OF_READWRITE | OF_DELETE)) path = write_path(path, buf, "OpenFile");
    else if (!(style & OF_PARSE)) path = read_path(path, buf);
    HFILE h = real_OpenFile(path, of, style);
    if (h != HFILE_ERROR && (style & OF_CREATE)) temp_made(path);
    return h;
}

static HFILE WINAPI my__lcreat(LPCSTR path, int attr)
{
    char buf[MAX_PATH];
    LPCSTR use = write_path(path, buf, "_lcreat");
    HFILE h = real__lcreat(use, attr);
    if (h != HFILE_ERROR) temp_made(use);
    return h;
}

static HFILE WINAPI my__lopen(LPCSTR path, int mode)
{
    char buf[MAX_PATH];
    path = (mode & (OF_WRITE | OF_READWRITE)) ? write_path(path, buf, "_lopen") : read_path(path, buf);
    return real__lopen(path, mode);
}

static BOOL WINAPI my_CopyFileA(LPCSTR from, LPCSTR to, BOOL fail)
{
    char a[MAX_PATH], b[MAX_PATH];
    return real_CopyFileA(read_path(from, a), write_path(to, b, "CopyFile to"), fail);
}

/* deletions, moves and attribute changes act on the mate's own files and redirected copies only */
static BOOL outside(LPCSTR path, char *buf, LPCSTR *use)
{
    if (!redirected(path, buf)) {
        *use = path;
        return FALSE;
    }
    *use = buf;
    if (exists(buf)) return FALSE;
    SetLastError(ERROR_FILE_NOT_FOUND);       /* as if it were not there: the original is never touched */
    log_debug("not found in redirected\\: %s", path ? path : "");
    return TRUE;
}

static BOOL WINAPI my_DeleteFileA(LPCSTR path)
{
    char buf[MAX_PATH];
    LPCSTR use;
    if (outside(path, buf, &use)) return FALSE;
    return traced("DeleteFile", path, use, real_DeleteFileA(use));
}

static BOOL WINAPI my_RemoveDirectoryA(LPCSTR path)
{
    char buf[MAX_PATH];
    LPCSTR use;
    if (outside(path, buf, &use)) return FALSE;
    return traced("RemoveDirectory", path, use, real_RemoveDirectoryA(use));
}

static BOOL WINAPI my_SetFileAttributesA(LPCSTR path, DWORD attr)
{
    char buf[MAX_PATH];
    LPCSTR use;
    return outside(path, buf, &use) ? FALSE : real_SetFileAttributesA(use, attr);
}

static BOOL WINAPI my_MoveFileA(LPCSTR from, LPCSTR to)
{
    char a[MAX_PATH], b[MAX_PATH];
    LPCSTR use;
    if (outside(from, a, &use)) return FALSE;
    return real_MoveFileA(use, write_path(to, b, "MoveFile to"));
}

static BOOL WINAPI my_CreateDirectoryA(LPCSTR path, LPSECURITY_ATTRIBUTES sa)
{
    char buf[MAX_PATH];
    LPCSTR use = write_path(path, buf, "CreateDirectory");
    return real_CreateDirectoryA(use, use == path ? sa : NULL);
}

static DWORD WINAPI my_GetFileAttributesA(LPCSTR path)
{
    char buf[MAX_PATH];
    LPCSTR use = read_path(path, buf);
    DWORD attr = real_GetFileAttributesA(use);
    traced("GetFileAttributes", path, use, attr != INVALID_FILE_ATTRIBUTES);
    return attr;
}

static BOOL WINAPI my_GetFileAttributesExA(LPCSTR path, GET_FILEEX_INFO_LEVELS level, LPVOID info)
{
    char buf[MAX_PATH];
    return real_GetFileAttributesExA(read_path(path, buf), level, info);
}

/* a listing of a folder that has a redirected copy lists the copy */
static HANDLE WINAPI my_FindFirstFileA(LPCSTR pattern, LPWIN32_FIND_DATAA data)
{
    char dir[MAX_PATH], buf[MAX_PATH], use[MAX_PATH];
    if (pattern && strlen(pattern) < MAX_PATH) {
        lstrcpyA(dir, pattern);
        char *slash = strrchr(dir, '\\');
        if (slash) {
            *slash = 0;
            if (redirected(dir[0] ? dir : "\\", buf) && exists(buf) &&
                strlen(buf) + strlen(slash + 1) + 2 < MAX_PATH) {
                sprintf(use, "%s\\%s", buf, slash + 1);
                HANDLE h = real_FindFirstFileA(use, data);
                traced("FindFirstFile", pattern, use, h != INVALID_HANDLE_VALUE);
                return h;
            }
        }
    }
    HANDLE h = real_FindFirstFileA(pattern, data);
    traced("FindFirstFile", pattern, pattern, h != INVALID_HANDLE_VALUE);
    return h;
}

/* a unique file made in a folder (AdTools test whether a folder is writable this way): outside the mate's folder it
   is made in the redirected copy of the folder, and the mate gets the name in the folder it asked for */
static UINT (WINAPI *real_GetTempFileNameA)(LPCSTR, LPCSTR, UINT, LPSTR);

static UINT WINAPI my_GetTempFileNameA(LPCSTR dir, LPCSTR prefix, UINT unique, LPSTR out)
{
    char rdir[MAX_PATH], made[MAX_PATH], probe[MAX_PATH];
    if (!dir || !redirected(dir, rdir)) {
        UINT r = real_GetTempFileNameA(dir, prefix, unique, out);
        if (r && !unique) temp_made(out);
        return r;
    }
    if (!exists(rdir) && !exists(dir)) {
        SetLastError(ERROR_DIRECTORY);
        return 0;
    }
    snprintf(probe, sizeof probe, "%s\\x", dir);
    write_path(probe, made, "GetTempFileName in");          /* makes the redirected folders */
    UINT r = real_GetTempFileNameA(rdir, prefix, unique, made);
    if (!r) return 0;
    const char *name = strrchr(made, '\\');
    size_t n = strlen(dir);
    snprintf(out, MAX_PATH, "%s%s%s", dir, n && dir[n - 1] == '\\' ? "" : "\\", name ? name + 1 : made);
    log_debug("GetTempFileName %s: %s", dir, out);
    return r;
}

static HCURSOR WINAPI my_LoadCursorFromFileA(LPCSTR path)
{
    char buf[MAX_PATH];
    return LoadCursorFromFileA(read_path(path, buf));
}

static DWORD WINAPI my_GetShortPathNameA(LPCSTR path, LPSTR out, DWORD n)
{
    char buf[MAX_PATH];
    return GetShortPathNameA(read_path(path, buf), out, n);
}

/* temporary files (the music player's .mid) go to the mate's folder */
static DWORD WINAPI my_GetTempPathA(DWORD n, LPSTR out)
{
    const char *temp = temp_dir();
    DWORD len = (DWORD)lstrlenA(temp);
    if (n <= len) return len + 1;
    lstrcpyA(out, temp);
    return len;
}

static BOOL WINAPI my_SetPriorityClass(HANDLE proc, DWORD cls)
{
    char v[8];
    if (GetEnvironmentVariableA("SMATE_IDLE_PRIORITY", v, sizeof v) && v[0] == '1') {
        log_line("priority class 0x%lx kept (SMATE_IDLE_PRIORITY)", cls);
        return SetPriorityClass(proc, cls);
    }
    log_debug("priority class 0x%lx ignored", cls);
    return TRUE;
}

/* menu items that install the mate: "Run on Startup", "Load at startup", "Start with Windows"... */
static BOOL installs(const char *text)
{
    char low[128];
    lstrcpynA(low, text, sizeof low);
    CharLowerA(low);
    return strstr(low, "startup") || strstr(low, "start up") || strstr(low, "start-up") ||
           (strstr(low, "start") && strstr(low, "windows")) || strstr(low, "install");
}

static void remove_install_items(HMENU menu)
{
    for (int i = GetMenuItemCount(menu) - 1; i >= 0; i--) {
        HMENU sub = GetSubMenu(menu, i);
        if (sub) {
            remove_install_items(sub);
            continue;
        }
        char text[128];
        if (GetMenuStringA(menu, i, text, sizeof text, MF_BYPOSITION) && installs(text)) {
            log_line("menu item \"%s\" removed", text);
            DeleteMenu(menu, i, MF_BYPOSITION);
        }
    }
}

static HMENU WINAPI my_LoadMenuA(HINSTANCE inst, LPCSTR name)
{
    HMENU menu = real_LoadMenuA(inst, name);
    if (menu) remove_install_items(menu);
    return menu;
}

/* ---- the wide versions (otvdm's Win16 modules use them): a path that ANSI can hold goes through the ANSI hook,
   any other is the system's own and left alone ---- */
static HANDLE (WINAPI *real_CreateFileW)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static BOOL (WINAPI *real_DeleteFileW)(LPCWSTR);
static BOOL (WINAPI *real_CreateDirectoryW)(LPCWSTR, LPSECURITY_ATTRIBUTES);
static BOOL (WINAPI *real_RemoveDirectoryW)(LPCWSTR);
static DWORD (WINAPI *real_GetFileAttributesW)(LPCWSTR);
static BOOL (WINAPI *real_SetFileAttributesW)(LPCWSTR, DWORD);
static BOOL (WINAPI *real_MoveFileW)(LPCWSTR, LPCWSTR);
static HANDLE (WINAPI *real_FindFirstFileW)(LPCWSTR, LPWIN32_FIND_DATAW);
static UINT (WINAPI *real_GetTempFileNameW)(LPCWSTR, LPCWSTR, UINT, LPWSTR);
static BOOL (WINAPI *real_WritePrivateProfileSectionW)(LPCWSTR, LPCWSTR, LPCWSTR);
static DWORD (WINAPI *real_GetPrivateProfileSectionA)(LPCSTR, LPSTR, DWORD, LPCSTR);
static DWORD (WINAPI *real_GetPrivateProfileSectionNamesA)(LPSTR, DWORD, LPCSTR);
static BOOL (WINAPI *real_GetPrivateProfileStructA)(LPCSTR, LPCSTR, LPVOID, UINT, LPCSTR);
static BOOL (WINAPI *real_WritePrivateProfileSectionA)(LPCSTR, LPCSTR, LPCSTR);
static BOOL (WINAPI *real_WritePrivateProfileStructA)(LPCSTR, LPCSTR, LPVOID, UINT, LPCSTR);

static BOOL narrow(LPCWSTR in, char *out)
{
    BOOL lossy = FALSE;
    return in && WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, in, -1, out, MAX_PATH, NULL, &lossy) && !lossy;
}

static void widen(const char *in, WCHAR *out, int n)
{
    if (!MultiByteToWideChar(CP_ACP, 0, in, -1, out, n)) out[0] = 0;
}

static HANDLE WINAPI my_CreateFileW(LPCWSTR path, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp,
                                    DWORD flags, HANDLE tmpl)
{
    char a[MAX_PATH];
    return narrow(path, a) ? my_CreateFileA(a, access, share, sa, disp, flags, tmpl)
                           : real_CreateFileW(path, access, share, sa, disp, flags, tmpl);
}

static BOOL WINAPI my_DeleteFileW(LPCWSTR path)
{
    char a[MAX_PATH];
    return narrow(path, a) ? my_DeleteFileA(a) : real_DeleteFileW(path);
}

static BOOL WINAPI my_CreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES sa)
{
    char a[MAX_PATH];
    return narrow(path, a) ? my_CreateDirectoryA(a, sa) : real_CreateDirectoryW(path, sa);
}

static BOOL WINAPI my_RemoveDirectoryW(LPCWSTR path)
{
    char a[MAX_PATH];
    return narrow(path, a) ? my_RemoveDirectoryA(a) : real_RemoveDirectoryW(path);
}

static DWORD WINAPI my_GetFileAttributesW(LPCWSTR path)
{
    char a[MAX_PATH];
    return narrow(path, a) ? my_GetFileAttributesA(a) : real_GetFileAttributesW(path);
}

static BOOL WINAPI my_SetFileAttributesW(LPCWSTR path, DWORD attr)
{
    char a[MAX_PATH];
    return narrow(path, a) ? my_SetFileAttributesA(a, attr) : real_SetFileAttributesW(path, attr);
}

static BOOL WINAPI my_MoveFileW(LPCWSTR from, LPCWSTR to)
{
    char a[MAX_PATH], b[MAX_PATH];
    return narrow(from, a) && narrow(to, b) ? my_MoveFileA(a, b) : real_MoveFileW(from, to);
}

static HANDLE WINAPI my_FindFirstFileW(LPCWSTR pattern, LPWIN32_FIND_DATAW data)
{
    char a[MAX_PATH], dir[MAX_PATH], buf[MAX_PATH], use[MAX_PATH];
    if (narrow(pattern, a)) {
        lstrcpyA(dir, a);
        char *slash = strrchr(dir, '\\');
        if (slash) {
            *slash = 0;
            if (redirected(dir[0] ? dir : "\\", buf) && exists(buf) && strlen(buf) + strlen(slash + 1) + 2 < MAX_PATH) {
                WCHAR w[MAX_PATH];
                sprintf(use, "%s\\%s", buf, slash + 1);
                widen(use, w, MAX_PATH);
                HANDLE h = real_FindFirstFileW(w, data);
                traced("FindFirstFile", a, use, h != INVALID_HANDLE_VALUE);
                return h;
            }
        }
    }
    return real_FindFirstFileW(pattern, data);
}

static UINT WINAPI my_GetTempFileNameW(LPCWSTR dir, LPCWSTR prefix, UINT unique, LPWSTR out)
{
    char d[MAX_PATH], p[MAX_PATH], o[MAX_PATH];
    if (!narrow(dir, d) || !narrow(prefix ? prefix : L"", p)) return real_GetTempFileNameW(dir, prefix, unique, out);
    UINT r = my_GetTempFileNameA(d, p, unique, o);
    if (r) widen(o, out, MAX_PATH);
    return r;
}

static DWORD WINAPI my_GetTempPathW(DWORD n, LPWSTR out)
{
    WCHAR temp[MAX_PATH];
    widen(temp_dir(), temp, MAX_PATH);
    DWORD len = (DWORD)lstrlenW(temp);
    if (n <= len) return len + 1;
    lstrcpyW(out, temp);
    return len;
}

static BOOL WINAPI my_WritePrivateProfileSectionW(LPCWSTR app, LPCWSTR text, LPCWSTR file)
{
    char a[MAX_PATH], buf[MAX_PATH];
    if (!file || !narrow(file, a)) return real_WritePrivateProfileSectionW(app, text, file);
    LPCSTR path = strpbrk(a, "\\/:") ? write_path(a, buf, "ini") : ini_path(a, buf);
    WCHAR w[MAX_PATH];
    widen(path, w, MAX_PATH);
    return real_WritePrivateProfileSectionW(app, text, w);
}

static DWORD WINAPI my_GetPrivateProfileSectionA(LPCSTR app, LPSTR out, DWORD n, LPCSTR file)
{
    char buf[MAX_PATH];
    return real_GetPrivateProfileSectionA(app, out, n, ini_path(file, buf));
}

static DWORD WINAPI my_GetPrivateProfileSectionNamesA(LPSTR out, DWORD n, LPCSTR file)
{
    char buf[MAX_PATH];
    return real_GetPrivateProfileSectionNamesA(out, n, ini_path(file, buf));
}

static BOOL WINAPI my_GetPrivateProfileStructA(LPCSTR app, LPCSTR key, LPVOID data, UINT n, LPCSTR file)
{
    char buf[MAX_PATH];
    return real_GetPrivateProfileStructA(app, key, data, n, ini_path(file, buf));
}

static LPCSTR ini_write_path(LPCSTR file, char *buf)
{
    return file && strpbrk(file, "\\/:") ? write_path(file, buf, "ini") : ini_path(file, buf);
}

static BOOL WINAPI my_WritePrivateProfileSectionA(LPCSTR app, LPCSTR text, LPCSTR file)
{
    char buf[MAX_PATH];
    return real_WritePrivateProfileSectionA(app, text, ini_write_path(file, buf));
}

static BOOL WINAPI my_WritePrivateProfileStructA(LPCSTR app, LPCSTR key, LPVOID data, UINT n, LPCSTR file)
{
    char buf[MAX_PATH];
    return real_WritePrivateProfileStructA(app, key, data, n, ini_write_path(file, buf));
}

/* SearchPath of a file named with its folder (otvdm loads a 16-bit DLL so, e.g. the one an installer unpacked in
   the Windows folder): the redirected copy when there is one */
static DWORD (WINAPI *real_SearchPathA)(LPCSTR, LPCSTR, LPCSTR, DWORD, LPSTR, LPSTR *);
static DWORD (WINAPI *real_SearchPathW)(LPCWSTR, LPCWSTR, LPCWSTR, DWORD, LPWSTR, LPWSTR *);

static BOOL search_copy(LPCSTR file, LPCSTR ext, char *copy)
{
    char name[MAX_PATH];
    if (!file || !strpbrk(file, "\\/:") || strlen(file) + (ext ? strlen(ext) : 0) >= MAX_PATH) return FALSE;
    lstrcpyA(name, file);
    const char *base = strrchr(name, '\\');
    if (ext && !strchr(base ? base : name, '.')) lstrcatA(name, ext);
    return redirected(name, copy) && exists(copy);
}

static DWORD WINAPI my_SearchPathA(LPCSTR path, LPCSTR file, LPCSTR ext, DWORD n, LPSTR out, LPSTR *part)
{
    char copy[MAX_PATH];
    if (!search_copy(file, ext, copy)) return real_SearchPathA(path, file, ext, n, out, part);
    log_debug("SearchPath %s: %s", file, copy + strlen(g_dir));
    return real_SearchPathA(NULL, copy, NULL, n, out, part);
}

static DWORD WINAPI my_SearchPathW(LPCWSTR path, LPCWSTR file, LPCWSTR ext, DWORD n, LPWSTR out, LPWSTR *part)
{
    char f[MAX_PATH], e[MAX_PATH] = "", copy[MAX_PATH];
    if (!narrow(file, f) || (ext && !narrow(ext, e)) || !search_copy(f, ext ? e : NULL, copy))
        return real_SearchPathW(path, file, ext, n, out, part);
    WCHAR w[MAX_PATH];
    widen(copy, w, MAX_PATH);
    log_debug("SearchPath %s: %s", f, copy + strlen(g_dir));
    return real_SearchPathW(NULL, w, NULL, n, out, part);
}

void system_install_hooks(HMODULE exe)
{
    static BOOL started;
    if (!started) {
        started = TRUE;
        init_places();
        init_run_as();
    }
#define HOOK(dll, fn) hook_iat(exe, dll, #fn, my_##fn, NULL)
#define HOOK_REAL(dll, fn) \
    do { real_##fn = (void *)GetProcAddress(GetModuleHandleA(dll), #fn); hook_iat(exe, dll, #fn, my_##fn, NULL); } while (0)
    HOOK_REAL("kernel32.dll", GetPrivateProfileStringA);
    HOOK_REAL("kernel32.dll", GetPrivateProfileIntA);
    HOOK_REAL("kernel32.dll", WritePrivateProfileStringA);
    HOOK_REAL("kernel32.dll", CreateFileA);
    HOOK_REAL("kernel32.dll", OpenFile);
    HOOK_REAL("kernel32.dll", _lcreat);
    HOOK_REAL("kernel32.dll", _lopen);
    HOOK_REAL("kernel32.dll", CopyFileA);
    HOOK_REAL("kernel32.dll", DeleteFileA);
    HOOK_REAL("kernel32.dll", MoveFileA);
    HOOK_REAL("kernel32.dll", CreateDirectoryA);
    HOOK_REAL("kernel32.dll", RemoveDirectoryA);
    HOOK_REAL("kernel32.dll", SetFileAttributesA);
    HOOK_REAL("kernel32.dll", GetFileAttributesA);
    HOOK_REAL("kernel32.dll", GetFileAttributesExA);
    HOOK_REAL("kernel32.dll", FindFirstFileA);
    HOOK("kernel32.dll", GetTempPathA);
    HOOK("kernel32.dll", GetModuleFileNameA);
    HOOK_REAL("kernel32.dll", GetTempFileNameA);
    HOOK("kernel32.dll", GetShortPathNameA);
    HOOK("user32.dll", LoadCursorFromFileA);
    HOOK("kernel32.dll", SetPriorityClass);
    HOOK_REAL("user32.dll", LoadMenuA);
    HOOK_REAL("kernel32.dll", CreateFileW);
    HOOK_REAL("kernel32.dll", DeleteFileW);
    HOOK_REAL("kernel32.dll", CreateDirectoryW);
    HOOK_REAL("kernel32.dll", RemoveDirectoryW);
    HOOK_REAL("kernel32.dll", GetFileAttributesW);
    HOOK_REAL("kernel32.dll", SetFileAttributesW);
    HOOK_REAL("kernel32.dll", MoveFileW);
    HOOK_REAL("kernel32.dll", FindFirstFileW);
    HOOK_REAL("kernel32.dll", GetTempFileNameW);
    HOOK("kernel32.dll", GetTempPathW);
    HOOK_REAL("kernel32.dll", WritePrivateProfileSectionW);
    HOOK_REAL("kernel32.dll", GetPrivateProfileSectionA);
    HOOK_REAL("kernel32.dll", GetPrivateProfileSectionNamesA);
    HOOK_REAL("kernel32.dll", GetPrivateProfileStructA);
    HOOK_REAL("kernel32.dll", WritePrivateProfileSectionA);
    HOOK_REAL("kernel32.dll", WritePrivateProfileStructA);
    HOOK_REAL("kernel32.dll", SearchPathA);
    HOOK_REAL("kernel32.dll", SearchPathW);
#undef HOOK
#undef HOOK_REAL
}
