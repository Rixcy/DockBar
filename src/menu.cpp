// Mac-style pop-up menu. It never takes focus, so Copy and Paste still go to the user's app.
#include "common.h"

static struct Menu {
    HWND hwnd = nullptr;
    vector<MenuItem> items;
    vector<G::RectF> rects;
    std::function<void()> onClose;
    Surface surf;
    float s = 1, wide = 0, indent = 0, labelSize = 13;
    int hot = -1, x = 0, y = 0, margin = 0;
    bool hotPin = false;        // the pointer is on that row's pin
    POINT anchor{};
    MenuPlace place = MENU_BELOW;
    bool wasDown = false, armed = false;
    HWND fg = nullptr;
} M;

MenuItem menuSep() { MenuItem m; m.sep = true; return m; }
bool menuOpen() { return M.hwnd != nullptr; }

static const float PIN = 24;    // width of the pin button at the end of a row
static float trailingWidth(const MenuItem& item, float s) {
    if (item.preview) return 24 * s;
    return (item.key.empty() ? 0 : textWidth(item.key, F_TEXT, 13 * s) + 12 * s) + (item.pin ? PIN * s : 0);
}
// A pushpin: filled once pinned, an outline until then.
static void drawPin(G::Graphics& g, float cx, float cy, float s, G::Color c, bool pinned) {
    auto P = [&](float x, float y) { return G::PointF(cx + x * s, cy + y * s); };
    G::PointF body[] = {P(-3.2f, -6), P(3.2f, -6), P(2.2f, -4.4f), P(2.2f, -1.2f), P(4.2f, 1.4f), P(-4.2f, 1.4f), P(-2.2f, -1.2f), P(-2.2f, -4.4f)};
    if (!pinned) c = G::Color((BYTE)(c.GetA() * 6 / 10), c.GetR(), c.GetG(), c.GetB());
    G::Pen pen(c, 1.2f * s);
    pen.SetStartCap(G::LineCapRound); pen.SetEndCap(G::LineCapRound); pen.SetLineJoin(G::LineJoinRound);
    G::SolidBrush b(c);
    if (pinned) g.FillPolygon(&b, body, 8);
    g.DrawPolygon(&pen, body, 8);
    g.DrawLine(&pen, P(0, 1.4f), P(0, 6));
}

