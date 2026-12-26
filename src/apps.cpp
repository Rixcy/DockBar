// Which windows are open, which app each belongs to, and which apps are pinned.
#include "common.h"
#include <appmodel.h>
#include <propsys.h>
#include <propvarutil.h>
#include <set>

static const PROPERTYKEY PK_AUMID = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
static const wchar_t* SETTINGS_ID = L"windows.immersivecontrolpanel_cw5n1h2txyewy!microsoft.windows.immersivecontrolpanel";

// Query the items inside Quick access: resolving their paths first loses System.Home.IsPinned.
vector<ExplorerFolder> quickAccessFolders() {
    static const PROPERTYKEY pinned = {{0x30c8eef4, 0xa832, 0x41e2, {0xab, 0x32, 0xe3, 0xc3, 0xca, 0x28, 0xfd, 0x29}}, 4};
    vector<ExplorerFolder> folders;
    IShellItem* home = nullptr;
    if (FAILED(SHCreateItemFromParsingName(QUICK_ACCESS, nullptr, IID_PPV_ARGS(&home)))) return folders;
    IEnumShellItems* items = nullptr;
    home->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&items));
    home->Release();
    if (!items) return folders;
    IShellItem* item;
    while (items->Next(1, &item, nullptr) == S_OK) {
        IShellItem2* details = nullptr;
        if (SUCCEEDED(item->QueryInterface(IID_PPV_ARGS(&details)))) {
            BOOL pin = FALSE;
            SFGAOF attrs = 0;
            PWSTR path = nullptr, name = nullptr;
            if (SUCCEEDED(details->GetBool(pinned, &pin)) && pin &&
                SUCCEEDED(item->GetAttributes(SFGAO_FOLDER | SFGAO_STREAM, &attrs)) && attrs == SFGAO_FOLDER &&
                SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path && *path &&
                SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && name && *name)
                folders.push_back({name, path});
            CoTaskMemFree(name);
            CoTaskMemFree(path);
            details->Release();
        }
        item->Release();
    }
    items->Release();
    return folders;
}

wstring className(HWND h) { WCHAR c[128] = {}; GetClassNameW(h, c, 128); return c; }
static wstring storeAumid(IPropertyStore* ps) {
    PROPVARIANT v;
    PropVariantInit(&v);
    wstring r;
    if (SUCCEEDED(ps->GetValue(PK_AUMID, &v)) && v.vt == VT_LPWSTR && v.pwszVal) r = v.pwszVal;
    PropVariantClear(&v);
    return r;
}
static wstring processAumid(HANDLE p) {
    typedef LONG(WINAPI * Fn)(HANDLE, UINT32*, PWSTR);
    static Fn fn = (Fn)(void*)GetProcAddress(GetModuleHandleW(L"kernel32"), "GetApplicationUserModelId");
    WCHAR b[256];
    UINT32 n = 256;
    return fn && fn(p, &n, b) == ERROR_SUCCESS ? b : L"";
}

static wstring processPath(HANDLE p) {
    WCHAR b[1024];
    DWORD n = 1024;
    return QueryFullProcessImageNameW(p, 0, b, &n) ? b : L"";
}

Ident identOf(HWND h) {
    struct Entry { DWORD pid; Ident id; };
    static std::map<HWND, Entry> cache;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    auto it = cache.find(h);
    if (it != cache.end() && it->second.pid == pid) return it->second.id;
    if (cache.size() > 400) cache.clear();

    Ident id;
    IPropertyStore* ps = nullptr;
    typedef HRESULT(WINAPI * Fn)(HWND, REFIID, void**);
    static Fn storeFor = (Fn)(void*)GetProcAddress(GetModuleHandleW(L"shell32"), "SHGetPropertyStoreForWindow");
    if (storeFor && SUCCEEDED(storeFor(h, IID_IPropertyStore, (void**)&ps)) && ps) {
        id.aumid = storeAumid(ps);
        ps->Release();
    }
    DWORD realPid = pid;
    bool frame = className(h) == L"ApplicationFrameWindow";
    if (frame) { // Store apps live in a child window owned by another process
        HWND core = FindWindowExW(h, nullptr, L"Windows.UI.Core.CoreWindow", nullptr);
        if (core) GetWindowThreadProcessId(core, &realPid);
    }
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, realPid)) {
        id.exe = processPath(p);
        if (id.aumid.empty()) id.aumid = processAumid(p);
        CloseHandle(p);
    }
    // A Store window is briefly created before its app attaches; do not remember that state.
    // Other apps may set their id just after the window appears, so only a found id is kept at once.
    if (!(frame && id.aumid.empty())) cache[h] = {pid, id};
    return id;
}

