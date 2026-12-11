/* What a mate may not do, whatever it is: these were advertisements that counted their views over the network,
   mailed copies of themselves "to a friend", hung up the dial-up connection when done, launched the browser on the
   sponsor's site, installed themselves and read the desktop icons out of Explorer's memory. All of it is refused
   and logged ("refused: ..."); the mate sees an offline PC and carries on.

   Every replacement is also returned by GetProcAddress, because WinINet, RAS and MAPI are looked up at run time.
   The test runner (tools/deskrun.c) adds the operating system's own walls on top: low integrity and a job object. */
#include "common.h"
#include <shellapi.h>
#include <stdio.h>
#include <string.h>

/* ---- network: offline ---------------------------------------------------------------------------------------- */
static void (WINAPI *p_WSASetLastError)(int);

static void wsa_error(int e)
{
    if (!p_WSASetLastError) {
        HMODULE ws = GetModuleHandleA("ws2_32.dll");
        if (ws) p_WSASetLastError = (void (WINAPI *)(int))GetProcAddress(ws, "WSASetLastError");
    }
    if (p_WSASetLastError) p_WSASetLastError(e);
}

static int WINAPI my_WSAStartup(WORD ver, void *data)
{
    (void)data;
    log_debug("refused: WSAStartup %u.%u (offline)", LOBYTE(ver), HIBYTE(ver));
    return WSASYSNOTREADY;
}

static void *WINAPI my_gethostbyname(const char *name)
{
    log_line("refused: gethostbyname %s", name ? name : "");
    wsa_error(WSAHOST_NOT_FOUND);
    return NULL;
}

static int WINAPI my_connect(UINT_PTR s, const void *addr, int len)
{
    (void)s, (void)addr, (void)len;
    log_line("refused: connect");
    wsa_error(WSAENETUNREACH);
    return -1;
}

static int WINAPI my_send(UINT_PTR s, const char *buf, int len, int flags)
{
    (void)s, (void)buf, (void)len, (void)flags;
    log_line("refused: send");
    wsa_error(WSAENETUNREACH);
    return -1;
}

static int WINAPI my_sendto(UINT_PTR s, const char *buf, int len, int flags, const void *to, int tolen)
{
    (void)s, (void)buf, (void)len, (void)flags, (void)to, (void)tolen;
    log_line("refused: sendto");
    wsa_error(WSAENETUNREACH);
    return -1;
}

/* WinINet */
static BOOL WINAPI my_InternetGetConnectedState(DWORD *flags, DWORD res)
{
    (void)res;
    if (flags) *flags = 0x20; /* INTERNET_CONNECTION_OFFLINE */
    return FALSE;
}

static DWORD WINAPI my_InternetAttemptConnect(DWORD res)
{
    (void)res;
    log_line("refused: InternetAttemptConnect");
    return ERROR_NOT_CONNECTED;
}

static void *WINAPI my_InternetOpenA(const char *agent, DWORD type, const char *proxy, const char *bypass, DWORD flags)
{
    (void)type, (void)proxy, (void)bypass, (void)flags;
    log_line("refused: InternetOpen %s", agent ? agent : "");
    SetLastError(ERROR_NOT_CONNECTED);
    return NULL;
}

static void *WINAPI my_InternetOpenUrlA(void *inet, const char *url, const char *hdr, DWORD n, DWORD flags,
                                        DWORD_PTR ctx)
{
    (void)inet, (void)hdr, (void)n, (void)flags, (void)ctx;
    log_line("refused: InternetOpenUrl %s", url ? url : "");
    SetLastError(ERROR_NOT_CONNECTED);
    return NULL;
}

static void *WINAPI my_InternetConnectA(void *inet, const char *server, WORD port, const char *user,
                                        const char *pass, DWORD svc, DWORD flags, DWORD_PTR ctx)
{
    (void)inet, (void)user, (void)pass, (void)svc, (void)flags, (void)ctx;
    log_line("refused: InternetConnect %s:%u", server ? server : "", port);
    SetLastError(ERROR_NOT_CONNECTED);
    return NULL;
}

