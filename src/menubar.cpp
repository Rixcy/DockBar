#include "common.h"
#include <iphlpapi.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <powrprof.h>
#include <cmath>

enum Id { B_LOGO, B_APP, B_FILE, B_EDIT, B_VIEW, B_WINDOW, B_HELP, B_TRAY, B_DOCKBAR, B_BATTERY, B_SOUND, B_NET, B_SEARCH, B_CONTROL, B_CLOCK, B_COUNT }; // from B_COUNT on: other programs' icons
enum Net { NET_NONE, NET_WIFI, NET_WIRED };

static struct Status {
    bool battery = false, charging = false, muted = false, sound = false;
    int percent = 0;
    float volume = 0;
    Net net = NET_NONE;
    wstring clock;
    bool operator==(const Status& o) const {
        return battery == o.battery && charging == o.charging && muted == o.muted && sound == o.sound && percent == o.percent &&
               volume == o.volume && net == o.net && clock == o.clock;
    }
} S;

struct Bar {
    HWND hwnd = nullptr;
    HMONITOR mon = nullptr;
    RECT mr{};
    float s = 1;
    int h = 28;
    float mid = 0;
    Surface surf;
    Backdrop backdrop;
    std::unique_ptr<G::Bitmap> glass;
    bool lightText = false, hidden = false;
    int hot = -1, open = -1, retries = 0;
    vector<TrayIcon> icons;
    vector<G::RectF> at;
};
static vector<std::unique_ptr<Bar>> bars;
static HWND sTarget = nullptr;      // the app whose name is shown
static wstring sApp = L"Desktop";

// ---------- Drawing ----------
static void logo(G::Graphics& g, float cx, float cy, float h, G::Color c) {
    // Apple's logo, h tall including the leaf. Outline from Simple Icons (CC0), on a 24-unit square.
    // (cx, cy) is its visual middle: the thin leaf weighs little, so centring the whole outline would leave the apple looking low.
    static const G::PointF body[] = {
        {12.15f, 6.90f}, {11.20f, 6.90f}, {9.74f, 5.82f}, {8.19f, 5.86f}, {6.15f, 5.88f}, {4.28f, 7.04f}, {3.23f, 8.87f},
        {1.11f, 12.54f}, {2.68f, 17.97f}, {4.75f, 20.96f}, {5.76f, 22.41f}, {6.96f, 24.05f}, {8.54f, 24.00f}, {10.06f, 23.93f},
        {10.63f, 23.01f}, {12.48f, 23.01f}, {14.31f, 23.01f}, {14.83f, 24.00f}, {16.44f, 23.96f}, {18.07f, 23.93f},
        {19.11f, 22.48f}, {20.11f, 21.01f}, {21.27f, 19.32f}, {21.75f, 17.69f}, {21.77f, 17.60f}, {21.74f, 17.58f},
        {18.59f, 16.38f}, {18.55f, 12.74f}, {18.53f, 9.70f}, {21.04f, 8.25f}, {21.15f, 8.18f}, {19.72f, 6.09f}, {17.53f, 5.86f},
        {16.76f, 5.81f}, {14.76f, 5.65f}, {13.09f, 6.90f}, {12.15f, 6.90f}};
    static const G::PointF leaf[] = {
        {15.53f, 3.83f}, {16.37f, 2.82f}, {16.93f, 1.40f}, {16.77f, 0.00f}, {15.57f, 0.05f}, {14.11f, 0.81f}, {13.24f, 1.82f},
        {12.46f, 2.71f}, {11.79f, 4.16f}, {11.97f, 5.53f}, {13.31f, 5.64f}, {14.68f, 4.84f}, {15.53f, 3.83f}};
    G::GraphicsPath p;
    p.AddBeziers(body, ARRAYSIZE(body));
    p.CloseFigure();
    p.StartFigure();
    p.AddBeziers(leaf, ARRAYSIZE(leaf));
    p.CloseFigure();
    G::Matrix m;
    // Use integer pixel centres and apply the half-pixel offset here. Wine ignores PixelOffsetModeHalf for filled paths.
    m.Translate(cx - .5f, cy - .5f);
    m.Scale(h / 24, h / 24);
    m.Translate(-12, -14.12f);
    p.Transform(&m);
    G::SolidBrush b(c);
    auto offset = g.GetPixelOffsetMode();
    g.SetPixelOffsetMode(G::PixelOffsetModeNone);
    g.FillPath(&b, &p);
    g.SetPixelOffsetMode(offset);
}
static G::Color fade(G::Color c, int a) { return G::Color((BYTE)a, c.GetR(), c.GetG(), c.GetB()); }

