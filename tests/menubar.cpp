// Draws the real menu bar off screen and checks alignment and foreground changes.
// Usage: menubar-test [folder for PNG captures]
#include "../src/menubar.cpp"
#include <cstdio>

HINSTANCE gInst;
HWND gCtl;
std::atomic<bool> gOn;
bool gHotkey;
static HWND terminal;
static int iconRequests;
static vector<MenuItem> opened;
void openMenu(vector<MenuItem> items, POINT, MenuPlace, std::function<void()>) { opened = std::move(items); }
void closeMenu() {}
void updateMenu(vector<MenuItem>) {}
bool hasTrayIcons() { return false; }
vector<TrayIcon> trayIcons(bool pinned) { if (pinned) iconRequests++; return {}; }
void trayClick(const TrayIcon&, bool) {}
void trayPin(const TrayIcon&, bool) {}
wstring TrayIcon::label() const { return {}; }
void drawSmallIcon(G::Graphics&, const SmallIcon&, G::RectF, G::Color, float) {}
bool menuOpen() { return false; }
MenuItem menuSep() { return {}; }
void taskbarPeek() {}
bool taskbarPeeking() { return false; }
void appbarSet(HWND, UINT, RECT) {}
void appbarRemove(HWND) {}
void turnOff() {}
void toggleMacKeys() {}
bool macKeysOn() { return false; }
void toggleSpotlight() {}
void closeSpotlight() {}
void wake() {}
bool startsWithWindows() { return false; }
void setStartWithWindows(bool) {}
void dockAddSeparator() {}
void dockSetHidden(bool) {}
void showSettings() {}
vector<HWND> appWindows() { return {}; }
bool isAppWindow(HWND h) { return IsWindow(h); }
bool isTerminal(HWND h) { return h == terminal; }
bool isDesktopWindow(HWND) { return false; }
wstring className(HWND) { return {}; }
Ident identOf(HWND) { return {}; }
wstring appName(const Ident&) { return L"Sample"; }
void activateWindow(HWND) {}
Backdrop makeBackdrop(HMONITOR) { return {}; }
G::Bitmap* Backdrop::strip(RECT, DWORD, int, float*, int) const { return nullptr; }