static BOOL WINAPI my_HttpSendRequestA(void *req, const char *hdr, DWORD n, void *opt, DWORD optn)
{
    (void)req, (void)hdr, (void)n, (void)opt, (void)optn;
    log_line("refused: HttpSendRequest");
    SetLastError(ERROR_NOT_CONNECTED);
    return FALSE;
}

static BOOL WINAPI my_InternetAutodial(DWORD flags, HWND parent)
{
    (void)flags, (void)parent;
    log_line("refused: InternetAutodial");
    return FALSE;
}

/* "hang up when done": never touch the user's connection */
static BOOL WINAPI my_InternetAutodialHangup(DWORD res)
{
    (void)res;
    log_line("refused: InternetAutodialHangup");
    return TRUE;
}

/* RAS (dial-up) */
static DWORD WINAPI my_RasEnumConnectionsA(void *conns, DWORD *size, DWORD *count)
{
    (void)conns, (void)size;
    if (count) *count = 0;
    return 0;
}

static DWORD WINAPI my_RasHangUpA(void *conn)
{
    (void)conn;
    log_line("refused: RasHangUp");
    return 0;
}

static DWORD WINAPI my_RasDialA(void *ext, const char *book, void *params, DWORD notifier_type, void *notifier,
                                void *conn)
{
    (void)ext, (void)book, (void)params, (void)notifier_type, (void)notifier;
    log_line("refused: RasDial");
    if (conn) *(void **)conn = NULL;
    return 600; /* ERROR_INVALID_PORT_HANDLE family: "cannot dial" */
}

/* MAPI: "send to a friend" */
#define MAPI_E_FAILURE 2
static ULONG WINAPI my_MAPISendMail(ULONG_PTR session, ULONG_PTR ui, void *msg, ULONG flags, ULONG res)
{
    (void)session, (void)ui, (void)msg, (void)flags, (void)res;
    log_line("refused: MAPISendMail");
    return MAPI_E_FAILURE;
}

static ULONG WINAPI my_MAPISendDocuments(ULONG_PTR ui, const char *delim, const char *paths, const char *names,
                                         ULONG res)
{
    (void)ui, (void)delim, (void)paths, (void)names, (void)res;
    log_line("refused: MAPISendDocuments");
    return MAPI_E_FAILURE;
}

static ULONG WINAPI my_MAPILogon(ULONG_PTR ui, const char *profile, const char *pass, ULONG flags, ULONG res,
                                 void *session)
{
    (void)ui, (void)profile, (void)pass, (void)flags, (void)res;
    log_line("refused: MAPILogon");
    if (session) *(ULONG_PTR *)session = 0;
    return MAPI_E_FAILURE;
}

/* ---- other programs ------------------------------------------------------------------------------------------ */
static BOOL (WINAPI *real_CreateProcessA)(const char *, char *, void *, void *, BOOL, DWORD, void *, const char *,
                                         void *, void *);

/* the program a command line starts (its first word, quoted or not) and what follows it */
static const char *split_command(const char *cmd, char *exe, size_t n)
{
    while (*cmd == ' ') cmd++;
    const char *end = *cmd == '"' ? strchr(cmd + 1, '"') : strchr(cmd, ' ');
    const char *start = *cmd == '"' ? cmd + 1 : cmd;
    if (!end) end = cmd + strlen(cmd);
    lstrcpynA(exe, start, (int)min(n, (size_t)(end - start) + 1));
    return *end == '"' ? end + 1 : end;
}

/* the mate's own exe, started again in its folder with our DLL (hidden desktop and job of a test included) */
static BOOL start_self(const char *args, DWORD flags, void *si, void *pi)
{
    char own[MAX_PATH], line[MAX_PATH * 2];
    STARTUPINFOA plain = { sizeof plain };
    PROCESS_INFORMATION ignored;
    GetModuleFileNameA(NULL, own, MAX_PATH);
    snprintf(line, sizeof line, "\"%s\"%s%s", own, args[0] && args[0] != ' ' ? " " : "", args);
    SetEnvironmentVariableA("SMATE_RESTARTED", "1");
    BOOL ok = real_CreateProcessA(own, line, NULL, NULL, FALSE, flags & CREATE_SUSPENDED, NULL, g_dir,
                                  si ? si : &plain, pi ? pi : &ignored);
    if (ok && !pi) CloseHandle(ignored.hThread), CloseHandle(ignored.hProcess);
    log_line("started again: %s -> %d", line, ok);
    return ok;
}

