// Mac-style title bars, laid over the ones Windows draws for other programs. The programs themselves are left alone, so there is
// nothing to put back.
#include "common.h"

namespace {
struct Look {               // everything the picture depends on
    int w = 0, h = 0, hot = -1, press = -1;
    float s = 1;
    bool active = false, square = false, dark = false, can[3] = {};
    DWORD tint = 0;
    wstring title;
    bool operator==(const Look& o) const {
        return w == o.w && h == o.h && hot == o.hot && press == o.press && s == o.s && active == o.active && square == o.square &&
               dark == o.dark && std::equal(can, can + 3, o.can) && tint == o.tint && title == o.title;
    }
};
struct Title {
    HWND target = nullptr;
    HWND bar = nullptr;     // the whole picture; clicks pass through to the real title bar, so dragging and snapping are Windows' own
    HWND ends = nullptr;    // the same picture, cut down to the Mac buttons and the Windows buttons it covers; this one takes clicks
    RECT at{};
    Look look;
    Surface surf;
    ~Title() { DestroyWindow(ends); DestroyWindow(bar); }
};
vector<std::unique_ptr<Title>> titles;
HWINEVENTHOOK hook;

const float LEFT = 76, RIGHT = 150; // widths of the two ends; Windows' own three buttons take 138

G::RectF lightRect(int i, const Look& k) { return G::RectF((12 + i * 20) * k.s, (k.h - 12 * k.s) / 2, 12 * k.s, 12 * k.s); }
int lightAt(const Title& t, POINT screen) {
    for (int i = 0; i < 3; i++) {
        G::RectF r = lightRect(i, t.look);
        r.Inflate(4 * t.look.s, 6 * t.look.s);
        if (r.Contains((float)(screen.x - t.at.left), (float)(screen.y - t.at.top))) return i;
    }
    return -1;
}

DWORD integrity(HANDLE process) { // 0 when Windows won't say
    HANDLE token;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return 0;
    alignas(TOKEN_MANDATORY_LABEL) BYTE b[128];
    DWORD n = 0, level = 0;
    if (GetTokenInformation(token, TokenIntegrityLevel, b, sizeof b, &n)) {
        PSID sid = ((TOKEN_MANDATORY_LABEL*)b)->Label.Sid;
        level = *GetSidSubAuthority(sid, *GetSidSubAuthorityCount(sid) - 1);
    }
    CloseHandle(token);
    return level;
}
bool takesOurClicks(HWND h) { // Windows drops messages to programs that run as administrator, so our buttons would do nothing
    static const DWORD ours = integrity(GetCurrentProcess());
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return false;
    DWORD level = integrity(p);
    CloseHandle(p);
    return level && level <= ours;
}

// Browsers, File Explorer and many others draw their own title bar inside the client area, often with tabs in it. They keep it.
bool titleRect(HWND h, RECT& r) {
    if (!IsWindowVisible(h) || IsIconic(h) || (GetWindowLongPtrW(h, GWL_STYLE) & WS_CAPTION) != WS_CAPTION ||
        (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) || isCloaked(h)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId()) return false;
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)) && !GetWindowRect(h, &r)) return false;
    HMONITOR m = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
    if (IsZoomed(h)) { // the frame of a maximised window hangs over the edges of the screen
        RECT a = monInfo(m).rcWork;
        r = {max(r.left, a.left), max(r.top, a.top), min(r.right, a.right), r.bottom};
    }
    POINT client{0, 0};
    ClientToScreen(h, &client);
    r.bottom = client.y;
    if (GetMenu(h)) { // a menu bar comes between the two
        TITLEBARINFO bar{};
        bar.cbSize = sizeof bar;
        if (!GetTitleBarInfo(h, &bar)) return false;
        r.bottom = min(r.bottom, bar.rcTitleBar.bottom);
    }
    float s = dpiScale(m);
    return r.bottom - r.top >= 20 * s && r.bottom - r.top <= 64 * s && r.right - r.left >= (LEFT + 46) * s;
}

