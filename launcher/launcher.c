/* ScreenMates Revived launcher (ScreenMates.exe): the list of mates of the collection, a search box, Start,
   Stop all and Settings. The list comes from mates.txt next to it: one line per mate,
   "<name> TAB <exe path relative to the launcher> TAB <32 or 16>". A 16-bit mate runs in otvdm\otvdmw.exe (no console).
   Each mate starts in its own folder, where our winmm.dll is. */
#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IDC_SEARCH 100
#define IDC_LIST 101
#define IDC_START 102
#define IDC_STOP 103
#define IDC_SETTINGS 104
#define IDC_STATUS 105

typedef struct {
    WCHAR name[96];
    WCHAR exe[MAX_PATH];   /* relative to the launcher's folder */
    BOOL vdm;              /* 16-bit: run by otvdm */
} Mate;

static Mate *g_mates;
static int g_count;
static WCHAR g_dir[MAX_PATH];  /* the launcher's folder, with a trailing backslash */
static HWND g_search, g_list, g_start, g_stop, g_settings, g_status;
static HANDLE g_running[256];
static int g_nrunning;
static HFONT g_font;
static UINT g_dpi = 96;

static int px(int v) { return MulDiv(v, (int)g_dpi, 96); }

static void load_mates(void)
{
    WCHAR path[MAX_PATH];
    swprintf(path, MAX_PATH, L"%smates.txt", g_dir);
    FILE *f = _wfopen(path, L"rt, ccs=UTF-8");
    if (!f) return;
    WCHAR line[1024];
    int cap = 0;
    while (fgetws(line, 1024, f)) {
        WCHAR *tab1 = wcschr(line, L'\t');
        WCHAR *tab2 = tab1 ? wcschr(tab1 + 1, L'\t') : NULL;
        if (!tab2) continue;
        *tab1 = *tab2 = 0;
        if (g_count == cap) {
            cap = cap ? cap * 2 : 512;
            g_mates = realloc(g_mates, cap * sizeof *g_mates);
        }
        Mate *m = &g_mates[g_count++];
        lstrcpynW(m->name, line, 96);
        lstrcpynW(m->exe, tab1 + 1, MAX_PATH);
        m->vdm = wcstol(tab2 + 1, NULL, 10) == 16;
    }
    fclose(f);
}

static BOOL matches(const Mate *m, const WCHAR *filter)
{
    if (!filter[0]) return TRUE;
    WCHAR a[96], b[96];
    lstrcpynW(a, m->name, 96);
    lstrcpynW(b, filter, 96);
    CharLowerW(a);
    CharLowerW(b);
    return wcsstr(a, b) != NULL;
}

static void fill_list(void)
{
    WCHAR filter[96];
    GetWindowTextW(g_search, filter, 96);
    SendMessageW(g_list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_list);
    int shown = 0;
    for (int i = 0; i < g_count; i++) {
        if (!matches(&g_mates[i], filter)) continue;
        LVITEMW it = { LVIF_TEXT | LVIF_PARAM, shown, 0 };
        it.pszText = g_mates[i].name;
        it.lParam = i;
        SendMessageW(g_list, LVM_INSERTITEMW, 0, (LPARAM)&it);
        LVITEMW sub = { LVIF_TEXT, shown, 1 };
        sub.pszText = g_mates[i].vdm ? L"Windows 3.x" : L"Windows 95/98";
        SendMessageW(g_list, LVM_SETITEMW, 0, (LPARAM)&sub);
        shown++;
    }
    if (shown) ListView_SetItemState(g_list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    SendMessageW(g_list, WM_SETREDRAW, TRUE, 0);
    WCHAR s[128];
    swprintf(s, 128, L"%d of %d mates", shown, g_count);
    SetWindowTextW(g_status, s);
}

static void forget_ended(void)
{
    int n = 0;
    for (int i = 0; i < g_nrunning; i++) {
        if (WaitForSingleObject(g_running[i], 0) == WAIT_TIMEOUT) g_running[n++] = g_running[i];
        else CloseHandle(g_running[i]);
    }
    g_nrunning = n;
}

static void start_selected(HWND wnd)
{
    int sel = ListView_GetNextItem(g_list, -1, LVNI_SELECTED);
    if (sel < 0) return;
    LVITEMW it = { LVIF_PARAM, sel };
    SendMessageW(g_list, LVM_GETITEMW, 0, (LPARAM)&it);
    const Mate *m = &g_mates[it.lParam];
    WCHAR exe[MAX_PATH], dir[MAX_PATH], cmd[2 * MAX_PATH + 8];
    swprintf(exe, MAX_PATH, L"%s%s", g_dir, m->exe);
    lstrcpynW(dir, exe, MAX_PATH);
    WCHAR *slash = wcsrchr(dir, L'\\');
    if (slash) *slash = 0;
    if (m->vdm) swprintf(cmd, ARRAYSIZE(cmd), L"\"%sotvdm\\otvdmw.exe\" \"%s\"", g_dir, exe);
    else swprintf(cmd, ARRAYSIZE(cmd), L"\"%s\"", exe);
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi;
    forget_ended();
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        WCHAR msg[MAX_PATH + 64];
        swprintf(msg, ARRAYSIZE(msg), L"Could not start %s (error %lu).", exe, GetLastError());
        MessageBoxW(wnd, msg, L"ScreenMates Revived", MB_ICONWARNING);
        return;
    }
    CloseHandle(pi.hThread);
    if (g_nrunning < ARRAYSIZE(g_running)) g_running[g_nrunning++] = pi.hProcess;
    else CloseHandle(pi.hProcess);
    WCHAR s[160];
    swprintf(s, 160, L"Started %s", m->name);
    SetWindowTextW(g_status, s);
}

