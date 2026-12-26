// The dock. Positions are measured along the dock (x) and away from its screen edge (cross), so that one set of
// code serves the bottom, left and right edges.
#include "common.h"
#include <cmath>

enum Kind { K_APP, K_SEP, K_DIVIDER, K_TRASH }; // K_SEP is the user's own; the divider before the bin is always there
struct Item {
    Kind kind = K_APP;
    Pin pin;
    size_t order = SIZE_MAX; // position at the last save, new windows follow saved items
    bool pinned = false, dying = false;
    vector<HWND> wins;          // front to back
    float appear = 0;           // 0..1, animates in and out
    float slide = 0;            // leftover offset after a reorder
    double bounce = 0;          // launch time, 0 when idle
    float x = 0, w = 0;         // current layout, along the dock, window coordinates
    bool launchpad() const { return pin.aumid == L"@launchpad"; }
    bool line() const { return kind == K_SEP || kind == K_DIVIDER; }
    bool movable() const { return kind == K_APP || kind == K_SEP; }
};
typedef std::shared_ptr<Item> ItemPtr;
struct Overlay {
    HWND window;
    DWORD pid;
    SmallIcon image;
    bool alive() const {
        DWORD owner = 0;
        return GetWindowThreadProcessId(window, &owner) && owner == pid;
    }
};
enum Grab { G_NONE, G_ITEM, G_RESIZE, G_MOVE };

static struct Dock {
    HWND hwnd = nullptr;
    HMONITOR mon = nullptr;
    RECT mr{};                  // the monitor, without the menu bar when the dock is on a side
    int edge = EDGE_BOTTOM;
    float s = 1, cell = 58;
    int x = 0, y = 0;           // window position on screen
    Surface surf;
    vector<ItemPtr> items;
    std::map<wstring, size_t> runningOrder;
    vector<Overlay> overlays;   // most recently set first, independent of window focus
    vector<DWORD> glass;        // blurred wallpaper behind the dock, along the whole screen edge
    RECT glassAt{};
    int capW = 0, skinH = 0, skinPad = 0;
    vector<DWORD> shadow, body, rim; // the panel's rounded shape: one cap, one middle column, the other cap
    bool light = false;         // the panel is light, so marks on it are dark
    bool dirty = true, hidden = false, trashFull = false, live = false, preview = false;
    float mag = 0, hide = 0;    // hover zoom and auto-hide progress, 0..1
    float mouse = 0;            // last hover position along the dock
    bool hover = false, atEdge = false;
    double leftAt = 0;
    float left = 0, right = 0;  // panel extents along the dock
    ItemPtr hot, press, drag, menuFor;
    Grab grab = G_NONE;
    bool moved = false;         // the pointer went far enough for a press to become a drag
    POINT pressAt{};            // screen
    int sizeAt = 0;
    float dragX = 0, dragC = 0;
    size_t dragStart = 0;
    RECT barAt{};               // reserved strip as last requested
    int barEdge = -1;
} D;

static bool vertical() { return D.edge != EDGE_BOTTOM; }
static float length() { return (float)(vertical() ? D.surf.h : D.surf.w); }
static float depth() { return (float)(vertical() ? D.surf.w : D.surf.h); }
static float along(POINT scr) { return (float)(vertical() ? scr.y - D.y : scr.x - D.x); }
static float cross(POINT scr) { // from the screen edge inwards
    return (float)(D.edge == EDGE_BOTTOM ? D.mr.bottom - scr.y : D.edge == EDGE_LEFT ? scr.x - D.mr.left : D.mr.right - scr.x);
}
static G::PointF at(float x, float c) { // window coordinates of a point
    return D.edge == EDGE_BOTTOM ? G::PointF(x, D.surf.h - c) : D.edge == EDGE_LEFT ? G::PointF(c, x) : G::PointF(D.surf.w - c, x);
}
static G::RectF box(float x, float c, float w, float h) { // w along, h away from the edge
    G::PointF a = at(x, c), b = at(x + w, c + h);
    return G::RectF(min(a.X, b.X), min(a.Y, b.Y), std::fabs(a.X - b.X), std::fabs(a.Y - b.Y));
}
static POINT cursor() { POINT p; GetCursorPos(&p); return p; }

static float gap() { return 6 * D.s; }                    // between the panel and the screen edge
static float glassH() { return D.cell + 9 * D.s; }
static float endPad() { return 8 * D.s; }                 // empty glass at each end, also the handle for moving the dock
static float iconBase() { return gap() + 4.5f * D.s; }
static float hideBy() { return D.hide * (glassH() + 14 * D.s); }
static float baseW(const Item& i) { return i.line() ? D.cell * .28f : D.cell; }
static float zoomed() { return max(gP.zoom * D.s, D.cell); }    // size of the icon under the pointer

void dockInvalidate() { D.dirty = true; wake(); }
HMONITOR dockMonitor() {
    struct Find { wstring name; HMONITOR m; } f{gP.display, nullptr};
    if (!f.name.empty()) EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM p) -> BOOL {
        MONITORINFOEXW mi;
        mi.cbSize = sizeof mi;
        if (GetMonitorInfoW(m, (MONITORINFO*)&mi) && ((Find*)p)->name == mi.szDevice) ((Find*)p)->m = m;
        return TRUE;
    }, (LPARAM)&f);
    return f.m ? f.m : primaryMonitor();
}

static IconReq reqFor(const Item& i) {
    if (i.kind == K_TRASH) return {D.trashFull ? L"@bin-full" : L"@bin-empty", L"", L"", L"", 0};
    return {i.pin.key(), i.pin.aumid, i.pin.exe, i.pin.iconPath, i.pin.iconIdx};
}
static IconPtr iconFor(const Item& i) { return findIcon(reqFor(i)); }
vector<DockApp> dockApps() {
    vector<DockApp> v;
    for (auto& i : D.items) if (i->kind == K_APP && !i->dying) v.push_back({i->pin.name, reqFor(*i)});
    return v;
}

