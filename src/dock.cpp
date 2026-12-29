// The dock. Positions are measured along the dock (x) and away from its screen edge (cross), so that one set of
// code serves the bottom, left and right edges.
#include "common.h"
#include "dock_motion.h"
#include <future>
#include <thread>

enum Kind { K_APP, K_SEP, K_DIVIDER, K_TRASH }; // K_SEP is the user's own; the divider before the bin is always there
struct Item {
    Kind kind = K_APP;
    Pin pin;
    size_t order = SIZE_MAX; // position at the last save, new windows follow saved items
    bool pinned = false, dying = false;
    vector<HWND> wins;          // front to back
    unsigned notifications = 0;
    IconPtr notificationBadge;
    DockMotion::Spring appear, slide;
    DockMotion::Launch bounce;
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
    IconPtr badge;
    bool alive() const {
        DWORD owner = 0;
        return GetWindowThreadProcessId(window, &owner) && owner == pid;
    }
};
enum Grab { G_NONE, G_ITEM, G_RESIZE, G_MOVE };
struct DragImage { float center, base, width, alpha; };

static struct Dock {
    HWND hwnd = nullptr;
    HMONITOR mon = nullptr;
    RECT mr{};                  // the monitor, without the menu bar when the dock is on a side
    int edge = EDGE_BOTTOM;
    float s = 1, cell = 58;
    int x = 0, y = 0;           // window position on screen
    Surface surf;
    vector<ItemPtr> items;
    vector<ExplorerFolder> favorites;
    std::future<vector<ExplorerFolder>> pendingFolders;
    std::map<wstring, size_t> runningOrder;
    vector<Overlay> overlays;   // most recently set first, independent of window focus
    NotificationCounts notifications;
    Backdrop backdrop;          // shared with the preview panel
    vector<DWORD> glass;        // blurred wallpaper behind the dock, along the whole screen edge
    RECT glassAt{};
    int capW = 0, skinH = 0, skinPad = 0;
    vector<DWORD> shadow, body, rim; // the panel's rounded shape: one cap, one middle column, the other cap
    SmallIcon label;
    wstring labelText;
    float labelArrow = 0;
    bool light = false;         // the panel is light, so marks on it are dark
    bool dirty = true, hidden = false, trashFull = false, live = false, preview = false;
    DockMotion::Spring mag, hide;    // hover zoom and auto-hide progress, 0..1
    float mouse = 0;            // last hover position along the dock
    bool hover = false, atEdge = false;
    double leftAt = 0;
    double previewsAt = 0, previewsUntil = 0; // dwell on one icon, then allow a diagonal move to its previews
    float left = 0, right = 0;  // panel extents along the dock
    ItemPtr hot, press, drag, menuFor;
    Grab grab = G_NONE;
    bool moved = false;         // the pointer went far enough for a press to become a drag
    POINT pressAt{};            // screen
    int sizeAt = 0;
    float dragX = 0, dragC = 0;
    size_t dragStart = 0;
    ItemPtr released;
    DragImage releaseAt{};
    DockMotion::Spring landing;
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
static float hideBy() { return D.hide.value * (glassH() + 14 * D.s); }
static float baseW(const Item& i) { return i.line() ? D.cell * .28f : D.cell; }
static float maxSize() { return gP.magnify ? max(gP.zoom * D.s, D.cell) : D.cell; }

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
static float restLength() { float t = 0; for (auto& i : D.items) t += baseW(*i) * i->appear.value; return t; }
static void computeLayout() {
    DockMotion::Lens lens(length(), restLength(), endPad() + 4 * D.s, D.cell, maxSize(), D.mouse, D.mag.value);
    float acc = 0, x = lens.place(0);
    D.left = x - endPad();
    for (auto& i : D.items) {
        i->x = x;
        acc += baseW(*i) * i->appear.value;
        x = lens.place(acc);
        i->w = x - i->x;
    }
    D.right = x + endPad();
}

static float screenLength() { return (float)(vertical() ? D.mr.bottom - D.mr.top : D.mr.right - D.mr.left); }
static void fitCell() {
    float units = 0;
    for (auto& i : D.items) if (!i->dying) units += i->line() ? .28f : 1;
    D.cell = max(1.f, std::floor(min(gP.size * D.s, screenLength() * .9f / max(units, 1.f))));
}
static int reserveH() { return (int)std::ceil(glassH() + gap() + 4 * D.s); }

// The rounded panel is drawn once with GDI+ and then stretched by repeating its middle column.
static void makeSkin() {
    D.label = {};
    float s = D.s, rad = glassH() * .36f;
    int gh = (int)glassH(), pad = D.skinPad = (int)std::ceil(11 * s), cap = D.capW = pad + (int)std::ceil(rad + 6 * s);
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
    // The skin is measured from the screen edge inward, so the shadow falls toward smaller rows.
    D.shadow = layer([&](G::Graphics& g) {
        G::GraphicsPath p;
        G::RectF shade = box;
        shade.Y -= 2 * s;
        roundRect(p, shade, rad);
        G::SolidBrush b(G::Color(74, 0, 0, 0));
        g.FillPath(&b, &p);
    });
    boxBlur(D.shadow, W, H, (int)std::lround(3 * s));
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
        G::LinearGradientBrush shine(G::PointF(0, in.Y - 1), G::PointF(0, in.GetBottom() + 1),
                                    G::Color(D.light ? 52 : 30, 255, 255, 255), G::Color(D.light ? 152 : 100, 255, 255, 255));
        G::Pen rim(&shine, s);
        g.DrawPath(&rim, &p);
        in.Inflate(-2 * s, -2 * s);
        G::GraphicsPath inner;
        roundRect(inner, in, rad - 2.5f * s);
        G::Pen glow(G::Color(D.light ? 16 : 10, 255, 255, 255), 3 * s);
        g.DrawPath(&glow, &inner);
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
            if (py < 0 || py >= H) continue;
            int x = max(x0, 0), end = min(x1, W), mid = q * sw + D.capW;
            int a = max(x, x0 + D.capW), b = min(end, x1 - D.capW);
            // Most of the panel is plain glass. Copy that span from the already blurred wallpaper.
            if (a < b && !D.rim[mid] && (D.body[mid] >> 24) == 255 && a + ox >= 0 && b + ox <= gw) {
                for (; x < a; x++) put(x, q, x, py);
                auto row = D.glass.data() + (size_t)min(max(py + oy, 0), gh - 1) * gw;
                memcpy((DWORD*)D.surf.bits + (size_t)py * W + a, row + (a + ox), (b - a) * sizeof(DWORD));
                x = b;
            }
            for (; x < end; x++) put(x, q, x, py);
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
    int need = (int)(total + DockMotion::Lens::expansion(D.cell, maxSize()) + (vertical() ? 60 : 260) * D.s);
    int len = min((need / step + 1) * step, full), start = (full - len) / 2;
    // Room for the biggest icon while it bounces, and for its name.
    int deep = (int)(iconBase() + maxSize() + max(D.cell * .55f, 12 * D.s) + (vertical() ? 250 : 40) * D.s);
    int w = vertical() ? deep : len, h = vertical() ? len : deep;
    int x = D.edge == EDGE_BOTTOM ? D.mr.left + start : D.edge == EDGE_LEFT ? D.mr.left : D.mr.right - w;
    int y = D.edge == EDGE_BOTTOM ? D.mr.bottom - h : D.mr.top + start;
    if (w == D.surf.w && h == D.surf.h && x == D.x && y == D.y) return;
    float shift = (float)(vertical() ? D.y - y : D.x - x); // positions move with the window's start
    D.mouse += shift;
    D.dragX += shift;
    D.releaseAt.center += shift;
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
    Backdrop& bd = D.backdrop;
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
    closePreviews();
    if (D.edge != gP.edge) { D.hot = D.released = nullptr; D.hover = false; D.mag = {}; }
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
    if (icon) {
        auto image = smallIcon(icon, false);
        v.insert(v.begin(), {window, pid, image, dockBadge(image)});
    }
    dockInvalidate();
}

// A shortcut and its running windows need not expose the same app ID. Index both,
// then assign each sender once, regardless of how many windows share the icon.
static void matchNotifications() {
    std::map<wstring, Item*> ids;
    struct Candidate { Item* item; bool hasId; };
    std::map<wstring, Candidate> names;
    for (auto& i : D.items) {
        if (i->kind != K_APP || i->launchpad() || i->dying) continue;
        bool hasId = false;
        auto addId = [&](const wstring& id) {
            if (id.empty()) return;
            ids[lower(id)] = i.get();
            hasId = true;
        };
        addId(i->pin.aumid);
        for (HWND h : i->wins) addId(identOf(h).aumid);
        // Some desktop programs have an ID only when sending a toast. Use an
        // exact, unambiguous name only if at least one side is missing its ID.
        for (auto& name : {i->pin.name, stem(i->pin.exe)}) {
            if (name.empty()) continue;
            auto [it, added] = names.emplace(lower(name), Candidate{i.get(), hasId});
            if (!added && it->second.item != i.get()) it->second.item = nullptr;
        }
    }
    std::map<Item*, unsigned> totals;
    for (auto& [sender, count] : D.notifications) {
        const auto& [id, name] = sender;
        auto exact = ids.find(lower(id));
        if (exact != ids.end()) totals[exact->second] += count;
        else {
            auto it = names.find(lower(name));
            if (it != names.end() && it->second.item && (id.empty() || !it->second.hasId)) totals[it->second.item] += count;
        }
    }
    for (auto& i : D.items) {
        unsigned count = totals[i.get()];
        if (count == i->notifications) continue;
        i->notifications = count;
        i->notificationBadge = notificationBadge(count);
        dockInvalidate();
    }
}

void dockNotifications(NotificationCounts counts) {
    if (counts == D.notifications) return;
    D.notifications = std::move(counts);
    matchNotifications();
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
            if (nw.size() > i->wins.size()) i->bounce.opened(nowSec());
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
    if (!D.notifications.empty()) matchNotifications();
    float cell = D.cell;
    if (alive != was) { fitCell(); if (cell != D.cell) place(); }
    if (previewWindow()) updatePreviews(D.hot->wins);
    if (changed || !fresh.empty()) dockInvalidate();
}

// ---------- Drawing ----------
static void dot(G::Graphics& g, float cx, float cy, float r, G::Color c) {
    G::SolidBrush b(c);
    g.FillEllipse(&b, cx - r, cy - r, 2 * r, 2 * r);
}
// Cache the label while it follows an icon. Only a new name, a clamped arrow or a new skin needs text rasterisation.
static void bubble(G::Graphics& g, const wstring& text, float x, float c, float alpha = 1) {
    float s = D.s, pad = std::ceil(4 * s), a = std::round(6 * s), h = std::round(27 * s);
    bool changed = !D.label.bmp || D.labelText != text;
    float w = changed ? std::ceil(min(textWidth(text, F_TEXT, 13 * s), 210 * s) + 22 * s) :
              D.label.bmp->GetWidth() - 2 * pad - (vertical() ? a : 0);
    float span = vertical() ? h : w;
    float origin = max(pad, min(x - span / 2, length() - span - pad));
    float arrow = std::round(max(a, min(x - origin, span - a)));
    int W = (int)(w + 2 * pad + (vertical() ? a : 0)), H = (int)(h + 2 * pad + (vertical() ? 0 : a));
    if (changed || arrow != D.labelArrow) {
        D.labelText = text;
        D.labelArrow = arrow;
        D.label.bmp = std::make_shared<G::Bitmap>(W, H, PixelFormat32bppPARGB);
        G::Graphics label(D.label.bmp.get());
        label.SetSmoothingMode(G::SmoothingModeAntiAlias);
        label.SetPixelOffsetMode(G::PixelOffsetModeHalf);
        label.SetTextRenderingHint(G::TextRenderingHintAntiAlias);
        G::RectF r(pad + (D.edge == EDGE_LEFT ? a : 0), pad, w, h);
        G::PointF q[3];
        if (!vertical()) {
            float cx = pad + arrow, y = r.GetBottom();
            q[0] = {cx - a, y - 1}; q[1] = {cx + a, y - 1}; q[2] = {cx, y + a};
        } else {
            float cy = pad + arrow, side = D.edge == EDGE_LEFT ? r.X : r.GetRight(), d = D.edge == EDGE_LEFT ? 1.f : -1.f;
            q[0] = {side + d, cy - d * a}; q[1] = {side + d, cy + d * a}; q[2] = {side - d * a, cy};
        }
        G::GraphicsPath p(G::FillModeWinding);
        roundRect(p, r, 9 * s);
        p.AddPolygon(q, 3);
        bool dark = uiDark();
        G::SolidBrush b(dark ? G::Color(238, 47, 47, 51) : G::Color(240, 245, 245, 247));
        for (int i = 3; i > 0; i--) {
            G::Pen sh(G::Color(14, 0, 0, 0), i * 2 * s);
            sh.SetLineJoin(G::LineJoinRound);
            label.DrawPath(&sh, &p);
        }
        label.FillPath(&b, &p);
        r.Inflate(-9 * s, 0);
        drawText(label, text, F_TEXT, 13 * s, dark ? G::Color(255, 245, 245, 247) : G::Color(255, 28, 28, 30), r, G::StringAlignmentCenter);
    }
    G::RectF dest = box(std::round(origin - pad), std::round(c - pad), vertical() ? H : W, vertical() ? W : H);
    drawSmallIcon(g, D.label, dest, G::Color::White, alpha);
}
static float bounceY(const Item& i, double now) { return (1 - D.hide.value) * D.cell * i.bounce.lift(now); }
static bool draggedOut() { return D.dragC > gap() + glassH() + D.cell * .5f; }
static DragImage dragImage() {
    float w = max(D.cell * 1.08f, D.drag->w), room = draggedOut() ? 34 * D.s : 0;
    return {D.dragX, min(max(D.dragC - w / 2, 0.f), depth() - w - room), w, draggedOut() ? .6f : 1.f};
}
static void drawItem(G::Graphics& g, const Item& i, G::RectF r, float alpha) {
    bool pressed = D.press.get() == &i && D.hover && !D.moved && D.hot == D.press;
    drawIcon(D.surf, iconFor(i), r.X, r.Y, r.Width, alpha, pressed);
    if (r.Width < 1 || (i.wins.empty() && !i.notificationBadge)) return;
    // The app knows its unread state. Notification Center is a fallback, never an addition.
    IconPtr badge = i.notificationBadge;
    for (auto& o : D.overlays) {
        if (std::find(i.wins.begin(), i.wins.end(), o.window) == i.wins.end() || !o.alive()) continue;
        if (!o.badge) {
            float size = min(r.Width * .5f, max(16 * D.s, r.Width * .36f));
            drawSmallIcon(g, o.image, G::RectF(r.GetRight() - size, r.Y, size, size), G::Color::White, alpha);
            return;
        }
        badge = o.badge;
        break;
    }
    if (badge) {
        float size = min(r.Width * .5f, max(20 * D.s, r.Width * .47f));
        drawIcon(D.surf, badge, r.GetRight() - size, r.Y, size, alpha);
    }
}
static void render(double now = nowSec()) {
    float s = D.s, gh = glassH(), off = hideBy(), base = iconBase() - off;
    D.surf.clear();
    if (D.hide.value == 1) { D.surf.present(D.hwnd, D.x, D.y); return; }
    auto g = D.surf.gfx();
    {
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
        float x = i->x + i->slide.value, w = i->w;
        if (i->line()) {
            if ((i == D.drag && draggedOut()) || (i == D.released && i->dying)) continue;
            bool strong = i == D.hot || i == D.drag || (i == D.press && D.grab == G_RESIZE);
            BYTE a = (BYTE)((strong ? 130 : 66) * i->appear.value);
            G::SolidBrush b(D.light ? G::Color(a, 0, 0, 0) : G::Color(a, 255, 255, 255));
            float t = max(1.f, std::round(s)), pad = std::round(gh * .17f);
            g->FillRectangle(&b, box(std::round(x + w / 2 - t / 2), gap() - off + pad, t, gh - 2 * pad));
            continue;
        }
        if (i != D.released) drawItem(*g, *i, box(x, base + bounceY(*i, now), w, w), i->appear.value);
        if (gP.dots && !i->wins.empty()) { G::PointF p = at(x + w / 2, iconBase() - off); dot(*g, p.X, p.Y, 2 * s * min(1.f, i->appear.value), ink); }
    }
    // Keep the released icon above its neighbours while they make room for it.
    if (D.released && !D.released->line()) {
        const Item& i = *D.released;
        const auto& start = D.releaseAt;
        float t = D.landing.value;
        auto blend = [t](float from, float to) { return to + (from - to) * t; };
        float x = i.dying ? start.center : blend(start.center, i.x + i.w / 2);
        float c = i.dying ? start.base : blend(start.base, base + bounceY(i, now));
        float w = blend(start.width, i.dying ? start.width * .75f : i.w);
        drawItem(*g, i, box(x - w / 2, c, w, w), i.dying ? start.alpha * t : blend(start.alpha, 1));
    }
    if (D.drag) {
        bool out = draggedOut();
        if (D.drag->kind == K_APP) {
            auto image = dragImage();
            drawItem(*g, *D.drag, box(image.center - image.width / 2, image.base, image.width, image.width), image.alpha);
            if (out && D.drag->pinned) bubble(*g, L"Remove", image.center, image.base + image.width - 4 * s);
        } else if (out) bubble(*g, L"Remove", D.dragX, min(D.dragC, depth() - 44 * s));
    } else if (D.hot && !D.hot->line() && D.hot->wins.size() < 2 && D.mag.value > .55f && !D.preview && !menuOpen() && D.hide.value < .5f) {
        float alpha = min(1.f, (D.mag.value - .55f) / .35f);
        bubble(*g, D.hot->kind == K_TRASH ? L"Recycle Bin" : D.hot->pin.name, D.hot->x + D.hot->slide.value + D.hot->w / 2,
               base + D.hot->w - 2 * s + bounceY(*D.hot, now), alpha);
    }
    g.reset();
    D.surf.present(D.hwnd, D.x, D.y);
}

// ---------- Animation ----------
static void dragMove(POINT c);
static ItemPtr itemAt(float x) {
    for (auto& i : D.items) if (x >= i->x && x < i->x + i->w) return i;
    return nullptr;
}
bool dockTick(double dt) {
    if (!D.hwnd || D.hidden) return false;
    double now = nowSec();
    bool busy = false;
    POINT p = cursor();
    float mx = along(p), mc = cross(p) + hideBy();

    bool was = D.hover, over = false, sizing = D.moved && (D.grab == G_RESIZE || D.grab == G_MOVE);
    if (D.hide.value < .9f && cross(p) >= 0 && mx >= D.left && mx < D.right) {
        ItemPtr i = itemAt(mx);
        over = mc <= max(gap() + glassH(), i && !i->line() && D.mag.value > .1f ? iconBase() + i->w : 0.f);
        if (over) { // ignore the pointer when another window sits between it and the dock
            HWND w = WindowFromPoint(p);
            if (w == D.hwnd) { // auto-hide can reveal the dock under a stationary pointer
                TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, D.hwnd, 0};
                TrackMouseEvent(&track);
            }
            over = w == D.hwnd || D.drag || (was && mc <= gap() + glassH() && !w);
        }
    }
    bool switchingGroup = false;
    if (HWND h = previewWindow()) {
        // Bridge the gap and the transparent padding at the top of the icon, even for a slow crossing.
        RECT r;
        GetWindowRect(h, &r);
        LONG bridge = std::lround(18 * D.s);
        if (!vertical()) r.bottom += bridge;
        else if (D.edge == EDGE_LEFT) r.left -= bridge;
        else r.right += bridge;
        if ((over ? itemAt(mx) == D.hot : PtInRect(&r, p)) || GetCapture() == h) D.previewsUntil = now + .22;
        // Time spent crossing another icon already counts towards its dwell.
        switchingGroup = over && now >= D.previewsUntil;
        if (now >= D.previewsUntil || menuOpen() || D.preview || (GetAsyncKeyState(VK_ESCAPE) & 0x8001)) closePreviews();
        else over = true; // keep the dock up and its magnification anchored on the original icon
    }
    if (D.previewsUntil && !previewWindow()) {
        D.previewsUntil = 0;
        if (!over) D.hot = nullptr; // don't flash the icon label as the previews disappear
    }
    if (sizing) { over = was; D.hot = nullptr; }
    else if (menuOpen() && D.menuFor) over = was;
    else if (over && !D.drag && !previewWindow()) {
        if (!was || (mx != D.mouse && gP.magnify) || itemAt(mx) != D.hot) D.dirty = true;
        D.mouse = mx;
    }
    D.hover = over;
    if (over && !was) {
        TRACKMOUSEEVENT leave{sizeof(leave), TME_LEAVE, D.hwnd, 0};
        TrackMouseEvent(&leave);
    }
    if (was && !over) { D.leftAt = now; D.dirty = true; }
    if (!over && !(menuOpen() && D.menuFor) && D.mag.value <= .55f && D.hot) { D.hot = nullptr; D.dirty = true; }
    if (D.preview) D.mouse = length() / 2;

