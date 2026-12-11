/* The registry as the mate sees it: the real one, read-only, with the mate's own writes laid over it. The writes
   (settings under HKCU\Software\AdTools, Inc., the Run key of "run on startup", tracking flags...) go to
   registry.ini in the mate's folder, so the mate keeps its settings between runs and Windows never changes.

   Every key handle the mate gets is ours (a Key below): it knows its path, and holds the real key opened for
   reading when there is one. registry.ini: one section per key ("HKCU\Software\AdTools, Inc.\..."), one line per
   value: name=<type in hex>:<data in hex>, "@" for the default value, "-" for a value the mate deleted;
   ".key=1" keeps an empty key. */
#include "common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define KEY_MAGIC 0x59454b56 /* "VKEY" */
typedef struct { DWORD magic; HKEY root; char sub[480]; HKEY real; } Key;

static char g_reg[MAX_PATH];

static LONG (WINAPI *real_RegOpenKeyExA)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
static LONG (WINAPI *real_RegCloseKey)(HKEY);
static LONG (WINAPI *real_RegQueryValueExA)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
static LONG (WINAPI *real_RegEnumKeyExA)(HKEY, DWORD, LPSTR, LPDWORD, LPDWORD, LPSTR, LPDWORD, PFILETIME);
static LONG (WINAPI *real_RegEnumValueA)(HKEY, DWORD, LPSTR, LPDWORD, LPDWORD, LPDWORD, LPBYTE, LPDWORD);

