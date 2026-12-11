/* Entry point of our winmm.dll: passes winmm to the system DLL and hooks the mate's imports. */
#include "common.h"
#include <psapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char g_dir[MAX_PATH];
char g_ini[MAX_PATH];
char g_vdm_dir[MAX_PATH];

/* The IAT slot of dll!fn in mod: by name, else (imports by ordinal, e.g. wsock32) by the address the loader put
   there. NULL when the module does not import it. */
static ULONG_PTR *find_slot(HMODULE mod, const char *dll, const char *fn)
{
    BYTE *base = (BYTE *)mod;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return NULL;
    HMODULE target = GetModuleHandleA(dll);
    ULONG_PTR addr = target ? (ULONG_PTR)GetProcAddress(target, fn) : 0;
    ULONG_PTR *by_addr = NULL;
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); d->Name; d++) {
        BOOL same_dll = !lstrcmpiA((char *)base + d->Name, dll);
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk));
        IMAGE_THUNK_DATA *addrs = (IMAGE_THUNK_DATA *)(base + d->FirstThunk);
        for (; names->u1.AddressOfData; names++, addrs++) {
            if (same_dll && !IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) &&
                !lstrcmpA((char *)((IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData))->Name, fn))
                return &addrs->u1.Function;
            if (addr && addrs->u1.Function == addr && !by_addr) by_addr = &addrs->u1.Function;
        }
    }
    return by_addr;
}

BOOL hook_iat(HMODULE mod, const char *dll, const char *fn, void *repl, void **orig)
{
    ULONG_PTR *slot = find_slot(mod, dll, fn);
    if (!slot) {
        log_trace("hook_iat: %s!%s not imported", dll, fn);
        return FALSE;
    }
    DWORD old;
    VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old);
    if (orig) *orig = (void *)*slot;
    *slot = (ULONG_PTR)repl;
    VirtualProtect(slot, sizeof *slot, old, &old);
    return TRUE;
}

void game_path(char *out, const char *name)
{
    lstrcpynA(out, g_dir, MAX_PATH);
    lstrcpynA(out + lstrlenA(out), name, MAX_PATH - lstrlenA(out));
}

static char g_shared_ini[MAX_PATH];

BOOL shared_path(char *out, const char *name)
{
    char dir[MAX_PATH];
    lstrcpynA(dir, g_dir, MAX_PATH);
    for (int up = 0; up <= 2; up++) {
        lstrcpynA(out, dir, MAX_PATH);
        lstrcpynA(out + lstrlenA(out), name, MAX_PATH - lstrlenA(out));
        if (GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES) return TRUE;
        int n = lstrlenA(dir);                    /* "...\a\b\" -> "...\a\" */
        if (n > 0) dir[n - 1] = 0;
        char *slash = strrchr(dir, '\\');
        if (!slash) break;
        slash[1] = 0;
    }
    game_path(out, name);
    return FALSE;
}

DWORD setting_str(const char *section, const char *key, const char *def, char *out, DWORD n)
{
    const char *files[] = { g_ini, g_shared_ini };
    for (int i = 0; i < 2; i++) {
        if (!files[i][0]) continue;
        GetPrivateProfileStringA(section, key, "\x01", out, n, files[i]);
        if (out[0] != 1) return lstrlenA(out);
    }
    lstrcpynA(out, def, n);
    return lstrlenA(out);
}

int setting_int(const char *section, const char *key, int def)
{
    char v[32];
    setting_str(section, key, "", v, sizeof v);
    return v[0] ? atoi(v) : def;
}

BOOL in_game_dir(const char *path)
{
    char full[MAX_PATH];
    if (!path || !GetFullPathNameA(path, MAX_PATH, full, NULL)) return FALSE;
    return !_strnicmp(full, g_dir, strlen(g_dir));
}

/* at level 2, crashes are logged where they happen: the exception, and the code addresses on the stack (module+offset),
   for the mates that die without a word. C++ exceptions and debugger notices are left alone. */
static void where(DWORD_PTR addr, char *out, size_t n)
{
    HMODULE mod = NULL;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)addr, &mod) && GetModuleFileNameA(mod, name, MAX_PATH)) {
        const char *base = strrchr(name, '\\');
        snprintf(out, n, "%s+%lX", base ? base + 1 : name, (unsigned long)(addr - (DWORD_PTR)mod));
    } else {
        snprintf(out, n, "%08lX", (unsigned long)addr);
    }
}