bool isDesktopWindow(HWND h) {
    if (h == GetDesktopWindow() || h == GetShellWindow()) return true;
    wstring c = className(h);
    return c == L"Progman" || c == L"WorkerW";
}

bool isTerminal(HWND h) { // also called from the keyboard thread, so it keeps no cache
    if (!h) return false;
    wstring c = className(h);
    if (c == L"CASCADIA_HOSTING_WINDOW_CLASS" || c == L"ConsoleWindowClass") return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return false;
    wstring exe = fileName(processPath(p));
    CloseHandle(p);
    for (auto t : {L"mintty.exe", L"ConEmu.exe", L"ConEmu64.exe", L"alacritty.exe", L"wezterm-gui.exe"}) if (ieq(exe, t)) return true;
    return false;
}

bool isCloaked(HWND h) { // hidden Store apps and windows on other virtual desktops
    int c = 0;
    DwmGetWindowAttribute(h, DWMWA_CLOAKED, &c, sizeof c);
    return c != 0;
}
bool isAppWindow(HWND h) {
    if (!IsWindowVisible(h)) return false;
    LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    if (!(ex & WS_EX_APPWINDOW)) {
        if (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return false;
        HWND o = GetWindow(h, GW_OWNER);
        if (o && IsWindowVisible(o)) return false;
        if (o && !IsWindowVisible(o)) { RECT r{}; GetWindowRect(o, &r); if (!IsRectEmpty(&r) && GetWindowTextLengthW(o)) return false; }
    }
    if (!GetWindowTextLengthW(h)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId()) return className(h) == L"DockBarSettings";
    if (isCloaked(h)) return false;
    wstring c = className(h);
    static const wchar_t* skip[] = {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"Windows.UI.Core.CoreWindow",
                                    L"XamlExplorerHostIslandWindow", L"TopLevelWindowForOverflowXamlIsland"};
    for (auto s : skip) if (c == s) return false;
    return true;
}
vector<HWND> appWindows() {
    vector<HWND> v;
    EnumWindows([](HWND h, LPARAM p) -> BOOL { if (isAppWindow(h)) ((vector<HWND>*)p)->push_back(h); return TRUE; }, (LPARAM)&v);
    return v;
}

// ---------- Matching ----------
static bool distinctId(const wstring& a) { return a.find(L'!') != wstring::npos || a.find(L"_crx_") != wstring::npos; }
bool pinMatchesId(const Pin& p, const Ident& id) { return !p.aumid.empty() && ieq(p.aumid, id.aumid); }
bool pinMatchesExe(const Pin& p, const Ident& id) {
    // Store apps and browser web apps share a host program, so only their own id may identify them.
    if (distinctId(p.aumid) || distinctId(id.aumid) || id.exe.empty()) return false;
    if (ieq(p.exe, id.exe)) return true;
    // Discord, Slack and similar: the shortcut runs Update.exe, the window belongs to app-x.y.z\Name.exe.
    if (ieq(fileName(p.target), L"Update.exe")) {
        size_t i = p.args.find(L"--processStart");
        if (i != wstring::npos) {
            wstring a = p.args.substr(i + 14);
            size_t s = a.find_first_not_of(L" =\"");
            if (s != wstring::npos) {
                a = a.substr(s);
                a = a.substr(0, a.find_first_of(L"\" "));
                wstring root = dirName(p.target) + L"\\";
                return ieq(fileName(id.exe), a) && ieq(id.exe.substr(0, root.size()), root);
            }
        }
    }
    return false;
}

// ---------- Names ----------
static wstring shellName(const wstring& parse) {
    IShellItem* it = nullptr;
    wstring r;
    if (SUCCEEDED(SHCreateItemFromParsingName(parse.c_str(), nullptr, IID_IShellItem, (void**)&it)) && it) {
        PWSTR n = nullptr;
        if (SUCCEEDED(it->GetDisplayName(SIGDN_NORMALDISPLAY, &n)) && n) r = n;
        CoTaskMemFree(n);
        it->Release();
    }
    return r;
}
static bool inAppsFolder(const wstring& aumid) { return !aumid.empty() && !shellName(L"shell:AppsFolder\\" + aumid).empty(); }
static wstring exeDescription(const wstring& exe) {
    DWORD z, n = GetFileVersionInfoSizeW(exe.c_str(), &z);
    if (!n) return L"";
    vector<BYTE> b(n);
    if (!GetFileVersionInfoW(exe.c_str(), 0, n, b.data())) return L"";
    struct { WORD lang, cp; }* tr = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(b.data(), L"\\VarFileInfo\\Translation", (void**)&tr, &len) || len < 4) return L"";
    WCHAR q[80];
    swprintf(q, 80, L"\\StringFileInfo\\%04x%04x\\FileDescription", tr->lang, tr->cp);
    WCHAR* s = nullptr;
    if (!VerQueryValueW(b.data(), q, (void**)&s, &len) || !len || !s) return L"";
    wstring r = s;
    while (!r.empty() && iswspace(r.back())) r.pop_back();
    return r.size() > 40 ? L"" : r;
}
wstring appName(const Ident& id) {
    static std::map<wstring, wstring> cache;
    wstring key = lower(id.aumid + L"|" + id.exe);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    wstring n;
    if (ieq(fileName(id.exe), L"explorer.exe")) n = L"File Explorer";
    if (n.empty() && !id.aumid.empty()) n = shellName(L"shell:AppsFolder\\" + id.aumid);
    if (n.empty()) n = exeDescription(id.exe);
    if (n.empty() && !(n = stem(id.exe)).empty()) CharUpperBuffW(&n[0], 1);
    if (n.empty()) n = L"App";
    return cache[key] = n;
}
Pin pinFromIdent(const Ident& id) {
    Pin p;
    p.name = appName(id);
    p.exe = p.target = id.exe;
    p.aumid = id.aumid;
    if (ieq(fileName(id.exe), L"explorer.exe")) p.aumid = EXPLORER_ID;
    return p;
}