/* The AdTools screensaver stub (a .scr the mate writes) finds the running mate's window, "<exename>Class1", and
   sends it 0x46C to show the screensaver, 0x46D when the user ends it. Here the mate itself asks for its
   screensaver (Preview): the same messages, to its own window; the end comes with the user's next input. */
#define SAVER_SHOW 0x46C
#define SAVER_END 0x46D

static HWND g_saver_window;
static DWORD g_saver_input;

static BOOL CALLBACK find_saver_window(HWND hwnd, LPARAM lp)
{
    DWORD pid;
    char cls[128];
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId() || !GetClassNameA(hwnd, cls, sizeof cls)) return TRUE;
    size_t n = strlen(cls);
    if (n <= 6 || strcmp(cls + n - 6, "Class1")) return TRUE;
    *(HWND *)lp = hwnd;
    return FALSE;
}

static VOID CALLBACK saver_watch(HWND hwnd, UINT msg, UINT_PTR id, DWORD now)
{
    (void)hwnd, (void)msg, (void)now;
    LASTINPUTINFO li = { sizeof li };
    if (!GetLastInputInfo(&li) || li.dwTime == g_saver_input) return;
    KillTimer(NULL, id);
    log_line("screensaver: ended by the user");
    PostMessageA(g_saver_window, SAVER_END, 0, 0);
}

static BOOL show_screensaver(void)
{
    HWND hwnd = NULL;
    EnumWindows(find_saver_window, (LPARAM)&hwnd);
    if (!hwnd) {
        log_line("screensaver: the mate's window <exename>Class1 not found");
        return FALSE;
    }
    g_saver_window = hwnd;
    LASTINPUTINFO li = { sizeof li };
    GetLastInputInfo(&li);
    g_saver_input = li.dwTime;
    PostMessageA(hwnd, SAVER_SHOW, 0, 0);
    SetTimer(NULL, 0, 500, saver_watch);
    log_line("screensaver: shown by the mate itself (%p)", (void *)hwnd);
    return TRUE;
}

/* The mates start no program, except themselves:
   - the copy they "installed" (see file_is_own_copy): the mate's exe starts again in its place;
   - their screensaver stub: shown as the stub would show it (show_screensaver). */
static BOOL start_program(const char *target, const char *args, DWORD flags, void *si, void *pi)
{
    if (file_is_own_copy(target)) {
        file_set_run_as(target);
        return start_self(args, flags, si, pi);
    }
    if (file_is_screensaver_stub(target)) {
        while (*args == ' ') args++;
        if ((args[0] == '-' || args[0] == '/') && (args[1] == 's' || args[1] == 'S')) return show_screensaver();
        log_line("screensaver %s %s: only showing it is done", target, args);
        return FALSE;
    }
    return FALSE;
}

