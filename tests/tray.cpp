// Checks the menu bar's handling of other programs' icons, without touching the real desktop: everything runs on a
// private, invisible desktop with a stand-in for Explorer, and the registry is redirected to a throwaway key.
#include "controller.h"
#include <shlwapi.h>
#include <cstdio>

static const wchar_t* DESK = L"DockBarTest";
static const wchar_t* HIVE = L"Software\\DockBarTest";
enum { ASK_EVENT = WM_APP + 100, ASK_RESULT, DO_MODIFY, DO_DELETE, ASK_TASKBAR, ASK_RECT, ASK_COUNT, ICON_MSG = WM_APP + 5 };
static int sFailed = 0;
static wstring sShots;

static void check(bool ok, const char* what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); if (!ok) sFailed++; }
static void pump(int ms) {
    DWORD end = GetTickCount() + ms;
    MSG m;
    while ((int)(end - GetTickCount()) > 0) {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    }
}
static int loop() { MSG m; while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m); return 0; }
static HWND window(const wchar_t* cls, WNDPROC p, const wchar_t* title) {
    WNDCLASSW w{};
    w.lpfnWndProc = p; w.hInstance = gInst; w.lpszClassName = cls;
    RegisterClassW(&w);
    return CreateWindowExW(WS_EX_TOOLWINDOW, cls, title, WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, gInst, nullptr);
}

// ---------- Stand-in for Explorer ----------
static const RECT TASKBAR = {0, 1000, 1920, 1048};
static vector<std::pair<DWORD, DWORD>> sHeld;
static LRESULT CALLBACK explorerProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == ASK_COUNT) return sHeld.size();
    if (m != WM_COPYDATA) return DefWindowProcW(h, m, w, l);
    auto* c = (COPYDATASTRUCT*)l;
    auto* d = (DWORD*)c->lpData;
    if (c->dwData == 1) {
        std::pair<DWORD, DWORD> k{d[3], d[4]};
        auto at = std::find(sHeld.begin(), sHeld.end(), k);
        bool has = at != sHeld.end();
        if (d[1] == NIM_ADD) { if (has) return FALSE; sHeld.push_back(k); return TRUE; }
        if (d[1] == NIM_DELETE && has) sHeld.erase(at);
        return has;
    }
    if (c->dwData == 0 && c->cbData == 64 && d[10] == ABM_GETTASKBARPOS) {
        HANDLE sh;
        memcpy(&sh, d + 12, sizeof sh);
        auto* out = (DWORD*)SHLockShared(sh, d[14]);
        if (!out) return FALSE;
        out[3] = ABE_BOTTOM;
        memcpy(out + 4, &TASKBAR, sizeof TASKBAR);
        SHUnlockShared(out);
        return TRUE;
    }
    return 0;
}