static bool pinFromLnk(const wstring& path, Pin& out) {
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) return false;
    IPersistFile* pf = nullptr;
    bool ok = false;
    if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf)) && SUCCEEDED(pf->Load(path.c_str(), STGM_READ))) {
        WCHAR b[2048] = {}, x[2048] = {};
        out.name = stem(path);
        if (sl->GetPath(b, 2048, nullptr, 0) == S_OK) out.target = b;
        b[0] = 0;
        if (SUCCEEDED(sl->GetArguments(b, 2048))) out.args = b;
        b[0] = 0;
        if (SUCCEEDED(sl->GetWorkingDirectory(b, 2048))) { ExpandEnvironmentStringsW(b, x, 2048); out.workdir = x; }
        b[0] = 0;
        if (SUCCEEDED(sl->GetIconLocation(b, 2048, &out.iconIdx)) && b[0]) { ExpandEnvironmentStringsW(b, x, 2048); out.iconPath = x; }
        IPropertyStore* ps = nullptr;
        if (SUCCEEDED(sl->QueryInterface(IID_IPropertyStore, (void**)&ps))) { out.aumid = storeAumid(ps); ps->Release(); }
        out.exe = out.target;
        // An .ico chosen by the shortcut matters; the program's own first icon is found anyway, in better quality.
        if (!fileExists(out.iconPath) || (ieq(out.iconPath, out.target) && !out.iconIdx)) { out.iconPath.clear(); out.iconIdx = 0; }
        ok = !out.target.empty() || !out.aumid.empty();
    }
    if (pf) pf->Release();
    sl->Release();
    return ok;
}
bool pinFromFile(const wstring& path, Pin& out) {
    wstring f = lower(path);
    if (f.size() > 4 && f.substr(f.size() - 4) == L".lnk") return pinFromLnk(path, out);
    if (f.size() > 4 && f.substr(f.size() - 4) == L".exe") {
        out.exe = out.target = path;
        out.name = appName({L"", path});
        return true;
    }
    return false;
}

