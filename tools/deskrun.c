/* Tests in the background, contained: runs a program on a desktop of its own, which is never shown, so its windows
   cannot cover the screen or take the keyboard while the user works, and keeps it from changing Windows:
   - low integrity level: the kernel refuses its writes to the registry, to files outside folders labelled low (our
     work folder), and its access to other processes and to the windows of other programs (UIPI);
   - UAC virtualization off, so nothing is redirected to VirtualStore;
   - a job object: no child processes, no system parameters / display settings / clipboard / desktop switching /
     ExitWindows, and the program dies with deskrun. Captures the program's windows with PrintWindow every few
   seconds, lists them (catches message boxes), then ends the program.

   Usage: deskrun <seconds> <shot every s, 0 = none> <output folder> <program> [arguments]
   The program starts in its own folder and inherits the environment (FELIX_LOG_LEVEL, FELIX_SHOTS...).
   DESKRUN_DESKTOP=default: the user's desktop instead of a hidden one, only for programs without windows
   (tools/probe.c), still contained.
   DESKRUN_WINDOW="x y w h": an ordinary captioned window of ours on the test desktop (something to stand on).
   DESKRUN_ACTIONS="<s>:<action>;...", messages posted to the program's windows (no real input; settext <class> <text>
   sets a dialog's edit field):
     rclick <class> / lclick <class> / dblclick <class>   at the middle of its first visible window of that class
     lclickat <class> <x> <y>                              at that client point (physical pixels)
     cmd <class> <id>                                      WM_COMMAND id to its first window of that class
     key <class> <vk, decimal>                             WM_KEYDOWN + WM_KEYUP
     close <class>                                         WM_CLOSE
   Exit code: the program's exit code, or 259 when it was still running and got ended. */
#include <windows.h>
#include <shlwapi.h>
#include <aclapi.h>
#include <sddl.h>
#include <stdio.h>
#include <string.h>

static DWORD g_pid;
static HANDLE g_job;

/* the processes of the job: the mate, and the mate again when it restarts itself (AdTools "installs") */
static BOOL in_job(DWORD pid)
{
    struct { JOBOBJECT_BASIC_PROCESS_ID_LIST list; ULONG_PTR more[7]; } ids;
    if (pid == g_pid) return TRUE;
    if (!g_job || !QueryInformationJobObject(g_job, JobObjectBasicProcessIdList, &ids, sizeof ids, NULL)) return FALSE;
    for (DWORD i = 0; i < ids.list.NumberOfProcessIdsInList; i++)
        if (ids.list.ProcessIdList[i] == pid) return TRUE;
    return FALSE;
}

static DWORD job_processes(void)
{
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info;
    if (!QueryInformationJobObject(g_job, JobObjectBasicAccountingInformation, &info, sizeof info, NULL)) return 0;
    return info.ActiveProcesses;
}

typedef struct { const char *cls; HWND found; BOOL visible_only; } Find;

static BOOL CALLBACK find_proc(HWND hwnd, LPARAM lp)
{
    Find *f = (Find *)lp;
    DWORD pid;
    char cls[128];
    GetWindowThreadProcessId(hwnd, &pid);
    if (!in_job(pid) || (f->visible_only && !IsWindowVisible(hwnd))) return TRUE;
    GetClassNameA(hwnd, cls, sizeof cls);
    /* "EntityClass" also finds "EntityClass_3a34": the later AdTools builds add a number that changes each run.
       "Class|Title" asks for a title that starts so. */
    const char *bar = strchr(f->cls, '|');
    size_t n = bar ? (size_t)(bar - f->cls) : strlen(f->cls);
    if (_strnicmp(cls, f->cls, n) || (cls[n] && cls[n] != '_')) return TRUE;
    if (bar) {
        char title[256];
        GetWindowTextA(hwnd, title, sizeof title);
        if (_strnicmp(title, bar + 1, strlen(bar + 1))) return TRUE;   /* a prefix: arguments have no spaces */
    }
    f->found = hwnd;
    return FALSE;
}

static HWND find_window(const char *cls, BOOL visible_only)
{
    Find f = { cls, NULL, visible_only };
    EnumWindows(find_proc, (LPARAM)&f);
    return f.found;
}

