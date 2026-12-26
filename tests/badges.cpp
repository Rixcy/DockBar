// Draw the real dock on a private desktop. Only the sample windows and Explorer's taskbar are stand-ins.
#include "../src/dock.cpp"
#include "../src/icons.cpp"
#include "controller.h"
#include <cstdio>

static int failures;
static void check(bool ok, const char* what) {
    printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failures++;
}

// Observe delivery before DockBar handles the message so a forwarding or drawing bug can't trigger the Wine fallback.
static WNDPROC originalBand;
static bool receivedOverlay;
static LRESULT CALLBACK observeBand(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_USER + 79) receivedOverlay = true;
    return CallWindowProcW(originalBand, h, m, w, l);
}

static int forwarded, cleared;
static LRESULT CALLBACK explorer(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_USER + 79) {
        if (l && IsWindow((HWND)w)) forwarded++;
        if (!l) cleared++;
        return 0;
    }
    if (m == WM_USER + 80) return 42;
    return DefWindowProcW(h, m, w, l);
}

static HICON countIcon(const wchar_t* text) {
    G::Bitmap b(16, 16, PixelFormat32bppPARGB);
    {
        auto g = gfx(&b);
        g->SetTextRenderingHint(G::TextRenderingHintAntiAlias);
        dot(*g, 8, 8, 8, G::Color(255, 238, 47, 67));
        drawText(*g, text, F_BOLD, 12, G::Color::White, G::RectF(0, 0, 16, 16), G::StringAlignmentCenter);
    }
    HICON icon = nullptr;
    b.GetHICON(&icon);
    return icon;
}

static void layout(int edge, float scale) {
    D.edge = edge;
    D.s = scale;
    D.cell = 58 * D.s;
    int length = (int)(230 * scale), depth = (int)(84 * scale);
    D.surf.ensure(vertical() ? depth : length, vertical() ? length : depth);
    D.glassAt = {0, 0, D.surf.w, D.surf.h};
    D.glass.assign(D.surf.w * D.surf.h, 0xff525575);
    makeSkin();
    computeLayout();
}

static void setupDock(HWND app) {
    for (int art : {201, 207, 202}) {
        auto i = std::make_shared<Item>();
        i->appear = 1;
        i->pin.exe = std::to_wstring(art);
        if (art == 207) i->wins = {app};
        D.items.push_back(i);
        iconArrived(new IconResult{i->pin.key(), gP.iconStyle, 0, artTile(art)});
    }
    layout(EDGE_BOTTOM, 2);
}

static vector<DWORD> frame(const wstring& file = L"") {
    render();
    if (!file.empty()) {
        CLSID jpg;
        CLSIDFromString(L"{557cf401-1a04-11d3-9a73-0000f81ef32e}", &jpg);
        G::Bitmap b(D.surf.w, D.surf.h, PixelFormat32bppRGB);
        { G::Graphics g(&b); g.Clear(G::Color(255, 32, 34, 60)); g.DrawImage(D.surf.gb.get(), 0, 0); }
        check(b.Save(file.c_str(), &jpg, nullptr) == G::Ok, "saved dock image");
    }
    return pixels(D.surf.gb.get());
}

static void checkDockTicks() {
    // Use the same three icons and the badge left behind by the closed sample window.
    for (auto& i : D.items) i->pinned = true;
    D.hwnd = makeOverlay(L"DockBarDock", proc, nullptr);
    D.mr = {0, 0, 640, 480};
    layout(EDGE_BOTTOM, 1);
    D.glassAt = D.mr;
    D.glass.assign(640 * 480, 0xff525575);
    D.dirty = false;
    dockRefreshApps();
    check(D.dirty && D.overlays.empty(), "an expired badge requests a fresh frame even with dots off");
    POINT outside{10, 10}, middle{320, 450};
    tickAt(outside, .016);
    ShowWindow(D.hwnd, SW_SHOWNOACTIVATE);
    dockRefreshApps();
    check(!D.dirty && !tickAt(outside, .016), "unchanged windows leave the dock asleep");

    auto settle = [](POINT p) {
        for (int n = 0; n < 60; n++) if (!tickAt(p, .016)) return true;
        return false;
    };
    auto target = D.items[1];
    check(settle(middle) && D.hot == target && D.mag == 1, "a stationary pointer keeps its magnified icon without more frames");
    gP.autoHide = 1;
    check(!tickAt(middle, .016) && D.hide == 0, "auto-hide sleeps while the dock is in use");
    check(tickAt(outside, .016) && !D.hover, "leaving the dock restarts animation");
    D.leftAt = nowSec() - 1;
    check(settle(outside) && D.hide == 1 && !D.hot, "the dock finishes hiding");
    D.atEdge = true;
    check(settle(middle) && D.hide == 0 && D.mag == 1, "revealing the dock restores hover");
    D.drag = target;
    POINT right{400, 450};
    check(settle(right) && D.items.back() == target, "dragging reorders icons and sleeps once they settle");
    check(tickAt({305, 450}, .016) && D.items[1] == target, "a new drag position restarts animation");
    DestroyWindow(D.hwnd);
}