// ---------- Pins ----------
static Pin special(const wchar_t* name, const wstring& aumid, const wstring& exe = L"") {
    Pin p;
    p.name = name; p.aumid = aumid; p.exe = p.target = exe;
    return p;
}

// First run: start from whatever is pinned to the user's own Windows taskbar, in the same order.
static vector<Pin> defaultPins() {
    WCHAR win[MAX_PATH] = {};
    GetWindowsDirectoryW(win, MAX_PATH);
    vector<Pin> v;
    v.push_back(special(L"File Explorer", EXPLORER_ID, wstring(win) + L"\\explorer.exe"));
    v.push_back(special(L"Launchpad", L"@launchpad"));

    vector<BYTE> blob;
    DWORD n = 0;
    const wchar_t* tb = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Taskband";
    if (!RegGetValueW(HKEY_CURRENT_USER, tb, L"Favorites", RRF_RT_REG_BINARY, nullptr, nullptr, &n) && n) {
        blob.resize(n);
        if (RegGetValueW(HKEY_CURRENT_USER, tb, L"Favorites", RRF_RT_REG_BINARY, nullptr, blob.data(), &n)) blob.clear();
        else blob.resize(n);
    }
    wstring even(blob.size() / 2, 0), odd(blob.size() > 1 ? (blob.size() - 1) / 2 : 0, 0);
    if (!even.empty()) memcpy(&even[0], blob.data(), even.size() * 2);
    if (!odd.empty()) memcpy(&odd[0], blob.data() + 1, odd.size() * 2);
    even = lower(even); odd = lower(odd);

    struct Found { size_t at; Pin p; };
    vector<Found> found;
    wstring dir = knownFolder(FOLDERID_RoamingAppData) + L"\\Microsoft\\Internet Explorer\\Quick Launch\\User Pinned\\TaskBar\\";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"*.lnk").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            Pin p;
            if (!pinFromLnk(dir + fd.cFileName, p) || p.explorer()) continue;
            size_t a = even.find(lower(fd.cFileName)), b = odd.find(lower(fd.cFileName));
            found.push_back({a != wstring::npos ? a * 2 : b != wstring::npos ? b * 2 : (size_t)1 << 40, p});
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    // Pinned Store apps have no shortcut file, only an id such as Name_8wekyb3d8bbwe!App.
    std::set<wstring> seen;
    for (auto* s : {&even, &odd})
        for (size_t i = s->find(L'!'); i != wstring::npos; i = s->find(L'!', i + 1)) {
            auto idc = [](wchar_t c) { return c < 128 && (iswalnum(c) || c == L'.' || c == L'_' || c == L'-'); };
            size_t a = i, b = i + 1;
            while (a > 0 && idc((*s)[a - 1])) a--;
            while (b < s->size() && idc((*s)[b])) b++;
            wstring id = s->substr(a, b - a);
            size_t us = id.find(L'_');
            if (us == wstring::npos || us == 0 || b == i + 1 || !seen.insert(id).second) continue;
            wstring name = shellName(L"shell:AppsFolder\\" + id);
            if (!name.empty()) found.push_back({a * 2, special(name.c_str(), id)});
        }
    std::stable_sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.at < b.at; });
    bool browser = false, settings = false;
    for (auto& f : found) {
        bool dup = false;
        for (auto& p : v) dup |= p.key() == f.p.key();
        if (dup) continue;
        wstring e = lower(fileName(f.p.target));
        browser |= e == L"msedge.exe" || e == L"chrome.exe" || e == L"firefox.exe" || e == L"brave.exe" || e == L"opera.exe" || e == L"vivaldi.exe";
        settings |= ieq(f.p.aumid, SETTINGS_ID);
        v.push_back(f.p);
    }
    wstring edge = knownFolder(FOLDERID_ProgramFilesX86) + L"\\Microsoft\\Edge\\Application\\msedge.exe";
    if (!browser && fileExists(edge)) v.insert(v.begin() + 2, special(L"Microsoft Edge", L"MSEdge", edge));
    if (!settings && inAppsFolder(SETTINGS_ID)) v.push_back(special(L"Settings", SETTINGS_ID));
    return v;
}