static auto divider() {
    return std::find_if(D.items.begin(), D.items.end(), [](const ItemPtr& i) { return i->kind == K_DIVIDER; });
}

static void persist() {
    vector<DockSlot> slots;
    D.runningOrder.clear();
    for (auto& i : D.items) {
        if (!i->movable() || i->dying) continue;
        i->order = slots.size();
        if (i->pinned) slots.push_back({i->pin, {}});
        else {
            wstring key = i->pin.key();
            D.runningOrder[key] = i->order;
            slots.push_back({{}, key});
        }
    }
    saveDockLayout(slots);
}

// ---------- Layout ----------
// The Mac's magnification: the dock is stretched like a rubber band around the pointer, most at the pointer and
// fading out smoothly about three icons away. Every edge moves along one continuous curve, so icons grow into each
// other without jitter and the dock keeps a constant length while the pointer runs along it.
static const float REACH = 3.2f;             // in icons, on each side
static float stretch(float room) {           // strength that makes a centred icon exactly the chosen size
    if (!gP.magnify) return 0;
    float c = D.cell, r = REACH * c, k = 2 * (zoomed() - c) / (c + 2 * r / (float)M_PI * std::sin((float)M_PI * c / (2 * r)));
    return min(k, max(room, 0.f) / r);       // never longer than the screen
}
static float restLength() { float t = 0; for (auto& i : D.items) t += baseW(*i) * i->appear; return t; }
static void computeLayout() {
    float total = restLength(), left0 = (length() - total) / 2, u = min(max(D.mouse - left0, 0.f), total);
    float k = stretch(length() - 2 * endPad() - 8 * D.s - total) * D.mag, r = REACH * D.cell;
    auto place = [&](float e) {
        float d = e - u, m = std::fabs(d) >= r ? std::copysign(r, d) : d + r / (float)M_PI * std::sin((float)M_PI * d / r);
        return left0 + e + k / 2 * m;
    };
    float acc = 0;
    for (auto& i : D.items) {
        i->x = place(acc);
        acc += baseW(*i) * i->appear;
        i->w = place(acc) - i->x;
    }
    D.left = place(0) - endPad();
    D.right = place(total) + endPad();
}

static float screenLength() { return (float)(vertical() ? D.mr.bottom - D.mr.top : D.mr.right - D.mr.left); }
static void fitCell() {
    float units = 0;
    for (auto& i : D.items) if (!i->dying) units += i->line() ? .28f : 1;
    D.cell = std::floor(min(gP.size * D.s, screenLength() * .9f / max(units, 1.f)));
}
static int reserveH() { return (int)std::ceil(glassH() + gap() + 4 * D.s); }

// The rounded panel is drawn once with GDI+ and then stretched by repeating its middle column.
static void makeSkin() {
    float s = D.s, rad = 18 * s * D.cell / (58 * s);
    int gh = (int)glassH(), pad = D.skinPad = (int)std::ceil(8 * s), cap = D.capW = pad + (int)std::ceil(rad) + 1;
    int W = cap * 2 + 1, H = D.skinH = gh + 2 * pad;
    G::RectF box((float)pad, (float)pad, W - 2.f * pad, (float)gh);
    auto layer = [&](std::function<void(G::Graphics&)> f) {
        G::Bitmap b(W, H, PixelFormat32bppPARGB);
        {
            G::Graphics g(&b);
            g.SetSmoothingMode(G::SmoothingModeAntiAlias);
            g.SetPixelOffsetMode(G::PixelOffsetModeHalf);
            f(g);
        }
        return pixels(&b);
    };
    D.shadow = layer([&](G::Graphics& g) {
        G::GraphicsPath p;
        roundRect(p, box, rad);
        for (int i = 4; i > 0; i--) { G::Pen sh(G::Color(8, 0, 0, 0), i * 2 * s); g.DrawPath(&sh, &p); }
    });
    D.body = layer([&](G::Graphics& g) {
        G::GraphicsPath p;
        roundRect(p, box, rad);
        G::SolidBrush b(G::Color(255, 0, 0, 0));
        g.FillPath(&b, &p);
    });
    D.rim = layer([&](G::Graphics& g) {
        G::GraphicsPath p;
        G::RectF in = box;
        in.Inflate(-.5f * s, -.5f * s);
        roundRect(p, in, rad - .5f * s);
        G::Pen pen(D.light ? G::Color(120, 255, 255, 255) : G::Color(52, 255, 255, 255), s);
        g.DrawPath(&pen, &p);
    });
}
static void drawPanel(int left, int right, int from) { // from: distance of the panel's outer side from the screen edge
    int sw = D.capW * 2 + 1, pad = D.skinPad, x0 = left - pad, x1 = right + pad, W = D.surf.w, H = D.surf.h;
    int gw = D.glassAt.right - D.glassAt.left, gh = D.glassAt.bottom - D.glassAt.top;
    int ox = D.x - D.glassAt.left, oy = D.y - D.glassAt.top;
    auto put = [&](int x, int q, int px, int py) {
        size_t k = (size_t)q * sw + (x - x0 < D.capW ? x - x0 : x1 - 1 - x < D.capW ? sw - (x1 - x) : D.capW);
        DWORD& out = ((DWORD*)D.surf.bits)[(size_t)py * W + px];
        DWORD bo = D.body[k] >> 24, ri = D.rim[k];
        // Only the rim and antialiased edges need blending. The glass already includes the wallpaper and tint.
        if (!bo && !ri) { out = D.shadow[k]; return; }
        DWORD g = D.glass[(size_t)min(max(py + oy, 0), gh - 1) * gw + min(max(px + ox, 0), gw - 1)];
        if (bo == 255 && !ri) { out = g; return; }
        DWORD sh = D.shadow[k], ia = 255 - bo, ir = 255 - (ri >> 24), o = 0;
        for (int c = 0; c < 32; c += 8) {
            DWORD v = ((g >> c & 255) * bo + (sh >> c & 255) * ia) / 255;
            o |= min<DWORD>(255, v * ir / 255 + (ri >> c & 255)) << c;
        }
        out = o;
    };
    if (!vertical()) {
        for (int q = 0; q < D.skinH; q++) {
            int py = H - 1 - (from - pad + q);
            if (py >= 0 && py < H) for (int x = max(x0, 0); x < min(x1, W); x++) put(x, q, x, py);
        }
    } else for (int x = max(x0, 0); x < min(x1, H); x++)
        for (int q = 0; q < D.skinH; q++) {
            int c = from - pad + q, px = D.edge == EDGE_LEFT ? c : W - 1 - c;
            if (px >= 0 && px < W) put(x, q, px, x);
        }
}