static void render(Menu& menu = M) {
    bool dark = uiDark();
    Palette pal = palette();
    float s = menu.s, w = (float)menu.surf.w, h = (float)menu.surf.h, mg = (float)menu.margin;
    menu.surf.clear();
    auto g = menu.surf.gfx();
    G::RectF box(mg, mg, w - 2 * mg, h - 2 * mg);
    // Soft shadow: stacked translucent outlines, cheap and smooth.
    for (int i = (int)mg; i > 0; i -= 1) {
        G::RectF r = box;
        r.Inflate((float)i, (float)i);
        r.Y += mg * .25f;
        float k = 1 - i / mg;
        G::GraphicsPath p;
        roundRect(p, r, 10 * s + i);
        G::SolidBrush b(G::Color((BYTE)(1 + 5 * k * k / s), 0, 0, 0));
        g->FillPath(&b, &p);
    }
    G::GraphicsPath p;
    roundRect(p, box, 10 * s);
    G::SolidBrush bg(dark ? pal.card : pal.bg);
    g->FillPath(&bg, &p);
    G::Pen edge(dark ? G::Color(60, 255, 255, 255) : G::Color(48, 0, 0, 0), 1);
    g->DrawPath(&edge, &p);
    for (size_t i = 0; i < menu.items.size(); i++) {
        auto& it = menu.items[i];
        G::RectF r = menu.rects[i];
        if (it.sep) {
            G::SolidBrush b(dark ? G::Color(46, 255, 255, 255) : G::Color(36, 0, 0, 0));
            g->FillRectangle(&b, r.X + 10 * s, r.Y + r.Height / 2, r.Width - 20 * s, max(1.f, s));
            continue;
        }
        bool hot = (int)i == menu.hot && it.enabled;
        if (hot) {
            G::GraphicsPath hp;
            roundRect(hp, r, 5 * s);
            G::SolidBrush b(pal.accent);
            g->FillPath(&b, &hp);
        }
        G::Color c = hot ? pal.onAccent : pal.text;
        if (!it.enabled) c = G::Color(100, c.GetR(), c.GetG(), c.GetB());
        if (it.checked) {
            G::Pen pen(c, 1.6f * s);
            pen.SetStartCap(G::LineCapRound); pen.SetEndCap(G::LineCapRound); pen.SetLineJoin(G::LineJoinRound);
            float cx = r.X + 6 * s, cy = r.Y + r.Height / 2;
            G::PointF q[3] = {{cx, cy}, {cx + 3 * s, cy + 3.4f * s}, {cx + 8 * s, cy - 4 * s}};
            g->DrawLines(&pen, q, 3);
        }
        drawSmallIcon(*g, it.image, G::RectF(r.X + 9 * s, r.Y + (r.Height - 16 * s) / 2, 16 * s, 16 * s), c);
        if (it.submenu) {
            float x = r.GetRight() - 12 * s, y = r.Y + r.Height / 2;
            G::PointF q[3] = {{x, y - 4 * s}, {x + 4 * s, y}, {x, y + 4 * s}};
            G::Pen pen(c, 1.5f * s);
            pen.SetLineJoin(G::LineJoinRound);
            g->DrawLines(&pen, q, 3);
            r.Width -= 14 * s;
        }
        float kw = trailingWidth(it, s);
        drawText(*g, it.text, it.bold ? F_BOLD : F_TEXT, menu.labelSize * s, c,
                 G::RectF(r.X + menu.indent, r.Y, r.Width - menu.indent - 10 * s - kw, r.Height));
        if (it.preview) it.preview(*g, r);
        else if (!it.key.empty()) drawText(*g, it.key, F_TEXT, 13 * s, hot ? c : G::Color(c.GetA() * 5 / 10, c.GetR(), c.GetG(), c.GetB()),
                         G::RectF(r.GetRight() - 10 * s - kw, r.Y, it.pin ? kw - PIN * s : kw, r.Height), G::StringAlignmentFar);
        if (it.pin) {
            float cx = r.GetRight() - 15 * s, cy = r.Y + r.Height / 2;
            if (hot && menu.hotPin) {
                G::GraphicsPath bp;
                roundRect(bp, G::RectF(cx - 11 * s, cy - 11 * s, 22 * s, 22 * s), 5 * s);
                G::SolidBrush b(G::Color(60, 255, 255, 255));
                g->FillPath(&b, &bp);
            }
            drawPin(*g, cx, cy, s, c, it.pinned);
        }
    }
    g.reset();
    menu.surf.present(menu.hwnd, menu.x, menu.y);
}

// A tray app owns its popup, including keyboard navigation, submenus and the return value of
// TrackPopupMenu. Paint over the native rows without taking a single click away from them.
struct TrayPopup : Menu {
    HWND popup;
    HMENU native;
    ~TrayPopup() { if (hwnd) DestroyWindow(hwnd); }
};
static struct {
    DWORD pid = 0;
    POINT click{};
    double until = 0;
    vector<std::unique_ptr<TrayPopup>> chain;
} tray;

void watchTrayMenu(DWORD pid, POINT click) {
    closeMenu();
    tray.pid = pid;
    tray.click = click;
    tray.until = nowSec() + .75;
}