/* "<what>; stack: exe+1234 ...": the code addresses found on the stack from sp */
void log_stack(const char *what, const DWORD *sp)
{
    char at[MAX_PATH + 32], line[1024];
    int len = snprintf(line, sizeof line, "%s; stack:", what);
    for (int i = 0; i < 64 && len < (int)sizeof line - 80; i++) {
        DWORD v;
        if (IsBadReadPtr(sp + i, 4)) break;
        v = sp[i];
        MEMORY_BASIC_INFORMATION mi;
        if (v < 0x10000 || !VirtualQuery((void *)v, &mi, sizeof mi) || mi.Type != MEM_IMAGE ||
            !(mi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE)))
            continue;
        where(v, at, sizeof at);
        len += snprintf(line + len, sizeof line - len, " %s", at);
    }
    log_line("%s", line);
}

static LONG CALLBACK log_exception(EXCEPTION_POINTERS *e)
{
    DWORD code = e->ExceptionRecord->ExceptionCode;
    if (code == 0xE06D7363 || code == 0x40010006 || code == 0x4001000A || code == 0x406D1388 || code < 0x80000000)
        return EXCEPTION_CONTINUE_SEARCH;
    char at[MAX_PATH + 32], what[MAX_PATH + 64];
    where((DWORD_PTR)e->ExceptionRecord->ExceptionAddress, at, sizeof at);
    snprintf(what, sizeof what, "exception %08lX at %s", code, at);
    log_stack(what, (const DWORD *)e->ContextRecord->Esp);
    return EXCEPTION_CONTINUE_SEARCH;
}

static void install_hooks(HMODULE mod)
{
    guard_install_hooks(mod);
    registry_install_hooks(mod);
    system_install_hooks(mod);
    screen_install_hooks(mod);
    audio_install_hooks(mod);
    flash_install_hooks(mod);
}

/* ---- 16-bit mates: otvdm.exe <mate>.exe. Its Win16 modules (krnl386.exe16, user.exe16, gdi.exe16, ...) are
   32-bit DLLs in its dll\ folder that call Windows for the mate, so they get the hooks; otvdm loads them as the
   mate needs them, hence the LoadLibrary hooks. ---- */
static HMODULE g_self;
static HMODULE g_vdm_hooked[128];
static int g_vdm_nhooked;
static HMODULE (WINAPI *real_LoadLibraryA)(LPCSTR);
static HMODULE (WINAPI *real_LoadLibraryW)(LPCWSTR);
static HMODULE (WINAPI *real_LoadLibraryExA)(LPCSTR, HANDLE, DWORD);
static HMODULE (WINAPI *real_LoadLibraryExW)(LPCWSTR, HANDLE, DWORD);
static void vdm_hook_new_modules(void);

static HMODULE WINAPI my_LoadLibraryA(LPCSTR name)
{
    HMODULE m = real_LoadLibraryA(name);
    vdm_hook_new_modules();
    return m;
}

static HMODULE WINAPI my_LoadLibraryW(LPCWSTR name)
{
    HMODULE m = real_LoadLibraryW(name);
    vdm_hook_new_modules();
    return m;
}

static HMODULE WINAPI my_LoadLibraryExA(LPCSTR name, HANDLE file, DWORD flags)
{
    HMODULE m = real_LoadLibraryExA(name, file, flags);
    if (m && !(flags & (LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)))
        vdm_hook_new_modules();
    return m;
}

static HMODULE WINAPI my_LoadLibraryExW(LPCWSTR name, HANDLE file, DWORD flags)
{
    HMODULE m = real_LoadLibraryExW(name, file, flags);
    if (m && !(flags & (LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE)))
        vdm_hook_new_modules();
    return m;
}

/* every module of otvdm's folder not hooked yet (not us) */
static void vdm_hook_new_modules(void)
{
    HMODULE mods[512];
    DWORD bytes = 0;
    if (!K32EnumProcessModules(GetCurrentProcess(), mods, sizeof mods, &bytes)) return;
    for (DWORD i = 0; i < bytes / sizeof mods[0] && i < ARRAYSIZE(mods); i++) {
        HMODULE m = mods[i];
        char path[MAX_PATH];
        if (m == g_self || !GetModuleFileNameA(m, path, MAX_PATH) || _strnicmp(path, g_vdm_dir, strlen(g_vdm_dir)))
            continue;
        BOOL done = FALSE;
        for (int k = 0; k < g_vdm_nhooked && !done; k++) done = g_vdm_hooked[k] == m;
        if (done || g_vdm_nhooked >= (int)ARRAYSIZE(g_vdm_hooked)) continue;
        g_vdm_hooked[g_vdm_nhooked++] = m;
        log_debug("otvdm module %s: hooked", path + strlen(g_vdm_dir));
        install_hooks(m);
        hook_iat(m, "kernel32.dll", "LoadLibraryA", my_LoadLibraryA, NULL);
        hook_iat(m, "kernel32.dll", "LoadLibraryW", my_LoadLibraryW, NULL);
        hook_iat(m, "kernel32.dll", "LoadLibraryExA", my_LoadLibraryExA, NULL);
        hook_iat(m, "kernel32.dll", "LoadLibraryExW", my_LoadLibraryExW, NULL);
    }
}