/* the deepest visible child of h at the client point *pt, which becomes that child's own client point, as real
   mouse input would go (a Flash control's window inside the mate's panel...) */
static HWND child_at(HWND h, POINT *pt)
{
    for (;;) {
        HWND c = ChildWindowFromPointEx(h, *pt, CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT);
        if (!c || c == h) return h;
        MapWindowPoints(h, c, pt, 1);
        h = c;
    }
}

static void do_action(const char *a)
{
    char verb[32] = "", cls[128] = "";
    int arg = 0, arg2 = 0, arg3 = 0, arg4 = 0;
    sscanf(a, "%31s %127s %d %d %d %d", verb, cls, &arg, &arg2, &arg3, &arg4);
    BOOL mouse = !strcmp(verb, "rclick") || !strcmp(verb, "lclick") || !strcmp(verb, "dblclick") ||
                 !strcmp(verb, "lclickat") || !strcmp(verb, "drag");
    HWND h = find_window(cls, mouse);
    printf("action \"%s\": window %p\n", a, (void *)h);
    if (!h) return;
    RECT r;
    GetClientRect(h, &r);
    LPARAM mid = MAKELPARAM(r.right / 2, r.bottom / 2);
    if (!strcmp(verb, "rclick")) {
        PostMessageA(h, WM_RBUTTONDOWN, MK_RBUTTON, mid);
        PostMessageA(h, WM_RBUTTONUP, 0, mid);
    } else if (!strcmp(verb, "lclick")) {
        PostMessageA(h, WM_LBUTTONDOWN, MK_LBUTTON, mid);
        PostMessageA(h, WM_LBUTTONUP, 0, mid);
    } else if (!strcmp(verb, "lclickat")) {
        POINT pt = { arg, arg2 };
        HWND c = child_at(h, &pt);
        LPARAM at = MAKELPARAM(pt.x, pt.y);
        PostMessageA(c, WM_MOUSEMOVE, 0, at);
        PostMessageA(c, WM_LBUTTONDOWN, MK_LBUTTON, at);
        PostMessageA(c, WM_LBUTTONUP, 0, at);
    } else if (!strcmp(verb, "drag")) {
        /* drag <class> x1 y1 x2 y2: pressed at the first point, moved in steps (time for the program's frames
           between them), released at the second; points in the window's client area */
        POINT from = { arg, arg2 };
        HWND c = child_at(h, &from);
        POINT d = { arg, arg2 }, origin = { 0, 0 };
        MapWindowPoints(h, c, &origin, 1);
        PostMessageA(c, WM_MOUSEMOVE, 0, MAKELPARAM(from.x, from.y));
        PostMessageA(c, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(from.x, from.y));
        for (int i = 1; i <= 12; i++) {
            Sleep(60);
            d.x = arg + (arg3 - arg) * i / 12 + origin.x;
            d.y = arg2 + (arg4 - arg2) * i / 12 + origin.y;
            PostMessageA(c, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(d.x, d.y));
        }
        Sleep(100);
        PostMessageA(c, WM_LBUTTONUP, 0, MAKELPARAM(d.x, d.y));
    } else if (!strcmp(verb, "dblclick")) {
        PostMessageA(h, WM_LBUTTONDBLCLK, MK_LBUTTON, mid);
        PostMessageA(h, WM_LBUTTONUP, 0, mid);
    } else if (!strcmp(verb, "cmd")) {
        PostMessageA(h, WM_COMMAND, (WPARAM)arg, 0);
    } else if (!strcmp(verb, "key")) {
        PostMessageA(h, WM_KEYDOWN, (WPARAM)arg, 1);
        PostMessageA(h, WM_KEYUP, (WPARAM)arg, 0xC0000001);
    } else if (!strcmp(verb, "settext")) {
        /* settext <class> <text>: the text of the window's first edit control (a dialog's path field) */
        char text[128] = "";
        sscanf(a, "%*s %*s %127s", text);
        HWND e = NULL;    /* in any window of that class: the one with an edit control */
        for (HWND w = FindWindowExA(NULL, NULL, cls, NULL); w && !e; w = FindWindowExA(NULL, w, cls, NULL))
            for (HWND c = GetWindow(w, GW_CHILD); c && !e; c = GetWindow(c, GW_HWNDNEXT)) {
                char cc[64];
                GetClassNameA(c, cc, sizeof cc);
                if (StrStrIA(cc, "edit")) e = c;
            }
        printf("  edit control %p\n", (void *)e);
        if (e) SendMessageTimeoutA(e, WM_SETTEXT, 0, (LPARAM)text, SMTO_ABORTIFHUNG, 1000, NULL);
    } else if (!strcmp(verb, "close")) {
        PostMessageA(h, WM_CLOSE, 0, 0);
    }
}