void render(Title& t) {
    const Look& k = t.look;
    Palette pal = palette();
    float w = (float)k.w, h = (float)k.h, s = k.s;
    t.surf.ensure(k.w, k.h);
    t.surf.clear();
    auto g = t.surf.gfx();
    G::GraphicsPath shape;
    roundRect(shape, G::RectF(0, 0, w, h * 2), k.square ? 0 : 8 * s); // only the top corners fall inside the picture
    G::SolidBrush back(G::Color(255, k.tint >> 16 & 255, k.tint >> 8 & 255, k.tint & 255)), line(pal.line);
    g->FillPath(&back, &shape);
    g->FillRectangle(&line, 0.f, h - 1, w, 1.f);
    float px = 13 * s, side = LEFT * s;
    drawText(*g, k.title, F_BOLD, px, k.active ? pal.text : pal.sub, G::RectF(side, h / 2 - capMiddle(F_BOLD, px, k.h), w - 2 * side, h),
             G::StringAlignmentCenter);
    for (int i = 0; i < 3; i++) drawLight(*g, i, lightRect(i, k), k.can[i] && (k.active || k.hot >= 0), k.can[i] && k.hot >= 0, k.press == i && k.hot == i);
}

void stack(Title& t) { // keep both windows directly above the program's own, and below whatever covers it
    const UINT keep = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    LONG_PTR top = GetWindowLongPtrW(t.target, GWL_EXSTYLE) & WS_EX_TOPMOST;
    HWND below = t.target;
    for (HWND h : {t.bar, t.ends}) {
        if ((GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOPMOST) != top) SetWindowPos(h, top ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, keep);
        HWND above = GetWindow(below, GW_HWNDPREV);
        if (above != h) SetWindowPos(h, above ? above : HWND_TOP, 0, 0, 0, 0, keep);
        below = h;
    }
}

void place(Title& t, RECT r) {
    typedef BOOL(WINAPI * Fn)(HWND);
    static Fn snapped = (Fn)(void*)GetProcAddress(GetModuleHandleW(L"user32"), "IsWindowArranged");
    Look k;
    k.w = r.right - r.left;
    k.h = r.bottom - r.top;
    k.hot = t.look.hot;
    k.press = t.look.press;
    k.s = dpiScale(MonitorFromWindow(t.target, MONITOR_DEFAULTTONEAREST));
    k.active = GetForegroundWindow() == t.target;
    k.square = IsZoomed(t.target) || (snapped && snapped(t.target)); // Windows squares these corners off too
    k.dark = uiDark();
    k.tint = themeTint(k.dark);
    LONG_PTR style = GetWindowLongPtrW(t.target, GWL_STYLE);
    k.can[0] = style & WS_SYSMENU;
    k.can[1] = k.can[0] && (style & WS_MINIMIZEBOX);
    k.can[2] = k.can[0] && (style & WS_MAXIMIZEBOX);
    WCHAR title[256] = {};
    GetWindowTextW(t.target, title, 256);
    k.title = title;

    bool sized = k.w != t.look.w || k.h != t.look.h || k.s != t.look.s, moved = !EqualRect(&r, &t.at);
    bool redraw = !(k == t.look);
    t.at = r;
    t.look = std::move(k);
    if (sized) {
        HRGN cut = CreateRectRgn(0, 0, (int)(LEFT * t.look.s), t.look.h);
        HRGN right = CreateRectRgn(max(t.look.w - (int)(RIGHT * t.look.s), 0), 0, t.look.w, t.look.h);
        CombineRgn(cut, cut, right, RGN_OR);
        DeleteObject(right);
        SetWindowRgn(t.ends, cut, FALSE); // Windows owns the region now
    }
    if (redraw) render(t);
    if (redraw || moved) for (HWND h : {t.bar, t.ends}) t.surf.present(h, r.left, r.top);
    stack(t);
    for (HWND h : {t.bar, t.ends}) if (!IsWindowVisible(h)) ShowWindow(h, SW_SHOWNOACTIVATE);
}