static void stop_all(void)
{
    forget_ended();
    for (int i = 0; i < g_nrunning; i++) {
        TerminateProcess(g_running[i], 0);
        CloseHandle(g_running[i]);
    }
    SetWindowTextW(g_status, g_nrunning ? L"Stopped the mates started from here" : L"No mate running from here");
    g_nrunning = 0;
}

static void open_settings(void)
{
    WCHAR ini[MAX_PATH];
    swprintf(ini, MAX_PATH, L"%sScreenMates.ini", g_dir);
    ShellExecuteW(NULL, L"open", L"notepad.exe", ini, NULL, SW_SHOWNORMAL);
}

static void layout(HWND wnd)
{
    RECT rc;
    GetClientRect(wnd, &rc);
    int m = px(8), bh = px(28), bw = px(96), w = rc.right - 2 * m;
    MoveWindow(g_search, m, m, w, px(24), TRUE);
    int top = m + px(24) + m, bottom = rc.bottom - m - bh - m;
    MoveWindow(g_list, m, top, w, bottom - top, TRUE);
    int y = rc.bottom - m - bh;
    MoveWindow(g_start, m, y, bw, bh, TRUE);
    MoveWindow(g_stop, m + bw + m, y, bw, bh, TRUE);
    MoveWindow(g_settings, m + 2 * (bw + m), y, bw, bh, TRUE);
    MoveWindow(g_status, m + 3 * (bw + m), y + px(6), w - 3 * (bw + m), bh - px(6), TRUE);
    ListView_SetColumnWidth(g_list, 0, w - px(140) - GetSystemMetrics(SM_CXVSCROLL));
    ListView_SetColumnWidth(g_list, 1, px(130));
}

static void make_font(void)
{
    if (g_font) DeleteObject(g_font);
    NONCLIENTMETRICSW ncm = { sizeof ncm };
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0, g_dpi);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
}

static void set_fonts(HWND wnd)
{
    HWND kids[] = { g_search, g_list, g_start, g_stop, g_settings, g_status };
    for (int i = 0; i < ARRAYSIZE(kids); i++) SendMessageW(kids[i], WM_SETFONT, (WPARAM)g_font, TRUE);
    layout(wnd);
}

static WNDPROC g_search_proc;

/* Enter in the search box starts the first mate shown, the arrows move in the list */
static LRESULT CALLBACK search_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_KEYDOWN && (wp == VK_DOWN || wp == VK_UP || wp == VK_NEXT || wp == VK_PRIOR))
        return SendMessageW(g_list, msg, wp, lp);
    if (msg == WM_CHAR && wp == VK_RETURN) {
        start_selected(GetParent(hwnd));
        return 0;
    }
    return CallWindowProcW(g_search_proc, hwnd, msg, wp, lp);
}