static BOOL WINAPI my_CreateProcessA(const char *app, char *cmd, void *pa, void *ta, BOOL inherit, DWORD flags,
                                     void *env, const char *dir, void *si, void *pi)
{
    (void)pa, (void)ta, (void)inherit, (void)env, (void)dir;
    char target[MAX_PATH] = "";
    const char *args = "";
    if (app) {
        lstrcpynA(target, app, MAX_PATH);
        if (cmd) args = split_command(cmd, (char[MAX_PATH]){ 0 }, MAX_PATH);
    } else if (cmd) {
        args = split_command(cmd, target, MAX_PATH);
    }
    if (start_program(target, args, flags, si, pi)) return TRUE;
    log_line("refused: CreateProcess %s %s", app ? app : "", cmd ? cmd : "");
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

static UINT WINAPI my_WinExec(const char *cmd, UINT show)
{
    (void)show;
    char target[MAX_PATH] = "";
    const char *args = cmd ? split_command(cmd, target, MAX_PATH) : "";
    if (start_program(target, args, 0, NULL, NULL)) return 33;   /* > 31: started */
    log_line("refused: WinExec %s", cmd ? cmd : "");
    return ERROR_FILE_NOT_FOUND;
}

/* the 2010-11 ThinkDesktop mates start their installed copy through the shell */
static BOOL shell_start(const char *file, const char *params, HANDLE *process)
{
    STARTUPINFOA si = { sizeof si };
    PROCESS_INFORMATION pi = { 0 };
    if (!file || !start_program(file, params ? params : "", 0, &si, &pi)) return FALSE;
    if (pi.hThread) CloseHandle(pi.hThread);
    if (process) *process = pi.hProcess;
    else if (pi.hProcess) CloseHandle(pi.hProcess);
    return TRUE;
}

static HINSTANCE WINAPI my_ShellExecuteA(HWND hwnd, const char *verb, const char *file, const char *params,
                                         const char *dir, INT show)
{
    (void)hwnd, (void)dir, (void)show;
    if (shell_start(file, params, NULL)) return (HINSTANCE)(INT_PTR)33;
    log_line("refused: ShellExecute %s %s %s", verb ? verb : "", file ? file : "", params ? params : "");
    return (HINSTANCE)(INT_PTR)5; /* SE_ERR_ACCESSDENIED */
}

static BOOL WINAPI my_ShellExecuteExA(SHELLEXECUTEINFOA *info)
{
    HANDLE process = NULL;
    if (info && shell_start(info->lpFile, info->lpParameters, &process)) {
        if (info->fMask & SEE_MASK_NOCLOSEPROCESS) info->hProcess = process;
        else if (process) CloseHandle(process);
        info->hInstApp = (HINSTANCE)(INT_PTR)33;
        return TRUE;
    }
    log_line("refused: ShellExecuteEx %s %s %s", info && info->lpVerb ? info->lpVerb : "",
             info && info->lpFile ? info->lpFile : "", info && info->lpParameters ? info->lpParameters : "");
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

/* ---- other processes and their windows ----------------------------------------------------------------------- */
static HANDLE (WINAPI *real_OpenProcess)(DWORD, BOOL, DWORD);
static LONG (WINAPI *real_SetWindowLongA)(HWND, int, LONG);

static HANDLE WINAPI my_OpenProcess(DWORD access, BOOL inherit, DWORD pid)
{
    if (pid == GetCurrentProcessId()) return real_OpenProcess(access, inherit, pid);
    log_line("refused: OpenProcess %lu (another program's memory)", pid);
    SetLastError(ERROR_ACCESS_DENIED);
    return NULL;
}

static BOOL ours(HWND hwnd)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid == GetCurrentProcessId();
}

static LONG WINAPI my_SetWindowLongA(HWND hwnd, int index, LONG value)
{
    if (ours(hwnd)) return real_SetWindowLongA(hwnd, index, value);
    log_line("refused: SetWindowLong %d on another program's window %p", index, (void *)hwnd);
    SetLastError(ERROR_ACCESS_DENIED);
    return 0;
}

/* other programs' windows: no messages (the taskbar's "minimize all windows"), no showing, hiding or closing them,
   and no simulated keys or mouse (Win+M) */
static LRESULT (WINAPI *real_SendMessageA)(HWND, UINT, WPARAM, LPARAM);
static BOOL (WINAPI *real_PostMessageA)(HWND, UINT, WPARAM, LPARAM);
static BOOL (WINAPI *real_ShowWindow)(HWND, int);
static BOOL (WINAPI *real_ShowWindowAsync)(HWND, int);
static BOOL (WINAPI *real_DestroyWindow)(HWND);

static BOOL foreign_target(HWND hwnd, const char *what, UINT msg)
{
    if (!hwnd || ours(hwnd)) return FALSE;
    if (hwnd != HWND_BROADCAST && !IsWindow(hwnd)) return FALSE;
    log_line("refused: %s 0x%x to another program's window %p", what, msg, (void *)hwnd);
    return TRUE;
}

static LRESULT WINAPI my_SendMessageA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (foreign_target(hwnd, "SendMessage", msg)) return 0;
    return real_SendMessageA(hwnd, msg, wp, lp);
}