// Keeps the window only as long as the dock can get, which keeps hovering fast on big screens.
static void fitWindow() {
    float total = 0;
    for (auto& i : D.items) total += baseW(*i);
    int full = (int)screenLength(), step = max(2, (int)(64 * D.s)) & ~1;
    int need = (int)(total + stretch(1e9f) * REACH * D.cell + (vertical() ? 60 : 260) * D.s);
    int len = min((need / step + 1) * step, full), start = (full - len) / 2;
    // Room for the biggest icon while it bounces, and for its name.
    int deep = (int)(iconBase() + zoomed() + max(D.cell * .5f, 12 * D.s) + (vertical() ? 250 : 40) * D.s);
    int w = vertical() ? deep : len, h = vertical() ? len : deep;
    int x = D.edge == EDGE_BOTTOM ? D.mr.left + start : D.edge == EDGE_LEFT ? D.mr.left : D.mr.right - w;
    int y = D.edge == EDGE_BOTTOM ? D.mr.bottom - h : D.mr.top + start;
    if (w == D.surf.w && h == D.surf.h && x == D.x && y == D.y) return;
    float shift = (float)(vertical() ? D.y - y : D.x - x); // positions move with the window's start
    D.mouse += shift;
    D.dragX += shift;
    D.surf.ensure(w, h);
    D.x = x;
    D.y = y;
}
static void place() {
    fitCell();
    fitWindow();
    LONG a = (LONG)gap(), b = a + (LONG)glassH();
    RECT g = D.mr;
    if (D.edge == EDGE_BOTTOM) { g.top = D.mr.bottom - b; g.bottom = D.mr.bottom - a; }
    else if (D.edge == EDGE_LEFT) { g.left = D.mr.left + a; g.right = D.mr.left + b; }
    else { g.left = D.mr.right - b; g.right = D.mr.right - a; }
    static Backdrop bd;
    static wstring sig;
    RECT whole = monInfo(D.mon).rcMonitor;
    if (!D.live || !EqualRect(&bd.mon, &whole)) {
        wstring now = wallpaperSignature();
        if (now != sig || !EqualRect(&bd.mon, &whole)) { bd = makeBackdrop(D.mon); sig = now; }
    }
    float lum = 0;
    std::unique_ptr<G::Bitmap> strip(bd.strip(g, themeTint(uiDark()), 255 * (100 - gP.dockClear) / 100, &lum));
    D.light = lum > .52f;
    D.glass = pixels(strip.get());
    D.glassAt = g;
    makeSkin();
    if (!D.live) {
        RECT r = D.mr;
        if (D.edge == EDGE_BOTTOM) r.top = r.bottom - reserveH();
        else if (D.edge == EDGE_LEFT) r.right = r.left + reserveH();
        else r.left = r.right - reserveH();
        if (gP.autoHide) { appbarRemove(D.hwnd); D.barEdge = -1; }
        else {
            if (D.barEdge != D.edge) appbarRemove(D.hwnd);
            static const UINT ABE[3] = {ABE_BOTTOM, ABE_LEFT, ABE_RIGHT};
            // Asking again for the same strip would make every maximised window lay itself out for nothing.
            if (D.barEdge != D.edge || !EqualRect(&r, &D.barAt)) appbarSet(D.hwnd, ABE[D.edge], r);
            D.barEdge = D.edge;
            D.barAt = r;
        }
    }
    D.dirty = true;
}
void dockLayout() {
    if (!D.hwnd) return;
    if (D.edge != gP.edge) { D.hot = nullptr; D.hover = false; D.mag = 0; }
    D.edge = gP.edge;
    D.mon = dockMonitor();
    D.mr = monInfo(D.mon).rcMonitor;
    D.s = dpiScale(D.mon);
    if (vertical()) D.mr.top += barHeight(D.mon);
    place();
    wake();
}
void dockLive(bool on) {
    if (on == D.live) return;
    D.live = on;
    if (!on) dockLayout();
}
void dockPreviewZoom(bool on) { D.preview = on; dockInvalidate(); }

// ---------- Keeping up with open windows ----------
void dockOverlay(HWND window, HICON icon) {
    DWORD pid = 0;
    if (!window || !GetWindowThreadProcessId(window, &pid)) return;
    auto& v = D.overlays;
    auto old = std::find_if(v.begin(), v.end(), [window](const Overlay& o) { return o.window == window; });
    if (old != v.end()) v.erase(old);
    else if (!icon) return;
    if (icon) v.insert(v.begin(), {window, pid, smallIcon(icon, false)});
    dockInvalidate();
}

