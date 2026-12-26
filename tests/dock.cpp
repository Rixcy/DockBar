// Drive the dock window on a private desktop with sample apps and an isolated Pins value.
#include "controller.h"
#include <cstdio>

static DWORD pointerPos;
static BOOL sampleCursor(POINT* p) { *p = {GET_X_LPARAM(pointerPos), GET_Y_LPARAM(pointerPos)}; return TRUE; }
static double sampleTime;
static double sampleNow() { return sampleTime ? sampleTime : nowSec(); }
static vector<HWND> windows;
static vector<HWND> sampleWindows() { return windows; }
static Ident sampleId(HWND h) { return {L"", h == (HWND)1 ? L"Orc.exe" : h == (HWND)2 ? L"Mail.exe" : L"Notes.exe"}; }
static vector<MenuItem> menu;
static void captureMenu(vector<MenuItem> items, POINT, MenuPlace, std::function<void()> close) {
    menu = std::move(items);
    close();
}
static wstring opened, arguments;
static void captureOpen(const wchar_t* uri, const wchar_t* args = L"") { opened = uri; arguments = args; }
#define GetMessagePos() pointerPos
#define GetCursorPos sampleCursor
#define nowSec sampleNow
#define appWindows sampleWindows
#define identOf sampleId
#define openMenu captureMenu
#define openUri captureOpen
#include "../src/dock.cpp"
#undef openUri
#undef openMenu
#undef identOf
#undef appWindows
#undef nowSec
#undef GetMessagePos
#undef GetCursorPos
#include "../src/icons.cpp"

// Observe the requests without starting a system-wide Peek during the test.
static HWND peekTarget;
static int peekCalls;
static bool rejectPeek;
static HRESULT WINAPI samplePeek(BOOL on, HWND target, HWND panel, UINT, UINT_PTR) {
    peekCalls++;
    if (panel != previewWindow() || (on && rejectPeek)) return E_FAIL;
    peekTarget = on ? target : nullptr;
    return S_OK;
}
#define GetProcAddress(module, name) samplePeek
#include "../src/previews.cpp"
#undef GetProcAddress

static int failures;
static void check(bool ok, const char* what) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