/* waits up to ms while keeping our own test window alive */
/* until every process of the job ends (TRUE) or ms pass (FALSE), dispatching our own messages meanwhile */
static BOOL wait_process(HANDLE proc, DWORD ms)
{
    static BOOL told;
    DWORD end = GetTickCount() + ms;
    for (;;) {
        DWORD now = GetTickCount(), left = (int)(end - now) > 0 ? end - now : 0;
        BOOL first_ended = WaitForSingleObject(proc, 0) == WAIT_OBJECT_0;
        if (first_ended) {
            DWORD more = job_processes();
            if (!more) return TRUE;
            if (!told) printf("the first process ended; %lu more of the mate still running\n", more), fflush(stdout);
            told = TRUE;
        }
        DWORD r = first_ended ? MsgWaitForMultipleObjects(0, NULL, FALSE, left < 200 ? left : 200, QS_ALLINPUT)
                              : MsgWaitForMultipleObjects(1, &proc, FALSE, left, QS_ALLINPUT);
        MSG msg;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageA(&msg);
        if (!first_ended && r == WAIT_OBJECT_0) continue;   /* it just ended: are others left? */
        if (left == 0 || (!first_ended && r == WAIT_TIMEOUT)) return FALSE;
    }
}

static void save_bmp(HWND hwnd, const char *path)
{
    RECT r;
    GetWindowRect(hwnd, &r);
    int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 0 || h <= 0) return;
    HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB } };
    void *bits;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    HGDIOBJ old = SelectObject(dc, bmp);
    BOOL ok = PrintWindow(hwnd, dc, PW_RENDERFULLCONTENT);
    SelectObject(dc, old);
    if (ok) {
        FILE *f = fopen(path, "wb");
        if (f) {
            BITMAPFILEHEADER fh = { 0x4D42, sizeof fh + sizeof bi.bmiHeader + w * h * 4, 0, 0, sizeof fh + sizeof bi.bmiHeader };
            fwrite(&fh, sizeof fh, 1, f);
            fwrite(&bi.bmiHeader, sizeof bi.bmiHeader, 1, f);
            fwrite(bits, 4, (size_t)w * h, f);
            fclose(f);
        }
    }
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
}

typedef struct { const char *dir; double at; int n; } Shot;

/* the texts inside a window (a message box's message and buttons) */
static BOOL CALLBACK each_child(HWND hwnd, LPARAM unused)
{
    char text[512];
    if (IsWindowVisible(hwnd) && GetWindowTextA(hwnd, text, sizeof text) > 0) printf("    text \"%s\"\n", text);
    return TRUE;
}

/* creates the folder and its parents */
static void make_dirs(const char *path)
{
    char p[MAX_PATH];
    lstrcpynA(p, path, MAX_PATH);
    for (char *c = p + 3; *c; c++)
        if (*c == '\\' || *c == '/') {
            char keep = *c;
            *c = 0;
            CreateDirectoryA(p, NULL);
            *c = keep;
        }
    CreateDirectoryA(p, NULL);
}

static BOOL CALLBACK each_window(HWND hwnd, LPARAM lp)
{
    Shot *s = (Shot *)lp;
    DWORD pid;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!in_job(pid) || !IsWindowVisible(hwnd)) return TRUE;
    char title[256], cls[128], path[MAX_PATH];
    RECT r;
    GetWindowTextA(hwnd, title, sizeof title);
    GetClassNameA(hwnd, cls, sizeof cls);
    GetWindowRect(hwnd, &r);
    if (r.right <= r.left || r.bottom <= r.top) return TRUE;
    char shape[64] = "";
    HRGN rgn = CreateRectRgn(0, 0, 0, 0);
    RECT box;
    if (GetWindowRgn(hwnd, rgn) != ERROR && GetRgnBox(rgn, &box) != ERROR)
        snprintf(shape, sizeof shape, ", region %ld,%ld %ldx%ld", box.left, box.top, box.right - box.left, box.bottom - box.top);
    DeleteObject(rgn);
    printf("  window \"%s\" class %s at %ld,%ld %ldx%ld%s\n", title, cls, r.left, r.top, r.right - r.left,
           r.bottom - r.top, shape);
    EnumChildWindows(hwnd, each_child, 0);
    if (s->dir) {
        sprintf(path, "%s\\win_%g_%d.bmp", s->dir, s->at, s->n++);
        save_bmp(hwnd, path);
    }
    return TRUE;
}