void dockRefreshApps() {
    if (!D.hwnd) return;
    auto& overlays = D.overlays;
    auto expired = std::remove_if(overlays.begin(), overlays.end(), [](const Overlay& o) { return !o.alive(); });
    bool changed = expired != overlays.end();
    overlays.erase(expired, overlays.end());
    vector<HWND> wins = appWindows();
    std::map<Item*, vector<HWND>> next;
    vector<ItemPtr> fresh;
    for (HWND h : wins) {
        Ident id = identOf(h);
        if (id.exe.empty() && id.aumid.empty()) continue;
        ItemPtr it;
        for (int pass = 0; pass < 2 && !it; pass++) {
            for (auto* list : {&D.items, &fresh})
                for (auto& c : *list)
                    if (!it && c->kind == K_APP && !c->launchpad() && (pass ? pinMatchesExe(c->pin, id) : pinMatchesId(c->pin, id))) it = c;
        }
        if (!it) {
            it = std::make_shared<Item>();
            it->pin = pinFromIdent(id);
            fresh.push_back(it);
        }
        next[it.get()].push_back(h);
    }
    int alive = 0, was = 0;
    for (auto& i : D.items) {
        was += !i->dying;
        if (i->kind == K_APP) {
            auto f = next.find(i.get());
            vector<HWND> nw = f == next.end() ? vector<HWND>() : std::move(f->second);
            if (nw.size() > i->wins.size()) i->bounce = i->bounce ? min(i->bounce, nowSec() - 100) : 0; // it opened: settle
            bool dying = !i->pinned && nw.empty() && i != D.press;
            // Keep the latest window order for clicks, even when the dot and badge stay the same.
            if (dying != i->dying || (gP.dots && nw.empty() != i->wins.empty()) || (!overlays.empty() && nw != i->wins)) changed = true;
            i->wins = std::move(nw);
            i->dying = dying;
        }
        alive += !i->dying;
    }
    for (auto& f : fresh) {
        f->wins = std::move(next[f.get()]);
        auto saved = D.runningOrder.find(f->pin.key());
        if (saved != D.runningOrder.end()) f->order = saved->second;
        auto at = std::find_if(D.items.begin(), D.items.end(), [&](const ItemPtr& i) {
            return !i->movable() || i->order > f->order;
        });
        D.items.insert(at, f);
        alive++;
    }
    float cell = D.cell;
    if (alive != was) { fitCell(); if (cell != D.cell) place(); }
    if (changed || !fresh.empty()) dockInvalidate();
}

// ---------- Drawing ----------
static void dot(G::Graphics& g, float cx, float cy, float r, G::Color c) {
    G::SolidBrush b(c);
    g.FillEllipse(&b, cx - r, cy - r, 2 * r, 2 * r);
}
static void bubble(G::Graphics& g, const wstring& text, float x, float c) { // points at (x, c)
    float s = D.s, w = min(textWidth(text, F_TEXT, 13 * s), 210 * s) + 24 * s, h = 27 * s, a = 6 * s;
    G::PointF tip = at(x, c), q[3];
    G::RectF r;
    if (D.edge == EDGE_BOTTOM) {
        r = G::RectF(min(max(tip.X - w / 2, 4 * s), D.surf.w - w - 4 * s), tip.Y - a - h, w, h);
        q[0] = {tip.X - a, tip.Y - a - .5f}; q[1] = {tip.X + a, tip.Y - a - .5f};
    } else {
        float d = D.edge == EDGE_LEFT ? 1.f : -1.f, side = tip.X + d * a;
        r = G::RectF(d > 0 ? side : side - w, tip.Y - h / 2, w, h);
        q[0] = {side + d * .5f, tip.Y - a}; q[1] = {side + d * .5f, tip.Y + a};
    }
    q[2] = tip;
    G::GraphicsPath p(G::FillModeWinding);
    roundRect(p, r, 7 * s);
    p.AddPolygon(q, 3);
    bool dark = uiDark();
    G::SolidBrush b(dark ? G::Color(238, 52, 52, 56) : G::Color(240, 240, 240, 243));
    for (int i = 3; i > 0; i--) {
        G::Pen sh(G::Color(14, 0, 0, 0), i * 2 * s);
        sh.SetLineJoin(G::LineJoinRound);
        g.DrawPath(&sh, &p);
    }
    g.FillPath(&b, &p);
    G::RectF t = r;
    t.Inflate(-10 * s, 0);
    drawText(g, text, F_TEXT, 13 * s, dark ? G::Color(255, 245, 245, 247) : G::Color(255, 28, 28, 30), t, G::StringAlignmentCenter);
}
static float bounceY(const Item& i, double now) {
    if (!i.bounce) return 0;
    double t = std::fmod(now - i.bounce, .62) / .62;
    return (float)(4 * t * (1 - t)) * D.cell * .42f;
}
static bool draggedOut() { return D.dragC > gap() + glassH() + D.cell * .5f; }
static void drawItem(G::Graphics& g, const Item& i, G::RectF r, float alpha) {
    drawIcon(D.surf, iconFor(i), r.X, r.Y, r.Width, alpha);
    if (i.wins.empty() || r.Width < 1) return;
    for (auto& o : D.overlays) {
        if (std::find(i.wins.begin(), i.wins.end(), o.window) == i.wins.end() || !o.alive()) continue;
        float size = min(r.Width * .5f, max(16 * D.s, r.Width * .36f));
        if (o.image.bmp) drawSmallIcon(g, o.image, G::RectF(r.GetRight() - size, r.Y, size, size), G::Color::White, alpha);
        // The app set an overlay but its image was unavailable. Keep the signal without inventing a count.
        else dot(g, r.GetRight() - size * .42f, r.Y + size * .42f, size * .31f, G::Color((BYTE)(255 * alpha), 255, 59, 48));
        break;
    }
}
static void render() {
    float s = D.s, gh = glassH(), off = hideBy(), base = iconBase() - off;
    double now = nowSec();
    D.surf.clear();
    auto g = D.surf.gfx();
    if (D.hide < 1) {
        int l = (int)std::lround(D.left), r = (int)std::lround(D.right);
        drawPanel(l, r, (int)(gap() - off));
        // Nearly invisible strip up to the screen edge, so a click at the very edge still counts.
        for (int c = 0; c < (int)gap(); c++)
            for (int x = max(l, 0); x < min(r, (int)length()); x++) {
                int px = D.edge == EDGE_BOTTOM ? x : D.edge == EDGE_LEFT ? c : D.surf.w - 1 - c, py = D.edge == EDGE_BOTTOM ? D.surf.h - 1 - c : x;
                DWORD& p = ((DWORD*)D.surf.bits)[(size_t)py * D.surf.w + px];
                if (!(p >> 24)) p = 0x01000000;
            }
    }
    G::Color ink = D.light ? G::Color(200, 20, 20, 24) : G::Color(220, 255, 255, 255);
    for (auto& i : D.items) {
        if (i == D.drag && i->kind == K_APP) continue;
        float x = i->x + i->slide, w = i->w;
        if (i->line()) {
            if (i == D.drag && draggedOut()) continue;
            bool strong = i == D.hot || i == D.drag || (i == D.press && D.grab == G_RESIZE);
            BYTE a = (BYTE)((strong ? 130 : 66) * i->appear);
            G::SolidBrush b(D.light ? G::Color(a, 0, 0, 0) : G::Color(a, 255, 255, 255));
            float t = max(1.f, s), pad = gh * .17f;
            g->FillRectangle(&b, box(x + w / 2 - t / 2, gap() - off + pad, t, gh - 2 * pad));
            continue;
        }
        G::RectF r = box(x, base + bounceY(*i, now), w, w);
        drawItem(*g, *i, r, i->appear);
        if (gP.dots && !i->wins.empty()) { G::PointF p = at(x + w / 2, iconBase() - off); dot(*g, p.X, p.Y, 2 * s * min(1.f, i->appear), ink); }
    }
    if (D.drag) {
        bool out = draggedOut();
        if (D.drag->kind == K_APP) {
            float w = D.cell * 1.08f, room = out ? 34 * s : 0, c = min(max(D.dragC - w / 2, 0.f), depth() - w - room); // room for the label
            G::RectF r = box(D.dragX - w / 2, c, w, w);
            drawItem(*g, *D.drag, r, out ? .6f : 1);
            if (out && D.drag->pinned) bubble(*g, L"Remove", D.dragX, c + w - 4 * s);
        } else if (out) bubble(*g, L"Remove", D.dragX, min(D.dragC, depth() - 44 * s));
    } else if (D.hot && !D.hot->line() && D.mag > .3f && !D.preview && !menuOpen() && D.hide < .5f)
        bubble(*g, D.hot->kind == K_TRASH ? L"Recycle Bin" : D.hot->pin.name, D.hot->x + D.hot->w / 2, base + D.hot->w - 2 * s + bounceY(*D.hot, now));
    g.reset();
    D.surf.present(D.hwnd, D.x, D.y);
}