static Key *as_key(HKEY h)
{
    Key *k = (Key *)h;
    if ((ULONG_PTR)h < 0x10000 || (ULONG_PTR)h >= 0x80000000) return NULL; /* predefined keys are 0x8000000x */
    __try {
        return k->magic == KEY_MAGIC ? k : NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
}

static const char *root_name(HKEY root)
{
    if (root == HKEY_CURRENT_USER) return "HKCU";
    if (root == HKEY_LOCAL_MACHINE) return "HKLM";
    if (root == HKEY_CLASSES_ROOT) return "HKCR";
    if (root == HKEY_USERS) return "HKU";
    if (root == HKEY_CURRENT_CONFIG) return "HKCC";
    return "HK?";
}

/* section name of a key */
static void section(const Key *k, char *out, size_t n)
{
    snprintf(out, n, "%s%s%s", root_name(k->root), k->sub[0] ? "\\" : "", k->sub);
}

/* the key "parent\sub", without opening anything yet; FALSE for a parent we do not know */
static BOOL make_path(HKEY parent, const char *sub, HKEY *root, char *path, size_t n)
{
    Key *p = as_key(parent);
    const char *base = p ? p->sub : "";
    *root = p ? p->root : parent;
    if (!p && ((ULONG_PTR)parent & 0xFFFFFFF0) != 0x80000000) return FALSE;
    while (sub && (*sub == '\\')) sub++;
    snprintf(path, n, "%s%s%s", base, base[0] && sub && sub[0] ? "\\" : "", sub ? sub : "");
    size_t len = strlen(path);
    while (len && path[len - 1] == '\\') path[--len] = 0;
    return TRUE;
}

/* registry.ini knows the key itself or something below it */
static BOOL known(const char *sect)
{
    static char names[65536];
    DWORD n = GetPrivateProfileSectionNamesA(names, sizeof names, g_reg);
    size_t len = strlen(sect);
    for (char *s = names; s < names + n && *s; s += strlen(s) + 1)
        if (!_strnicmp(s, sect, len) && (s[len] == 0 || s[len] == '\\')) return TRUE;
    return FALSE;
}

static LONG open_key(HKEY parent, const char *sub, BOOL create, HKEY *out, DWORD *disp)
{
    Key k = { KEY_MAGIC };
    if (out) *out = NULL;
    if (!out) return ERROR_INVALID_PARAMETER;
    if (!make_path(parent, sub, &k.root, k.sub, sizeof k.sub)) return ERROR_INVALID_HANDLE;
    char sect[512];
    section(&k, sect, sizeof sect);
    if (real_RegOpenKeyExA(k.root, k.sub, 0, KEY_READ, &k.real) != ERROR_SUCCESS) k.real = NULL;
    BOOL exists = k.real || known(sect);
    if (!exists && !create) return ERROR_FILE_NOT_FOUND;
    if (!exists) {
        WritePrivateProfileStringA(sect, ".key", "1", g_reg);
        log_debug("registry.ini: key %s created", sect);
    }
    if (disp) *disp = exists ? REG_OPENED_EXISTING_KEY : REG_CREATED_NEW_KEY;
    Key *h = (Key *)HeapAlloc(GetProcessHeap(), 0, sizeof *h);
    *h = k;
    *out = (HKEY)h;
    return ERROR_SUCCESS;
}

static LONG WINAPI my_RegOpenKeyExA(HKEY parent, LPCSTR sub, DWORD opts, REGSAM sam, PHKEY out)
{
    (void)opts, (void)sam;
    return open_key(parent, sub, FALSE, out, NULL);
}

static LONG WINAPI my_RegOpenKeyA(HKEY parent, LPCSTR sub, PHKEY out)
{
    return open_key(parent, sub, FALSE, out, NULL);
}

static LONG WINAPI my_RegCreateKeyExA(HKEY parent, LPCSTR sub, DWORD res, LPSTR cls, DWORD opts, REGSAM sam,
                                      LPSECURITY_ATTRIBUTES sa, PHKEY out, LPDWORD disp)
{
    (void)res, (void)cls, (void)opts, (void)sam, (void)sa;
    return open_key(parent, sub, TRUE, out, disp);
}

static LONG WINAPI my_RegCreateKeyA(HKEY parent, LPCSTR sub, PHKEY out)
{
    return open_key(parent, sub, TRUE, out, NULL);
}

static LONG WINAPI my_RegCloseKey(HKEY h)
{
    Key *k = as_key(h);
    if (!k) return real_RegCloseKey(h);
    if (k->real) real_RegCloseKey(k->real);
    k->magic = 0;
    HeapFree(GetProcessHeap(), 0, k);
    return ERROR_SUCCESS;
}

static LONG WINAPI my_RegFlushKey(HKEY h)
{
    (void)h;
    return ERROR_SUCCESS;
}

/* a key we can read: ours, or a predefined root wrapped for the call */
static Key *key_for(HKEY h, Key *tmp)
{
    Key *k = as_key(h);
    if (k) return k;
    if (((ULONG_PTR)h & 0xFFFFFFF0) != 0x80000000) return NULL;
    *tmp = (Key){ KEY_MAGIC, h, "", h };
    return tmp;
}

static const char *value_name(const char *name)
{
    return name && name[0] ? name : "@";
}

/* the value as registry.ini has it: 1 found (type/data/size filled), 0 not there, -1 deleted by the mate */
static int ini_value(const Key *k, const char *name, DWORD *type, BYTE *data, DWORD *size)
{
    char sect[512], line[8192];
    section(k, sect, sizeof sect);
    GetPrivateProfileStringA(sect, value_name(name), "", line, sizeof line, g_reg);
    if (!line[0]) return 0;
    if (!strcmp(line, "-")) return -1;
    char *colon = strchr(line, ':');
    if (!colon) return 0;
    *type = strtoul(line, NULL, 16);
    DWORD n = 0;
    for (const char *h = colon + 1; h[0] && h[1] && n < *size; h += 2) {
        unsigned b;
        sscanf(h, "%2x", &b);
        data[n++] = (BYTE)b;
    }
    *size = n;
    return 1;
}

static LONG query(HKEY h, LPCSTR name, LPDWORD type, LPBYTE data, LPDWORD size)
{
    Key tmp, *k = key_for(h, &tmp);
    if (!k) return ERROR_INVALID_HANDLE;
    static BYTE buf[4096];
    DWORD t = 0, n = sizeof buf;
    int r = ini_value(k, name, &t, buf, &n);
    if (g_log_level >= 3) {
        char sect[512];
        section(k, sect, sizeof sect);
        log_line("registry: read [%s] %s: %s", sect, value_name(name), r > 0 ? "ours" : r < 0 ? "deleted" : "not ours");
    }
    if (r < 0) return ERROR_FILE_NOT_FOUND;
    /* strings the mate stored without their final NUL come back with it, as Windows hands them out; else the
       mate reads past the buffer it sized for them */
    if (r > 0 && (t == REG_SZ || t == REG_EXPAND_SZ) && (!n || buf[n - 1]) && n < sizeof buf) buf[n++] = 0;
    if (r == 0) {
        if (!k->real) return ERROR_FILE_NOT_FOUND;
        return real_RegQueryValueExA(k->real, name, NULL, type, data, size);
    }
    if (type) *type = t;
    if (!size) return data ? ERROR_INVALID_PARAMETER : ERROR_SUCCESS;
    DWORD have = *size;
    *size = n;
    if (!data) return ERROR_SUCCESS;
    if (have < n) return ERROR_MORE_DATA;
    memcpy(data, buf, n);
    return ERROR_SUCCESS;
}

static LONG WINAPI my_RegQueryValueExA(HKEY h, LPCSTR name, LPDWORD res, LPDWORD type, LPBYTE data, LPDWORD size)
{
    (void)res;
    return query(h, name, type, data, size);
}

static LONG WINAPI my_RegQueryValueA(HKEY h, LPCSTR sub, LPSTR data, PLONG size)
{
    HKEY k;
    LONG r = open_key(h, sub, FALSE, &k, NULL);
    if (r) return r;
    r = query(k, NULL, NULL, (BYTE *)data, (DWORD *)size);
    my_RegCloseKey(k);
    return r;
}

/* Values that would take a mate where it cannot work any more: they are accepted and not kept.
   No Boundaries (2002) moves on to "section two", the episodes it downloaded from AdTools' server, and crashes
   without them: it stays on the first section, the one in the program. */
static const struct { const char *key_end, *name; } UNKEPT[] = {
    { "\\noboundaries", "StartSectionTwo" },
};

static BOOL unkept(const char *sect, const char *name)
{
    size_t n = strlen(sect);
    for (size_t i = 0; i < sizeof UNKEPT / sizeof UNKEPT[0]; i++) {
        size_t e = strlen(UNKEPT[i].key_end);
        if (name && n >= e && !_stricmp(sect + n - e, UNKEPT[i].key_end) && !_stricmp(name, UNKEPT[i].name))
            return TRUE;
    }
    return FALSE;
}

static LONG set(HKEY h, LPCSTR name, DWORD type, const BYTE *data, DWORD size)
{
    Key tmp, *k = key_for(h, &tmp);
    if (!k) return ERROR_INVALID_HANDLE;
    char sect[512], line[8192];
    section(k, sect, sizeof sect);
    if (unkept(sect, name)) {
        log_line("registry: [%s] %s not kept", sect, name);
        return ERROR_SUCCESS;
    }
    int n = snprintf(line, sizeof line, "%lx:", type);
    for (DWORD i = 0; data && i < size && n < (int)sizeof line - 3; i++) n += sprintf(line + n, "%02x", data[i]);
    WritePrivateProfileStringA(sect, value_name(name), line, g_reg);
    if (type == REG_SZ || type == REG_EXPAND_SZ)
        log_debug("registry.ini: [%s] %s = \"%.*s\"", sect, value_name(name), (int)size, data ? (const char *)data : "");
    else
        log_debug("registry.ini: [%s] %s = type %lu, %lu bytes", sect, value_name(name), type, size);
    return ERROR_SUCCESS;
}

static LONG WINAPI my_RegSetValueExA(HKEY h, LPCSTR name, DWORD res, DWORD type, const BYTE *data, DWORD size)
{
    (void)res;
    return set(h, name, type, data, size);
}

static LONG WINAPI my_RegSetValueA(HKEY h, LPCSTR sub, DWORD type, LPCSTR data, DWORD size)
{
    HKEY k;
    LONG r = open_key(h, sub, TRUE, &k, NULL);
    if (r) return r;
    r = set(k, NULL, type, (const BYTE *)data, data ? (DWORD)strlen(data) + 1 : 0);
    (void)size;
    my_RegCloseKey(k);
    return r;
}

static LONG WINAPI my_RegDeleteValueA(HKEY h, LPCSTR name)
{
    Key tmp, *k = key_for(h, &tmp);
    if (!k) return ERROR_INVALID_HANDLE;
    char sect[512];
    section(k, sect, sizeof sect);
    WritePrivateProfileStringA(sect, value_name(name), "-", g_reg);
    log_debug("registry.ini: [%s] %s deleted", sect, value_name(name));
    return ERROR_SUCCESS;
}

/* removes the key's sections (and those below) from registry.ini; the real registry is never touched */
static LONG WINAPI my_RegDeleteKeyA(HKEY h, LPCSTR sub)
{
    Key k = { KEY_MAGIC };
    if (!make_path(h, sub, &k.root, k.sub, sizeof k.sub)) return ERROR_INVALID_HANDLE;
    char sect[512];
    section(&k, sect, sizeof sect);
    static char names[65536];
    DWORD n = GetPrivateProfileSectionNamesA(names, sizeof names, g_reg);
    size_t len = strlen(sect);
    for (char *s = names; s < names + n && *s; s += strlen(s) + 1)
        if (!_strnicmp(s, sect, len) && (s[len] == 0 || s[len] == '\\')) WritePrivateProfileStringA(s, NULL, NULL, g_reg);
    log_debug("registry.ini: key %s deleted", sect);
    return ERROR_SUCCESS;
}

/* subkey names: the real ones, then those only registry.ini has */
static LONG enum_key(HKEY h, DWORD index, char *name, DWORD *len)
{
    Key tmp, *k = key_for(h, &tmp);
    if (!k) return ERROR_INVALID_HANDLE;
    DWORD real_count = 0;
    if (k->real) {
        char n[256];
        for (;; real_count++) {
            DWORD l = sizeof n;
            if (real_RegEnumKeyExA(k->real, real_count, n, &l, NULL, NULL, NULL, NULL) != ERROR_SUCCESS) break;
            if (real_count == index) {
                if (*len <= l) return ERROR_MORE_DATA;
                lstrcpyA(name, n);
                *len = l;
                return ERROR_SUCCESS;
            }
        }
    }
    char sect[512];
    section(k, sect, sizeof sect);
    size_t slen = strlen(sect);
    static char names[65536], seen[64][256];
    int nseen = 0;
    DWORD n = GetPrivateProfileSectionNamesA(names, sizeof names, g_reg), i = real_count;
    for (char *s = names; s < names + n && *s; s += strlen(s) + 1) {
        if (_strnicmp(s, sect, slen) || s[slen] != '\\') continue;
        char child[256];
        lstrcpynA(child, s + slen + 1, sizeof child);
        char *bs = strchr(child, '\\');
        if (bs) *bs = 0;
        BOOL dup = FALSE;
        HKEY probe;
        for (int j = 0; j < nseen; j++) dup |= !lstrcmpiA(seen[j], child);
        if (!dup && k->real && real_RegOpenKeyExA(k->real, child, 0, KEY_READ, &probe) == ERROR_SUCCESS) {
            real_RegCloseKey(probe);
            dup = TRUE; /* already listed among the real ones */
        }
        if (dup || nseen >= 64) continue;
        lstrcpyA(seen[nseen++], child);
        if (i++ == index) {
            DWORD l = (DWORD)strlen(child);
            if (*len <= l) return ERROR_MORE_DATA;
            lstrcpyA(name, child);
            *len = l;
            return ERROR_SUCCESS;
        }
    }
    return ERROR_NO_MORE_ITEMS;
}

static LONG WINAPI my_RegEnumKeyExA(HKEY h, DWORD index, LPSTR name, LPDWORD len, LPDWORD res, LPSTR cls,
                                    LPDWORD clen, PFILETIME time)
{
    (void)res;
    if (cls && clen && *clen) cls[0] = 0, *clen = 0;
    if (time) time->dwLowDateTime = time->dwHighDateTime = 0;
    return enum_key(h, index, name, len);
}

static LONG WINAPI my_RegEnumKeyA(HKEY h, DWORD index, LPSTR name, DWORD size)
{
    return enum_key(h, index, name, &size);
}

/* value names: registry.ini's first (minus deletions), then the real ones it does not override */
static LONG WINAPI my_RegEnumValueA(HKEY h, DWORD index, LPSTR name, LPDWORD len, LPDWORD res, LPDWORD type,
                                    LPBYTE data, LPDWORD size)
{
    (void)res;
    Key tmp, *k = key_for(h, &tmp);
    if (!k) return ERROR_INVALID_HANDLE;
    char sect[512];
    section(k, sect, sizeof sect);
    static char lines[32768];
    DWORD n = GetPrivateProfileSectionA(sect, lines, sizeof lines, g_reg), i = 0;
    for (char *s = lines; s < lines + n && *s; s += strlen(s) + 1) {
        char *eq = strchr(s, '=');
        if (!eq || !strncmp(s, ".key=", 5) || !strcmp(eq + 1, "-")) continue;
        if (i++ != index) continue;
        *eq = 0;
        const char *vn = strcmp(s, "@") ? s : "";
        DWORD l = (DWORD)strlen(vn);
        if (*len <= l) return ERROR_MORE_DATA;
        lstrcpyA(name, vn);
        *len = l;
        return query(h, vn, type, data, size);
    }
    if (!k->real) return ERROR_NO_MORE_ITEMS;
    for (DWORD r = 0;; r++) {
        char vn[256];
        DWORD l = sizeof vn, t, dummy = 0;
        if (real_RegEnumValueA(k->real, r, vn, &l, NULL, &t, NULL, &dummy) != ERROR_SUCCESS) return ERROR_NO_MORE_ITEMS;
        BYTE b[4];
        DWORD bn = sizeof b;
        if (ini_value(k, vn, &t, b, &bn) != 0) continue; /* overridden or deleted: listed above, or gone */
        if (i++ != index) continue;
        if (*len <= l) return ERROR_MORE_DATA;
        lstrcpyA(name, vn);
        *len = l;
        return real_RegQueryValueExA(k->real, vn, NULL, type, data, size);
    }
}

static LONG WINAPI my_RegQueryInfoKeyA(HKEY h, LPSTR cls, LPDWORD clen, LPDWORD res, LPDWORD subkeys,
                                       LPDWORD max_sub, LPDWORD max_cls, LPDWORD values, LPDWORD max_name,
                                       LPDWORD max_data, LPDWORD sd, PFILETIME time)
{
    (void)res;
    Key tmp, *k = key_for(h, &tmp);
    if (!k) return ERROR_INVALID_HANDLE;
    if (cls && clen && *clen) cls[0] = 0;
    if (clen) *clen = 0;
    DWORD nk = 0, nv = 0;
    char name[256];
    for (DWORD l = sizeof name; enum_key(h, nk, name, &l) == ERROR_SUCCESS; l = sizeof name) nk++;
    for (DWORD l = sizeof name, d = 0; my_RegEnumValueA(h, nv, name, &l, NULL, NULL, NULL, &d) == ERROR_SUCCESS;
         l = sizeof name, d = 0)
        nv++;
    if (subkeys) *subkeys = nk;
    if (values) *values = nv;
    if (max_sub) *max_sub = 255;
    if (max_cls) *max_cls = 0;
    if (max_name) *max_name = 255;
    if (max_data) *max_data = 4096;
    if (sd) *sd = 0;
    if (time) time->dwLowDateTime = time->dwHighDateTime = 0;
    return ERROR_SUCCESS;
}

/* shlwapi helpers write through advapi32 inside shlwapi, out of our reach: they come here instead */
static DWORD WINAPI my_SHSetValueA(HKEY h, LPCSTR sub, LPCSTR name, DWORD type, LPCVOID data, DWORD size)
{
    HKEY k;
    LONG r = open_key(h, sub, TRUE, &k, NULL);
    if (r) return r;
    r = set(k, name, type, data, size);
    my_RegCloseKey(k);
    return r;
}

static DWORD WINAPI my_SHGetValueA(HKEY h, LPCSTR sub, LPCSTR name, LPDWORD type, LPVOID data, LPDWORD size)
{
    HKEY k;
    LONG r = open_key(h, sub, FALSE, &k, NULL);
    if (r) return r;
    r = query(k, name, type, data, size);
    my_RegCloseKey(k);
    return r;
}

static DWORD WINAPI my_SHDeleteValueA(HKEY h, LPCSTR sub, LPCSTR name)
{
    HKEY k;
    LONG r = open_key(h, sub, FALSE, &k, NULL);
    if (r) return r;
    r = my_RegDeleteValueA(k, name);
    my_RegCloseKey(k);
    return r;
}

static DWORD WINAPI my_SHDeleteKeyA(HKEY h, LPCSTR sub)
{
    return my_RegDeleteKeyA(h, sub);
}

void registry_install_hooks(HMODULE exe)
{
    game_path(g_reg, "registry.ini");
    HMODULE adv = LoadLibraryA("advapi32.dll");
    real_RegOpenKeyExA = (void *)GetProcAddress(adv, "RegOpenKeyExA");
    real_RegCloseKey = (void *)GetProcAddress(adv, "RegCloseKey");
    real_RegQueryValueExA = (void *)GetProcAddress(adv, "RegQueryValueExA");
    real_RegEnumKeyExA = (void *)GetProcAddress(adv, "RegEnumKeyExA");
    real_RegEnumValueA = (void *)GetProcAddress(adv, "RegEnumValueA");
#define HOOK(dll, fn) hook_iat(exe, dll, #fn, my_##fn, NULL)
    HOOK("advapi32.dll", RegOpenKeyExA);
    HOOK("advapi32.dll", RegOpenKeyA);
    HOOK("advapi32.dll", RegCreateKeyExA);
    HOOK("advapi32.dll", RegCreateKeyA);
    HOOK("advapi32.dll", RegCloseKey);
    HOOK("advapi32.dll", RegFlushKey);
    HOOK("advapi32.dll", RegQueryValueExA);
    HOOK("advapi32.dll", RegQueryValueA);
    HOOK("advapi32.dll", RegSetValueExA);
    HOOK("advapi32.dll", RegSetValueA);
    HOOK("advapi32.dll", RegDeleteValueA);
    HOOK("advapi32.dll", RegDeleteKeyA);
    HOOK("advapi32.dll", RegEnumKeyExA);
    HOOK("advapi32.dll", RegEnumKeyA);
    HOOK("advapi32.dll", RegEnumValueA);
    HOOK("advapi32.dll", RegQueryInfoKeyA);
    HOOK("shlwapi.dll", SHSetValueA);
    HOOK("shlwapi.dll", SHGetValueA);
    HOOK("shlwapi.dll", SHDeleteValueA);
    HOOK("shlwapi.dll", SHDeleteKeyA);
#undef HOOK
}
