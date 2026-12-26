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

static void setupDock(HWND app) {
    D.s = 2;
    D.cell = 58 * D.s;
    D.surf.ensure(460, 168);
    D.glassAt = {0, 0, D.surf.w, D.surf.h};
    D.glass.assign(D.surf.w * D.surf.h, 0xff525575);
    makeSkin();
    for (int art : {201, 207, 202}) {
        auto i = std::make_shared<Item>();
        i->appear = 1;
        i->pin.exe = std::to_wstring(art);
        if (art == 207) i->wins = {app};
        D.items.push_back(i);
        iconArrived(new IconResult{i->pin.key(), gP.iconStyle, 0, artTile(art)});
    }
    computeLayout();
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
    trayStart();
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    HWND band = (HWND)GetPropW(tray, L"TaskbandHWND");
    HWND real = window(L"Shell_TrayWnd"), listener = window(L"STATIC");
    SetWindowLongPtrW(listener, GWLP_WNDPROC, (LONG_PTR)explorer);
    SetPropW(real, L"TaskbandHWND", listener);
    trayPoll();
    check(band && explorerTray() == real, "DockBar advertises its own taskband beside Explorer");
    check(SendMessageW(band, WM_USER + 80, (WPARAM)app, 0) == 42, "other taskband calls keep Explorer's reply");

    bool messages = argc > 1 && wstring(argv[1]) == L"--messages";
    wstring folder = argc > 1 + messages ? argv[1 + messages] : L"";
    ITaskbarList3* taskbar = nullptr;
    if (!messages && (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&taskbar))) ||
                      FAILED(taskbar->HrInit()))) return 2;
    auto set = [&](HWND h, const wchar_t* text) {
        HICON icon = text ? countIcon(text) : nullptr;
        if (text && !icon) { check(false, "created sample badge"); return; }
        if (messages) SendMessageW(band, WM_USER + 79, (WPARAM)h, (LPARAM)icon);
        else check(SUCCEEDED(taskbar->SetOverlayIcon(h, icon, text)), "Windows accepted SetOverlayIcon");
        if (icon) DestroyIcon(icon); // the sender releases its copy immediately
    };
    setupDock(app);
    auto plain = frame();
    set(app, L"3");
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
    set(app, nullptr);
    check(frame() == plain && cleared == 2, "clearing removes the badge from both taskbars");
    gP.dots = 0;
    auto noDots = frame();
    set(app, L"3");
    check(frame() != noDots, "badges work with running dots off");
    DestroyWindow(app);
    check(frame() == noDots, "an app that exits without clearing leaves no badge");
    if (taskbar) taskbar->Release();
    trayStop();
    check(!IsWindow(band) && GetPropW(real, L"TaskbandHWND") == listener, "turning off leaves Explorer's taskband intact");
    return failures ? 1 : 0;
}
