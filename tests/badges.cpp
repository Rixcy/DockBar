// Draw the real dock on a private desktop with sample windows, a stand-in taskbar and synthetic Notification Center snapshots.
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
        drawText(*g, text, F_BOLD, text[1] ? 10.f : 12.f, G::Color::White, G::RectF(0, 0, 16, 16), G::StringAlignmentCenter);
    }
    HICON icon = nullptr;
    b.GetHICON(&icon);
    return icon;
}

static void checkBadgeTypes() {
    vector<DWORD> v(16 * 16);
    auto badge = [&] { return dockBadge({fromPixels(v, 16, 16)}); };
    auto missing = badge();
    check(missing && missing == dockBadge({}), "empty and unreadable images give the same dot");
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) {
        float dx = x - 7.5f, dy = y - 7.5f;
        if (dx * dx + dy * dy < 36) v[y * 16 + x] = 0xfff25757;
    }
    check(badge() == missing, "a padded red dot stays a dot");
    for (int y = 5; y < 11; y++) v[y * 16 + 8] = 0xffffffff;
    auto count = badge();
    check(count && count != missing, "a white mark on a padded red disc gets a badge");
    v[8 * 16 + 8] = 0x80808080;
    check(!badge(), "a translucent symbol keeps the supplied artwork");
    v[8 * 16 + 8] = 0xff322b7a;
    check(!badge(), "a coloured symbol on a red disc keeps the supplied artwork");
    for (DWORD& p : v) if (p) p = 0xff18ae65;
    check(!badge(), "other status colours keep the supplied artwork");
    std::fill(v.begin(), v.end(), 0xfff25757);
    check(!badge(), "a red square stays square");
}

// A 16 px mark is enlarged several times under the pointer. It needs a clean outline, with no haze over the red.
static void checkBadgeEdges() {
    for (auto text : {L"1", L"3", L"12"}) {
        HICON icon = countIcon(text);
        auto badge = dockBadge(smallIcon(icon, false));
        DestroyIcon(icon);
        if (!badge) { check(false, "a small count gets a badge"); return; }
        Surface s;
        s.ensure(100, 100);
        s.clear();
        drawIcon(s, badge, 2.4f, 2.3f, 90);
        int solid = 0, soft = 0;
        for (int y = 26; y < 62; y++) for (int x = 24; x < 78; x++) {
            int green = ((DWORD*)s.bits)[y * s.w + x] >> 8 & 255; // 65 on the red face, 255 on the mark
            if (green > 240) solid++;
            else if (green > 72) soft++;
        }
        printf("Badge %ls: %d solid and %d soft pixels\n", text, solid, soft);
        check(solid > 60 && soft < solid, "a magnified count has clean edges");
    }
}

// A flat Windows-style chat icon exercises the same path as an installed app.
static IconPtr chatIcon() {
    auto b = newBmp(N);
    {
        auto g = gfx(b.get());
        dot(*g, 128, 128, 124, G::Color(255, 88, 101, 242));
        G::SolidBrush white(G::Color::White);
        G::GraphicsPath bubble;
        roundRect(bubble, G::RectF(48, 63, 160, 118), 48);
        g->FillPath(&white, &bubble);
        G::Point tail[] = {{72, 164}, {70, 201}, {117, 169}};
        g->FillPolygon(&white, tail, 3);
        for (int x : {92, 128, 164}) dot(*g, (float)x, 122, 10, G::Color(255, 88, 101, 242));
    }
    return makeTile(b.get(), false);
}

static void layout(int edge, float scale, float size = 58) {
    D.edge = edge;
    D.s = scale;
    D.cell = size * D.s;
    int length = (int)(D.items.size() * D.cell + 56 * scale), depth = (int)((size + 26) * scale);
    D.surf.ensure(vertical() ? depth : length, vertical() ? length : depth);
    D.glassAt = {0, 0, D.surf.w, D.surf.h};
    D.glass.assign(D.surf.w * D.surf.h, 0xff525575);
    makeSkin();
    computeLayout();
}