void press(HWND h, int light) {
    WPARAM what = light == 0 ? SC_CLOSE : light == 1 ? SC_MINIMIZE : IsZoomed(h) ? SC_RESTORE : SC_MAXIMIZE;
    PostMessageW(h, WM_SYSCOMMAND, what, 0);
}

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto* t = (Title*)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (!t || h != t->ends) return DefWindowProcW(h, m, w, l);
    auto light = [&](LPARAM client) {
        POINT p{GET_X_LPARAM(client), GET_Y_LPARAM(client)};
        ClientToScreen(h, &p);
        return lightAt(*t, p);
    };
    auto set = [&](int hot, int pressed) {
        if (hot == t->look.hot && pressed == t->look.press) return;
        t->look.hot = hot;
        t->look.press = pressed;
        render(*t);
        for (HWND x : {t->bar, t->ends}) t->surf.present(x, t->at.left, t->at.top);
    };
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_NCHITTEST: return lightAt(*t, {GET_X_LPARAM(l), GET_Y_LPARAM(l)}) >= 0 ? HTCLIENT : HTCAPTION;
    case WM_NCLBUTTONDOWN: case WM_NCLBUTTONDBLCLK: case WM_NCRBUTTONDOWN: case WM_NCRBUTTONUP:
        // Away from the Mac buttons this is plain title bar, so the program gets the click as if it had landed on its own.
        if (m == WM_NCLBUTTONDOWN || m == WM_NCRBUTTONDOWN) activateWindow(t->target);
        if (IsWindowEnabled(t->target)) PostMessageW(t->target, m, HTCAPTION, l);
        return 0;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT e{sizeof e, TME_LEAVE, h, 0};
        TrackMouseEvent(&e);
        set(light(l), t->look.press);
        return 0;
    }
    case WM_MOUSELEAVE: set(-1, t->look.press); return 0;
    case WM_LBUTTONDOWN: SetCapture(h); set(light(l), light(l)); return 0;
    case WM_LBUTTONUP: {
        int i = light(l), was = t->look.press;
        ReleaseCapture();
        if (i < 0 || i != was || !t->look.can[i]) return 0;
        if (IsWindowEnabled(t->target)) press(t->target, i);
        else activateWindow(t->target); // it is waiting for an answer in a dialog, so show that instead
        return 0;
    }
    case WM_CAPTURECHANGED: set(t->look.hot, -1); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void update(HWND h) {
    auto it = std::find_if(titles.begin(), titles.end(), [h](const std::unique_ptr<Title>& t) { return t->target == h; });
    RECT r;
    if (!titleRect(h, r)) { if (it != titles.end()) titles.erase(it); return; }
    if (it == titles.end()) {
        if (!takesOurClicks(h)) return;
        std::unique_ptr<Title> t(new Title);
        t->target = h;
        t->bar = makeOverlay(L"DockBarTitle", proc, t.get());
        t->ends = makeOverlay(L"DockBarTitle", proc, t.get());
        SetWindowLongPtrW(t->bar, GWL_EXSTYLE, GetWindowLongPtrW(t->bar, GWL_EXSTYLE) | WS_EX_TRANSPARENT);
        BOOL off = FALSE; // these belong to a program's window, so a peek at another one hides them too
        for (HWND x : {t->bar, t->ends}) DwmSetWindowAttribute(x, DWMWA_EXCLUDED_FROM_PEEK, &off, sizeof off);
        titles.push_back(std::move(t));
        it = titles.end() - 1;
    }
    place(**it, r);
}
} // namespace

void drawLight(G::Graphics& g, int i, G::RectF r, bool lit, bool glyph, bool pressed) {
    static const DWORD COLOURS[3] = {0xFFFF5F57, 0xFFFEBC2E, 0xFF28C840};
    G::SolidBrush fill(lit ? G::Color((G::ARGB)COLOURS[i]) : palette().track), shade(G::Color(60, 0, 0, 0));
    g.FillEllipse(&fill, r);
    if (pressed && lit) g.FillEllipse(&shade, r);
    if (!glyph) return;
    float u = r.Width / 13, x = r.X + r.Width / 2, y = r.Y + r.Height / 2;
    G::Pen k(G::Color(150, 60, 20, 0), 1.3f * u);
    if (i == 0) {
        g.DrawLine(&k, x - 2.6f * u, y - 2.6f * u, x + 2.6f * u, y + 2.6f * u);
        g.DrawLine(&k, x + 2.6f * u, y - 2.6f * u, x - 2.6f * u, y + 2.6f * u);
        return;
    }
    g.DrawLine(&k, x - 3.2f * u, y, x + 3.2f * u, y);
    if (i == 2) g.DrawLine(&k, x, y - 3.2f * u, x, y + 3.2f * u);
}

void titlebarSeen(HWND h) { if (hook) update(h); }
void titlebarsSync() {
    if (!hook) return;
    for (size_t i = titles.size(); i--;) if (!IsWindow(titles[i]->target)) titles.erase(titles.begin() + i);
    EnumWindows([](HWND h, LPARAM) -> BOOL { update(h); return TRUE; }, 0);
}
void titlebarsApply() {
    bool want = gOn && gP.titleBars;
    if (want == !!hook) return;
    if (want) {
        // Windows reports every move here, the pointer's included, so only listen while the title bars are on.
        hook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_NAMECHANGE, nullptr,
                               [](HWINEVENTHOOK, DWORD, HWND h, LONG obj, LONG child, DWORD, DWORD) {
                                   if (h && obj == OBJID_WINDOW && child == CHILDID_SELF && GetAncestor(h, GA_ROOT) == h) titlebarSeen(h);
                               }, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        titlebarsSync();
    } else {
        UnhookWinEvent(hook);
        hook = nullptr;
        titles.clear();
    }
}