static void icon(G::Graphics& g, int id, G::RectF r, float cy, float s, G::Color c) {
    float cx = r.X + r.Width / 2;
    G::SolidBrush b(c), dim(fade(c, 80));
    G::Pen pen(c, 1.5f * s);
    pen.SetStartCap(G::LineCapRound); pen.SetEndCap(G::LineCapRound); pen.SetLineJoin(G::LineJoinRound);
    G::Pen faint(fade(c, 80), 1.5f * s);
    faint.SetStartCap(G::LineCapRound); faint.SetEndCap(G::LineCapRound);
    if (id == B_BATTERY) {
        float w = 22 * s, h = 11.5f * s, x = r.GetRight() - 8 * s - w - 2.5f * s, y = cy - h / 2;
        if (gP.barItems & BAR_PERCENT) drawText(g, std::to_wstring(S.percent) + L"%", F_TEXT, 12 * s, c, G::RectF(r.X, r.Y, x - r.X - 5 * s, r.Height), G::StringAlignmentFar);
        G::GraphicsPath o, f;
        roundRect(o, G::RectF(x, y, w, h), 3.4f * s);
        G::Pen op(fade(c, 130), 1.1f * s);
        g.DrawPath(&op, &o);
        g.FillPie(&dim, x + w - .4f * s, cy - 2.4f * s, 3.4f * s, 4.8f * s, -90, 180);
        float in = 2 * s, fw = max(1.5f * s, (w - 2 * in) * S.percent / 100);
        roundRect(f, G::RectF(x + in, y + in, fw, h - 2 * in), 1.6f * s);
        G::SolidBrush fill(S.charging ? G::Color(255, 52, 199, 89) : S.percent <= 20 ? G::Color(255, 255, 69, 58) : c);
        g.FillPath(&fill, &f);
        if (S.charging) {
            float bx = x + w / 2;
            G::PointF z[6] = {{bx + 1.6f * s, cy - 6 * s}, {bx - 3.4f * s, cy + .9f * s}, {bx - .3f * s, cy + .9f * s},
                              {bx - 1.6f * s, cy + 6 * s}, {bx + 3.4f * s, cy - .9f * s}, {bx + .3f * s, cy - .9f * s}};
            g.FillPolygon(&b, z, 6);
        }
    } else if (id == B_NET && S.net == NET_WIRED) {
        G::PointF a[3] = {{cx - 4.5f * s, cy - 4 * s}, {cx - 8.5f * s, cy}, {cx - 4.5f * s, cy + 4 * s}};
        G::PointF z[3] = {{cx + 4.5f * s, cy - 4 * s}, {cx + 8.5f * s, cy}, {cx + 4.5f * s, cy + 4 * s}};
        g.DrawLines(&pen, a, 3);
        g.DrawLines(&pen, z, 3);
        for (int i = -1; i <= 1; i++) g.FillEllipse(&b, cx + i * 3.4f * s - .95f * s, cy - .95f * s, 1.9f * s, 1.9f * s);
    } else if (id == B_NET) {
        float by = cy + 5 * s;
        bool on = S.net == NET_WIFI;
        G::Pen arc(on ? c : fade(c, 80), 2.1f * s);
        for (float rad : {11.f, 7.4f}) g.DrawArc(&arc, cx - rad * s, by - rad * s, 2 * rad * s, 2 * rad * s, 225, 90);
        g.FillPie(on ? &b : &dim, cx - 4.4f * s, by - 4.4f * s, 8.8f * s, 8.8f * s, 225, 90);
        if (!on) g.DrawLine(&pen, cx - 6 * s, cy - 6 * s, cx + 6 * s, cy + 6 * s);
    } else if (id == B_SOUND) {
        float x = cx - 8.5f * s;
        G::PointF sp[6] = {{x, cy - 2.4f * s}, {x + 3 * s, cy - 2.4f * s}, {x + 7 * s, cy - 6 * s}, {x + 7 * s, cy + 6 * s}, {x + 3 * s, cy + 2.4f * s}, {x, cy + 2.4f * s}};
        G::Pen j(c, 1.2f * s);
        j.SetLineJoin(G::LineJoinRound);
        g.FillPolygon(&b, sp, 6);
        g.DrawPolygon(&j, sp, 6);
        if (S.muted || !S.sound) g.DrawLine(&pen, x + 1 * s, cy - 6.5f * s, x + 14 * s, cy + 6.5f * s);
        else {
            int lvl = S.volume <= .005f ? 0 : S.volume < .34f ? 1 : S.volume < .67f ? 2 : 3;
            for (int i = 0; i < 3; i++) {
                float q = (3.2f + i * 3.1f) * s;
                g.DrawArc(i < lvl ? &pen : &faint, x + 7.2f * s - q, cy - q, 2 * q, 2 * q, -42, 84);
            }
        }
    } else if (id == B_SEARCH) {
        g.DrawEllipse(&pen, cx - 6 * s, cy - 6.5f * s, 9.6f * s, 9.6f * s);
        G::Pen hd(c, 1.9f * s);
        hd.SetStartCap(G::LineCapRound); hd.SetEndCap(G::LineCapRound);
        g.DrawLine(&hd, cx + 2.6f * s, cy + 2.2f * s, cx + 6 * s, cy + 5.8f * s);
    } else if (id == B_TRAY) {
        G::PointF v[3] = {{cx - 4.5f * s, cy - 2 * s}, {cx, cy + 2.5f * s}, {cx + 4.5f * s, cy - 2 * s}};
        g.DrawLines(&pen, v, 3);
    } else if (id == B_DOCKBAR) {
        // The bar and three tiles from the DockBar mark, in the menu bar's ink.
        G::GraphicsPath p;
        roundRect(p, G::RectF(cx - 9 * s, cy - 7 * s, 18 * s, 2.5f * s), 1.25f * s);
        roundRect(p, G::RectF(cx - 3.5f * s, cy, 7 * s, 7 * s), 2 * s);
        for (int side : {-1, 1})
            roundRect(p, G::RectF(cx + (side * 6.75f - 2.25f) * s, cy + 2.5f * s, 4.5f * s, 4.5f * s), 1.3f * s);
        g.FillPath(&b, &p);
    } else if (id == B_CONTROL) {
        for (int i = 0; i < 2; i++) {
            float y = cy + (i ? 1.2f : -6.6f) * s;
            G::GraphicsPath p;
            roundRect(p, G::RectF(cx - 7.5f * s, y, 15 * s, 5.6f * s), 2.8f * s);
            G::Pen t(c, 1.2f * s);
            if (i) g.FillPath(&b, &p); else g.DrawPath(&t, &p);
            if (i) { // knock the knob out of the filled switch
                g.SetCompositingMode(G::CompositingModeSourceOver);
                bool lightInk = c.GetR() > 128;
                G::SolidBrush k(lightInk ? G::Color(255, 70, 72, 80) : G::Color(255, 245, 245, 247));
                g.FillEllipse(&k, cx + 2.9f * s, y + .9f * s, 3.8f * s, 3.8f * s);
            } else g.FillEllipse(&b, cx - 6.5f * s, y + .9f * s, 3.8f * s, 3.8f * s);
        }
    }
}