// Fall back to the real menu if any row can't be read or matched to its on-screen hit area.
static bool refresh(TrayPopup& m) {
    RECT bounds;
    if (!IsWindowVisible(m.popup) || !GetWindowRect(m.popup, &bounds)) return false;
    int n = GetMenuItemCount(m.native);
    if (n <= 0 || n > bounds.bottom - bounds.top) return false;
    int pad = m.margin + (int)(4 * m.s + .5f); // cover the square corners inside the rounded background
    int x = bounds.left - pad, y = bounds.top - pad;
    int w = bounds.right - bounds.left + 2 * pad, h = bounds.bottom - bounds.top + 2 * pad;
    bool changed = m.x != x || m.y != y || m.surf.w != w || m.surf.h != h || (int)m.items.size() != n;
    m.items.resize(n);
    m.rects.resize(n);
    int hot = -1;
    LONG bottom = bounds.top;
    for (int i = 0; i < n; ++i) {
        WCHAR label[512] = {};
        MENUITEMINFOW info{sizeof info};
        info.fMask = MIIM_STRING | MIIM_STATE | MIIM_FTYPE | MIIM_SUBMENU;
        info.dwTypeData = label;
        info.cch = ARRAYSIZE(label);
        RECT r;
        if (!GetMenuItemInfoW(m.native, i, TRUE, &info) ||
            (info.fType & (MFT_OWNERDRAW | MFT_BITMAP | MFT_MENUBREAK | MFT_MENUBARBREAK | MFT_RIGHTORDER)) ||
            !GetMenuItemRect(nullptr, m.native, i, &r) || IsRectEmpty(&r) || r.top < bottom || r.bottom > bounds.bottom ||
            r.left < bounds.left || r.right > bounds.right) return false;
        bottom = r.bottom;
        G::RectF row((float)(r.left - x), (float)(r.top - y), (float)(r.right - r.left), (float)(r.bottom - r.top));
        MenuItem item;
        item.sep = info.fType & MFT_SEPARATOR;
        item.enabled = !(info.fState & MFS_DISABLED);
        item.checked = info.fState & MFS_CHECKED;
        item.bold = info.fState & MFS_DEFAULT;
        item.submenu = info.hSubMenu;
        if (info.fState & MFS_HILITE) hot = i;
        if (!item.sep && info.cch >= ARRAYSIZE(label) - 1) return false;
        for (auto p = label; *p; ++p) {
            if (*p == L'\t') { item.key = p + 1; break; }
            if (*p == L'&') {
                if (p[1] != L'&') continue; // skip a mnemonic prefix
                ++p; // && prints a single &
            }
            item.text += *p;
        }
        if (!item.sep && item.text.empty()) return false;
        auto& old = m.items[i];
        if (!m.rects[i].Equals(row) || item.text != old.text || item.key != old.key || item.sep != old.sep ||
            item.enabled != old.enabled || item.checked != old.checked || item.bold != old.bold || item.submenu != old.submenu) {
            changed = true;
            old = std::move(item);
            m.rects[i] = row;
        }
    }
    if (!changed && m.hot == hot) return true;
    if (changed) { // Windows picked the width using a different font. Keep the full command visible.
        bool checks = std::any_of(m.items.begin(), m.items.end(), [](const MenuItem& i) { return i.checked; });
        m.indent = (checks ? 20 : 10) * m.s;
        m.labelSize = 13;
        for (int i = 0; i < n; ++i) {
            auto& it = m.items[i];
            if (it.sep) continue;
            float room = m.rects[i].Width - m.indent - (it.submenu ? 24 : 10) * m.s - trailingWidth(it, m.s);
            m.labelSize = min(m.labelSize, 13 * room / textWidth(it.text, it.bold ? F_BOLD : F_TEXT, 13 * m.s));
        }
        if (m.labelSize < 11) return false;
    }
    m.hot = hot;
    m.x = x;
    m.y = y;
    m.surf.ensure(w, h);
    if (!m.surf.bits) return false;
    if (!m.hwnd) {
        m.hwnd = makeOverlay(L"DockBarTrayMenu", DefWindowProcW, nullptr);
        if (!m.hwnd || !SetWindowLongPtrW(m.hwnd, GWL_EXSTYLE, GetWindowLongPtrW(m.hwnd, GWL_EXSTYLE) | WS_EX_TRANSPARENT)) return false;
    }
    render(m);
    return true;
}