static void setupDock(HWND app) {
    for (int art : {201, 0, 214, 203, 202}) {
        auto i = std::make_shared<Item>();
        i->appear = {1};
        i->pinned = true;
        i->pin.exe = std::to_wstring(art);
        if (!art) { i->wins = {app}; i->pin.aumid = L"Example.Chat"; i->pin.name = L"Chat"; }
        if (art == 214) i->pin.aumid = L"@launchpad";
        if (art == 203) i->pin.name = L"Console";
        D.items.push_back(i);
        iconArrived(new IconResult{i->pin.key(), gP.iconStyle, 0, art ? artTile(art) : chatIcon()});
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
        ULONG quality = 98;
        G::EncoderParameters params{};
        params.Count = 1;
        params.Parameter[0] = {G::EncoderQuality, 1, G::EncoderParameterValueTypeLong, &quality};
        check(b.Save(file.c_str(), &jpg, &params) == G::Ok, "saved dock image");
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
    checkBadgeTypes();
    checkBadgeEdges();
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
    auto plain = frame(folder.empty() ? L"" : folder + L"\\clear.jpg");
    bool probeWine = !messages && !requireApi && GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version");
    if (probeWine) {
        originalBand = (WNDPROC)SetWindowLongPtrW(band, GWLP_WNDPROC, (LONG_PTR)observeBand);
        if (!originalBand) { puts("Could not observe the test taskband"); return 2; }
    }
    int failed = failures;
    set(app, L"3");
    if (probeWine) {
        SetWindowLongPtrW(band, GWLP_WNDPROC, (LONG_PTR)originalBand);
        if (failures == failed && !receivedOverlay) {
            puts("SKIP  Wine accepted SetOverlayIcon without delivery. Testing direct taskband messages.");
            messages = true;
            set(app, L"3");
        }
    }
    auto three = frame(folder.empty() ? L"" : folder + L"\\badge.jpg");
    check(three != plain && forwarded == 1, "a 3 survives release and reaches both the dock and Explorer");
    check(!D.overlays.empty() && D.overlays.front().badge, "a round 16 px count gets a smooth badge");
    set(app, L"1");
    auto one = frame(folder.empty() ? L"" : folder + L"\\one.jpg");
    check(one != plain && one != three, "the sender's 1 and 3 stay distinct");
    set(app, L"12");
    auto twelve = frame(folder.empty() ? L"" : folder + L"\\twelve.jpg");
    check(!D.overlays.empty() && D.overlays.front().badge && twelve != one && twelve != three && twelve != plain,
          "a two-digit badge keeps its own mark");
    set(app, L"3");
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
    check(indicator != plain && indicator != eight && indicator != three && indicator != twelve && indicator != one,
          "an unreadable icon shows an indicator instead of a stale count");
    set(app, nullptr);
    check(frame() == plain && cleared == 2, "clearing removes the badge from both taskbars");

    NotificationCounts two = {{{L"EXAMPLE.chat", L"Console"}, 2}};
    dockNotifications(two);
    auto toasts = frame(folder.empty() ? L"" : folder + L"\\toasts.jpg");
    check(toasts != plain && target.notifications == 2 && !D.items[3]->notifications,
          "the app ID beats another app's name and counts once across grouped windows");
    D.dirty = false;
    dockNotifications(two);
    check(!D.dirty && frame() == toasts, "re-reading Notification Center neither adds to the count nor requests a frame");
    set(app, L"3");
    check(frame() == three, "the app's own badge replaces the pending count");
    dockNotifications({{{L"Example.Chat", L"Chat"}, 1}, {{L"Example.Terminal", L"CONSOLE"}, 12}});
    auto mixed = frame(folder.empty() ? L"" : folder + L"\\mixed.jpg");
    check(mixed != three && D.items[3]->notifications == 12, "a pinned desktop app with no window matches its unique display name");
    dockNotifications({{{L"Example.Chat", L"Chat"}, 1}});
    check(frame() == three, "dismissing another app's notifications leaves the overlay untouched");
    set(app, nullptr);
    auto remaining = frame(folder.empty() ? L"" : folder + L"\\remaining.jpg");
    check(remaining != plain && remaining != toasts && remaining != three && target.notifications == 1,
          "clearing the overlay reveals the latest remaining count");
    dockNotifications({{{L"Example.Chat", L""}, 99}});
    auto ninetyNine = frame();
    dockNotifications({{{L"Example.Chat", L""}, 100}});
    auto capped = frame(folder.empty() ? L"" : folder + L"\\capped.jpg");
    dockNotifications({{{L"Example.Chat", L""}, 125}});
    check(capped != ninetyNine && capped != plain && frame() == capped, "the display caps counts above 99 at 99+");
    dockNotifications({});
    check(frame() == plain, "dismissing the last toast clears the badge");
    D.items[0]->pin.name = L"Console";
    dockNotifications({{{L"Other.Chat", L"Chat"}, 3}, {{L"", L"Console"}, 2}, {{L"@launchpad", L""}, 1}});
    check(frame() == plain, "conflicting IDs, ambiguous names and non-app items get no badge");
    D.items[0]->pin.name.clear();
    dockNotifications({});

    for (int size : {32, 72, 144}) {
        layout(EDGE_BOTTOM, 1, (float)size);
        set(app, L"1");
        auto scaled = frame(folder.empty() ? L"" : folder + L"\\size-" + std::to_wstring(size) + L".jpg");
        G::RectF r = box(target.x, iconBase(), target.w, target.w);
        int red = 0, white = 0;
        for (int y = (int)r.Y; y < r.Y + size * .35f; y++) for (int x = (int)(r.X + size * .65f); x < r.GetRight(); x++) {
            DWORD p = scaled[y * D.surf.w + x];
            if ((p >> 16 & 255) > 200 && (p & 255) < 100) red++;
            if ((p >> 16 & 255) > 235 && (p >> 8 & 255) > 165 && (p & 255) > 165) white++;
        }
        check(red > size * size * .06f && white > 0, "a count stays visible at small, regular and magnified sizes");
        set(app, nullptr);
    }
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
    dragEnd(false);
    check(frame() == dragged, "releasing a dragged icon keeps its badge and position on the first frame");
    D.landing.step(0, 34, .05);
    auto settling = frame();
    check(settling != dragged, "the icon moves back into its slot");
    DestroyWindow(app);
    check(frame() != settling, "the returning icon carries the badge until the app exits");
    D.released = nullptr;
    check(frame() == noDots, "an app that exits without clearing leaves no badge");
    if (taskbar) taskbar->Release();
    trayStop();
    check(!IsWindow(band) && GetPropW(real, L"TaskbandHWND") == listener, "turning off leaves Explorer's taskband intact");
    for (auto& i : D.items) i->pinned = true;
    D.hwnd = makeOverlay(L"DockBarDock", proc, nullptr);
    D.dirty = false;
    dockRefreshApps();
    check(D.dirty && D.overlays.empty(), "an expired badge requests a fresh frame even with dots off");
    DestroyWindow(D.hwnd);
    return failures ? 1 : 0;
}