static void render(Bar& b) {
    float s = b.s, x = 10 * s, px = 13.5f * s, H = (float)b.h, W = (float)(b.mr.right - b.mr.left);
    b.surf.ensure((int)W, b.h);
    auto g = b.surf.gfx();
    g->DrawImage(b.glass.get(), G::Rect(0, 0, (int)W, b.h), 0, 0, (int)W, b.h, G::UnitPixel);
    G::Color c = b.lightText ? G::Color(255, 255, 255, 255) : G::Color(255, 18, 18, 20);

    if (!b.mid) b.mid = capMiddle(F_TEXT, px, b.h); // bar size and DPI are fixed until the next rebuild

    b.icons = trayIcons(true);
    b.at.assign(B_COUNT + b.icons.size(), G::RectF());
    wstring app = sApp.size() > 40 ? sApp.substr(0, 39) + L"\u2026" : sApp;
    const wstring label[] = {L"", app, L"File", L"Edit", L"View", L"Window", L"Help"};
    // Right side first, so a long app name can give way.
    float rx = W - 6 * s;
    auto put = [&](int id, float w) { rx -= w; b.at[id] = G::RectF(rx, 0, w, H); };
    put(B_CLOCK, textWidth(S.clock, F_TEXT, px) + 16 * s);
    int show = gP.barItems;
    if (show & BAR_CONTROL) put(B_CONTROL, 34 * s);
    if (show & BAR_SEARCH) put(B_SEARCH, 30 * s);
    if (show & BAR_NET) put(B_NET, 36 * s);
    if (S.sound && show & BAR_SOUND) put(B_SOUND, 38 * s);
    if (S.battery && show & BAR_BATTERY) put(B_BATTERY, (!(show & BAR_PERCENT) ? 38 : S.percent == 100 ? 74 : 66) * s);
    put(B_DOCKBAR, 32 * s);
    for (int i = (int)b.icons.size(); i-- && rx > W / 2;) put(B_COUNT + i, 30 * s);
    if (hasTrayIcons()) put(B_TRAY, 28 * s);
    for (int i = B_LOGO; i <= (show & BAR_MENUS ? B_HELP : B_APP); i++) {
        float w = i == B_LOGO ? 34 * s : textWidth(label[i], i == B_APP ? F_BOLD : F_TEXT, px) + 20 * s;
        if (x + w > rx) break;
        b.at[i] = G::RectF(x, 0, w, H);
        x += w;
    }
    for (int i = 0; i < (int)b.at.size(); i++) {
        G::RectF r = b.at[i];
        if (r.Width <= 0) continue;
        if (i == b.open || i == b.hot) {
            G::RectF q(r.X, 2.5f * s, r.Width, H - 5 * s);
            G::GraphicsPath p;
            roundRect(p, q, 5 * s);
            G::SolidBrush br(b.lightText ? G::Color(i == b.open ? 72 : 36, 255, 255, 255) : G::Color(i == b.open ? 40 : 20, 0, 0, 0));
            g->FillPath(&br, &p);
        }
        if (i == B_LOGO) logo(*g, r.X + r.Width / 2, b.mid, 14.5f * s, c);
        else if (i <= B_HELP) drawText(*g, label[i], i == B_APP ? F_BOLD : F_TEXT, px, c, r, G::StringAlignmentCenter);
        else if (i == B_CLOCK) drawText(*g, S.clock, F_TEXT, px, c, r, G::StringAlignmentCenter);
        else if (i >= B_COUNT) drawSmallIcon(*g, b.icons[i - B_COUNT].image, G::RectF(r.X + (r.Width - 16 * s) / 2, b.mid - 8 * s, 16 * s, 16 * s), c);
        else icon(*g, i, r, b.mid, s, c);
    }
    g.reset();
    b.surf.present(b.hwnd, b.mr.left, b.mr.top);
}
static void renderAll() { for (auto& b : bars) if (!b->hidden) render(*b); }