// ---------- Animation ----------
static void dragMove(POINT c);
static ItemPtr itemAt(float x) {
    for (auto& i : D.items) if (x >= i->x && x < i->x + i->w) return i;
    return nullptr;
}
static bool approach(float& v, float to, float rate, double dt) {
    if (v == to) return false;
    v += (to - v) * (float)(1 - std::exp(-rate * dt));
    if (std::fabs(v - to) < .004f) v = to;
    return true;
}
static bool tickAt(POINT p, double dt) {
    double now = nowSec();
    bool busy = false;
    float mx = along(p), mc = cross(p) + hideBy();

    bool was = D.hover, over = false, sizing = D.moved && (D.grab == G_RESIZE || D.grab == G_MOVE);
    if (D.hide < .9f && cross(p) >= 0 && mx >= D.left && mx < D.right) {
        ItemPtr i = itemAt(mx);
        over = mc <= max(gap() + glassH(), i && !i->line() && D.mag > .1f ? iconBase() + i->w : 0.f);
        if (over) { // ignore the pointer when another window sits between it and the dock
            HWND w = WindowFromPoint(p);
            if (w == D.hwnd) { // auto-hide can reveal the dock under a stationary pointer
                TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, D.hwnd, 0};
                TrackMouseEvent(&track);
            }
            over = w == D.hwnd || D.drag || (was && mc <= gap() + glassH() && !w);
        }
    }
    if (sizing) { over = was; D.hot = nullptr; }
    else if (menuOpen() && D.menuFor) over = was;
    else if (over && !D.drag) {
        if (mx != D.mouse) { D.mouse = mx; if (gP.magnify) D.dirty = true; }
        ItemPtr i = itemAt(mx);
        if (i != D.hot) { D.hot = i; D.dirty = true; }
    }
    D.hover = over;
    if (was && !over) { D.leftAt = now; D.dirty = true; }
    if (!over && !(menuOpen() && D.menuFor) && D.mag < .3f && D.hot) { D.hot = nullptr; D.dirty = true; }
    if (D.preview) D.mouse = length() / 2;
    if (D.drag) dragMove(p); // the icons may still be settling under a pointer that has stopped

    if (approach(D.mag, (over && !D.drag && !sizing) || D.preview ? 1.f : 0.f, 18, dt)) { D.dirty = busy = true; }

    bool canHide = gP.autoHide && !D.hover && !D.atEdge && !D.drag && !sizing && !D.preview && !(menuOpen() && D.menuFor);
    bool wantHide = canHide && now - D.leftAt > .35;
    if (approach(D.hide, wantHide ? 1.f : 0.f, 14, dt)) { D.dirty = busy = true; }

    for (size_t k = 0; k < D.items.size();) {
        auto& i = *D.items[k];
        if (approach(i.appear, i.dying ? 0.f : 1.f, 13, dt)) D.dirty = busy = true;
        if (i.slide) { approach(i.slide, 0, 16, dt); D.dirty = busy = true; }
        if (i.bounce) {
            double age = now - i.bounce, phase = std::fmod(age, .62);
            // Bounce until a window appears, for at most six seconds, and always land first.
            if (age > 6 && phase < dt * 1.5) i.bounce = 0;
            D.dirty = busy = true;
        }
        if (i.dying && i.appear == 0) { D.items.erase(D.items.begin() + k); float c = D.cell; fitCell(); if (c != D.cell) place(); D.dirty = true; } else k++;
    }
    if (D.dirty) {
#ifdef FRAMELOG
        static double sum = 0, worst = 0; static int n = 0; double t0 = nowSec();
#endif
        fitWindow();
        computeLayout();
        render();
        D.dirty = false;
        // Pace moving icons to the display, then sleep until the next mouse move or leave.
        if (D.hover || D.drag) busy = true;
#ifdef FRAMELOG
        t0 = nowSec() - t0; sum += t0; worst = max(worst, t0);
        if (++n == 60) { fprintf(stderr, "frame avg %.1f ms, worst %.1f ms\n", sum / n * 1000, worst * 1000); sum = worst = 0; n = 0; }
#endif
    }
    return busy || (canHide && D.hide < 1);
}
bool dockTick(double dt) { return D.hwnd && !D.hidden && tickAt(cursor(), dt); }
// Slow poll, only needed to notice the pointer reaching the screen edge of a hidden dock.
void dockPoll() {
    if (!D.hwnd || !gP.autoHide) return;
    POINT p = cursor();
    float c = cross(p), x = along(p);
    bool e = !D.hidden && c >= 0 && c <= 2 && PtInRect(&D.mr, p) && x >= D.left && x < D.right && !(GetAsyncKeyState(VK_LBUTTON) & 0x8000);
    if (e != D.atEdge) { D.atEdge = e; if (!e) D.leftAt = nowSec(); wake(); }
}
void dockSetHidden(bool h) {
    if (!D.hwnd || h == D.hidden) return;
    D.hidden = h;
    D.hot = nullptr;
    D.hover = false;
    D.mag = 0;
    ShowWindow(D.hwnd, h ? SW_HIDE : SW_SHOWNOACTIVATE);
    if (!h) { SetWindowPos(D.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); dockInvalidate(); }
}
void dockTrash(bool full) { if (full != D.trashFull) { D.trashFull = full; dockInvalidate(); } }

