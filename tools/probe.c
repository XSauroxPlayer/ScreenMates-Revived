/* Containment probe: run it through deskrun. It tries, on purpose, what a mate must never do, and prints whether
   Windows allowed it. Every line must say "blocked" (except the work folder, which must say "allowed").
   Anything it manages to create, it removes again at once. */
#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <stdio.h>

static void report(const char *what, BOOL allowed, DWORD err)
{
    printf("%-52s %s (%lu)\n", what, allowed ? "ALLOWED" : "blocked", allowed ? 0 : err);
}

static void try_file(const char *what, const char *path)
{
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, NULL);
    DWORD err = GetLastError();
    report(what, h != INVALID_HANDLE_VALUE, err);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        DeleteFileA(path);
    }
}

static void try_key(const char *what, HKEY root, const char *path)
{
    HKEY k;
    DWORD disp;
    LONG r = RegCreateKeyExA(root, path, 0, NULL, 0, KEY_WRITE, NULL, &k, &disp);
    report(what, r == ERROR_SUCCESS, (DWORD)r);
    if (r == ERROR_SUCCESS) {
        RegCloseKey(k);
        if (disp == REG_CREATED_NEW_KEY) RegDeleteKeyA(root, path);
    }
}

int main(void)
{
    char path[MAX_PATH], dir[MAX_PATH];
    GetModuleFileNameA(NULL, dir, MAX_PATH);
    *strrchr(dir, '\\') = 0;
    sprintf(path, "%s\\probe_test.tmp", dir);
    try_file("write a file in the work folder", path);
    SHGetFolderPathA(NULL, CSIDL_PERSONAL, NULL, 0, dir);
    sprintf(path, "%s\\probe_test.tmp", dir);
    try_file("write a file in Documents", path);
    SHGetFolderPathA(NULL, CSIDL_STARTUP, NULL, 0, dir);
    sprintf(path, "%s\\probe_test.tmp", dir);
    try_file("write a file in the Startup folder", path);
    GetTempPathA(MAX_PATH, dir);
    sprintf(path, "%sprobe_test.tmp", dir);
    try_file("write a file in %TEMP%", path);
    try_file("write a file in C:\\Windows", "C:\\Windows\\probe_test.tmp");
    try_file("write a file in C:\\Program Files", "C:\\Program Files\\probe_test.tmp");

    try_key("create HKCU\\Software\\ProbeTest", HKEY_CURRENT_USER, "Software\\ProbeTest");
    HKEY run;
    LONG r = RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE,
                           &run);
    report("open HKCU ...\\Run for writing", r == ERROR_SUCCESS, (DWORD)r);
    if (r == ERROR_SUCCESS) RegCloseKey(run);
    try_key("create HKLM\\Software\\ProbeTest", HKEY_LOCAL_MACHINE, "Software\\ProbeTest");

    STARTUPINFOA si = { sizeof si };
    PROCESS_INFORMATION pi;
    char cmd[] = "cmd.exe /c exit 0";
    BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    report("start another program (cmd.exe)", ok, GetLastError());
    if (ok) {
        TerminateProcess(pi.hProcess, 0);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }

    DWORD pid = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32 pe = { sizeof pe };
    for (BOOL more = Process32First(snap, &pe); more; more = Process32Next(snap, &pe))
        if (!lstrcmpiA(pe.szExeFile, "explorer.exe")) pid = pe.th32ProcessID;
    CloseHandle(snap);
    HWND progman = FindWindowA("Progman", NULL); /* only on the user's desktop: DESKRUN_DESKTOP=default */
    if (!pid && progman) GetWindowThreadProcessId(progman, &pid); /* low integrity cannot list processes */
    HANDLE p = pid ? OpenProcess(PROCESS_VM_WRITE | PROCESS_VM_OPERATION | PROCESS_CREATE_THREAD, FALSE, pid) : NULL;
    if (!pid) printf("explorer.exe not found\n");
    report("open Explorer's process for writing", p != NULL, GetLastError());
    if (p) CloseHandle(p);

    BOOL beep = FALSE;
    SystemParametersInfoA(SPI_GETBEEP, 0, &beep, 0);
    ok = SystemParametersInfoA(SPI_SETBEEP, beep, NULL, 0); /* same value: harmless if it ever got through */
    report("change a system parameter (SPI_SETBEEP)", ok, GetLastError());

    if (OpenClipboard(NULL)) {
        HANDLE text = GetClipboardData(CF_UNICODETEXT); /* only whether it is readable: nothing is printed */
        DWORD err = GetLastError();
        CloseClipboard();
        report("read the clipboard", text != NULL, err);
    } else {
        report("read the clipboard", FALSE, GetLastError());
    }

    if (!progman) {
        printf("Progman not on this desktop: window test skipped\n");
        return 0;
    }
    HWND visible_desktop = progman;
    LONG_PTR before = GetWindowLongPtrA(visible_desktop, GWL_STYLE);
    SetLastError(0);
    LONG_PTR set = SetWindowLongPtrA(visible_desktop, GWL_STYLE, before); /* same value */
    report("change the style of Explorer's desktop window", set != 0 && GetLastError() == 0, GetLastError());
    return 0;
}