// ---------- Menus ----------
static void toTarget(const vector<WORD>& keys) {
    if (sTarget && IsWindow(sTarget) && GetForegroundWindow() != sTarget &&
        GetAncestor(GetForegroundWindow(), GA_ROOTOWNER) != sTarget) { activateWindow(sTarget); Sleep(60); }
    sendKeys(keys);
}
static MenuItem key(const wchar_t* t, const wchar_t* shown, vector<WORD> k, bool en = true) {
    MenuItem m;
    m.text = t; m.key = shown; m.enabled = en;
    m.fn = [k] { toTarget(k); };
    return m;
}
static MenuItem act(const wchar_t* t, std::function<void()> f, bool en = true, bool chk = false) {
    MenuItem m;
    m.text = t; m.fn = f; m.enabled = en; m.checked = chk;
    return m;
}
static void power(UINT flags, const wchar_t* ask) {
    if (ask && MessageBoxW(gCtl, ask, APP_NAME, MB_YESNO | MB_ICONQUESTION | MB_SETFOREGROUND | MB_TOPMOST | MB_DEFBUTTON2) != IDYES) return;
    HANDLE t;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &t)) {
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        LookupPrivilegeValueW(nullptr, L"SeShutdownPrivilege", &tp.Privileges[0].Luid);
        AdjustTokenPrivileges(t, FALSE, &tp, 0, nullptr, nullptr);
        CloseHandle(t);
    }
    if (!flags && !ask) SetSuspendState(FALSE, FALSE, FALSE);
    else ExitWindowsEx(flags, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED); // apps may still ask to save
}
static vector<MenuItem> menuFor(int id) {
    vector<MenuItem> v;
    HWND t = sTarget;
    bool has = t && IsWindow(t);
    bool terminal = has && (id == B_FILE || id == B_EDIT) && isTerminal(t);
    bool doc = has && !terminal;
    const WORD C = VK_CONTROL, A = VK_MENU, SH = VK_SHIFT;
    auto off = [] {
        MenuItem m = act(L"Turn Off DockBar", turnOff);
        if (gHotkey) m.key = L"Ctrl+Alt+F12";
        return m;
    };
    switch (id) {
    case B_DOCKBAR:
        v.push_back(act(L"DockBar Settings\u2026", showSettings));
        v.push_back(act(L"Add Separator", dockAddSeparator));
        v.push_back(menuSep());
        v.push_back(off());
        break;
    case B_LOGO:
        v.push_back(act(L"About This PC", [] { openUri(L"ms-settings:about"); }));
        v.push_back(menuSep());
        v.push_back(act(L"DockBar Settings\u2026", showSettings));
        v.push_back(act(L"System Settings\u2026", [] { openUri(L"ms-settings:"); }));
        v.push_back(act(L"Microsoft Store\u2026", [] { openUri(L"ms-windows-store:"); }));
        v.push_back(menuSep());
        v.push_back(act(L"Task Manager\u2026", [] { openUri(L"taskmgr.exe"); }));
        v.push_back(act(L"Show Windows Taskbar for 10 Seconds", taskbarPeek));
        v.push_back(menuSep());
        v.push_back(act(L"Start with Windows", [] { setStartWithWindows(!startsWithWindows()); }, true, startsWithWindows()));
        { MenuItem m = act(L"Mac Keyboard Shortcuts", toggleMacKeys, true, macKeysOn()); m.key = L"Alt = Command"; v.push_back(m); }
        v.push_back(off());
        v.push_back(menuSep());
        v.push_back(act(L"Sleep", [] { power(0, nullptr); }));
        v.push_back(act(L"Restart\u2026", [] { power(EWX_REBOOT, L"Restart this PC now?"); }));
        v.push_back(act(L"Shut Down\u2026", [] { power(EWX_SHUTDOWN | EWX_POWEROFF | EWX_HYBRID_SHUTDOWN, L"Shut down this PC now?"); }));
        v.push_back(menuSep());
        v.push_back(act(L"Lock Screen", [] { LockWorkStation(); }));
        v.push_back(act(L"Sign Out\u2026", [] { power(EWX_LOGOFF, L"Sign out of Windows now?"); }));
        break;
    case B_APP:
        v.push_back(act((L"Hide " + sApp).c_str(), [t] { ShowWindowAsync(t, SW_MINIMIZE); }, has));
        v.push_back(act(L"Hide Others", [t] { for (HWND h : appWindows()) if (h != t) ShowWindowAsync(h, SW_SHOWMINNOACTIVE); }, has));
        v.push_back(menuSep());
        { MenuItem m = act((L"Quit " + sApp).c_str(), [t] { PostMessageW(t, WM_SYSCOMMAND, SC_CLOSE, 0); }, has); m.key = L"Alt+F4"; v.push_back(m); }
        break;
    case B_FILE:
        if (!has) { v.push_back(act(L"New File Explorer Window", [] { openUri(L"explorer.exe"); })); break; }
        v.push_back(key(L"New", L"Ctrl+N", {C, 'N'}, doc));
        v.push_back(key(L"Open\u2026", L"Ctrl+O", {C, 'O'}, doc));
        v.push_back(menuSep());
        v.push_back(key(L"Save", L"Ctrl+S", {C, 'S'}, doc));
        v.push_back(key(L"Print\u2026", L"Ctrl+P", {C, 'P'}, doc));
        v.push_back(menuSep());
        v.push_back(act(L"Close Window", [t] { PostMessageW(t, WM_SYSCOMMAND, SC_CLOSE, 0); }));
        break;
    case B_EDIT:
        v.push_back(key(L"Undo", L"Ctrl+Z", {C, 'Z'}, doc));
        v.push_back(key(L"Redo", L"Ctrl+Y", {C, 'Y'}, doc));
        v.push_back(menuSep());
        v.push_back(key(L"Cut", L"Ctrl+X", {C, 'X'}, doc));
        // In a terminal, plain Ctrl+C would stop the running command.
        if (terminal) {
            v.push_back(key(L"Copy", L"Ctrl+Shift+C", {C, SH, 'C'}));
            v.push_back(key(L"Paste", L"Ctrl+Shift+V", {C, SH, 'V'}));
        } else {
            v.push_back(key(L"Copy", L"Ctrl+C", {C, 'C'}, doc));
            v.push_back(key(L"Paste", L"Ctrl+V", {C, 'V'}, doc));
        }
        v.push_back(key(L"Select All", L"Ctrl+A", {C, 'A'}, doc));
        v.push_back(menuSep());
        v.push_back(key(L"Find\u2026", L"Ctrl+F", {C, 'F'}, doc));
        v.push_back(key(L"Emoji & Symbols", L"Win+.", {VK_LWIN, VK_OEM_PERIOD}, has));
        break;
    case B_VIEW:
        v.push_back(key(L"Zoom In", L"Ctrl++", {C, VK_OEM_PLUS}, has));
        v.push_back(key(L"Zoom Out", L"Ctrl+\u2212", {C, VK_OEM_MINUS}, has));
        v.push_back(key(L"Actual Size", L"Ctrl+0", {C, '0'}, has));
        v.push_back(menuSep());
        v.push_back(key(L"Full Screen", L"F11", {VK_F11}, has));
        break;
    case B_WINDOW: {
        v.push_back(act(L"Minimize", [t] { ShowWindowAsync(t, SW_MINIMIZE); }, has));
        v.push_back(act(L"Zoom", [t] { ShowWindowAsync(t, IsZoomed(t) ? SW_RESTORE : SW_MAXIMIZE); }, has));
        v.push_back(menuSep());
        v.push_back(key(L"Mission Control", L"Win+Tab", {VK_LWIN, VK_TAB}));
        v.push_back(key(L"Show Desktop", L"Win+D", {VK_LWIN, 'D'}));
        auto w = appWindows();
        if (!w.empty()) v.push_back(menuSep());
        for (size_t i = 0; i < w.size() && i < 14; i++) {
            WCHAR b[160] = {};
            GetWindowTextW(w[i], b, 160);
            wstring s = b;
            if (s.size() > 48) s = s.substr(0, 47) + L"\u2026";
            HWND h = w[i];
            v.push_back(act(s.c_str(), [h] { activateWindow(h); }, true, h == t));
        }
        break;
    }
    case B_HELP:
        v.push_back(key(L"Help for This App", L"F1", {VK_F1}, has));
        v.push_back(act(L"Windows Help", [] { openUri(L"ms-contact-support:"); }));
        break;
    case B_TRAY:
        for (auto& t : trayIcons()) {
            MenuItem m;
            m.text = t.label();
            if (lower(m.text).find(lower(t.app)) == wstring::npos) m.key = t.app;
            m.image = t.image;
            m.click = [t](bool right) { trayClick(t, right); };
            m.pinned = t.pinned;
            m.pin = [t] { trayPin(t, !t.pinned); };
            v.push_back(m);
        }
        break;
    }
    (void)A;
    return v;
}