static LRESULT CALLBACK wnd_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        HINSTANCE inst = ((CREATESTRUCTW *)lp)->hInstance;
        g_dpi = GetDpiForWindow(wnd);
        g_search = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                   0, 0, 0, 0, wnd, (HMENU)IDC_SEARCH, inst, NULL);
        SendMessageW(g_search, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search");
        g_search_proc = (WNDPROC)SetWindowLongPtrW(g_search, GWLP_WNDPROC, (LONG_PTR)search_proc);
        g_list = CreateWindowExW(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                                 0, 0, 0, 0, wnd, (HMENU)IDC_LIST, inst, NULL);
        ListView_SetExtendedListViewStyle(g_list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
        LVCOLUMNW col = { LVCF_TEXT | LVCF_WIDTH, 0, 200, L"Mate" };
        SendMessageW(g_list, LVM_INSERTCOLUMNW, 0, (LPARAM)&col);
        col.pszText = L"Made for";
        SendMessageW(g_list, LVM_INSERTCOLUMNW, 1, (LPARAM)&col);
        g_start = CreateWindowExW(0, L"BUTTON", L"Start", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                  0, 0, 0, 0, wnd, (HMENU)IDC_START, inst, NULL);
        g_stop = CreateWindowExW(0, L"BUTTON", L"Stop all", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                 0, 0, 0, 0, wnd, (HMENU)IDC_STOP, inst, NULL);
        g_settings = CreateWindowExW(0, L"BUTTON", L"Settings", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                     0, 0, 0, 0, wnd, (HMENU)IDC_SETTINGS, inst, NULL);
        g_status = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_ENDELLIPSIS,
                                   0, 0, 0, 0, wnd, (HMENU)IDC_STATUS, inst, NULL);
        make_font();
        set_fonts(wnd);
        fill_list();
        if (!g_count) SetWindowTextW(g_status, L"mates.txt is missing next to ScreenMates.exe");
        SetFocus(g_search);
        return 0;
    }
    case WM_SIZE:
        layout(wnd);
        return 0;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO *)lp)->ptMinTrackSize.x = px(460);
        ((MINMAXINFO *)lp)->ptMinTrackSize.y = px(300);
        return 0;
    case WM_DPICHANGED: {
        g_dpi = HIWORD(wp);
        RECT *r = (RECT *)lp;
        SetWindowPos(wnd, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        make_font();
        set_fonts(wnd);
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_SEARCH:
            if (HIWORD(wp) == EN_CHANGE) fill_list();
            return 0;
        case IDOK:
        case IDC_START: start_selected(wnd); return 0;
        case IDC_STOP: stop_all(); return 0;
        case IDC_SETTINGS: open_settings(); return 0;
        }
        break;
    case WM_NOTIFY: {
        NMHDR *n = (NMHDR *)lp;
        if (n->idFrom == IDC_LIST && (n->code == NM_DBLCLK || n->code == LVN_KEYDOWN)) {
            if (n->code == NM_DBLCLK || ((NMLVKEYDOWN *)lp)->wVKey == VK_RETURN) start_selected(wnd);
        }
        break;
    }
    case WM_DESTROY:
        PostQuitMessage(0);   /* the mates keep running */
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

static int cmp_mates(const void *a, const void *b)
{
    return lstrcmpiW(((const Mate *)a)->name, ((const Mate *)b)->name);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmdline, int show)
{
    (void)prev, (void)cmdline;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    /* the mates inherit it: an old program's crash ends it quietly, no Windows error box */
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    GetModuleFileNameW(NULL, g_dir, MAX_PATH);
    WCHAR *slash = wcsrchr(g_dir, L'\\');
    if (slash) slash[1] = 0;
    load_mates();
    qsort(g_mates, g_count, sizeof *g_mates, cmp_mates);

    WNDCLASSEXW wc = { sizeof wc };
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = L"ScreenMatesLauncher";
    RegisterClassExW(&wc);
    UINT dpi = GetDpiForSystem();
    HWND wnd = CreateWindowExW(0, wc.lpszClassName, L"ScreenMates Revived", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT,
                               CW_USEDEFAULT, MulDiv(560, dpi, 96), MulDiv(640, dpi, 96), NULL, NULL, inst, NULL);
    ShowWindow(wnd, show);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0)) {
        if (IsDialogMessageW(wnd, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