/* our own token, at low integrity and without UAC virtualization */
/* DESKRUN_DEBUG=1: the program runs under this debugger; DLL loads and exceptions are printed with the module
   they happen in, until it exits or the time is up (no shots, no actions) */
typedef struct { DWORD base, size; char name[64]; } Module;

static void module_name(HANDLE file, char *name, size_t n)
{
    char path[MAX_PATH] = "?";
    if (file) GetFinalPathNameByHandleA(file, path, sizeof path, 0);
    const char *b = strrchr(path, '\\');
    lstrcpynA(name, b ? b + 1 : path, (int)n);
}

static DWORD image_size(HANDLE proc, DWORD base)
{
    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS32 nt;
    if (!ReadProcessMemory(proc, (void *)(UINT_PTR)base, &dos, sizeof dos, NULL) ||
        !ReadProcessMemory(proc, (void *)(UINT_PTR)(base + dos.e_lfanew), &nt, sizeof nt, NULL))
        return 0;
    return nt.OptionalHeader.SizeOfImage;
}

static DWORD debug_loop(HANDLE proc, double seconds)
{
    static Module mods[128];
    int nmods = 0;
    DWORD t0 = GetTickCount(), code = STILL_ACTIVE;
    for (;;) {
        DEBUG_EVENT ev;
        if (!WaitForDebugEvent(&ev, 200)) {
            if ((GetTickCount() - t0) / 1000.0 >= seconds) break;
            continue;
        }
        DWORD cont = DBG_CONTINUE;
        double at = (GetTickCount() - t0) / 1000.0;
        switch (ev.dwDebugEventCode) {
        case CREATE_PROCESS_DEBUG_EVENT:
        case LOAD_DLL_DEBUG_EVENT: {
            HANDLE f = ev.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT ? ev.u.LoadDll.hFile : ev.u.CreateProcessInfo.hFile;
            DWORD base = (DWORD)(UINT_PTR)(ev.dwDebugEventCode == LOAD_DLL_DEBUG_EVENT ? ev.u.LoadDll.lpBaseOfDll
                                                                                      : ev.u.CreateProcessInfo.lpBaseOfImage);
            if (nmods < 128) {
                mods[nmods].base = base;
                mods[nmods].size = image_size(proc, base);
                module_name(f, mods[nmods].name, sizeof mods[nmods].name);
                printf("%6.2f load %s at %08lX\n", at, mods[nmods].name, base);
                nmods++;
            }
            if (f) CloseHandle(f);
            break;
        }
        case EXCEPTION_DEBUG_EVENT: {
            EXCEPTION_RECORD *r = &ev.u.Exception.ExceptionRecord;
            DWORD addr = (DWORD)(UINT_PTR)r->ExceptionAddress;
            const char *in = "?";
            DWORD off = addr;
            for (int i = 0; i < nmods; i++)
                if (addr >= mods[i].base && addr - mods[i].base < mods[i].size) in = mods[i].name, off = addr - mods[i].base;
            static BOOL first_break = TRUE;
            if (r->ExceptionCode == EXCEPTION_BREAKPOINT && first_break) {
                first_break = FALSE;
                break;
            }
            printf("%6.2f exception %08lX at %08lX (%s+%lX)%s", at, r->ExceptionCode, addr, in, off,
                   ev.u.Exception.dwFirstChance ? " first chance" : " UNHANDLED");
            if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION)
                printf(", %s %08lX", r->ExceptionInformation[0] ? "writing" : "reading", (DWORD)r->ExceptionInformation[1]);
            printf("\n");
            /* who got there: the code addresses on the top of the stack */
            HANDLE th = r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && ev.u.Exception.dwFirstChance
                            ? OpenThread(THREAD_GET_CONTEXT, FALSE, ev.dwThreadId)
                            : NULL;
            CONTEXT ctx = { 0 };
            ctx.ContextFlags = CONTEXT_FULL;
            if (th && GetThreadContext(th, &ctx)) {
                DWORD stack[64];
                SIZE_T got = 0;
                ReadProcessMemory(proc, (void *)(UINT_PTR)ctx.Esp, stack, sizeof stack, &got);
                printf("        eax %08lX ecx %08lX edx %08lX esi %08lX edi %08lX ebp %08lX esp %08lX; stack:",
                       ctx.Eax, ctx.Ecx, ctx.Edx, ctx.Esi, ctx.Edi, ctx.Ebp, ctx.Esp);
                for (SIZE_T i = 0; i < got / 4; i++)
                    for (int m = 0; m < nmods; m++)
                        if (stack[i] - mods[m].base < mods[m].size) {
                            printf(" [%u]%s+%lX", (unsigned)i, mods[m].name, stack[i] - mods[m].base);
                            break;
                        }
                printf("\n");
            }
            if (th) CloseHandle(th);
            cont = DBG_EXCEPTION_NOT_HANDLED;
            break;
        }
        case EXIT_PROCESS_DEBUG_EVENT:
            code = ev.u.ExitProcess.dwExitCode;
            printf("%6.2f exited with code 0x%08lX\n", at, code);
            ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, DBG_CONTINUE);
            return code;
        }
        fflush(stdout);
        ContinueDebugEvent(ev.dwProcessId, ev.dwThreadId, cont);
    }
    return code;
}