vector<DockSlot> loadDockLayout() {
    wstring s = regGetStr(L"Pins", L"?");
    vector<DockSlot> v;
    if (s == L"?") {
        for (auto& p : defaultPins()) v.push_back({p, {}});
        saveDockLayout(v);
        return v;
    }
    size_t i = 0;
    while (i < s.size()) {
        size_t e = s.find(L'\n', i);
        if (e == wstring::npos) e = s.size();
        wstring line = s.substr(i, e - i);
        i = e + 1;
        vector<wstring> f;
        size_t a = 0;
        for (;;) {
            size_t t = line.find(L'\t', a);
            f.push_back(line.substr(a, t == wstring::npos ? t : t - a));
            if (t == wstring::npos) break;
            a = t + 1;
        }
        // Older versions skip short records, so they still see exactly the pinned launchers.
        if (f.size() == 2 && f[0] == L"@running" && !f[1].empty()) v.push_back({{}, f[1]});
        if (f.size() < 8) continue;
        Pin p;
        p.name = f[0]; p.aumid = f[1]; p.exe = f[2]; p.target = f[3]; p.args = f[4]; p.workdir = f[5]; p.iconPath = f[6];
        p.iconIdx = _wtoi(f[7].c_str());
        v.push_back({p, {}});
    }
    return v;
}
void saveDockLayout(const vector<DockSlot>& slots) {
    wstring s;
    for (auto& slot : slots) {
        if (!slot.runningKey.empty()) {
            if (slot.runningKey.find_first_of(L"\t\n") == wstring::npos) s += L"@running\t" + slot.runningKey + L"\n";
            continue;
        }
        auto& p = slot.pin;
        wstring f[7] = {p.name, p.aumid, p.exe, p.target, p.args, p.workdir, p.iconPath};
        for (auto& x : f) { for (auto& c : x) if (c == L'\t' || c == L'\n') c = L' '; s += x + L"\t"; }
        s += std::to_wstring(p.iconIdx) + L"\n";
    }
    regSetStr(L"Pins", s);
}

// ---------- Opening and switching ----------
bool launchElevatedAware(const wstring& file, const wstring& args, const wstring& dir) {
    SHELLEXECUTEINFOW si{};
    si.cbSize = sizeof si;
    si.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOZONECHECKS;
    si.lpFile = file.c_str();
    si.lpParameters = args.empty() ? nullptr : args.c_str();
    si.lpDirectory = dir.empty() ? nullptr : dir.c_str();
    si.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&si); // Windows still shows its own permission prompt when the app needs one
}
void launchPin(const Pin& p, bool) {
    if (p.aumid == L"@launchpad") { sendKeys({VK_LWIN}); return; }
    AllowSetForegroundWindow(ASFW_ANY);
    if (ieq(p.aumid, EXPLORER_ID)) { launchElevatedAware(L"explorer.exe", L"", L""); return; }
    bool store = p.aumid.find(L'!') != wstring::npos;
    bool ok = false;
    if (!store && fileExists(p.target)) ok = launchElevatedAware(p.target, p.args, p.workdir.empty() ? dirName(p.target) : p.workdir);
    if (!ok && !p.aumid.empty()) ok = launchElevatedAware(L"shell:AppsFolder\\" + p.aumid, L"", L"");
    if (!ok && !store && GetLastError() != ERROR_CANCELLED)
        MessageBoxW(gCtl, (L"\"" + p.name + L"\" could not be opened. It may have been moved or removed.").c_str(), APP_NAME, MB_ICONINFORMATION | MB_SETFOREGROUND);
}
void activateWindow(HWND h) {
    if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
    HWND pop = GetLastActivePopup(h);
    if (!pop || !IsWindowVisible(pop)) pop = h;
    if (!SetForegroundWindow(pop)) SwitchToThisWindow(pop, TRUE);
}