// ---------- Clicks ----------
static void openNew(const ItemPtr& i) {
    if (!i->launchpad() && gP.bounce) i->bounce = nowSec();
    wake();
    launchPin(i->pin);
}
static void clicked(const ItemPtr& i, bool newWindow) {
    if (i->kind == K_TRASH) { openUri(L"shell:RecycleBinFolder"); return; }
    if (i->kind != K_APP) return;
    vector<HWND> w;
    for (HWND h : i->wins) if (IsWindow(h)) w.push_back(h);
    if (w.empty() || newWindow) { openNew(i); return; }
    HWND fg = GetForegroundWindow();
    if (fg) fg = GetAncestor(fg, GA_ROOTOWNER);
    bool active = std::find(w.begin(), w.end(), fg) != w.end() && !IsIconic(fg); // a minimised window can still count as in front
    if (!active) activateWindow(w[0]);
    else if (w.size() > 1) activateWindow(w.back()); // cycles, because the list is in front-to-back order
    else ShowWindowAsync(w[0], SW_MINIMIZE);
    dockRefreshApps();
}
static void setPinned(const ItemPtr& i, bool pin) {
    if (pin && std::find(D.items.begin(), D.items.end(), i) == D.items.end()) D.items.insert(divider(), i);
    i->pinned = pin;
    i->dying = !pin && i->wins.empty();
    persist();
    dockInvalidate();
}
static MenuItem mi(const wstring& t, std::function<void()> f, bool chk = false, bool en = true) {
    MenuItem m;
    m.text = t; m.fn = f; m.checked = chk; m.enabled = en;
    return m;
}
static ItemPtr newSeparator(const Pin& p = Pin()) {
    auto i = std::make_shared<Item>();
    i->kind = K_SEP;
    i->pin = p;
    i->pin.name = L"Separator";
    i->pin.aumid = L"@separator";
    i->pinned = true;
    return i;
}
static void addSeparator(const ItemPtr& after) {
    auto end = divider();
    auto at = std::find(D.items.begin(), end, after);
    D.items.insert(at == end ? end : at + 1, newSeparator());
    persist();
    place();
    wake();
}
void dockAddSeparator() { if (D.hwnd) addSeparator(nullptr); }
static void contextMenu(const ItemPtr& i) {
    vector<MenuItem> v;
    if (!i || i->line()) {
        v.push_back(mi(L"Add Separator", [i] { addSeparator(i); }));
        if (i && i->kind == K_SEP) v.push_back(mi(L"Remove Separator", [i] { i->dying = true; persist(); dockInvalidate(); }));
    } else if (i->kind == K_TRASH) {
        v.push_back(mi(L"Open", [] { openUri(L"shell:RecycleBinFolder"); }));
        v.push_back(menuSep());
        v.push_back(mi(L"Empty Recycle Bin\u2026", [] { SHEmptyRecycleBinW(gCtl, nullptr, 0); }, false, D.trashFull)); // Windows asks first
    } else {
        for (HWND h : i->wins) {
            WCHAR t[200] = {};
            GetWindowTextW(h, t, 200);
            wstring s = t;
            if (s.size() > 48) s = s.substr(0, 47) + L"\u2026";
            v.push_back(mi(s, [h] { activateWindow(h); }, GetForegroundWindow() == h));
            if (v.size() >= 15) break;
        }
        if (!v.empty()) v.push_back(menuSep());
        v.push_back(mi(i->wins.empty() || i->launchpad() ? L"Open" : L"Open New Window", [i] { openNew(i); }));
        v.push_back(mi(L"Keep in Dock", [i] { setPinned(i, !i->pinned); }, i->pinned));
        v.push_back(mi(L"Change Icon\u2026", [i] { pickIcon(i->pin.key()); }));
        v.push_back(menuSep());
        v.push_back(mi(L"Add Separator", [i] { addSeparator(i); }));
        if (!i->wins.empty()) {
            v.push_back(menuSep());
            v.push_back(mi(L"Quit", [i] { for (HWND h : i->wins) PostMessageW(h, WM_SYSCOMMAND, SC_CLOSE, 0); }));
        }
    }
    v.push_back(menuSep());
    v.push_back(mi(L"DockBar Settings\u2026", showSettings));
    if (!i || i->line()) v.push_back(mi(L"Turn Off DockBar", turnOff));
    G::PointF q = at(i ? i->x + i->w / 2 : D.mouse, iconBase() + (gP.magnify ? zoomed() : D.cell) + 6 * D.s);
    POINT a{D.x + (LONG)q.X, D.y + (LONG)q.Y};
    D.menuFor = i ? i : std::make_shared<Item>();
    openMenu(v, a, D.edge == EDGE_BOTTOM ? MENU_ABOVE : D.edge == EDGE_LEFT ? MENU_RIGHT : MENU_LEFT, [] { D.menuFor = nullptr; D.leftAt = nowSec(); dockInvalidate(); });
    dockInvalidate();
}