    // dockPoll wakes us while hovering, even when the animation has settled.
    if (!over || D.press || D.grab || D.preview || menuOpen()) D.previewsAt = 0;
    else if (D.previewsAt && now >= D.previewsAt && D.hot && D.hot->wins.size() > 1 && itemAt(mx) == D.hot) {
        D.previewsAt = 0;
        if (!((GetAsyncKeyState(VK_LBUTTON) | GetAsyncKeyState(VK_RBUTTON) | GetAsyncKeyState(VK_MBUTTON)) & 0x8000)) {
            float top = max(gap() + glassH(), iconBase() + D.hot->w);
            auto q = at(D.hot->x + D.hot->w / 2, top + 6 * D.s);
            openPreviews(D.hot->wins, iconFor(*D.hot), {D.x + (LONG)q.X, D.y + (LONG)q.Y}, D.mr, D.s, D.backdrop);
            D.previewsUntil = now + .22;
            D.dirty = true;
        }
    }

    bool magnify = (over && !D.drag && !sizing) || D.preview;
    if (D.mag.step(magnify ? 1.f : 0.f, 36, dt)) D.dirty = busy = true;

    bool canHide = gP.autoHide && !over && !D.atEdge && !D.drag && !sizing && !D.preview && !(menuOpen() && D.menuFor);
    if (D.hide.step(canHide && now - D.leftAt > .35 ? 1.f : 0.f, 25, dt)) D.dirty = busy = true;
    if (D.released && D.landing.step(0, 34, dt)) {
        if (D.landing.value == 0) D.released = nullptr;
        D.dirty = busy = true;
    }