static HANDLE low_token(void)
{
    HANDLE self, low = NULL;
    if (!OpenProcessToken(GetCurrentProcess(),
                          TOKEN_DUPLICATE | TOKEN_QUERY | TOKEN_ADJUST_DEFAULT | TOKEN_ASSIGN_PRIMARY, &self))
        return NULL;
    if (DuplicateTokenEx(self, 0, NULL, SecurityImpersonation, TokenPrimary, &low)) {
        PSID sid = NULL;
        ConvertStringSidToSidA("S-1-16-4096", &sid); /* Low Mandatory Level */
        TOKEN_MANDATORY_LABEL tml = { { sid, SE_GROUP_INTEGRITY } };
        DWORD off = 0;
        if (!SetTokenInformation(low, TokenIntegrityLevel, &tml, sizeof tml + GetLengthSid(sid))) {
            fprintf(stderr, "low integrity refused: %lu\n", GetLastError());
            CloseHandle(low);
            low = NULL;
        } else if (!SetTokenInformation(low, TokenVirtualizationEnabled, &off, sizeof off)) {
            fprintf(stderr, "virtualization off refused: %lu\n", GetLastError());
            CloseHandle(low);
            low = NULL;
        }
        LocalFree(sid);
    }
    CloseHandle(self);
    return low;
}

/* low-integrity processes may use the desktop: label it low (no-write-up would refuse them CreateWindow) */
static BOOL label_low(HANDLE obj)
{
    PSECURITY_DESCRIPTOR sd;
    PACL sacl = NULL;
    BOOL present = FALSE, defaulted = FALSE, ok = FALSE;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorA("S:(ML;;NW;;;LW)", SDDL_REVISION_1, &sd, NULL)) {
        if (GetSecurityDescriptorSacl(sd, &present, &sacl, &defaulted))
            ok = SetSecurityInfo(obj, SE_WINDOW_OBJECT, LABEL_SECURITY_INFORMATION, NULL, NULL, NULL, sacl) == 0;
        LocalFree(sd);
    }
    return ok;
}