static void dragMove(POINT c) {
    float x = along(c), depth = cross(c);
    if (D.dragX != x || D.dragC != depth) D.dirty = true;
    D.dragX = x;
    D.dragC = depth;
    auto& v = D.items;
    int from = (int)(std::find(v.begin(), v.end(), D.drag) - v.begin());
    int n = (int)(divider() - v.begin());
    if (from >= n) return;
    computeLayout();
    int to = from;
    while (to + 1 < n && D.dragX > v[to + 1]->x + v[to + 1]->w / 2) to++;
    while (to > 0 && D.dragX < v[to - 1]->x + v[to - 1]->w / 2) to--;
    if (to != from) {
        std::map<Item*, float> old;
        for (auto& i : v) old[i.get()] = i->x + i->slide;
        ItemPtr d = v[from];
        v.erase(v.begin() + from);
        v.insert(v.begin() + to, d);
        computeLayout();
        for (auto& i : v) i->slide = old[i.get()] - i->x;
        d->slide = 0;
        D.dirty = true;
    }
}
static void dragEnd(bool cancel) {
    ItemPtr d = D.drag;
    D.drag = nullptr;
    if (!d) return;
    if (cancel) {
        auto at = std::find(D.items.begin(), D.items.end(), d);
        if (at != D.items.end()) {
            D.items.erase(at);
            auto end = divider();
            D.items.insert(D.items.begin() + min(D.dragStart, (size_t)(end - D.items.begin())), d);
            for (auto& i : D.items) i->slide = 0;
        }
        dockInvalidate();
        return;
    }
    if (draggedOut()) {
        d->pinned = false;
        if (d->wins.empty()) { d->dying = true; d->appear = 0.01f; }
    } else d->pinned = true;
    persist();
    dockInvalidate();
}

// ---------- Resizing and moving by hand ----------
static void resizeTo(POINT p) {
    int v = min(max(D.sizeAt + (int)std::lround((cross(p) - (D.edge == EDGE_BOTTOM ? D.mr.bottom - D.pressAt.y : D.edge == EDGE_LEFT
        ? D.pressAt.x - D.mr.left : D.mr.right - D.pressAt.x)) / D.s), ICON_MIN), ICON_MAX);
    if (v == gP.size) return;
    gP.size = v;
    place();
    wake();
}
static void moveTo(POINT p) { // the dock jumps to whichever edge is nearest, on whichever screen
    HMONITOR m = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW mi;
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(m, (MONITORINFO*)&mi);
    RECT r = mi.rcMonitor;
    float w = (float)(r.right - r.left), h = (float)(r.bottom - r.top);
    float d[3] = {(r.bottom - p.y) / h, (p.x - r.left) / w, (r.right - p.x) / w};
    int e = (int)(std::min_element(d, d + 3) - d);
    if (e == gP.edge && m == D.mon) return;
    gP.edge = e;
    gP.display = m == primaryMonitor() ? L"" : mi.szDevice;
    dockLayout();
}
static Grab grabFor(const ItemPtr& i) {
    if (gP.locked) return G_NONE;
    if (!i || (GetKeyState(VK_SHIFT) & 0x8000 && i->line())) return G_MOVE;
    return i->kind == K_DIVIDER ? G_RESIZE : i->movable() ? G_ITEM : G_NONE;
}
static void endGrab(bool cancel) {
    Grab g = D.moved ? D.grab : G_NONE;
    D.grab = G_NONE;
    D.press = nullptr;
    D.moved = false;
    if (g == G_ITEM) dragEnd(cancel);
    else if (g == G_RESIZE || g == G_MOVE) { D.leftAt = nowSec(); dockLive(false); savePrefs(); settingsRefresh(); dockInvalidate(); }
}