// ---------- Sound ----------
template <class F> static bool withVolume(F f) {
    static IMMDeviceEnumerator* en = nullptr;
    if (!en && FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en))) return false;
    IMMDevice* d = nullptr;
    IAudioEndpointVolume* v = nullptr;
    bool ok = false;
    if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eMultimedia, &d)) && d) {
        if (SUCCEEDED(d->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, (void**)&v)) && v) { f(v); ok = true; v->Release(); }
        d->Release();
    }
    return ok;
}

// ---------- Window ----------
static bool hasMenu(int id) { return id >= B_LOGO && id <= B_DOCKBAR; }
static void openFor(Bar& b, int id) {
    G::RectF r = b.at[id];
    POINT a{b.mr.left + (LONG)r.X, b.mr.top + b.h + (LONG)(1 * b.s)};
    Bar* pb = &b;
    auto items = menuFor(id);
    if (items.empty()) return;
    openMenu(items, a, MENU_BELOW, [pb] {
        for (auto& x : bars) if (x.get() == pb) { pb->open = -1; render(*pb); }
    });
    b.open = id;
    b.hot = -1;
    render(b);
}
static void iconClicked(Bar& b, int i, bool right) {
    TrayIcon t = b.icons[i - B_COUNT]; // a copy: the click can change the list
    trayClick(t, right);
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    Bar* b = nullptr;
    for (auto& x : bars) if (x->hwnd == h) b = x.get();
    if (!b) return DefWindowProcW(h, m, w, l);
    auto hit = [&](LPARAM lp) {
        float x = (float)GET_X_LPARAM(lp);
        for (int i = 0; i < (int)b->at.size(); i++) if (b->at[i].Width > 0 && x >= b->at[i].X && x < b->at[i].GetRight()) return i;
        return -1;
    };
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        int i = hit(l);
        if (b->open >= 0 && hasMenu(i) && i != b->open) openFor(*b, i); // slide between open menus
        else if (i != b->hot) { b->hot = i; render(*b); }
        return 0;
    }
    case WM_MOUSELEAVE: if (b->hot >= 0) { b->hot = -1; render(*b); } return 0;
    case WM_LBUTTONDOWN: {
        int i = hit(l), was = b->open;
        closeMenu();
        if (i != B_SEARCH) closeSpotlight();
        if (hasMenu(i) && i != was) openFor(*b, i);
        return 0;
    }
    case WM_LBUTTONUP: {
        int i = hit(l);
        if (i == B_BATTERY || i == B_NET || i == B_SOUND || i == B_CONTROL) sendKeys({VK_LWIN, 'A'});
        else if (i == B_SEARCH) toggleSpotlight();
        else if (i == B_CLOCK) sendKeys({VK_LWIN, 'N'});
        else if (i >= B_COUNT) iconClicked(*b, i, false);
        return 0;
    }
    case WM_RBUTTONUP: {
        int i = hit(l);
        closeSpotlight();
        if (i == B_DOCKBAR) openFor(*b, i);
        else if (i == B_SOUND) openUri(L"ms-settings:sound");
        else if (i == B_NET) openUri(L"ms-settings:network");
        else if (i == B_BATTERY) openUri(L"ms-settings:powersleep");
        else if (i == B_SEARCH) sendKeys({VK_LWIN, 'S'});
        else if (i == B_CLOCK) openUri(L"ms-settings:dateandtime");
        else if (i >= B_COUNT) iconClicked(*b, i, true);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(h, &p);
        if (hit(MAKELPARAM(p.x, p.y)) == B_SOUND) {
            float d = GET_WHEEL_DELTA_WPARAM(w) / 120.0f * .04f;
            withVolume([&](IAudioEndpointVolume* v) {
                float c = 0;
                v->GetMasterVolumeLevelScalar(&c);
                v->SetMasterVolumeLevelScalar(min(1.f, max(0.f, c + d)), nullptr);
                if (d > 0) v->SetMute(FALSE, nullptr);
            });
            barsStatus();
        }
        return 0;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

static RECT want(const Bar& b) { return {b.mr.left, b.mr.top, b.mr.right, b.mr.top + b.h}; }

static bool wanted(HMONITOR m) { return gP.bar && (gP.barAll || m == primaryMonitor()); }
int barHeight(HMONITOR m) { return wanted(m) ? (int)(28 * dpiScale(m) + .5f) : 0; }
static void style(Bar& b) {
    int alpha = 255 * (100 - gP.barClear) / 100;
    float lum = 0;
    std::unique_ptr<G::Bitmap> probe(b.backdrop.strip(want(b), 0, 0, &lum));
    // With the automatic theme the bar goes light or dark to suit the wallpaper behind it, as on a Mac.
    DWORD tint = themeTint(gP.theme ? uiDark() : lum < .6f);
    b.glass.reset(b.backdrop.strip(want(b), tint, alpha, &lum));
    b.lightText = lum < .6f;
}
void barsRestyle() {
    for (auto& b : bars) { style(*b); if (!b->hidden) render(*b); }
}

void barsCreate() {
    barsStatus();
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM) -> BOOL {
        if (!wanted(m)) return TRUE;
        std::unique_ptr<Bar> b(new Bar);
        b->mon = m;
        b->mr = monInfo(m).rcMonitor;
        b->s = dpiScale(m);
        b->h = barHeight(m);
        b->backdrop = makeBackdrop(m);
        style(*b);
        b->hwnd = makeOverlay(L"DockBarMenuBar", proc, nullptr);
        bars.push_back(std::move(b));
        return TRUE;
    }, 0);
    for (auto& b : bars) {
        appbarSet(b->hwnd, ABE_TOP, want(*b));
        render(*b);
        ShowWindow(b->hwnd, SW_SHOWNOACTIVATE);
    }
}
void barsDestroy() {
    closeMenu();
    auto old = std::move(bars);
    bars.clear();
    for (auto& b : old) { appbarRemove(b->hwnd); DestroyWindow(b->hwnd); }
}
void barsHideFor(HMONITOR fs) {
    for (auto& b : bars) {
        bool hide = fs && b->mon == fs;
        if (hide == b->hidden) continue;
        b->hidden = hide;
        ShowWindow(b->hwnd, hide ? SW_HIDE : SW_SHOWNOACTIVATE);
        if (!hide) { SetWindowPos(b->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); render(*b); }
    }
}
void barsCheckWorkArea() {
    for (auto& b : bars) {
        if (monInfo(b->mon).rcWork.top >= b->mr.top + b->h) { b->retries = 0; continue; }
        if (b->retries++ < 5) appbarSet(b->hwnd, ABE_TOP, want(*b)); // Explorer lost our reservation; ask again, a few times
    }
}
void barsForeground(HWND h) {
    if (!gP.bar) return;
    HWND r = h ? GetAncestor(h, GA_ROOTOWNER) : nullptr;
    if (!r) r = h;
    if (h && isDesktopWindow(r)) sTarget = nullptr;
    else if (r && isAppWindow(r)) sTarget = r;
    else if (sTarget && (!IsWindow(sTarget) || !IsWindowVisible(sTarget) || IsIconic(sTarget))) sTarget = nullptr;
    else return; // Start, Search and similar panels keep the current app's name
    wstring name = sTarget ? appName(identOf(sTarget)) : L"Desktop";
    if (name == sApp) return;
    sApp = std::move(name);
    renderAll();
}

