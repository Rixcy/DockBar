// Drive the dock window on a private desktop with sample apps and an isolated Pins value.
#include "controller.h"
#include <cstdio>

static DWORD pointerPos;
static BOOL sampleCursor(POINT* p) { *p = {GET_X_LPARAM(pointerPos), GET_Y_LPARAM(pointerPos)}; return TRUE; }
static vector<HWND> windows;
static vector<HWND> sampleWindows() { return windows; }
static Ident sampleId(HWND h) { return {L"", h == (HWND)1 ? L"Orc.exe" : h == (HWND)2 ? L"Mail.exe" : L"Notes.exe"}; }
static vector<MenuItem> menu;
static void captureMenu(vector<MenuItem> items, POINT, MenuPlace, std::function<void()> close) {
    menu = std::move(items);
    close();
}
#define GetMessagePos() pointerPos
#define GetCursorPos sampleCursor
#define appWindows sampleWindows
#define identOf sampleId
#define openMenu captureMenu
#include "../src/dock.cpp"
#undef openMenu
#undef identOf
#undef appWindows
#undef GetMessagePos
#undef GetCursorPos
#include "../src/icons.cpp"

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
        check(has(id == 'M' ? L"Quit" : L"Open") && !has(L"Add Separator") && !has(L"DockBar Settings\u2026"),
              "an icon's right-click menu only contains commands for that icon");
    }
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
    CoUninitialize();
    RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
    RegCloseKey(hive);
    RegDeleteTreeW(HKEY_CURRENT_USER, name.c_str());
    return failures ? 1 : 0;
}