int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    wstring name = L"DockBarBadges-" + std::to_wstring(GetCurrentProcessId());
    HDESK desk = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desk || !SetThreadDesktop(desk) || explorerTray()) { puts("Could not isolate the test desktop"); return 2; }
    gInst = GetModuleHandleW(nullptr);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ULONG_PTR token;
    G::GdiplusStartupInput in;
    G::GdiplusStartup(&token, &in, nullptr);
    initFonts();
    auto window = [](const wchar_t* cls) {
        return CreateWindowExW(0, cls, L"Sample", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, nullptr, nullptr, gInst, nullptr);
    };
    HWND app = window(L"STATIC"), second = window(L"STATIC");
    ShowWindow(app, SW_SHOWNOACTIVATE);
    ShowWindow(second, SW_SHOWNOACTIVATE);
    trayStart();
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    HWND band = (HWND)GetPropW(tray, L"TaskbandHWND");
    HWND real = window(L"Shell_TrayWnd"), listener = window(L"STATIC");
    SetWindowLongPtrW(listener, GWLP_WNDPROC, (LONG_PTR)explorer);
    SetPropW(real, L"TaskbandHWND", listener);
    trayPoll();
    check(tray && band && real && listener && FindWindowW(L"Shell_TrayWnd", nullptr) == tray && explorerTray() == real,
          "DockBar advertises its own taskband beside Explorer");
    check(SendMessageW(band, WM_USER + 80, (WPARAM)app, 0) == 42, "other taskband calls keep Explorer's reply");

    bool messages = argc > 1 && wstring(argv[1]) == L"--messages";
    bool requireApi = argc > 1 && wstring(argv[1]) == L"--api";
    int path = messages || requireApi ? 2 : 1;
    wstring folder = argc > path ? argv[path] : L"";
    ITaskbarList3* taskbar = nullptr;
    if (!messages && (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&taskbar))) ||
                      FAILED(taskbar->HrInit()))) return 2;
    auto set = [&](HWND h, const wchar_t* text) {
        HICON icon = text ? countIcon(text) : nullptr;
        if (text && !icon) { check(false, "created sample badge"); return; }
        if (messages) SendMessageW(band, WM_USER + 79, (WPARAM)h, (LPARAM)icon);
        else check(SUCCEEDED(taskbar->SetOverlayIcon(h, icon, text)), "SetOverlayIcon returned success");
        if (icon) DestroyIcon(icon); // the sender releases its copy immediately
    };
    setupDock(app);
    auto plain = frame();
    bool probeWine = !messages && !requireApi && GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version");
    if (probeWine) {
        originalBand = (WNDPROC)SetWindowLongPtrW(band, GWLP_WNDPROC, (LONG_PTR)observeBand);
        if (!originalBand) { puts("Could not observe the test taskband"); return 2; }
    }
    set(app, L"3");
    if (probeWine) {
        SetWindowLongPtrW(band, GWLP_WNDPROC, (LONG_PTR)originalBand);
        if (!failures && !receivedOverlay) {
            puts("SKIP  Wine accepted SetOverlayIcon without delivery. Testing direct taskband messages.");
            messages = true;
            set(app, L"3");
        }
    }
    auto three = frame(folder.empty() ? L"" : folder + L"\\badge.jpg");
    check(three != plain && forwarded == 1, "a 3 survives release and reaches both the dock and Explorer");
    set(second, L"8");
    check(frame() == three, "another app's badge does not leak across");
    auto& target = *D.items[1];
    target.wins.push_back(second);
    auto eight = frame();
    check(eight != three && eight != plain, "the newest badge wins for grouped windows");
    std::reverse(target.wins.begin(), target.wins.end());
    check(frame() == eight, "focus changes leave the newest badge in place");
    set(second, nullptr);
    check(frame() == three, "clearing the newest badge brings back the other window's badge");
    set(app, L"8");
    check(frame() == eight, "a new count replaces the old one");
    HICON expired = countIcon(L"1");
    DestroyIcon(expired);
    SendMessageW(band, WM_USER + 79, (WPARAM)app, (LPARAM)expired);
    auto indicator = frame(folder.empty() ? L"" : folder + L"\\indicator.jpg");
    check(indicator != plain && indicator != eight && indicator != three, "an unreadable icon shows an indicator instead of a stale count");
    set(app, nullptr);
    check(frame() == plain && cleared == 2, "clearing removes the badge from both taskbars");
    for (int edge : {EDGE_BOTTOM, EDGE_LEFT, EDGE_RIGHT}) {
        layout(edge, edge == EDGE_BOTTOM ? 1.f : 1.5f);
        auto before = frame();
        set(app, L"3");
        auto after = frame();
        G::RectF r = box(target.x, iconBase(), target.w, target.w);
        bool inside = true;
        for (int y = 0; y < D.surf.h; y++) for (int x = 0; x < D.surf.w; x++) {
            int p = y * D.surf.w + x;
            if (before[p] != after[p])
                inside &= x >= r.X + r.Width / 2 && x < r.GetRight() && y >= r.Y - 1 && y < r.Y + r.Height / 2;
        }
        check(inside && before != after, "only the app's upper-right corner changes");
        set(app, nullptr);
    }
    gP.dots = 0;
    auto noDots = frame();
    set(app, L"3");
    check(frame() != noDots, "badges work with running dots off");
    D.drag = D.items[1];
    D.dragX = target.x + target.w / 2;
    D.dragC = D.cell * .6f;
    auto dragged = frame();
    DestroyWindow(app);
    check(frame() != dragged, "dragging carries the badge with the icon");
    D.drag = nullptr;
    check(frame() == noDots, "an app that exits without clearing leaves no badge");
    if (taskbar) taskbar->Release();
    trayStop();
    check(!IsWindow(band) && GetPropW(real, L"TaskbandHWND") == listener, "turning off leaves Explorer's taskband intact");
    checkDockTicks();
    return failures ? 1 : 0;
}