static int failures;
static void check(bool ok, const char* what, float s, float got, float want) {
    printf("%s  %3.0f%%  %s: %.2f, expected %.2f\n", ok ? "ok  " : "FAIL", s * 100, what, got, want);
    if (!ok) failures++;
}
struct Ink { float top = 1e9f, bottom = 0, left = 1e9f, right = 0, midY = 0; };
// Edges and vertical centre of weight of the dark ink on the white bar between x0 and x1. Part-filled pixels count in part.
static Ink ink(const Surface& f, float x0, float x1) {
    Ink k;
    auto dark = [&](int x, int y) { return 1 - f.bits[(y * f.w + x) * 4 + 1] / 255.f; };
    vector<float> rows(f.h), cols(f.w);
    float sum = 0;
    for (int y = 0; y < f.h; y++)
        for (int x = max(0, (int)x0); x < min(f.w, (int)x1); x++) {
            sum += dark(x, y);
            k.midY += dark(x, y) * (y + .5f);
            rows[y] = max(rows[y], dark(x, y));
            cols[x] = max(cols[x], dark(x, y));
        }
    k.midY /= max(sum, 1e-6f);
    auto span = [](const vector<float>& v, float& a, float& b) {
        for (int i = 0; i < (int)v.size(); i++) if (v[i] > .05f) { a = min(a, i + 1 - min(1.f, v[i] / .92f)); b = i + min(1.f, v[i] / .92f); }
    };
    span(rows, k.top, k.bottom);
    span(cols, k.left, k.right);
    return k;
}
static void save(G::Bitmap& b, const wstring& path) {
    CLSID png;
    CLSIDFromString(L"{557cf406-1a04-11d3-9a73-0000f81ef32e}", &png);
    if (b.Save(path.c_str(), &png, nullptr) != G::Ok) { printf("FAIL  could not save a capture\n"); failures++; }
}
static void checkUpdates() {
    auto window = [] { return CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, gInst, nullptr); };
    auto copyKey = []() -> wstring {
        for (auto& item : menuFor(B_EDIT)) if (item.text == L"Copy" && item.enabled) return item.key;
        return {};
    };
    HWND doc = window();
    terminal = window();
    int before = iconRequests;
    barsForeground(doc);
    bool first = doc && sTarget == doc && copyKey() == L"Ctrl+C" && iconRequests == before + 1;
    int shown = iconRequests;
    barsForeground(terminal);
    bool switched = terminal && sTarget == terminal && copyKey() == L"Ctrl+Shift+C" && iconRequests == shown;
    check(first && switched, "repaints for two same-name windows with different Copy shortcuts", bars.back()->s,
          (float)(iconRequests - before), 1);
    DestroyWindow(doc);
    DestroyWindow(terminal);

    gP.barItems = 0;
    barsStatus(true);
    Bar& b = *bars.back();
    G::RectF mark = b.at[B_DOCKBAR];
    Ink logo = ink(b.surf, mark.X, mark.GetRight());
    check(logo.right > logo.left && mark.GetRight() == b.at[B_CLOCK].X,
          "DockBar stays beside the clock with all optional items off and no tray icons", b.s, mark.GetRight(), b.at[B_CLOCK].X);
    for (UINT message : {WM_LBUTTONDOWN, WM_RBUTTONUP}) {
        opened.clear();
        proc(b.hwnd, message, 0, MAKELPARAM((int)(mark.X + mark.Width / 2), b.h / 2));
        int found = 0;
        for (auto& m : opened) if (m.enabled && m.fn && (m.text == L"DockBar Settings\u2026" || m.text == L"Add Separator")) ++found;
        check(found == 2, "either button opens the dock controls", b.s, (float)found, 2);
    }
    bool hidden = bars.back()->at[B_SEARCH].Width == 0;
    gP.barItems = BAR_SEARCH;
    barsStatus(true);
    float width = bars.back()->at[B_SEARCH].Width;
    check(hidden && width == 30 * bars.back()->s, "search appears when enabled without a clock change", bars.back()->s, width, 30 * bars.back()->s);
}
int wmain(int argc, wchar_t** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0); // keep the results if drawing crashes
    gInst = GetModuleHandleW(nullptr);
    ULONG_PTR tok;
    G::GdiplusStartupInput in;
    G::GdiplusStartup(&tok, &in, nullptr);
    initFonts();
    sApp = L"HHH"; // symmetrical capitals, so their centre of weight is mid cap height
    S.sound = S.battery = true; S.percent = 80; S.volume = .5f; S.net = NET_WIFI; S.clock = L"Sat 26 Dec  09:41";
    for (float s : {1.f, 1.25f, 1.5f, 2.f, 3.f}) {
        bars.clear();
        bars.push_back(std::make_unique<Bar>());
        Bar& b = *bars.back();
        b.s = s;
        b.h = (int)std::lround(28 * s);
        b.mr = RECT{0, 0, (LONG)(900 * s), 800};
        b.glass.reset(new G::Bitmap(b.mr.right, b.h, PixelFormat32bppPARGB));
        { G::Graphics g(b.glass.get()); g.Clear(G::Color(255, 255, 255, 255)); }
        render(b);
        G::RectF l = b.at[B_LOGO], w = b.at[B_APP];
        Ink logoInk = ink(b.surf, l.X, l.GetRight()), text = ink(b.surf, w.X, w.GetRight());
        check(std::fabs(logoInk.midY - text.midY) <= .5f, "logo middle against the capitals", s, logoInk.midY, text.midY);
        float mx = (logoInk.left + logoInk.right) / 2, want = l.X + l.Width / 2;
        check(std::fabs(mx - want) <= .5f, "logo middle in its highlight", s, mx, want);
        check(logoInk.top > 2.5f * s && logoInk.bottom < b.h - 2.5f * s, "logo height, inside the highlight", s, logoInk.bottom - logoInk.top, 14.5f * s);
        if (argc > 1) {
            sApp = L"Firefox";
            render(b);
            save(*b.surf.gb, wstring(argv[1]) + L"\\bar-" + std::to_wstring((int)(s * 100)) + L".png");
            sApp = L"HHH";
        }
    }
    checkUpdates();
    printf(failures ? "%d failed\n" : "All passed\n", failures);
    return failures ? 1 : 0;
}