static char label(const Item& i) {
    if (i.kind == K_DIVIDER) return '|';
    if (i.kind == K_TRASH) return '#';
    if (i.kind == K_SEP) return '/';
    return i.launchpad() ? 'L' : (char)i.pin.name.front();
}
static void expect(const char* wanted, const char* what) {
    std::string actual;
    for (auto& i : D.items) if (!i->dying) actual += label(*i);
    check(actual == wanted, what);
    if (actual != wanted) printf("    expected %s, got %s\n", wanted, actual.c_str());
}
static void settle() {
    for (auto& i : D.items) { i->appear = {i->dying ? 0.f : 1.f}; i->slide = {}; }
    fitWindow();
    computeLayout();
}
static ItemPtr item(char id) {
    for (auto& i : D.items) if (label(*i) == id) return i;
    return nullptr;
}
static void mouse(UINT message, char id, int offset = 0) {
    auto i = item(id);
    if (!i) { check(false, "found drag target"); return; }
    auto p = at(i->x + i->w / 2 + offset, D.cell / 2);
    pointerPos = MAKELONG(D.x + (int)p.X, D.y + (int)p.Y);
    SendMessageW(D.hwnd, message, message == WM_LBUTTONUP ? 0 : MK_LBUTTON, 0);
}
static void drag(char from, char to, int offset = 0) {
    settle();
    mouse(WM_LBUTTONDOWN, from);
    mouse(WM_MOUSEMOVE, to, offset);
    SendMessageW(D.hwnd, WM_LBUTTONUP, 0, 0);
}
static bool settleMotion() {
    for (int n = 0; n < 60; n++) if (!dockTick(.016)) return true;
    return false;
}
static void checkHover() {
    DWORD outside = MAKELONG(D.mr.left, D.mr.top);
    pointerPos = outside;
    D.leftAt = nowSec();
    dockTick(.016);
    dockRefreshApps();
    check(!D.dirty, "unchanged windows leave the rendered dock intact");

    mouse(WM_MOUSEMOVE, 'M');
    check(settleMotion() && D.hot == item('M') && D.mag.value == 1 && D.hide.value == 0, "hover keeps its magnified icon without more frames");
    pointerPos = outside;
    SendMessageW(D.hwnd, WM_MOUSELEAVE, 0, 0);
    check(dockTick(.016) && !D.hover, "leaving the dock restarts animation");
    D.leftAt = nowSec() - 1;
    check(settleMotion() && D.hide.value == 1 && !D.hot, "the dock finishes hiding");
    D.atEdge = true;
    mouse(WM_MOUSEMOVE, 'M');
    check(settleMotion() && D.hide.value == 0 && D.mag.value == 1, "revealing the dock restores hover");
}
static void checkPreviews() {
    auto note = [](const wchar_t* title) {
        return CreateWindowExW(0, L"STATIC", title, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 960, 540, nullptr, nullptr, gInst, nullptr);
    };
    HWND a = note(L"First"), b = note(L"Second");
    ShowWindow(a, SW_MINIMIZE);
    ShowWindow(b, SW_MINIMIZE);
    windows = {a, b};
    gP.edge = EDGE_BOTTOM;
    sampleTime = 10;
    dockCreate();
    auto hover = [] {
        pointerPos = MAKELONG(D.mr.left, D.mr.top);
        dockTick(.016);
        mouse(WM_MOUSEMOVE, 'N');
        dockTick(.016);
        sampleTime += .08;
        check(settleMotion() && !previewWindow(), "a brief pass over an icon does not open previews");
        sampleTime += .08;
        dockPoll();
        dockTick(.016);
        return previewWindow();
    };
    auto dispatch = [] {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    };
    HWND active = GetActiveWindow(), popup = hover();
    check(popup && IsWindowVisible(popup) && GetActiveWindow() == active, "previews open within 160 ms without taking focus");
    RECT r{};
    GetWindowRect(popup, &r);
    int w = r.right - r.left, h = r.bottom - r.top;
    pointerPos = MAKELONG(r.left + w / 2, r.bottom + 2);
    sampleTime += 1;
    dockTick(.016);
    pointerPos = MAKELONG(r.left + 3 * w / 4, r.top + h / 2);
    sampleTime += 1;
    check(settleMotion() && previewWindow() == popup && D.hover && D.hide.value == 0, "crossing the gap to a preview holds the auto-hidden dock open");

    LPARAM first = MAKELPARAM(w / 4, h / 2);
    LPARAM second = MAKELPARAM(3 * w / 4, h / 2);
    int inset = (int)(22 * D.s);
    LPARAM close = MAKELPARAM(w - inset, inset);
    SendMessageW(popup, WM_MOUSEMOVE, 0, first);
    SendMessageW(popup, WM_MOUSEMOVE, 0, first);
    check(peekTarget == a && peekCalls == 1, "moving within a preview starts just one Peek");
    SendMessageW(popup, WM_MOUSEMOVE, 0, second);
    check(peekTarget == b && IsIconic(a) && IsIconic(b) && GetActiveWindow() == active,
          "crossing to another card peeks without restoring or activating either window");
    SendMessageW(popup, WM_MOUSEMOVE, 0, close);
    check(!peekTarget, "pointing at the close button ends Peek");
    SendMessageW(popup, WM_MOUSEMOVE, 0, first);
    rejectPeek = true;
    SendMessageW(popup, WM_MOUSEMOVE, 0, second);
    rejectPeek = false;
    check(!peekTarget && GetActiveWindow() == active, "an unavailable Peek clears the previous target without switching apps");
    SendMessageW(popup, WM_MOUSEMOVE, 0, first);
    SendMessageW(popup, WM_MOUSELEAVE, 0, 0);
    check(!peekTarget && previewWindow() == popup, "leaving a card ends Peek before the panel closes");
    SendMessageW(popup, WM_MOUSEMOVE, 0, second);
    std::reverse(windows.begin(), windows.end());
    dockRefreshApps();
    check(peekTarget == b, "a focus reorder preserves the hovered window");
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, second);
    SendMessageW(popup, WM_LBUTTONUP, 0, second);
    dispatch();
    check(!peekTarget && !previewWindow() && IsIconic(a) && !IsIconic(b), "a click ends Peek and restores just that window");

    popup = hover();
    SendMessageW(popup, WM_MOUSEMOVE, 0, second);
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, close);
    DestroyWindow(a);
    HWND c = note(L"Replacement");
    windows = {b, c};
    dockRefreshApps();
    SendMessageW(popup, WM_LBUTTONUP, 0, close);
    dispatch();
    check(!peekTarget && IsWindow(b) && IsWindow(c), "a replacement under a held close button is neither peeked nor closed");
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, close);
    SendMessageW(popup, WM_LBUTTONUP, 0, close);
    dispatch();
    check(IsWindow(b) && !IsWindow(c), "the close button closes just its own window");
    windows = {b};
    dockRefreshApps();
    check(!previewWindow() && !hover(), "a single remaining window goes back to its normal label");

    while (windows.size() < 6) windows.push_back(note(L"Another note"));
    openPreviews(windows, nullptr, {1720, 1240}, {0, 0, 3440, 1440}, 1.25f, D.backdrop);
    popup = previewWindow();
    GetClientRect(popup, &r);
    check(!lastStart() && r.right < 2700 && r.bottom <= 306, "six wide windows fit in a compact strip at 125% scale");
    SendMessageW(popup, WM_MOUSEMOVE, 0, MAKELPARAM(80, 90));
    SendMessageW(popup, WM_CLOSE, 0, 0);
    check(!peekTarget && !previewWindow(), "dismissing the panel ends Peek");

    // On this display six windows fit in two rows. Scroll the seventh into the bottom right.
    windows.push_back(note(L"One more note"));
    for (HWND window : windows) ShowWindow(window, SW_MINIMIZE);
    openPreviews(windows, nullptr, {480, 600}, {0, 0, 960, 700}, 1, D.backdrop);
    popup = previewWindow();
    SendMessageW(popup, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
    GetClientRect(popup, &r);
    LPARAM last = MAKELPARAM(5 * r.right / 6, 3 * r.bottom / 4);
    SendMessageW(popup, WM_LBUTTONDOWN, MK_LBUTTON, last);
    SendMessageW(popup, WM_LBUTTONUP, 0, last);
    dispatch();
    check(!previewWindow() && IsIconic(windows[5]) && !IsIconic(windows[6]), "scrolling reveals a selectable window in the second row");
    dockDestroy();
    for (HWND window : windows) DestroyWindow(window);
}
static void capture(const wchar_t* path) {
    settle();
    for (auto& i : D.items) {
        if (i->line()) continue;
        int art = i->launchpad() ? 214 : label(*i) == 'M' ? 201 : label(*i) == 'N' ? 204 : 203;
        iconArrived(new IconResult{reqFor(*i).key, gP.iconStyle, 0, i->kind == K_TRASH ? binIcon(false) : artTile(art)});
    }
    D.glass.assign(D.glass.size(), 0xff282638);
    D.light = false;
    makeSkin();
    render();
    int x = (int)D.left - 10, width = (int)(D.right - D.left) + 20, height = (int)glassH() + 24;
    G::Bitmap b(width, height, PixelFormat32bppRGB);
    { G::Graphics g(&b); g.Clear(G::Color(255, 56, 51, 76)); g.DrawImage(D.surf.gb.get(), -x, height - D.surf.h); }
    CLSID jpg;
    CLSIDFromString(L"{557cf401-1a04-11d3-9a73-0000f81ef32e}", &jpg);
    check(b.Save(path, &jpg, nullptr) == G::Ok, "saved dock image");
}

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    wstring name = L"DockBarOrder-" + std::to_wstring(GetCurrentProcessId());
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    HKEY hive;
    DWORD disposition;
    if (!desktop || !SetThreadDesktop(desktop) ||
        RegCreateKeyExW(HKEY_CURRENT_USER, name.c_str(), 0, nullptr, REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, nullptr, &hive, &disposition) ||
        disposition != REG_CREATED_NEW_KEY || RegOverridePredefKey(HKEY_CURRENT_USER, hive)) return 2;

    gInst = GetModuleHandleW(nullptr);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ULONG_PTR token;
    G::GdiplusStartupInput in;
    G::GdiplusStartup(&token, &in, nullptr);
    initFonts();
    gP.autoHide = 1;
    gP.size = 72;
    regSetStr(L"Pins", L"Launchpad\t@launchpad\t\t\t\t\t\t0\nSeparator\t@separator\t\t\t\t\t\t0\n");
    windows = {(HWND)1, (HWND)2, (HWND)3};
    dockCreate();
    expect("L/OMN|#", "old pin format and running apps");
    drag('O', '#');
    expect("L/MNO|#", "move Orc past two running apps to the divider");
    drag('/', 'O', -(int)(D.cell * .4f));
    expect("LMN/O|#", "move the separator just left of Orc");
    if (argc > 1) capture(argv[1]);
    checkHover();
    dockDestroy();
    std::reverse(windows.begin(), windows.end());
    dockCreate();
    expect("LMN/O|#", "reopen with reversed window order");
    check(item('O')->pinned && !item('M')->pinned && !item('N')->pinned, "only the dragged app was pinned");
    dockDestroy();
    windows.clear();
    dockCreate();
    expect("L/O|#", "closed running apps leave no gaps or launchers");
    windows.push_back((HWND)3);
    dockRefreshApps();
    expect("LN/O|#", "one app reopens in its saved group");
    windows.push_back((HWND)2);
    dockRefreshApps();
    expect("LMN/O|#", "a later app returns ahead of its neighbour");
    setPinned(item('N'), true);
    expect("LMN/O|#", "Keep in Dock preserves a mixed order");
    setPinned(item('N'), false);
    settle();
    auto saved = regGetStr(L"Pins");
    mouse(WM_LBUTTONDOWN, 'M');
    mouse(WM_MOUSEMOVE, '#');
    dockTick(.016);
    expect("LN/OM|#", "preview the new position");
    check(settleMotion() && D.drag == item('M'), "a stationary drag stops requesting frames");
    mouse(WM_MOUSEMOVE, 'L', -10);
    check(dockTick(.016) && D.items.front() == item('M'), "a new drag position restarts animation");
    ReleaseCapture();
    expect("LMN/O|#", "losing capture cancels the move");
    check(saved == regGetStr(L"Pins"), "a cancelled drag leaves saved settings alone");
    drag('/', 'L', -10);
    expect("/LMNO|#", "separator moves left");
    drag('L', '#');
    expect("/MNOL|#", "Launchpad moves right");
    drag('L', '/', -10);
    expect("L/MNO|#", "Launchpad moves left");
    check(grabFor(item('#')) == G_NONE && grabFor(item('|')) == G_RESIZE, "bin stays put and divider resizes");
    settle();
    mouse(WM_LBUTTONDOWN, 'O');
    mouse(WM_MOUSEMOVE, 'N', -10);
    mouse(WM_LBUTTONUP, 'L', -10);
    expect("OL/MN|#", "use the release position after a fast drag");
    drag('O', '#');
    gP.locked = 1;
    drag('O', 'L', -10);
    expect("L/MNO|#", "explicit dock lock prevents reordering");
    gP.locked = 0;
    settle();
    auto has = [](const wchar_t* command) {
        return std::any_of(menu.begin(), menu.end(), [&](const MenuItem& m) { return m.text == command; });
    };
    for (char id : {'M', 'L', '#'}) {
        mouse(WM_RBUTTONUP, id);
        check(has(id == 'M' ? L"Quit" : L"Open") && !has(L"Downloads") && !has(L"Add Separator") && !has(L"DockBar Settings\u2026"),
              "an icon's right-click menu only contains commands for that icon");
    }
    auto explorer = std::make_shared<Item>();
    explorer->pin.aumid = L"Microsoft.Windows.Explorer";
    contextMenu(explorer);
    check(has(L"Downloads") && has(L"Documents") && has(L"Pictures") && !has(L"Quit"),
          "Explorer offers common folders without Quick access or open windows");
    explorer->pin.aumid.clear();
    explorer->pin.exe = L"C:\\Windows\\explorer.exe";
    explorer->wins = {D.hwnd};
    D.favorites = {{L"Work", L"D:\\Team Files"}, {L"Duplicate", L"d:\\TEAM FILES"},
                   {L"Pinned downloads", knownFolder(FOLDERID_Downloads, KF_FLAG_DONT_VERIFY)}};
    contextMenu(explorer);
    check(has(L"Work") && has(L"Downloads") && !has(L"Duplicate") && !has(L"Pinned downloads") && has(L"Quit"),
          "Explorer merges pinned folders by path and keeps its window commands");
    for (auto& m : menu) if (m.text == L"Work") m.fn();
    check(opened == L"explorer.exe" && arguments == L"\"D:\\Team Files\"", "a favourite opens its full path, not its display name");
    D.favorites.clear();
    mouse(WM_RBUTTONUP, '|');
    check(has(L"Add Separator") && has(L"DockBar Settings\u2026"), "the divider keeps the dock controls");
    dockAddSeparator();
    expect("L/MNO/|#", "add a separator before the permanent divider");
    dockDestroy();
    gP.edge = EDGE_LEFT;
    dockCreate();
    expect("L/MNO/|#", "both separators survive a change of dock edge");
    drag('O', 'L', -10);
    expect("OL/MN/|#", "side dock uses the same order");
    dockDestroy();
    checkPreviews();
    CoUninitialize();
    RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
    RegCloseKey(hive);
    RegDeleteTreeW(HKEY_CURRENT_USER, name.c_str());
    return failures ? 1 : 0;
}