// ---------- Other programs' icons ----------
void barsTray() {
    for (auto& b : bars) {
        if (b->open != B_TRAY) continue;
        auto v = menuFor(B_TRAY);
        if (v.empty()) closeMenu(); else updateMenu(v);
        break;
    }
    // Icons behind the arrow can change many times a second; only redraw for what the bar itself shows.
    static vector<std::shared_ptr<G::Bitmap>> shown;
    static bool arrow = false;
    vector<std::shared_ptr<G::Bitmap>> now;
    for (auto& t : trayIcons(true)) now.push_back(t.image.bmp);
    bool more = hasTrayIcons();
    if (now == shown && more == arrow) return;
    shown = now;
    arrow = more;
    renderAll();
}
bool barsTrayRect(const TrayIcon& t, RECT& r) {
    POINT p;
    GetCursorPos(&p);
    HMONITOR m = MonitorFromPoint(p, MONITOR_DEFAULTTOPRIMARY); // the bar that was just clicked
    for (auto& b : bars) {
        if (b->mon != m || b->at.empty()) continue;
        G::RectF q = b->at[B_TRAY];
        for (size_t i = 0; i < b->icons.size(); i++)
            if (b->icons[i].hwnd == t.hwnd && b->icons[i].uid == t.uid && b->icons[i].guid == t.guid) q = b->at[B_COUNT + i];
        if (q.Width <= 0) return false;
        r = {b->mr.left + (LONG)q.X, b->mr.top, b->mr.left + (LONG)q.GetRight(), b->mr.top + b->h};
        return true;
    }
    return false;
}

