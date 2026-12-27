#include "common.h"
#include <objbase.h>
#include <thread>

HINSTANCE gInst;
HWND gCtl;
std::atomic<bool> gOn{false};
bool gHotkey = false;

static UINT sTaskbarCreated;
static bool sAwake = false, sQuit = false;
static HWINEVENTHOOK sHooks[4];
static HWND sForeground = nullptr;
static wstring sWallSig;

static const int HOTKEY = 1;

void wake() { if (!sAwake) { sAwake = true; PostMessageW(gCtl, WM_NULL, 0, 0); } }

// ---------- Install, startup and removal ----------
static const wchar_t* RUN = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* APPROVED = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
static const wchar_t* UNINST = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DockBar";

static wstring selfPath() { WCHAR b[2048] = {}; GetModuleFileNameW(nullptr, b, 2048); return b; }
static wstring installDir() { return knownFolder(FOLDERID_LocalAppData) + L"\\Programs\\DockBar"; }
static wstring installExe() { return installDir() + L"\\DockBar.exe"; }

bool startsWithWindows() {
    if (RegGetValueW(HKEY_CURRENT_USER, RUN, APP_NAME, RRF_RT_REG_SZ, nullptr, nullptr, nullptr)) return false;
    BYTE b[12] = {};
    DWORD n = sizeof b; // Task Manager's Startup page records "disabled" here, as an odd first byte
    return RegGetValueW(HKEY_CURRENT_USER, APPROVED, APP_NAME, RRF_RT_REG_BINARY, nullptr, b, &n) || !(b[0] & 1);
}
void setStartWithWindows(bool on) {
    if (on) {
        wstring v = L"\"" + selfPath() + L"\" --startup";
        RegSetKeyValueW(HKEY_CURRENT_USER, RUN, APP_NAME, REG_SZ, v.c_str(), (DWORD)(v.size() + 1) * 2);
        RegDeleteKeyValueW(HKEY_CURRENT_USER, APPROVED, APP_NAME);
    } else RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN, APP_NAME);
}
static void shortcut(const wstring& lnk, const wstring& exe, const wchar_t* args, const wchar_t* tip) {
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, (void**)&sl))) return;
    sl->SetPath(exe.c_str());
    sl->SetArguments(args);
    sl->SetDescription(tip);
    IPersistFile* pf = nullptr;
    if (SUCCEEDED(sl->QueryInterface(IID_IPersistFile, (void**)&pf))) { pf->Save(lnk.c_str(), TRUE); pf->Release(); }
    sl->Release();
}
static wstring lnkOn() { return knownFolder(FOLDERID_Programs) + L"\\DockBar.lnk"; }
static wstring lnkSet() { return knownFolder(FOLDERID_Programs) + L"\\DockBar Settings.lnk"; }
static wstring lnkOff() { return knownFolder(FOLDERID_Programs) + L"\\Turn off DockBar.lnk"; }