static void dropped(HDROP h) {
    ItemPtr i = itemAt(along(cursor()));
    vector<wstring> files;
    for (UINT k = 0, n = DragQueryFileW(h, ~0u, nullptr, 0); k < n; k++) {
        wstring f(DragQueryFileW(h, k, nullptr, 0) + 1, 0);
        DragQueryFileW(h, k, &f[0], (UINT)f.size());
        f.pop_back();
        files.push_back(f);
    }
    DragFinish(h);
    if (i && i->kind == K_TRASH) {
        wstring list;
        for (auto& f : files) { list += f; list.push_back(0); }
        list.push_back(0);
        SHFILEOPSTRUCTW op{};
        op.hwnd = gCtl;
        op.wFunc = FO_DELETE;
        op.pFrom = list.c_str();
        op.fFlags = FOF_ALLOWUNDO | FOF_WANTNUKEWARNING; // recycle, never delete for good without asking
        SHFileOperationW(&op);
        return;
    }
    bool pinnedAny = false;
    for (auto& f : files) {
        Pin pin;
        if (gP.locked || !pinFromFile(f, pin)) continue;
        pinnedAny = true;
        ItemPtr have;
        for (auto& x : D.items) if (x->kind == K_APP && x->pin.key() == pin.key()) have = x;
        if (have) { setPinned(have, true); continue; }
        have = std::make_shared<Item>();
        have->pin = pin;
        setPinned(have, true);
    }
    if (pinnedAny) { dockRefreshApps(); place(); return; }
    if (i && i->kind == K_APP && !i->launchpad() && fileExists(i->pin.exe))
        for (auto& f : files) launchElevatedAware(i->pin.exe, L"\"" + f + L"\"", dirName(f));
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    // Where the pointer was when this happened. By now it may be elsewhere, and the window itself moves while dragging.
    DWORD mp = GetMessagePos();
    POINT p{GET_X_LPARAM(mp), GET_Y_LPARAM(mp)};
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_SETCURSOR: {
        ItemPtr i = D.press ? D.press : itemAt(along(p));
        Grab g = D.grab ? D.grab : !i || i->line() ? grabFor(i) : G_NONE;
        if (g == G_ITEM && !i->line()) g = G_NONE;
        SetCursor(LoadCursorW(nullptr, g == G_MOVE ? IDC_SIZEALL : g != G_NONE ? vertical() ? IDC_SIZEWE : IDC_SIZENS : IDC_ARROW));
        return TRUE;
    }
    case WM_MOUSEMOVE:
        if (D.grab && !D.moved && (w & MK_LBUTTON)) {
            int dx = std::abs(p.x - D.pressAt.x), dy = std::abs(p.y - D.pressAt.y);
            if (dx + dy > (D.grab == G_RESIZE ? 2 : 9) * D.s) {
                D.moved = true;
                // A separator can be dragged along the dock to move it, or across it to resize the dock.
                if (D.press && D.press->kind == K_SEP && D.grab == G_ITEM && (vertical() ? dx > dy : dy > dx)) D.grab = G_RESIZE;
                if (D.grab == G_ITEM) {
                    D.drag = D.press;
                    D.dragStart = std::find(D.items.begin(), D.items.end(), D.drag) - D.items.begin();
                    D.dirty = true;
                } else { D.sizeAt = gP.size; D.live = true; }
                D.hot = nullptr;
            }
        }
        if (D.drag) dragMove(p);
        else if (D.moved && D.grab == G_RESIZE) resizeTo(p);
        else if (D.moved && D.grab == G_MOVE) moveTo(p);
        wake();
        return 0;
    case WM_MOUSELEAVE: wake(); return 0;
    case WM_LBUTTONDOWN:
        closeSpotlight();
        closeMenu();
        D.press = itemAt(along(p));
        D.grab = grabFor(D.press);
        D.moved = false;
        D.pressAt = p;
        SetCapture(h);
        return 0;
    case WM_LBUTTONUP: {
        ItemPtr i = D.press;
        bool moved = D.moved || std::abs(p.x - D.pressAt.x) + std::abs(p.y - D.pressAt.y) > 9 * D.s; // a locked dock does not drag
        if (D.drag) dragMove(p);
        endGrab(false);
        ReleaseCapture();
        if (!moved && i && i == itemAt(along(p))) clicked(i, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
        return 0;
    }
    case WM_CAPTURECHANGED: endGrab(true); return 0;
    case WM_MBUTTONUP:
        closeSpotlight();
        if (ItemPtr i = itemAt(along(p))) clicked(i, true);
        return 0;
    case WM_RBUTTONUP: closeSpotlight(); contextMenu(itemAt(along(p))); return 0;
    case WM_DROPFILES: dropped((HDROP)w); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void dockCreate() {
    D.hwnd = makeOverlay(L"DockBarDock", proc, nullptr);
    DragAcceptFiles(D.hwnd, TRUE);
    D.items.clear();
    D.runningOrder.clear();
    size_t order = 0;
    for (auto& slot : loadDockLayout()) {
        if (!slot.runningKey.empty()) {
            D.runningOrder[slot.runningKey] = order++;
            continue;
        }
        auto& p = slot.pin;
        ItemPtr i = p.aumid == L"@separator" ? newSeparator(p) : std::make_shared<Item>();
        i->order = order++;
        i->pin = p;
        i->pinned = true;
        D.items.push_back(i);
    }
    for (Kind k : {K_DIVIDER, K_TRASH}) {
        auto i = std::make_shared<Item>();
        i->kind = k;
        D.items.push_back(i);
    }
    D.barEdge = -1;
    D.edge = gP.edge;
    D.live = D.preview = D.moved = false;
    D.grab = G_NONE;
    D.hidden = D.hover = D.atEdge = false;
    D.hide = D.mag = 0;
    D.leftAt = nowSec();
    dockLayout();
    dockRefreshApps();
    for (auto& i : D.items) i->appear = 1;
    ShowWindow(D.hwnd, SW_SHOWNOACTIVATE);
    dockInvalidate();
}
void dockDestroy() {
    if (!D.hwnd) return;
    appbarRemove(D.hwnd);
    HWND h = D.hwnd;
    D.hwnd = nullptr;
    DestroyWindow(h);
    D.items.clear();
    D.overlays.clear();
    D.hot = D.press = D.drag = D.menuFor = nullptr;
    D.surf.release();
}