void trayMenuSeen(HWND popup) {
    if (!tray.pid || (tray.chain.empty() && nowSec() > tray.until)) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(popup, &pid);
    if (pid != tray.pid || (GetWindowLongPtrW(popup, GWL_EXSTYLE) & WS_EX_LAYOUTRTL)) return;
    float s = dpiScale(MonitorFromWindow(popup, MONITOR_DEFAULTTONEAREST));
    if (tray.chain.empty()) {
        RECT r;
        if (!GetWindowRect(popup, &r)) return;
        InflateRect(&r, (int)(36 * s), (int)(36 * s));
        if (!PtInRect(&r, tray.click)) return;
    }
    DWORD_PTR result = 0;
    if (!SendMessageTimeoutW(popup, MN_GETHMENU, 0, 0, SMTO_BLOCK | SMTO_ABORTIFHUNG, 40, &result) || !result) return;
    if (!tray.chain.empty()) { // only follow a submenu of a row we are already showing
        size_t depth = tray.chain.size();
        for (; depth; --depth) {
            auto& items = tray.chain[depth - 1]->items;
            if (std::any_of(items.begin(), items.end(), [&](const MenuItem& i) { return i.submenu == (HMENU)result; })) break;
        }
        if (!depth) return;
        tray.chain.resize(depth);
    }
    auto m = std::make_unique<TrayPopup>();
    m->popup = popup;
    m->native = (HMENU)result;
    m->s = s;
    m->margin = (int)(16 * s);
    if (!refresh(*m) || !SetTimer(gCtl, T_MENU, 15, nullptr)) return;
    SetWindowPos(m->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    tray.chain.push_back(std::move(m));
}

static int hit(LPARAM lp) {
    float x = (float)GET_X_LPARAM(lp), y = (float)GET_Y_LPARAM(lp);
    for (size_t i = 0; i < M.rects.size(); i++)
        if (!M.items[i].sep && M.rects[i].Contains(x, y)) return (int)i;
    return -1;
}
static bool onPin(int i, float x) { return i >= 0 && M.items[i].pin && x >= M.rects[i].GetRight() - (PIN + 4) * M.s; }
static void choose(int i) {
    auto fn = M.items[i].fn;
    closeMenu();
    if (fn) fn();
}
// Settings keeps keyboard focus while its pop-up is open.
bool menuKeyDown(WPARAM key) {
    if (!M.hwnd) return false;
    if (key == VK_ESCAPE || key == VK_TAB) { closeMenu(); return key == VK_ESCAPE; }
    if (key == VK_RETURN || key == VK_SPACE) {
        if (M.hot >= 0 && M.items[M.hot].enabled) choose(M.hot);
        return true;
    }
    if (key != VK_DOWN && key != VK_UP) return false;
    int n = (int)M.items.size(), step = key == VK_DOWN ? 1 : n - 1;
    int i = M.hot < 0 && key == VK_UP ? 0 : M.hot;
    for (int k = 0; k < n; ++k) {
        i = (i + step) % n;
        if (M.items[i].sep || !M.items[i].enabled) continue;
        M.hot = i;
        render();
        break;
    }
    return true;
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (h == M.hwnd) switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        int i = hit(l);
        if (i >= 0) M.armed = true;
        bool pin = onPin(i, (float)GET_X_LPARAM(l));
        if (i != M.hot || pin != M.hotPin) { M.hot = i; M.hotPin = pin; render(); }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (M.hot >= 0) { M.hot = -1; render(); }
        return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: {
        int i = hit(l);
        // A right-click that opened the menu must not also pick what appeared under the pointer.
        if (i < 0 || !M.items[i].enabled || !M.armed) return 0;
        if (m == WM_LBUTTONUP && onPin(i, (float)GET_X_LPARAM(l))) { // stays open, to pin several in a row
            auto pin = M.items[i].pin;
            pin();
            return 0;
        }
        if (auto click = M.items[i].click) { // stays open for a double click; closes when the program comes to the front
            if (m == WM_RBUTTONUP) closeMenu();
            click(m == WM_RBUTTONUP);
            return 0;
        }
        choose(i);
        return 0;
    }
    }
    return DefWindowProcW(h, m, w, l);
}