static void tell(Cmd c) {
    if (HWND h = FindWindowW(L"DockBarController", nullptr)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        AllowSetForegroundWindow(pid);
        PostMessageW(h, WM_COMMAND_LINE, c, 0);
    }
}
static void stopRunning() {
    HWND h = FindWindowW(L"DockBarController", nullptr);
    if (!h) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
    tell(CMD_QUIT);
    if (p) { WaitForSingleObject(p, 8000); CloseHandle(p); }
}
static bool install() {
    stopRunning();
    SHCreateDirectoryExW(nullptr, installDir().c_str(), nullptr);
    wstring from = selfPath(), to = installExe();
    bool ok = false;
    for (int i = 0; i < 20 && !(ok = CopyFileW(from.c_str(), to.c_str(), FALSE)); i++) Sleep(250); // the old copy may still be closing
    if (!ok) return false;
    wstring run = L"\"" + to + L"\" --startup", un = L"\"" + to + L"\" --uninstall";
    RegSetKeyValueW(HKEY_CURRENT_USER, RUN, APP_NAME, REG_SZ, run.c_str(), (DWORD)(run.size() + 1) * 2);
    RegDeleteKeyValueW(HKEY_CURRENT_USER, APPROVED, APP_NAME);
    auto set = [](const wchar_t* n, const wstring& v) { RegSetKeyValueW(HKEY_CURRENT_USER, UNINST, n, REG_SZ, v.c_str(), (DWORD)(v.size() + 1) * 2); };
    set(L"DisplayName", APP_NAME);
    set(L"DisplayVersion", APP_VERSION);
    set(L"DisplayIcon", to);
    set(L"UninstallString", un);
    DWORD one = 1;
    RegSetKeyValueW(HKEY_CURRENT_USER, UNINST, L"NoModify", REG_DWORD, &one, 4);
    RegSetKeyValueW(HKEY_CURRENT_USER, UNINST, L"NoRepair", REG_DWORD, &one, 4);
    shortcut(lnkOn(), to, L"--on", L"Turn on the Mac-style dock and menu bar");
    shortcut(lnkSet(), to, L"--settings", L"Change how DockBar looks and works");
    shortcut(lnkOff(), to, L"--off", L"Bring back the normal Windows taskbar");
    regSet(L"Enabled", 1);
    ShellExecuteW(nullptr, nullptr, to.c_str(), L"--settings", installDir().c_str(), SW_SHOWNORMAL);
    return true;
}
static int uninstall() {
    if (MessageBoxW(nullptr, L"Remove DockBar?\n\nThe normal Windows taskbar will come back and DockBar's settings will be deleted.", APP_NAME,
                    MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND) != IDYES) return 0;
    stopRunning();
    restoreDesktop();
    RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN, APP_NAME);
    RegDeleteKeyValueW(HKEY_CURRENT_USER, APPROVED, APP_NAME);
    RegDeleteTreeW(HKEY_CURRENT_USER, UNINST);
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\DockBar");
    DeleteFileW(lnkOn().c_str());
    DeleteFileW(lnkOff().c_str());
    DeleteFileW(lnkSet().c_str());
    WIN32_FIND_DATAW fd;
    wstring icons = dataDir() + L"\\Icons";
    HANDLE f = FindFirstFileW((icons + L"\\*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((icons + L"\\" + fd.cFileName).c_str());
        while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    RemoveDirectoryW(icons.c_str());
    RemoveDirectoryW(dataDir().c_str());
    MessageBoxW(nullptr, L"DockBar has been removed.", APP_NAME, MB_ICONINFORMATION | MB_SETFOREGROUND);
    if (ieq(selfPath(), installExe())) { // a running program cannot delete itself, so a short command does it afterwards
        wstring cmd = L"cmd.exe /d /c ping -n 3 127.0.0.1 >nul & del /q \"" + installExe() + L"\" & rmdir \"" + installDir() + L"\"";
        STARTUPINFOW si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        WCHAR sys[MAX_PATH] = {};
        GetSystemDirectoryW(sys, MAX_PATH);
        if (CreateProcessW((wstring(sys) + L"\\cmd.exe").c_str(), &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, sys, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    return 0;
}

// ---------- On and off ----------
static void trayIcon(bool show) {
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof n;
    n.hWnd = gCtl;
    n.uID = 1;
    if (!show) { Shell_NotifyIconW(NIM_DELETE, &n); return; }
    n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    n.uCallbackMessage = WM_TRAY;
    n.hIcon = (HICON)LoadImageW(gInst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    lstrcpynW(n.szTip, L"DockBar is off. Click to turn it on.", 128);
    Shell_NotifyIconW(NIM_ADD, &n);
}
static void foreground(HWND h) {
    sForeground = h;
    barsForeground(h);
}
static void CALLBACK onWinEvent(HWINEVENTHOOK, DWORD ev, HWND h, LONG obj, LONG child, DWORD, DWORD) {
    if (obj != OBJID_WINDOW || child != CHILDID_SELF || !h) return;
    if (ev == EVENT_OBJECT_SHOW) {
        wstring c = className(h);
        if (c == L"Shell_TrayWnd" || c == L"Shell_SecondaryTrayWnd") { taskbarEnforce(); return; }
        if (c == L"#32768") trayMenuSeen(h);
    }
    if (ev != EVENT_OBJECT_DESTROY && GetAncestor(h, GA_ROOT) != h) return;
    if (ev == EVENT_SYSTEM_FOREGROUND) { foreground(h); titlebarsSync(); }
    else titlebarSeen(h);
    if (ev == EVENT_SYSTEM_FOREGROUND || ev == EVENT_OBJECT_SHOW || ev == EVENT_OBJECT_UNCLOAKED) flyoutSeen(h);
    SetTimer(gCtl, T_REFRESH, 90, nullptr);
}
void rebuild() {
    if (!gOn) return;
    sWallSig = wallpaperSignature();
    barsDestroy();
    barsForeground(GetForegroundWindow());
    barsCreate();
    dockLayout();
}
static void checkTrash() {
    static bool busy = false;
    if (busy) return;
    busy = true;
    std::thread([] {
        SHQUERYRBINFO q{};
        q.cbSize = sizeof q;
        bool full = SUCCEEDED(SHQueryRecycleBinW(nullptr, &q)) && q.i64NumItems > 0;
        busy = false;
        PostMessageW(gCtl, WM_TRASH_STATE, full, 0);
    }).detach();
}
static void checkFullscreen() {
    HWND h = GetForegroundWindow();
    HMONITOR fs = nullptr;
    if (h && IsWindowVisible(h) && !IsIconic(h) && !isDesktopWindow(h)) {
        wstring c = className(h);
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        // Start, Search, Task View and the window switcher can also cover the screen; they are not full-screen apps.
        bool shell = c == L"Windows.UI.Core.CoreWindow" || !c.compare(0, 4, L"Xaml") || c == L"MultitaskingViewFrame" ||
                     c == L"ForegroundStaging" || pid == GetCurrentProcessId();
        RECT r;
        HMONITOR m = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
        RECT mr = monInfo(m).rcMonitor;
        if (!shell && GetWindowRect(h, &r) && r.left <= mr.left && r.top <= mr.top && r.right >= mr.right && r.bottom >= mr.bottom) fs = m;
    }
    barsHideFor(fs);
    dockSetHidden(taskbarPeeking() || (fs && fs == dockMonitor()));
}

void toggleMacKeys() {
    bool on = !macKeysOn();
    if (!on) macKeysStop();
    else if (gOn && !macKeysStart()) {
        MessageBoxW(nullptr, L"Windows did not let DockBar read the keyboard, so the Mac shortcuts stay off.", APP_NAME, MB_ICONWARNING | MB_SETFOREGROUND);
        return;
    }
    regSet(L"MacKeys", on);
    settingsRefresh();
}

void turnOn() {
    if (gOn) return;
    gOn = true;
    regSet(L"Enabled", 1);
    trayIcon(false);
    watchdogStart();      // first, so nothing is hidden without a safety net
    taskbarHide();
    cursorStart();
    foreground(GetForegroundWindow());
    barsCreate();
    dockCreate();
    trayStart();
    sWallSig = wallpaperSignature();
    const DWORD ev[4][2] = {{EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND}, {EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND},
                            {EVENT_OBJECT_DESTROY, EVENT_OBJECT_HIDE}, {EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED}};
    for (int i = 0; i < 4; i++) sHooks[i] = SetWinEventHook(ev[i][0], ev[i][1], nullptr, onWinEvent, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    titlebarsApply();
    SetTimer(gCtl, T_SLOW, 1000, nullptr);
    SetTimer(gCtl, T_FAST, 100, nullptr);
    checkTrash();
    if (regGet(L"MacKeys", 0)) macKeysStart();
    settingsRefresh();
}
static void tearDown() {
    if (!gOn) return;
    gOn = false;
    macKeysStop();
    titlebarsApply();
    for (auto& h : sHooks) { if (h) UnhookWinEvent(h); h = nullptr; }
    for (int t : {T_REFRESH, T_SLOW, T_FAST, T_REBUILD, T_WALL}) KillTimer(gCtl, t);
    closeSpotlight();
    closeMenu();
    trayStop();
    dockDestroy();
    barsDestroy();
    restoreDesktop(true);
}
void turnOff() {
    if (!gOn) return;
    regSet(L"Enabled", 0);
    tearDown();
    trayIcon(true);
    settingsRefresh();
}
void quitApp() {
    tearDown();
    trayIcon(false);
    sQuit = true;
    PostQuitMessage(0);
}

// ---------- Hidden controller window ----------
static LRESULT CALLBACK ctlProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == sTaskbarCreated && m) { // Explorer restarted, so everything it knew about us is gone
        if (gOn) { trayPoll(); taskbarHide(); SetTimer(h, T_REBUILD, 800, nullptr); }
        else trayIcon(true);
        return 0;
    }
    switch (m) {
    case WM_TIMER:
        switch (w) {
        case T_REFRESH:
            KillTimer(h, T_REFRESH);
            dockRefreshApps();
            foreground(GetForegroundWindow());
            break;
        case T_SLOW: {
            static int n = 0;
            n++;
            barsStatus();
            if (n % 5 == 0) { checkTrash(); watchdogStart(); barsCheckWorkArea(); dockRefreshApps(); }
            trayTidy();
            if (n % 20 == 0 && wallpaperSignature() != sWallSig) rebuild();
            break;
        }
        case T_FAST: {
            HWND f = GetForegroundWindow();
            if (f != sForeground) { foreground(f); dockRefreshApps(); } // in case Windows sent no event
            if (!isCloaked(f)) flyoutSeen(f); // the first time Notifications opens, every event comes before it has a size
            dockPoll();
            taskbarEnforce();
            trayPoll();
            checkFullscreen();
            titlebarsSync();
            break;
        }
        case T_REBUILD: KillTimer(h, T_REBUILD); rebuild(); break;
        case T_WALL: KillTimer(h, T_WALL); rebuild(); break;
        case T_TRAY: KillTimer(h, T_TRAY); barsTray(); break;
        case T_MENU: menuPoll(); break;
        }
        return 0;
    case WM_SPOTLIGHT: if (gOn && macKeysOn()) toggleSpotlight(); return 0;
    case WM_ICON_READY: iconArrived((IconResult*)l); dockInvalidate(); settingsRefresh(); spotlightRefresh(); return 0;
    case WM_UPDATE_READY: {
        std::unique_ptr<UpdateResult> result((UpdateResult*)l);
        settingsUpdateReady(std::move(*result));
        return 0;
    }
    case WM_FILE_PICKED: {
        std::unique_ptr<FilePick> p((FilePick*)l);
        if (p->path.empty()) return 0;
        if (p->kind == PickKind::Icon) setCustomIcon(p->key, p->path);
        else importCursor(p->path);
        return 0;
    }
    case WM_TRASH_STATE: dockTrash(w != 0); return 0;
    case WM_DISPLAYCHANGE: SetTimer(h, T_REBUILD, 500, nullptr); return 0;
    case WM_DPICHANGED: SetTimer(h, T_REBUILD, 500, nullptr); return 0;
    case WM_SETTINGCHANGE:
        if (w == SPI_SETDESKWALLPAPER || (l && !lstrcmpiW((LPCWSTR)l, L"ImmersiveColorSet"))) { SetTimer(h, T_WALL, 700, nullptr); settingsRefresh(); }
        return 0;
    case WM_TIMECHANGE: if (gOn) barsStatus(); return 0;
    case WM_POWERBROADCAST: if (gOn) barsStatus(); return TRUE;
    case WM_HOTKEY: gOn ? turnOff() : turnOn(); return 0;
    case WM_COMMAND_LINE:
        if (w == CMD_SETTINGS || (w == CMD_ON && gOn)) showSettings(); // opening DockBar again shows its window
        else if (w == CMD_ON) turnOn();
        else if (w == CMD_OFF) turnOff();
        else if (w == CMD_TOGGLE) gOn ? turnOff() : turnOn();
        else if (w == CMD_QUIT) quitApp();
        return 0;
    case WM_TRAY:
        if (l == WM_LBUTTONUP) turnOn();
        else if (l == WM_RBUTTONUP) {
            POINT p;
            GetCursorPos(&p);
            MenuItem a, b, c, d;
            a.text = L"Turn On DockBar"; a.fn = turnOn;
            b.text = L"Start with Windows"; b.checked = startsWithWindows(); b.fn = [] { setStartWithWindows(!startsWithWindows()); };
            c.text = L"Quit DockBar"; c.fn = quitApp;
            d.text = L"DockBar Settings\u2026"; d.fn = showSettings;
            openMenu({a, d, b, menuSep(), c}, p, MENU_ABOVE);
        }
        return 0;
    case WM_QUERYENDSESSION: return TRUE;
    case WM_ENDSESSION: if (w) tearDown(); return 0; // keeps "Enabled", so it comes back on next sign-in
    case WM_CLOSE: quitApp(); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static LONG WINAPI onCrash(EXCEPTION_POINTERS*) {
    restoreDesktop();
    return EXCEPTION_EXECUTE_HANDLER;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int) {
    gInst = inst;
    wstring c = cmd ? cmd : L"";
    auto has = [&](const wchar_t* f) { return c.find(f) != wstring::npos; };
    if (has(L"--watchdog")) return watchdogMain((DWORD)_wtoi(c.c_str() + c.find(L"--watchdog") + 10));
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (has(L"--uninstall")) return uninstall();

    bool portable = has(L"--portable");
    if (!portable && !ieq(selfPath(), installExe())) {
        if (has(L"--install") || MessageBoxW(nullptr,
                L"DockBar puts a Mac-style dock at the bottom of the screen and a Mac-style menu bar at the top.\n\n"
                L"\u2022  It starts with Windows.\n"
                L"\u2022  The normal taskbar is hidden while DockBar is on.\n"
                L"\u2022  To turn it off and get the taskbar back, press Ctrl+Alt+F12.\n\n"
                L"Install it now?", L"Install DockBar", MB_OKCANCEL | MB_ICONINFORMATION | MB_SETFOREGROUND) == IDOK) {
            if (!install()) MessageBoxW(nullptr, L"DockBar could not be copied into place. Close any running copy and try again.", APP_NAME, MB_ICONERROR);
        }
        return 0;
    }

    CreateMutexW(nullptr, TRUE, L"Local\\DockBarRunning");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        tell(has(L"--off") ? CMD_OFF : has(L"--toggle") ? CMD_TOGGLE : has(L"--quit") ? CMD_QUIT : has(L"--settings") ? CMD_SETTINGS : CMD_ON);
        return 0;
    }
    if (has(L"--off") || has(L"--quit")) { // nothing is running: restore any outstanding desktop changes
        regSet(L"Enabled", 0);
        restoreDesktop(true);
        return 0;
    }

    ULONG_PTR tok;
    G::GdiplusStartupInput gi;
    G::GdiplusStartup(&tok, &gi, nullptr);
    initFonts();
    loadPrefs();
    SetUnhandledExceptionFilter(onCrash);
    sTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSW wc{};
    wc.lpfnWndProc = ctlProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"DockBarController";
    RegisterClassW(&wc);
    gCtl = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, APP_NAME, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    gHotkey = RegisterHotKey(gCtl, HOTKEY, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_F12);
    initIcons();

    // At sign-in DockBar can start before Explorer has made its taskbar.
    for (int i = 0; i < 60 && has(L"--startup") && !FindWindowW(L"Shell_TrayWnd", nullptr); i++) Sleep(250);
    if ((has(L"--startup") || has(L"--settings")) && !regGet(L"Enabled", 1)) {
        restoreDesktop();
        trayIcon(true);
    } else turnOn();
    if (has(L"--settings")) showSettings();

    double last = nowSec();
    MSG msg;
    while (!sQuit) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { sQuit = true; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (sQuit) break;
        if (sAwake) {
            double t = nowSec(), dt = min(t - last, .05);
            last = t;
            sAwake = false;
            if (dockTick(dt)) sAwake = true;
            if (sAwake) {
                // Let the compositor pace high-refresh displays. Throttle only if no compositor is waiting.
                if (FAILED(DwmFlush()) || nowSec() - t < .001) Sleep(8);
            }
        } else {
            WaitMessage();
            last = nowSec();
        }
    }
    G::GdiplusShutdown(tok);
    ExitProcess(0);
}