static BOOL WINAPI my_PostMessageA(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (foreign_target(hwnd, "PostMessage", msg)) return TRUE;
    return real_PostMessageA(hwnd, msg, wp, lp);
}

static BOOL WINAPI my_ShowWindow(HWND hwnd, int cmd)
{
    if (foreign_target(hwnd, "ShowWindow", (UINT)cmd)) return TRUE;
    return real_ShowWindow(hwnd, cmd);
}

static BOOL WINAPI my_ShowWindowAsync(HWND hwnd, int cmd)
{
    if (foreign_target(hwnd, "ShowWindowAsync", (UINT)cmd)) return TRUE;
    return real_ShowWindowAsync(hwnd, cmd);
}

static BOOL WINAPI my_DestroyWindow(HWND hwnd)
{
    if (foreign_target(hwnd, "DestroyWindow", 0)) return FALSE;
    return real_DestroyWindow(hwnd);
}

static void WINAPI my_keybd_event(BYTE vk, BYTE scan, DWORD flags, ULONG_PTR extra)
{
    (void)scan, (void)extra;
    log_line("refused: keybd_event vk 0x%x flags 0x%lx", vk, flags);
}

static void WINAPI my_mouse_event(DWORD flags, DWORD dx, DWORD dy, DWORD data, ULONG_PTR extra)
{
    (void)dx, (void)dy, (void)data, (void)extra;
    log_line("refused: mouse_event 0x%lx", flags);
}

static UINT WINAPI my_SendInput(UINT n, void *inputs, int size)
{
    (void)inputs, (void)size;
    log_line("refused: SendInput (%u events)", n);
    return 0;
}

/* ---- system settings ----------------------------------------------------------------------------------------- */
static LONG WINAPI my_ChangeDisplaySettingsA(void *mode, DWORD flags)
{
    (void)mode;
    log_line("refused: ChangeDisplaySettings 0x%lx", flags);
    return -2; /* DISP_CHANGE_BADMODE */
}

/* the system cursors are Windows' own, for every program, until the next sign-in */
static BOOL WINAPI my_SetSystemCursor(HCURSOR cursor, DWORD id)
{
    log_line("refused: SetSystemCursor %lu", id);
    if (cursor) DestroyCursor(cursor);    /* SetSystemCursor would have taken it */
    return TRUE;
}

static BOOL WINAPI my_ExitWindowsEx(UINT flags, DWORD reason)
{
    (void)reason;
    log_line("refused: ExitWindowsEx 0x%x", flags);
    SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
}

/* Shell links (Start menu, desktop, Startup shortcuts) and Internet Explorer automation are refused; other COM
   objects (the Flash player of the later mates) are created. */
static HRESULT (WINAPI *real_CoCreateInstance)(const CLSID *, void *, DWORD, const IID *, void **);
static const GUID CLSID_ShellLink_ = { 0x00021401, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };
static const GUID CLSID_IE_ = { 0x0002DF01, 0, 0, { 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } };

/* the Active Desktop (wallpaper as a web page): Disney's desktop kits install their Flash wallpaper with it */
static const GUID CLSID_ActiveDesktop_ = { 0x75048700, 0xEF1F, 0x11D0, { 0x98, 0x88, 0x00, 0x60, 0x97, 0xDE, 0xAC, 0xF9 } };