// Sizes and places the menu for its items.
static void layout() {
    RECT mr = monInfo(MonitorFromPoint(M.anchor, MONITOR_DEFAULTTONEAREST)).rcMonitor;
    float s = M.s, wide = 120 * s;
    M.indent = 20 * s;
    for (auto& it : M.items) if (it.image.bmp) M.indent = 34 * s;
    for (auto& it : M.items)
        if (!it.sep) wide = max(wide, textWidth(it.text, F_TEXT, 13 * s) + trailingWidth(it, s) + (it.key.empty() ? 0 : 22 * s));
    // Never narrower than before, so an open menu does not twitch as its text changes.
    wide = M.wide = max(M.wide, min(wide + 24 * s + M.indent, 420 * s));
    M.margin = (int)(16 * s);
    float pad = 5 * s, y = M.margin + pad;
    M.rects.clear();
    for (auto& it : M.items) {
        float rh = (it.sep ? 11 : it.image.bmp ? 28 : 24) * s;
        M.rects.push_back(G::RectF(M.margin + pad, y, wide - 2 * pad, rh));
        y += rh;
    }
    int W = (int)(wide + 2 * M.margin + .5f), H = (int)(y + pad + M.margin + .5f);
    int cw = W - 2 * M.margin, ch = H - 2 * M.margin, gap = (int)(4 * s);
    int x = M.place == MENU_ABOVE ? M.anchor.x - cw / 2 : M.place == MENU_LEFT ? M.anchor.x - cw : M.anchor.x;
    int ty = M.place == MENU_BELOW ? M.anchor.y : M.place == MENU_ABOVE ? M.anchor.y - ch : M.anchor.y - ch / 2;
    x = min(max(x, (int)mr.left + gap), (int)mr.right - cw - gap);
    ty = min(max(ty, (int)mr.top + gap), (int)mr.bottom - ch - gap);
    M.x = x - M.margin;
    M.y = ty - M.margin;
    M.surf.ensure(W, H);
}
void openMenu(vector<MenuItem> items, POINT a, MenuPlace place, std::function<void()> onClose) {
    closeMenu();
    if (items.empty()) return;
    M.items = std::move(items);
    M.anchor = a;
    M.place = place;
    M.s = dpiScale(MonitorFromPoint(a, MONITOR_DEFAULTTONEAREST));
    M.wide = 0;
    M.onClose = onClose;
    M.hot = -1;
    M.hotPin = false;
    M.armed = false;
    layout();
    M.hwnd = makeOverlay(L"DockBarMenu", proc, nullptr);
    M.fg = GetForegroundWindow();
    M.wasDown = true;
    for (int k : {VK_ESCAPE, VK_LBUTTON, VK_RBUTTON, VK_MBUTTON}) GetAsyncKeyState(k); // forget earlier presses
    render();
    ShowWindow(M.hwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(M.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetTimer(gCtl, T_MENU, 15, nullptr);
}
void updateMenu(vector<MenuItem> items) {
    if (!M.hwnd) return;
    M.items = std::move(items);
    layout();
    if (M.hot >= 0) { // a row may have moved under the pointer
        POINT p;
        GetCursorPos(&p);
        M.hot = hit(MAKELPARAM(p.x - M.x, p.y - M.y));
        M.hotPin = onPin(M.hot, (float)(p.x - M.x));
    }
    render();
}
void closeMenu() {
    tray.pid = 0;
    if (!tray.chain.empty()) { tray.chain.clear(); KillTimer(gCtl, T_MENU); }
    if (!M.hwnd) return;
    HWND h = M.hwnd;
    M.hwnd = nullptr;
    KillTimer(gCtl, T_MENU);
    DestroyWindow(h);
    M.surf.release();
    auto cb = M.onClose;
    M.onClose = nullptr;
    if (cb) cb();
}
void menuPoll() {
    for (size_t i = 0; i < tray.chain.size(); ++i) {
        if (refresh(*tray.chain[i])) continue;
        if (i) tray.chain.resize(i); else closeMenu();
        return;
    }
    if (!M.hwnd) return;
    bool down = (GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000;
    // The low bit reports a tap that started and ended between two polls.
    if (GetAsyncKeyState(VK_ESCAPE) & 0x8001) { closeMenu(); return; }
    if (down && !M.wasDown) {
        POINT p;
        GetCursorPos(&p);
        DWORD pid = 0;
        GetWindowThreadProcessId(WindowFromPoint(p), &pid);
        if (pid != GetCurrentProcessId()) { closeMenu(); return; } // our own windows handle their clicks
    }
    if (!down) M.armed = true;
    M.wasDown = down;
    if (GetForegroundWindow() != M.fg) closeMenu();
}