static HANDLE make_job(void)
{
    HANDLE job = g_job = CreateJobObjectA(NULL, NULL);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim = { 0 };
    lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
                                           JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    lim.BasicLimitInformation.ActiveProcessLimit = 2;   /* the mate, and once more when it restarts itself */
    JOBOBJECT_BASIC_UI_RESTRICTIONS ui = { JOB_OBJECT_UILIMIT_SYSTEMPARAMETERS | JOB_OBJECT_UILIMIT_DISPLAYSETTINGS |
                                           JOB_OBJECT_UILIMIT_DESKTOP | JOB_OBJECT_UILIMIT_EXITWINDOWS |
                                           JOB_OBJECT_UILIMIT_READCLIPBOARD | JOB_OBJECT_UILIMIT_WRITECLIPBOARD };
    if (!job || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof lim) ||
        !SetInformationJobObject(job, JobObjectBasicUIRestrictions, &ui, sizeof ui)) {
        if (job) CloseHandle(job);
        return NULL;
    }
    return job;
}

int main(int argc, char **argv)
{
    if (argc < 5) {
        fprintf(stderr, "usage: deskrun <seconds> <shot every s> <output folder> <program> [arguments]\n");
        return 64;
    }
    double seconds = atof(argv[1]), every = atof(argv[2]);
    const char *out = argv[3], *exe = argv[4];
    char cmd[4096], dir[MAX_PATH], desk_name[64];
    snprintf(cmd, sizeof cmd, "\"%s\"", exe);
    for (int i = 5; i < argc; i++) {
        BOOL quote = strchr(argv[i], ' ') != NULL;
        strncat(cmd, quote ? " \"" : " ", sizeof cmd - strlen(cmd) - 1);
        strncat(cmd, argv[i], sizeof cmd - strlen(cmd) - 1);
        if (quote) strncat(cmd, "\"", sizeof cmd - strlen(cmd) - 1);
    }
    /* DESKRUN_DIR: the program's working folder (else its own): otvdm runs a 16-bit mate from the mate's folder */
    char cwd[MAX_PATH] = "";
    GetEnvironmentVariableA("DESKRUN_DIR", cwd, MAX_PATH);
    lstrcpynA(dir, exe, MAX_PATH);
    char *slash = strrchr(dir, '\\');
    if (slash) *slash = 0;
    make_dirs(out);

    /* the mates run without sound (no device opened: Windows would keep a registry entry for each of them and play
       their music on the user's speakers); DESKRUN_SOUND=1 keeps it */
    char sound[8] = "";
    if (!GetEnvironmentVariableA("DESKRUN_SOUND", sound, sizeof sound) || sound[0] != '1')
        SetEnvironmentVariableA("SMATE_NOSOUND", "1");

    char which[32] = "";
    GetEnvironmentVariableA("DESKRUN_DESKTOP", which, sizeof which);
    BOOL user_desktop = !lstrcmpiA(which, "default");
    sprintf(desk_name, user_desktop ? "Default" : "deskrun_%lu", GetCurrentProcessId());
    HDESK desk = user_desktop ? OpenDesktopA("Default", 0, FALSE, GENERIC_READ)
                              : CreateDesktopA(desk_name, NULL, NULL, 0, GENERIC_ALL, NULL);
    if (!desk) {
        fprintf(stderr, "CreateDesktop failed: %lu\n", GetLastError());
        return 1;
    }
    if (!user_desktop && !label_low(desk)) {
        fprintf(stderr, "cannot label the test desktop low: %lu\n", GetLastError());
        CloseDesktop(desk);
        return 1;
    }
    HANDLE token = low_token(), job = make_job();
    if (!token || !job) {
        fprintf(stderr, "containment unavailable (token %p, job %p): not starting\n", token, job);
        CloseDesktop(desk);
        return 1;
    }
    /* this thread has no windows yet: it can move to the test desktop, where EnumWindows and PrintWindow then work */
    if (!user_desktop) SetThreadDesktop(desk);

    char full_desk[80];
    sprintf(full_desk, "WinSta0\\%s", desk_name);
    STARTUPINFOA si = { sizeof si };
    si.lpDesktop = full_desk;
    PROCESS_INFORMATION pi;
    char dbg[8] = "";
    BOOL debug = GetEnvironmentVariableA("DESKRUN_DEBUG", dbg, sizeof dbg) && dbg[0] == '1';
    DWORD flags = CREATE_SUSPENDED | (debug ? DEBUG_ONLY_THIS_PROCESS : 0);
    /* no system error boxes for the program (inherited): Windows would show them on the user's desktop */
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    if (!CreateProcessAsUserA(token, NULL, cmd, NULL, NULL, FALSE, flags | CREATE_BREAKAWAY_FROM_JOB,
                              NULL, cwd[0] ? cwd : slash ? dir : NULL, &si, &pi) &&
        !CreateProcessAsUserA(token, NULL, cmd, NULL, NULL, FALSE, flags, NULL, cwd[0] ? cwd : slash ? dir : NULL, &si,
                              &pi)) {
        fprintf(stderr, "CreateProcess failed: %lu\n", GetLastError());
        CloseDesktop(desk);
        return 1;
    }
    if (!AssignProcessToJobObject(job, pi.hProcess)) {
        fprintf(stderr, "AssignProcessToJobObject failed: %lu: not starting\n", GetLastError());
        TerminateProcess(pi.hProcess, 1);
        CloseDesktop(desk);
        return 1;
    }
    ResumeThread(pi.hThread);
    g_pid = pi.dwProcessId;
    printf("started %s on hidden desktop %s, pid %lu, low integrity, in a job\n", exe, desk_name, g_pid);
    fflush(stdout);
    if (debug) {
        DWORD code = debug_loop(pi.hProcess, seconds);
        if (code == STILL_ACTIVE) {
            printf("still running after %g s: ending it\n", seconds);
            TerminateProcess(pi.hProcess, STILL_ACTIVE);
            DebugActiveProcessStop(pi.dwProcessId);
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        CloseHandle(job);
        CloseHandle(token);
        CloseDesktop(desk);
        return (int)code;
    }

    char env[1024];
    if (GetEnvironmentVariableA("DESKRUN_WINDOW", env, sizeof env)) {
        int x, y, w, h;
        if (sscanf(env, "%d %d %d %d", &x, &y, &w, &h) == 4) {
            HWND tw = CreateWindowExA(0, "STATIC", "deskrun test window", WS_OVERLAPPEDWINDOW | WS_VISIBLE, x, y, w, h,
                                      NULL, NULL, NULL, NULL);
            printf("test window %p at %d,%d %dx%d\n", (void *)tw, x, y, w, h);
        }
    }
    double act_at[32];
    char act[32][160];
    int nact = 0, next_act = 0;
    if (GetEnvironmentVariableA("DESKRUN_ACTIONS", env, sizeof env)) {
        for (char *tok = strtok(env, ";"); tok && nact < 32; tok = strtok(NULL, ";")) {
            char *colon = strchr(tok, ':');
            if (!colon) continue;
            act_at[nact] = atof(tok);
            lstrcpynA(act[nact++], colon + 1, sizeof act[0]);
        }
    }

    DWORD t0 = GetTickCount(), code = STILL_ACTIVE;
    double next = every > 0 ? every : seconds + 1;
    for (;;) {
        double now = (GetTickCount() - t0) / 1000.0;
        double until = next < seconds ? next : seconds;
        if (next_act < nact && act_at[next_act] < until) until = act_at[next_act];
        DWORD wait = until > now ? (DWORD)((until - now) * 1000) : 0;
        if (wait_process(pi.hProcess, wait)) break;
        now = (GetTickCount() - t0) / 1000.0;
        if (now >= seconds) break;
        if (next_act < nact && now >= act_at[next_act]) {
            printf("at %g s\n", act_at[next_act]);
            do_action(act[next_act++]);
            fflush(stdout);
            continue;
        }
        if (now < next) continue;
        printf("at %g s\n", next);
        Shot s = { out, next, 0 };
        EnumWindows(each_window, (LPARAM)&s);
        fflush(stdout);
        next += every;
    }
    GetExitCodeProcess(pi.hProcess, &code);
    if (job_processes()) code = STILL_ACTIVE;
    if (code == STILL_ACTIVE) {
        printf("still running after %g s: ending it\n", seconds);
        Shot s = { NULL, 0, 0 };
        EnumWindows(each_window, (LPARAM)&s);
        TerminateJobObject(job, STILL_ACTIVE);
        WaitForSingleObject(pi.hProcess, 5000);
    } else {
        printf("exited after %.1f s with code 0x%08lX\n", (GetTickCount() - t0) / 1000.0, code);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CloseHandle(job);
    CloseHandle(token);
    CloseDesktop(desk);
    return (int)code;
}