/* the program otvdm runs: the first argument that is not an option; FALSE without one */
static BOOL vdm_program(char *out)
{
    const char *p = GetCommandLineA();
    BOOL first = TRUE;
    for (;;) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) return FALSE;
        char arg[MAX_PATH];
        size_t n = 0;
        BOOL quoted = FALSE;
        for (; *p && (quoted || (*p != ' ' && *p != '\t')); p++) {
            if (*p == '"') quoted = !quoted;
            else if (n < MAX_PATH - 1) arg[n++] = *p;
        }
        arg[n] = 0;
        if (first) first = FALSE;
        else if (arg[0] != '-' && arg[0] != '/') return GetFullPathNameA(arg, MAX_PATH, out, NULL) != 0;
    }
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_DETACH) system_end();
    if (reason != DLL_PROCESS_ATTACH) return TRUE;

    char sys[MAX_PATH];
    GetSystemDirectoryA(sys, MAX_PATH);   /* SysWOW64 for us: the file system redirector maps it */
    lstrcatA(sys, "\\winmm.dll");
    HMODULE real = LoadLibraryA(sys);
    if (!real) return FALSE;
    winmm_forward_init(real);

    g_self = inst;
    GetModuleFileNameA(NULL, g_dir, MAX_PATH);
    char *slash = strrchr(g_dir, '\\');
    BOOL vdm = slash && (!lstrcmpiA(slash + 1, "otvdm.exe") || !lstrcmpiA(slash + 1, "otvdmw.exe"));
    if (slash) slash[1] = 0;
    char program[MAX_PATH] = "";
    if (vdm) {
        lstrcpyA(g_vdm_dir, g_dir);
        if (vdm_program(program)) {   /* the mate's folder is the 16-bit program's */
            lstrcpyA(g_dir, program);
            slash = strrchr(g_dir, '\\');
            if (slash) slash[1] = 0;
        }
    }
    game_path(g_ini, "ScreenMates.ini");
    if (!shared_path(g_shared_ini, "ScreenMates.ini") || !lstrcmpiA(g_shared_ini, g_ini)) g_shared_ini[0] = 0;
    log_open();
    if (g_log_level >= 2) AddVectoredExceptionHandler(1, log_exception);

    HMODULE exe = GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)((BYTE *)exe + ((IMAGE_DOS_HEADER *)exe)->e_lfanew);
    char name[MAX_PATH];
    GetModuleFileNameA(NULL, name, MAX_PATH);
    log_line("ScreenMates Revived: %s, timestamp 0x%08lx", name, nt->FileHeader.TimeDateStamp);
    if (!g_vdm_dir[0]) {
        SetCurrentDirectoryA(g_dir);
        install_hooks(exe);
        return TRUE;
    }
    /* a relative program path is otvdm's to resolve, from the folder it was started in */
    log_line("16-bit mate %s in otvdm", program[0] ? program : "(none)");
    /* the DOS environment of 16-bit programs, with 8.3 names as Windows 9x gave them: a 16-bit installer (GLBS)
       refuses "C:\Program Files (x86)" as its folder */
    static const char *const dirs[] = { "ProgramFiles", "CommonProgramFiles" };
    for (int i = 0; i < 2; i++) {
        char v[MAX_PATH], s[MAX_PATH];
        DWORD n = GetEnvironmentVariableA(dirs[i], v, MAX_PATH);
        if (n && n < MAX_PATH && GetShortPathNameA(v, s, MAX_PATH) && lstrcmpiA(v, s)) {
            SetEnvironmentVariableA(dirs[i], s);
            log_line("%s=%s", dirs[i], s);
        }
    }
    HMODULE k32 = GetModuleHandleA("kernel32.dll");
    real_LoadLibraryA = (void *)GetProcAddress(k32, "LoadLibraryA");
    real_LoadLibraryW = (void *)GetProcAddress(k32, "LoadLibraryW");
    real_LoadLibraryExA = (void *)GetProcAddress(k32, "LoadLibraryExA");
    real_LoadLibraryExW = (void *)GetProcAddress(k32, "LoadLibraryExW");
    vdm_hook_new_modules();
    return TRUE;
}