static void guid_text(const GUID *g, char *out)
{
    sprintf(out, "{%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X}", g->Data1, g->Data2, g->Data3, g->Data4[0],
            g->Data4[1], g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
}

static HRESULT WINAPI my_CoCreateInstance(const CLSID *clsid, void *outer, DWORD ctx, const IID *iid, void **out)
{
    const char *what = !clsid ? NULL
                       : IsEqualGUID(clsid, &CLSID_ShellLink_)     ? "ShellLink (a shortcut)"
                       : IsEqualGUID(clsid, &CLSID_IE_)            ? "InternetExplorer"
                       : IsEqualGUID(clsid, &CLSID_ActiveDesktop_) ? "ActiveDesktop (the wallpaper)"
                                                                   : NULL;
    if (what) {
        log_line("refused: CoCreateInstance %s", what);
        if (out) *out = NULL;
        return E_NOINTERFACE;
    }
    HRESULT hr = flash_create(clsid, outer, iid, out);
    if (hr != CLASS_E_CLASSNOTAVAILABLE) return hr;
    hr = real_CoCreateInstance(clsid, outer, ctx, iid, out);
    char c[40] = "?", i[40] = "?";
    if (clsid) guid_text(clsid, c);
    if (iid) guid_text(iid, i);
    log_debug("CoCreateInstance %s %s -> 0x%08lx", c, i, hr);
    return hr;
}

/* ---- table: static imports and GetProcAddress ---------------------------------------------------------------- */
/* A hard error (otvdm's krnl386.exe16 reports a 16-bit program's fatal errors so, e.g. "integer divide by 0") is
   shown by Windows on the user's desktop, whatever desktop the program is on: it becomes a message box of the
   mate's own (on the hidden test desktop, nobody sees it), answered OK. */
typedef struct { USHORT Length, MaximumLength; PWSTR Buffer; } HardErrorString;

static LONG NTAPI my_NtRaiseHardError(LONG status, ULONG count, ULONG strings, PULONG_PTR params, ULONG options,
                                      PULONG response)
{
    (void)options;
    WCHAR text[1024];
    int n = swprintf(text, 1024, L"Error 0x%08lX", (unsigned long)status);
    for (ULONG i = 0; i < count && i < 8 && n < 900; i++)
        if (strings & (1u << i) && params && params[i]) {
            const HardErrorString *s = (const HardErrorString *)params[i];
            n += swprintf(text + n, 1024 - n, L"\n%.*s", (int)min(s->Length / 2, 400), s->Buffer ? s->Buffer : L"");
        }
    log_line("hard error: %ls", text);
    MessageBoxW(NULL, text, L"ScreenMates Revived", MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    if (response) *response = 6;           /* ResponseOk */
    return 0;
}

typedef struct { const char *dll, *fn; void *repl; void **real; } Guard;
static const Guard g_guards[] = {
    { "ntdll.dll", "NtRaiseHardError", my_NtRaiseHardError, NULL },
    { "wsock32.dll", "WSAStartup", my_WSAStartup, NULL },
    { "wsock32.dll", "gethostbyname", my_gethostbyname, NULL },
    { "wsock32.dll", "connect", my_connect, NULL },
    { "wsock32.dll", "send", my_send, NULL },
    { "wsock32.dll", "sendto", my_sendto, NULL },
    { "ws2_32.dll", "WSAStartup", my_WSAStartup, NULL },
    { "ws2_32.dll", "gethostbyname", my_gethostbyname, NULL },
    { "ws2_32.dll", "connect", my_connect, NULL },
    { "ws2_32.dll", "send", my_send, NULL },
    { "ws2_32.dll", "sendto", my_sendto, NULL },
    { "wininet.dll", "InternetGetConnectedState", my_InternetGetConnectedState, NULL },
    { "wininet.dll", "InternetAttemptConnect", my_InternetAttemptConnect, NULL },
    { "wininet.dll", "InternetOpenA", my_InternetOpenA, NULL },
    { "wininet.dll", "InternetOpenUrlA", my_InternetOpenUrlA, NULL },
    { "wininet.dll", "InternetConnectA", my_InternetConnectA, NULL },
    { "wininet.dll", "HttpSendRequestA", my_HttpSendRequestA, NULL },
    { "wininet.dll", "InternetAutodial", my_InternetAutodial, NULL },
    { "wininet.dll", "InternetAutodialHangup", my_InternetAutodialHangup, NULL },
    { "rasapi32.dll", "RasEnumConnectionsA", my_RasEnumConnectionsA, NULL },
    { "rasapi32.dll", "RasHangUpA", my_RasHangUpA, NULL },
    { "rasapi32.dll", "RasDialA", my_RasDialA, NULL },
    { "mapi32.dll", "MAPISendMail", my_MAPISendMail, NULL },
    { "mapi32.dll", "MAPISendDocuments", my_MAPISendDocuments, NULL },
    { "mapi32.dll", "MAPILogon", my_MAPILogon, NULL },
    { "kernel32.dll", "CreateProcessA", my_CreateProcessA, (void **)&real_CreateProcessA },
    { "kernel32.dll", "WinExec", my_WinExec, NULL },
    { "kernel32.dll", "OpenProcess", my_OpenProcess, (void **)&real_OpenProcess },
    { "shell32.dll", "ShellExecuteA", my_ShellExecuteA, NULL },
    { "shell32.dll", "ShellExecuteExA", my_ShellExecuteExA, NULL },
    { "user32.dll", "SetWindowLongA", my_SetWindowLongA, (void **)&real_SetWindowLongA },
    { "user32.dll", "SendMessageA", my_SendMessageA, (void **)&real_SendMessageA },
    { "user32.dll", "PostMessageA", my_PostMessageA, (void **)&real_PostMessageA },
    { "user32.dll", "ShowWindow", my_ShowWindow, (void **)&real_ShowWindow },
    { "user32.dll", "ShowWindowAsync", my_ShowWindowAsync, (void **)&real_ShowWindowAsync },
    { "user32.dll", "DestroyWindow", my_DestroyWindow, (void **)&real_DestroyWindow },
    { "user32.dll", "keybd_event", my_keybd_event, NULL },
    { "user32.dll", "mouse_event", my_mouse_event, NULL },
    { "user32.dll", "SendInput", my_SendInput, NULL },
    { "user32.dll", "ChangeDisplaySettingsA", my_ChangeDisplaySettingsA, NULL },
    { "user32.dll", "ExitWindowsEx", my_ExitWindowsEx, NULL },
    { "user32.dll", "SetSystemCursor", my_SetSystemCursor, NULL },
    { "user32.dll", "UpdateLayeredWindow", screen_UpdateLayeredWindow, NULL },
    { "ole32.dll", "CoCreateInstance", my_CoCreateInstance, (void **)&real_CoCreateInstance },
};

void *guard_lookup(HMODULE mod, const char *name)
{
    char path[MAX_PATH];
    if (!mod || !HIWORD(name) || !GetModuleFileNameA(mod, path, MAX_PATH)) return NULL;
    const char *base = strrchr(path, '\\');
    base = base ? base + 1 : path;
    for (size_t i = 0; i < sizeof g_guards / sizeof g_guards[0]; i++)
        if (!lstrcmpiA(base, g_guards[i].dll) && !strcmp(name, g_guards[i].fn)) return g_guards[i].repl;
    return NULL;
}

static FARPROC (WINAPI *real_GetProcAddress)(HMODULE, LPCSTR);

static FARPROC WINAPI my_GetProcAddress(HMODULE mod, LPCSTR name)
{
    void *repl = guard_lookup(mod, name);
    if (repl) {
        log_debug("GetProcAddress %s: ours", name);
        return (FARPROC)repl;
    }
    return real_GetProcAddress(mod, name);
}

void guard_install_hooks(HMODULE exe)
{
    real_GetProcAddress = GetProcAddress;
    for (size_t i = 0; i < sizeof g_guards / sizeof g_guards[0]; i++) {
        const Guard *g = &g_guards[i];
        if (g->real && !*g->real) {
            HMODULE m = GetModuleHandleA(g->dll);
            if (!m) m = LoadLibraryA(g->dll); /* kernel32, user32, ole32: system DLLs */
            *g->real = m ? (void *)GetProcAddress(m, g->fn) : NULL;
        }
        hook_iat(exe, g->dll, g->fn, g->repl, NULL);
    }
    hook_iat(exe, "kernel32.dll", "GetProcAddress", my_GetProcAddress, NULL);
}