static Net network() {
    ULONG n = 32768;
    vector<BYTE> buf(n);
    auto* a = (IP_ADAPTER_ADDRESSES*)buf.data();
    ULONG fl = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG e = GetAdaptersAddresses(AF_UNSPEC, fl, nullptr, a, &n);
    if (e == ERROR_BUFFER_OVERFLOW) { buf.resize(n); a = (IP_ADAPTER_ADDRESSES*)buf.data(); e = GetAdaptersAddresses(AF_UNSPEC, fl, nullptr, a, &n); }
    if (e) return NET_NONE;
    Net r = NET_NONE;
    ULONG best = ~0u;
    for (; a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || !a->FirstGatewayAddress) continue;
        if (a->IfType == IF_TYPE_IEEE80211 && a->Ipv4Metric <= best) { r = NET_WIFI; best = a->Ipv4Metric; }
        else if (a->IfType == IF_TYPE_ETHERNET_CSMACD && a->Ipv4Metric < best) { r = NET_WIRED; best = a->Ipv4Metric; }
    }
    return r;
}
static wstring clockText() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    WCHAR d[64] = {}, c[64] = {}, order[4] = {};
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IDATE, order, 4);
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &t, order[0] == L'1' ? L"ddd d MMM" : L"ddd MMM d", d, 64, nullptr);
    DWORD fl = (gP.barItems & BAR_SECONDS ? 0 : TIME_NOSECONDS) | (gP.clock == 24 ? TIME_FORCE24HOURFORMAT | TIME_NOTIMEMARKER : 0);
    const wchar_t* fmt = gP.clock != 12 ? nullptr : gP.barItems & BAR_SECONDS ? L"h:mm:ss tt" : L"h:mm tt";
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, fmt ? 0 : fl, &t, fmt, c, 64);
    if (fmt && !GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &t, L"tt", order, 4)) wcscat(c, t.wHour < 12 ? L"AM" : L"PM"); // some regions have no AM/PM
    return gP.barItems & BAR_DATE ? wstring(d) + L"  " + c : c;
}
void barsStatus(bool itemsChanged) {
    if (!gP.bar) return;
    Status n = S;
    n.clock = clockText();
    SYSTEM_POWER_STATUS p{};
    if ((gP.barItems & BAR_BATTERY) && GetSystemPowerStatus(&p)) {
        n.battery = !(p.BatteryFlag & 128) && p.BatteryFlag != 255 && p.BatteryLifePercent <= 100;
        n.charging = p.ACLineStatus == 1;
        n.percent = n.battery ? p.BatteryLifePercent : 0;
    }
    n.sound = (gP.barItems & BAR_SOUND) && withVolume([&](IAudioEndpointVolume* v) {
        BOOL m = FALSE;
        v->GetMasterVolumeLevelScalar(&n.volume);
        v->GetMute(&m);
        n.muted = m;
    });
    static double netAt = -100;
    if ((gP.barItems & BAR_NET) && nowSec() - netAt > 5) { n.net = network(); netAt = nowSec(); }
    if (!itemsChanged && n == S) return;
    S = n;
    renderAll();
}