    for (size_t k = 0; k < D.items.size();) {
        auto& i = *D.items[k];
        if (i.appear.step(i.dying ? 0.f : 1.f, 28, dt)) D.dirty = busy = true;
        if (i.slide.step(0, 34, dt)) D.dirty = busy = true;
        if (i.bounce.end) {
            if (!gP.bounce || now >= i.bounce.end) i.bounce = {};
            D.dirty = busy = true;
        }
        if (i.dying && i.appear.value == 0) {
            D.items.erase(D.items.begin() + k);
            float c = D.cell;
            fitCell();
            if (c != D.cell) place();
            D.dirty = true;
        } else k++;
    }
    if (D.dirty) {
#ifdef FRAMELOG
        static double sum = 0, worst = 0; static int n = 0; double t0 = nowSec();
#endif
        fitWindow();
        computeLayout();
        if (D.drag) dragMove(p);
        // The previous frame can be an entire icon behind during a fast sweep.
        if (over && !D.drag && !sizing && !D.preview && !D.menuFor && !previewWindow()) {
            ItemPtr i = itemAt(D.mouse);
            if (!was || i != D.hot) D.previewsAt = switchingGroup ? now : now + .15;
            D.hot = i;
        }
        render(now);
        // A pointer sweep still needs display pacing after the magnification spring settles.
        if (over || D.drag) busy = true;
        D.dirty = false;
#ifdef FRAMELOG
        t0 = nowSec() - t0; sum += t0; worst = max(worst, t0);
        if (++n == 60) { fprintf(stderr, "frame avg %.1f ms, worst %.1f ms\n", sum / n * 1000, worst * 1000); sum = worst = 0; n = 0; }
#endif
    }
    return busy || (canHide && D.hide.value < 1);
}
// Slow poll for occlusion and the screen edge of a hidden dock.
void dockPoll() {
    if (!D.hwnd) return;
    if (D.hover) wake(); // also catch occlusion and a leave missed during capture
    if (!gP.autoHide) return;
    POINT p = cursor();
    float c = cross(p), x = along(p);
    bool e = !D.hidden && c >= 0 && c <= 2 && PtInRect(&D.mr, p) && x >= D.left && x < D.right && !(GetAsyncKeyState(VK_LBUTTON) & 0x8000);
    if (e != D.atEdge) { D.atEdge = e; if (!e) D.leftAt = nowSec(); wake(); }
}
void dockSetHidden(bool h) {
    if (!D.hwnd || h == D.hidden) return;
    closePreviews();
    D.hidden = h;
    D.hot = nullptr;
    D.hover = false;
    D.mag = {};
    ShowWindow(D.hwnd, h ? SW_HIDE : SW_SHOWNOACTIVATE);
    if (!h) { SetWindowPos(D.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); dockInvalidate(); }
}
void dockTrash(bool full) { if (full != D.trashFull) { D.trashFull = full; dockInvalidate(); } }