// ---------- Sample program ----------
static vector<WPARAM> sEvents, sWide;
static LRESULT sAdded = -1;
static wstring sTip;
static int sKind = 0;
static HICON drawn(int kind) { // 0 = colour, 1 = flat white, as many Windows 11 icons are
    Surface s;
    s.ensure(32, 32);
    {
        auto g = s.gfx();
        G::SolidBrush b(kind == 1 ? G::Color(255, 255, 255, 255) : G::Color(255, 20, 120, 220));
        g->FillEllipse(&b, 3, 3, 26, 26);
        if (!kind) { G::SolidBrush y(G::Color(255, 255, 200, 40)); g->FillEllipse(&y, 10, 10, 12, 12); }
    }
    for (int i = 0; i < 32 * 32 * 4; i += 4) // icons keep their colour at soft edges, drawings here do not
        if (int a = s.bits[i + 3]) for (int c = 0; c < 3; c++) s.bits[i + c] = (BYTE)min(255, s.bits[i + c] * 255 / a);
    ICONINFO ii{TRUE, 0, 0, CreateBitmap(32, 32, 1, 1, nullptr), s.bmp};
    SelectObject(s.dc, s.old);
    return CreateIconIndirect(&ii);
}
static NOTIFYICONDATAW nid(HWND h) {
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof n;
    n.hWnd = h;
    n.uID = 7;
    n.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    n.uCallbackMessage = ICON_MSG;
    static HICON ic = drawn(sKind);
    n.hIcon = ic;
    lstrcpynW(n.szTip, sTip.c_str(), 128);
    return n;
}
static LRESULT CALLBACK sampleProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    static UINT created = RegisterWindowMessageW(L"TaskbarCreated");
    auto add = [&] {
        NOTIFYICONDATAW n = nid(h);
        sAdded = Shell_NotifyIconW(NIM_ADD, &n);
        n.uVersion = NOTIFYICON_VERSION_4;
        if (sKind == 1) Shell_NotifyIconW(NIM_SETVERSION, &n);
    };
    if (m == WM_CREATE || m == created) { add(); return 0; }
    switch (m) {
    case ICON_MSG:
        sEvents.push_back(l);
        sWide.push_back(w);
        if (LOWORD(l) == WM_CONTEXTMENU) {
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, 1, L"&Open Sample");
            AppendMenuW(menu, MF_CHECKED, 2, L"Start with Windows");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_GRAYED, 3, L"Save && Close\tCtrl+S");
            TrackPopupMenuEx(menu, TPM_RETURNCMD, GET_X_LPARAM(w), GET_Y_LPARAM(w), h, nullptr);
            DestroyMenu(menu);
        }
        return 0;
    case ASK_EVENT: return w < sEvents.size() ? (l ? sWide[w] : sEvents[w]) : -1;
    case ASK_RESULT: return sAdded;
    case DO_MODIFY: { sTip = L"Second text"; NOTIFYICONDATAW n = nid(h); return Shell_NotifyIconW(NIM_MODIFY, &n); }
    case DO_DELETE: { NOTIFYICONDATAW n = nid(h); return Shell_NotifyIconW(NIM_DELETE, &n); }
    case ASK_TASKBAR: { APPBARDATA a{}; a.cbSize = sizeof a; SHAppBarMessage(ABM_GETTASKBARPOS, &a); return a.uEdge == ABE_BOTTOM && EqualRect(&a.rc, &TASKBAR); }
    case ASK_RECT: {
        NOTIFYICONIDENTIFIER id{};
        id.cbSize = sizeof id; id.hWnd = h; id.uID = 7;
        RECT r{};
        return SUCCEEDED(Shell_NotifyIconGetRect(&id, &r)) ? MAKELONG(r.left, r.bottom) : -1;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

// ---------- Pictures: every drawn window is also saved ----------
static const wchar_t* sName = nullptr;
extern "C" void __real__ZN7Surface7presentEP6HWND__ii(Surface*, HWND, int, int);
extern "C" void __wrap__ZN7Surface7presentEP6HWND__ii(Surface* s, HWND h, int x, int y) {
    __real__ZN7Surface7presentEP6HWND__ii(s, h, x, y);
    WCHAR c[64] = {};
    GetClassNameW(h, c, 64);
    if (sShots.empty() || !sName) return;
    CLSID png;
    CLSIDFromString(L"{557CF406-1A04-11D3-9A73-0000F81EF32E}", &png);
    GdiFlush();
    G::Bitmap b(s->w, s->h, s->w * 4, PixelFormat32bppPARGB, s->bits);
    b.Save((sShots + L"\\" + sName + L"-" + c + L".png").c_str(), &png, nullptr);
}

// ---------- The test ----------
static LRESULT CALLBACK ctlProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER && w == T_TRAY) { KillTimer(h, T_TRAY); barsTray(); return 0; }
    if (m == WM_ICON_READY) { iconArrived((IconResult*)l); return 0; }
    return DefWindowProcW(h, m, w, l);
}
static HANDLE start(wstring cmd) {
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return nullptr;
    CloseHandle(pi.hThread);
    WaitForInputIdle(pi.hProcess, 3000);
    return pi.hProcess;
}
static HWND waitFor(const wchar_t* cls, const wchar_t* title) {
    HWND h = nullptr;
    for (int i = 0; i < 100 && !(h = FindWindowW(cls, title)); i++) pump(50);
    return h;
}
static LRESULT ask(HWND h, UINT m, WPARAM w = 0, LPARAM l = 0) { // keeps answering messages meanwhile
    DWORD_PTR r = 0;
    SendMessageTimeoutW(h, m, w, l, SMTO_NORMAL, 5000, &r);
    return (LRESULT)r;
}
static const TrayIcon* named(const vector<TrayIcon>& v, const wchar_t* text) {
    for (auto& t : v) if (t.label() == text) return &t;
    return nullptr;
}
static int rowOf(const wchar_t* text) { auto v = trayIcons(); for (size_t i = 0; i < v.size(); i++) if (v[i].label() == text) return (int)i; return -1; }
static HWND primaryBar() {
    for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"DockBarMenuBar", nullptr));)
        if (MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST) == primaryMonitor()) return h;
    return FindWindowW(L"DockBarMenuBar", nullptr);
}
static int run() {
    gCtl = window(L"TestController", ctlProc, L"");
    wstring me(1024, 0);
    me.resize(GetModuleFileNameW(nullptr, &me[0], 1024));
    vector<HANDLE> kids;
    auto role = [&](const wchar_t* r) { kids.push_back(start(L"\"" + me + L"\" " + r)); return kids.back(); };
    role(L"--explorer");
    HWND real = waitFor(L"Shell_TrayWnd", nullptr);
    HANDLE blue = role(L"--sample 0 \"Blue sample\"");
    role(L"--sample 1 \"White sample\"");
    vector<wstring> ahk;
    int copy = 0;
    for (auto exe : {L"AutoHotkey64.exe", L"AutoHotkey64.exe", L"AutoHotkey32.exe"}) { // two scripts share one program
        wstring p = wstring(L"C:\\Program Files\\AutoHotkey\\v2\\") + exe;
        if (!fileExists(p)) { printf("skip  %ls is not installed\n", exe); continue; }
        wstring script = dirName(me) + L"\\" + stem(exe) + (copy++ ? L" extra.ahk" : L".ahk");
        if (FILE* f = _wfopen(script.c_str(), L"w")) { fputs("#Requires AutoHotkey v2.0\nPersistent\n", f); fclose(f); }
        kids.push_back(start(L"\"" + p + L"\" \"" + script + L"\""));
        ahk.push_back(fileName(script));
    }
    HWND hBlue = waitFor(L"Sample", L"Blue sample"), hWhite = waitFor(L"Sample", L"White sample");
    pump(800);
    check(real && hBlue && hWhite, "stand-in Explorer and sample programs are running");
    LRESULT before = ask(real, ASK_COUNT);

    initFonts();
    gOn = true;
    barsCreate();
    HWND bar = primaryBar();
    RECT br;
    GetWindowRect(bar, &br);
    trayStart();
    sName = L"2-bar";
    pump(1500);
    trayPoll();

    check(FindWindowW(L"Shell_TrayWnd", nullptr) != real && explorerTray() == real, "DockBar listens in front of Explorer and still finds the real taskbar");

    // Explorer's taskbar can come back in front just as programs answer DockBar's start. Then only Explorer hears them.
    ask(hBlue, DO_DELETE);
    SetWindowPos(real, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    ask(hBlue, RegisterWindowMessageW(L"TaskbarCreated"));
    bool unheard = !named(trayIcons(), L"Blue sample");
    trayPoll();
    pump(100);
    trayPoll();
    pump(500);
    check(unheard && named(trayIcons(), L"Blue sample"), "an icon that only Explorer heard about is asked for again");
    auto all = trayIcons();
    check(named(all, L"Blue sample") && named(all, L"White sample"), "icons added before DockBar started are listed");
    for (auto& a : ahk) check(named(all, a.c_str()), ("AutoHotkey script is listed: " + std::string(a.begin(), a.end())).c_str());
    check(ask(hBlue, ASK_RESULT) == 1 && ask(hWhite, ASK_RESULT) == 1, "a program adding its icon again is told it worked");
    check(ask(real, ASK_COUNT) == before, "Explorer keeps every icon, with no duplicates");
    check(ask(hBlue, ASK_TASKBAR), "another program can still ask where the taskbar is");
    auto *b0 = named(all, L"Blue sample"), *w0 = named(all, L"White sample");
    check(b0 && w0 && !b0->image.mono && w0->image.mono, "only the flat white icon follows the text colour");

    // Open the list the way a user does.
    LRESULT spot = ask(hBlue, ASK_RECT);
    int ax = LOWORD(spot) - br.left + 6;
    check(spot != -1 && HIWORD(spot) == br.bottom, "a program asking where its icon is gets the arrow in the menu bar");
    auto toBar = [&](UINT m, int x) { SendMessageW(bar, m, 0, MAKELPARAM(x, 8)); };
    sName = L"3-list";
    toBar(WM_LBUTTONDOWN, ax);
    toBar(WM_LBUTTONUP, ax);
    HWND menu = FindWindowW(L"DockBarMenu", nullptr);
    check(menu && menuOpen(), "clicking the arrow opens the list");
    float s = dpiScale(MonitorFromWindow(menu, MONITOR_DEFAULTTONEAREST));
    auto toRow = [&](UINT m, const wchar_t* text) { SendMessageW(menu, m, 0, MAKELPARAM((int)(60 * s), (int)((21 + 28 * (rowOf(text) + .5f)) * s))); };
    sName = L"4-hover";
    toRow(WM_MOUSEMOVE, L"Blue sample");
    toRow(WM_LBUTTONUP, L"Blue sample");
    toRow(WM_LBUTTONUP, L"Blue sample");
    pump(200);
    check(ask(hBlue, ASK_EVENT, 0) == WM_LBUTTONDOWN && ask(hBlue, ASK_EVENT, 1) == WM_LBUTTONUP && ask(hBlue, ASK_EVENT, 0, 1) == 7, "a left click reaches the program");
    check(ask(hBlue, ASK_EVENT, 2) == WM_LBUTTONDBLCLK && ask(hBlue, ASK_EVENT, 3) == WM_LBUTTONUP && menuOpen(), "a second click arrives as a double click");
    DWORD zero = 0;
    RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme", REG_DWORD, &zero, 4);
    sName = L"5-changed";
    ask(hBlue, DO_MODIFY);
    pump(200);
    check(rowOf(L"Second text") >= 0 && rowOf(L"Blue sample") < 0 && menuOpen(), "new text shows while the list is open");
    auto checkPopup = [&] {
        HWND popup = FindWindowW(L"#32768", nullptr);
        if (popup) trayMenuSeen(popup); // normally called by the controller's window-show hook
        HWND skin = FindWindowW(L"DockBarTrayMenu", nullptr);
        check(IsWindowVisible(popup) && IsWindowVisible(skin) && (GetWindowLongPtrW(skin, GWL_EXSTYLE) & WS_EX_TRANSPARENT),
              "the tray app keeps its native menu under a click-through DockBar menu");
        ask(hWhite, WM_CANCELMODE);
        pump(50);
        menuPoll();
        check(!IsWindowVisible(popup) && !IsWindow(skin), "the DockBar menu disappears with the app's popup");
    };
    toRow(WM_RBUTTONUP, L"White sample");
    pump(200);
    check(!menuOpen(), "a right click closes the list");
    check((ask(hWhite, ASK_EVENT, 0) & 0xFFFF) == WM_RBUTTONDOWN && (ask(hWhite, ASK_EVENT, 2) & 0xFFFF) == WM_CONTEXTMENU && HIWORD(ask(hWhite, ASK_EVENT, 2)) == 7,
          "a right click reaches a version 4 program in its own format");
    checkPopup();
    if (!ahk.empty()) {
        toBar(WM_LBUTTONDOWN, ax);
        menu = FindWindowW(L"DockBarMenu", nullptr);
        toRow(WM_MOUSEMOVE, ahk[0].c_str());
        toRow(WM_RBUTTONUP, ahk[0].c_str());
        pump(800);
        HWND pop = FindWindowW(L"#32768", nullptr);
        DWORD pid = 0;
        GetWindowThreadProcessId(pop, &pid);
        check(pop && pid == GetProcessId(kids[3]), "right-clicking the AutoHotkey icon opens AutoHotkey's own menu");
        SendMessageTimeoutW(FindWindowW(L"AutoHotkey", nullptr), WM_CANCELMODE, 0, 0, SMTO_ABORTIFHUNG, 1000, nullptr);
    }

    // The user's choice in Windows Settings puts an icon in the bar itself.
    const wchar_t* k = L"Control Panel\\NotifyIconSettings\\1";
    DWORD one = 1, seven = 7;
    RegSetKeyValueW(HKEY_CURRENT_USER, k, L"IsPromoted", REG_DWORD, &one, 4);
    RegSetKeyValueW(HKEY_CURRENT_USER, k, L"UID", REG_DWORD, &seven, 4);
    RegSetKeyValueW(HKEY_CURRENT_USER, k, L"ExecutablePath", REG_SZ, me.c_str(), (DWORD)(me.size() + 1) * 2);
    sName = L"6-kept";
    trayTidy();
    pump(200);
    check(trayIcons(true).size() == 2 && trayIcons().size() == ahk.size() + 2, "icons kept on the taskbar in Windows start out pinned");
    trayTidy();
    RegSetKeyValueW(HKEY_CURRENT_USER, k, L"IsPromoted", REG_DWORD, &zero, 4);
    trayTidy();
    check(trayIcons(true).empty() && hasTrayIcons(), "changing a Windows pin leaves the other icons behind the arrow");
    RegSetKeyValueW(HKEY_CURRENT_USER, k, L"IsPromoted", REG_DWORD, &one, 4);
    trayTidy();
    pump(100);
    check(trayIcons(true).size() == 2, "further changes to Windows pins still reach the bar");
    LRESULT at = ask(hWhite, ASK_RECT);
    toBar(WM_RBUTTONUP, LOWORD(at) - br.left + 6);
    pump(100);
    check((ask(hWhite, ASK_EVENT, 5) & 0xFFFF) == WM_CONTEXTMENU, "an icon in the bar takes clicks too");
    checkPopup();

    // Pinning from the list.
    auto pinRow = [&](const wchar_t* text) {
        RECT mr;
        GetWindowRect(menu, &mr);
        LPARAM at = MAKELPARAM(mr.right - mr.left - (int)(36 * s), (int)((21 + 28 * (rowOf(text) + .5f)) * s));
        SendMessageW(menu, WM_MOUSEMOVE, 0, at);
        SendMessageW(menu, WM_LBUTTONUP, 0, at);
        pump(100);
    };
    auto pinned = [](const wchar_t* text) { return named(trayIcons(true), text) != nullptr; };
    sName = L"7-pins";
    int left = LOWORD(ask(hWhite, ASK_RECT)) - br.left; // the arrow is left of the pinned icons, whose order can vary
    for (int back : {14, 44}) if (!menuOpen()) toBar(WM_LBUTTONDOWN, left - (int)(back * s));
    menu = FindWindowW(L"DockBarMenu", nullptr);
    check(menu != nullptr, "the list still opens with icons in the bar");
    LRESULT quiet = ask(hWhite, ASK_EVENT, 6);
    for (auto& a : ahk) pinRow(a.c_str()); // the first two scripts run in the same program
    check(menuOpen() && trayIcons(true).size() == ahk.size() + 2, "several icons can be pinned without the list closing");
    if (ahk.size() > 1) {
        pinRow(ahk[1].c_str());
        check(pinned(ahk[0].c_str()) && !pinned(ahk[1].c_str()), "each AutoHotkey script has its own pin");
    }
    pinRow(L"White sample");
    check(!pinned(L"White sample") && ask(hWhite, ASK_EVENT, 6) == quiet, "unpinning wins over Windows, and the click does not reach the program");
    closeMenu();
    trayStop();
    trayStart();
    pump(1000);
    check(!pinned(L"White sample") && (ahk.empty() || pinned(ahk[0].c_str())) && trayIcons().size() == ahk.size() + 2, "pins are remembered after a restart");

    size_t still = trayIcons(true).size();
    ask(hWhite, DO_DELETE);
    TerminateProcess(blue, 0);
    WaitForSingleObject(blue, 2000);
    trayTidy();
    check(trayIcons().size() == ahk.size() && trayIcons(true).size() == still, "removed icons and icons of ended programs disappear");

    trayStop();
    check(FindWindowW(L"Shell_TrayWnd", nullptr) == real && !hasTrayIcons(), "turning off hands everything back to Explorer");
    check(ask(real, ASK_COUNT) == before - 1, "Explorer's own list is still right afterwards"); // the ended program is Explorer's to tidy
    barsDestroy();
    for (HANDLE h : kids) if (h) TerminateProcess(h, 0);
    return sFailed;
}

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    gInst = GetModuleHandleW(nullptr);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    wstring role = argc > 1 ? argv[1] : L"";
    ULONG_PTR tok;
    G::GdiplusStartupInput gi;
    G::GdiplusStartup(&tok, &gi, nullptr);
    if (role == L"--explorer") {
        HWND h = window(L"Shell_TrayWnd", explorerProc, L"");
        SetWindowPos(h, HWND_TOPMOST, TASKBAR.left, TASKBAR.top, TASKBAR.right, TASKBAR.bottom - TASKBAR.top, SWP_NOACTIVATE);
        return loop();
    }
    if (role == L"--sample") {
        sKind = _wtoi(argv[2]);
        sTip = argv[3];
        window(L"Sample", sampleProc, argv[3]);
        return loop();
    }
    if (role == L"--inside") {
        if (argc > 2) sShots = argv[2];
        HKEY hive;
        RegCreateKeyExW(HKEY_CURRENT_USER, HIVE, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &hive, nullptr);
        RegOverridePredefKey(HKEY_CURRENT_USER, hive);
        int bad = run();
        RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
        RegCloseKey(hive);
        RegDeleteTreeW(HKEY_CURRENT_USER, HIVE);
        printf(bad ? "%d failed\n" : "all passed\n", bad);
        fflush(stdout);
        TerminateProcess(GetCurrentProcess(), bad);
    }
    // First start: make the private desktop and run there. The job ends every helper with us.
    HDESK d = CreateDesktopW(DESK, nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li);
    WCHAR me[1024];
    GetModuleFileNameW(nullptr, me, 1024);
    wstring cmd = L"\"" + wstring(me) + L"\" --inside" + (argc > 1 ? L" \"" + role + L"\"" : L"");
    STARTUPINFOW si{};
    si.cb = sizeof si;
    si.lpDesktop = (LPWSTR)DESK;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = si.hStdError = GetStdHandle(STD_OUTPUT_HANDLE);
    SetHandleInformation(si.hStdOutput, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, TRUE, CREATE_SUSPENDED, nullptr, nullptr, &si, &pi)) return 100;
    AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    DWORD code = 101;
    if (WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0) GetExitCodeProcess(pi.hProcess, &code);
    else puts("FAIL  timed out");
    CloseHandle(job);
    CloseDesktop(d);
    return (int)code;
}