// ---------- Clicks ----------
static void openNew(const ItemPtr& i) {
    if (!i->launchpad() && gP.bounce) i->bounce.begin(nowSec());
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

// Read ahead on startup and on button down. A slow shell extension or offline share must
// neither stall the dock nor move a row under the pointer after the menu has opened.
static void collectFolders() {
    if (D.pendingFolders.valid() && D.pendingFolders.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        D.favorites = D.pendingFolders.get();
}
static void refreshFolders() {
    collectFolders();
    if (D.pendingFolders.valid()) return;
    std::packaged_task<vector<ExplorerFolder>()> read([] {
        if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return vector<ExplorerFolder>{};
        auto folders = quickAccessFolders();
        CoUninitialize();
        return folders;
    });
    D.pendingFolders = read.get_future();
    std::thread(std::move(read)).detach();
}

static void contextMenu(const ItemPtr& i) {
    G::PointF q = at(i ? i->x + i->w / 2 : D.mouse, iconBase() + maxSize() + 6 * D.s);
    POINT a{D.x + (LONG)q.X, D.y + (LONG)q.Y};
    vector<MenuItem> v;
    if (!i || i->line()) {
        v.push_back(mi(L"Add Separator", [i] { addSeparator(i); }));
        if (i && i->kind == K_SEP) v.push_back(mi(L"Remove Separator", [i] { i->dying = true; persist(); dockInvalidate(); }));
        v.push_back(menuSep());
        v.push_back(mi(L"DockBar Settings\u2026", showSettings));
        v.push_back(mi(L"Turn Off DockBar", turnOff));
    } else if (i->kind == K_TRASH) {
        v.push_back(mi(L"Open", [] { openUri(L"shell:RecycleBinFolder"); }));
        v.push_back(menuSep());
        v.push_back(mi(L"Empty Recycle Bin\u2026", [] { SHEmptyRecycleBinW(gCtl, nullptr, 0); }, false, D.trashFull)); // Windows asks first
    } else {
        bool explorer = i->pin.explorer();
        int windows = min(15, (int)i->wins.size());
        if (explorer) {
            collectFolders();
            v.push_back(mi(L"New File Explorer Window", [i] { openNew(i); }));
            v.push_back(menuSep());
            vector<ExplorerFolder> folders;
            auto add = [&](const wstring& name, const wstring& path) {
                if (path.empty()) return;
                for (auto& f : folders) if (ieq(f.path, path)) return;
                folders.push_back({name, path});
            };
            add(L"Desktop", knownFolder(FOLDERID_Desktop, KF_FLAG_DONT_VERIFY));
            add(L"Downloads", knownFolder(FOLDERID_Downloads, KF_FLAG_DONT_VERIFY));
            add(L"Documents", knownFolder(FOLDERID_Documents, KF_FLAG_DONT_VERIFY));
            for (auto& f : D.favorites) add(f.name, f.path);
            if (D.favorites.empty()) {
                add(L"Pictures", knownFolder(FOLDERID_Pictures, KF_FLAG_DONT_VERIFY));
                add(L"Music", knownFolder(FOLDERID_Music, KF_FLAG_DONT_VERIFY));
                add(L"Videos", knownFolder(FOLDERID_Videos, KF_FLAG_DONT_VERIFY));
            }
            // Fit between the menu bar and dock. Reserve the commands, separators and padding (menu.cpp).
            int height = (vertical() ? D.mr.bottom : a.y - barHeight(D.mon)) - D.mr.top;
            int rows = max(4, (int)((height / D.s - 4 * 11 - 18) / 24) - 4);
            windows = min(windows, rows - 4);
            int limit = min(15, rows - windows);
            bool more = (int)folders.size() > limit;
            if (more) folders.resize(limit - 1);
            for (auto& f : folders)
                v.push_back(mi(f.name, [path = f.path] { openUri(L"explorer.exe", (L"\"" + path + L"\"").c_str()); }));
            if (more) v.push_back(mi(L"More in Quick access\u2026", [] { openUri(QUICK_ACCESS); }));
            if (!folders.empty()) v.push_back(menuSep());
        }
        for (int n = 0; n < windows; ++n) {
            HWND h = i->wins[n];
            WCHAR t[200] = {};
            GetWindowTextW(h, t, 200);
            wstring s = t;
            if (s.size() > 48) s = s.substr(0, 47) + L"\u2026";
            v.push_back(mi(s, [h] { activateWindow(h); }, GetForegroundWindow() == h));
        }
        if (windows) v.push_back(menuSep());
        if (!explorer) v.push_back(mi(i->wins.empty() || i->launchpad() ? L"Open" : L"Open New Window", [i] { openNew(i); }));
        v.push_back(mi(L"Keep in Dock", [i] { setPinned(i, !i->pinned); }, i->pinned));
        v.push_back(mi(L"Change Icon\u2026", [i] { pickIcon(i->pin.key()); }));
        if (!i->wins.empty()) {
            v.push_back(menuSep());
            v.push_back(mi(L"Quit", [i] { for (HWND h : i->wins) PostMessageW(h, WM_SYSCOMMAND, SC_CLOSE, 0); }));
        }
    }
    D.menuFor = i ? i : std::make_shared<Item>();
    openMenu(v, a, D.edge == EDGE_BOTTOM ? MENU_ABOVE : D.edge == EDGE_LEFT ? MENU_RIGHT : MENU_LEFT, [] { D.menuFor = nullptr; D.leftAt = nowSec(); dockInvalidate(); });
    dockInvalidate();
}

static void reorder(const std::function<void()>& change) {
    for (auto& i : D.items) i->slide.value += i->x;
    change();
    computeLayout();
    for (auto& i : D.items) i->slide.value -= i->x;
    D.drag->slide = {};
    wake(); // reordering can start a slide after this frame has stepped the springs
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
    if (to != from) reorder([&] {
        v.erase(v.begin() + from);
        v.insert(v.begin() + to, D.drag);
    });
}
static void dragEnd(bool cancel) {
    D.released = D.drag;
    D.releaseAt = dragImage();
    D.landing = {1};
    if (cancel) {
        auto at = std::find(D.items.begin(), D.items.end(), D.drag);
        if (at != D.items.end()) reorder([&] {
            D.items.erase(at);
            auto end = divider();
            D.items.insert(D.items.begin() + min(D.dragStart, (size_t)(end - D.items.begin())), D.drag);
        });
    } else {
        D.drag->pinned = !draggedOut();
    }
    D.drag->dying = !D.drag->pinned && D.drag->wins.empty();
    D.drag = nullptr;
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
    if (D.press) dockInvalidate();
    D.press = nullptr;
    D.moved = false;
    if (g == G_ITEM && D.drag) {
        dragEnd(cancel);
        if (!cancel) persist();
        dockInvalidate();
    }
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
    if (m == WM_LBUTTONDOWN || m == WM_RBUTTONUP || m == WM_MBUTTONUP || m == WM_DROPFILES) {
        D.previewsAt = 0;
        closePreviews();
    }
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_SETCURSOR: {
        ItemPtr i = D.press ? D.press : itemAt(along(p));
        Grab g = D.grab ? D.grab : !i || i->line() ? grabFor(i) : G_NONE;
        if (g == G_ITEM && !i->line()) g = G_NONE;
        SetCursor(LoadCursorW(nullptr, g == G_MOVE ? IDC_SIZEALL : g != G_NONE ? vertical() ? IDC_SIZEWE : IDC_SIZENS : IDC_ARROW));
        return TRUE;
    }
    case WM_MOUSELEAVE: wake(); return 0;
    case WM_MOUSEMOVE:
        if (D.grab && !D.moved && (w & MK_LBUTTON)) {
            int dx = std::abs(p.x - D.pressAt.x), dy = std::abs(p.y - D.pressAt.y);
            if (dx + dy > (D.grab == G_RESIZE ? 2 : 9) * D.s) {
                D.moved = true;
                // A separator can be dragged along the dock to move it, or across it to resize the dock.
                if (D.press && D.press->kind == K_SEP && D.grab == G_ITEM && (vertical() ? dx > dy : dy > dx)) D.grab = G_RESIZE;
                if (D.grab == G_ITEM) {
                    D.released = nullptr;
                    D.drag = D.press;
                    D.dragStart = std::find(D.items.begin(), D.items.end(), D.drag) - D.items.begin();
                    D.dirty = true;
                } else { D.sizeAt = gP.size; D.live = true; }
                D.hot = nullptr;
            }
        }
        if (D.drag) D.dirty = true;
        else if (D.moved && D.grab == G_RESIZE) resizeTo(p);
        else if (D.moved && D.grab == G_MOVE) moveTo(p);
        wake();
        return 0;
    case WM_LBUTTONDOWN:
        closeSpotlight();
        closeMenu();
        D.press = itemAt(along(p));
        D.grab = grabFor(D.press);
        D.moved = false;
        D.pressAt = p;
        SetCapture(h);
        dockInvalidate();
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
    case WM_RBUTTONDOWN:
        if (auto i = itemAt(along(p)); i && i->pin.explorer()) refreshFolders();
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
    D.hide = D.mag = {};
    D.leftAt = nowSec();
    dockLayout();
    dockRefreshApps();
    if (std::any_of(D.items.begin(), D.items.end(), [](const ItemPtr& i) { return i->pin.explorer(); })) refreshFolders();
    for (auto& i : D.items) i->appear = {1};
    ShowWindow(D.hwnd, SW_SHOWNOACTIVATE);
    dockInvalidate();
}
void dockDestroy() {
    if (!D.hwnd) return;
    closePreviews();
    appbarRemove(D.hwnd);
    HWND h = D.hwnd;
    D.hwnd = nullptr;
    DestroyWindow(h);
    D.items.clear();
    D.overlays.clear();
    D.notifications.clear();
    D.hot = D.press = D.drag = D.released = D.menuFor = nullptr;
    D.label = {};
    D.surf.release();
}
