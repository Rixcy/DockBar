#include "common.h"
#include <cmath>

enum Kind { K_APP, K_SEP, K_TRASH };
struct Item {
    Kind kind = K_APP;
    Pin pin;
    bool pinned = false, dying = false;
    vector<HWND> wins;          // front to back
    float appear = 0;           // 0..1, animates in and out
    float slide = 0;            // leftover offset after a reorder
    double bounce = 0;          // launch time, 0 when idle
    float x = 0, w = 0;         // current layout, window coordinates
    bool launchpad() const { return pin.aumid == L"@launchpad"; }
};
typedef std::shared_ptr<Item> ItemPtr;

static struct Dock {
    HWND hwnd = nullptr;
    HMONITOR mon = nullptr;
    RECT mr{};
    float s = 1, cell = 58;
    int x = 0, y = 0;           // window position on screen
    Surface surf;
    vector<ItemPtr> items;
    vector<DWORD> glass;        // blurred wallpaper behind the dock, as wide as the monitor
    int capW = 0, skinH = 0, skinPad = 0;
    vector<DWORD> shadow, body, rim; // the panel's rounded shape: left cap, one middle column, right cap
    bool dark = false, dirty = true, hidden = false, trashFull = false;
    float mag = 0, hide = 0;    // hover zoom and auto-hide progress, 0..1
    float mouse = 0;            // last hover position, window coordinates
    bool hover = false, atEdge = false;
    double leftAt = 0;
    float left = 0, right = 0;  // glass extents
    ItemPtr hot, press, drag, menuFor;
    POINT pressAt{};
    float dragX = 0, dragY = 0;
    HWND lastFg = nullptr;
} D;

static bool magnify() { return regGet(L"Magnify", 1) != 0; }
static bool autoHide() { return regGet(L"AutoHide", 0) != 0; }
static const float SIZES[3] = {46, 58, 72};
static const float ZOOM = 1.55f;

static float glassH() { return D.cell + 9 * D.s; }
static float glassBottom() { return D.surf.h - 6 * D.s; }
static float baseW(const Item& i) { return i.kind == K_SEP ? D.cell * .28f : D.cell; }

void dockInvalidate() { D.dirty = true; wake(); }

static IconReq reqFor(const Pin& p) { return {p.key(), p.aumid, p.exe, p.iconPath, p.iconIdx}; }
static IconPtr iconFor(const Item& i) {
    return i.kind == K_TRASH ? trashIcon(D.trashFull) : i.launchpad() ? launchpadIcon() : findIcon(reqFor(i.pin));
}

static void persist() {
    vector<Pin> v;
    for (auto& i : D.items) if (i->kind == K_APP && i->pinned && !i->dying) v.push_back(i->pin);
    savePins(v);
}

// ---------- Layout ----------
static void computeLayout() {
    float total = 0;
    for (auto& i : D.items) total += baseW(*i) * i->appear;
    float left0 = (D.surf.w - total) / 2, u = min(max(D.mouse - left0, 0.f), total);
    float acc = 0, wsum = 0, pu = 0;
    float z = magnify() ? (ZOOM - 1) * D.mag : 0;
    for (auto& i : D.items) {
        float b = baseW(*i) * i->appear, c = acc + b / 2, d = std::fabs(c - u) / (D.cell * 2.6f), k = 0;
        if (d < 1) { k = std::cos(d * (float)M_PI / 2); k *= k; }
        i->w = b * (i->kind == K_SEP ? 1 : 1 + z * k);
        if (u >= acc) pu = wsum + (b > 0 ? min((u - acc) / b, 1.f) : 0) * i->w;
        acc += b;
        wsum += i->w;
    }
    float x = left0 + u - pu; // the spot under the pointer stays under the pointer
    D.left = x - 5 * D.s;
    for (auto& i : D.items) { i->x = x; x += i->w; }
    D.right = x + 5 * D.s;
}

static void fitCell() {
    float units = 0;
    for (auto& i : D.items) if (!i->dying) units += i->kind == K_SEP ? .28f : 1;
    float want = SIZES[min<DWORD>(regGet(L"Size", 1), 2)] * D.s, avail = (D.mr.right - D.mr.left) * .9f;
    D.cell = std::floor(min(want, avail / max(units, 1.f)));
}
static int reserveH() { return (int)std::ceil(glassH() + 6 * D.s + 4 * D.s); }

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
        G::Pen pen(D.dark ? G::Color(60, 255, 255, 255) : G::Color(120, 255, 255, 255), s);
        g.DrawPath(&pen, &p);
    });
}
static void drawPanel(int left, int right, int top) {
    int mw = D.mr.right - D.mr.left, sw = D.capW * 2 + 1, pad = D.skinPad, x0 = left - pad, x1 = right + pad;
    int gh = D.skinH - 2 * pad, org = D.x - D.mr.left;
    for (int y = 0; y < D.skinH; y++) {
        int py = top - pad + y;
        if (py < 0 || py >= D.surf.h) continue;
        DWORD* out = (DWORD*)D.surf.bits + (size_t)py * D.surf.w;
        const DWORD *sh = &D.shadow[(size_t)y * sw], *bo = &D.body[(size_t)y * sw], *ri = &D.rim[(size_t)y * sw];
        const DWORD* gl = &D.glass[(size_t)min(max(y - pad, 0), gh - 1) * mw];
        for (int x = max(x0, 0); x < min(x1, D.surf.w); x++) {
            int k = x - x0 < D.capW ? x - x0 : x1 - 1 - x < D.capW ? sw - (x1 - x) : D.capW;
            DWORD a = bo[k] >> 24, r = ri[k], ia = 255 - a, ir = 255 - (r >> 24), g = gl[min(max(x + org, 0), mw - 1)], o = 0;
            for (int c = 0; c < 32; c += 8) {
                DWORD v = ((g >> c & 255) * a + (sh[k] >> c & 255) * ia) / 255;
                o |= min<DWORD>(255, v * ir / 255 + (r >> c & 255)) << c;
            }
            out[x] = o;
        }
    }
}

// Keeps the window only as wide as the dock can get, which keeps hovering fast on big screens.
static void fitWindow() {
    float total = 0;
    for (auto& i : D.items) total += baseW(*i);
    int mw = D.mr.right - D.mr.left, step = max(2, (int)(64 * D.s)) & ~1;
    int need = (int)(total + D.cell * 2.8f + 260 * D.s);
    int w = min((need / step + 1) * step, mw), h = (int)(6 * D.s + 9 * D.s + D.cell * (ZOOM + .5f) + 40 * D.s);
    int x = D.mr.left + (mw - w) / 2;
    if (w == D.surf.w && h == D.surf.h && x == D.x) return;
    float shift = (float)(D.x - x); // window coordinates move with the window's left edge
    D.mouse += shift;
    D.dragX += shift;
    D.pressAt.x += (LONG)shift;
    D.surf.ensure(w, h);
    D.x = x;
    D.y = D.mr.bottom - h;
}
static void place() {
    fitCell();
    fitWindow();
    int gh = (int)glassH();
    LONG top = D.mr.bottom - (LONG)(6 * D.s) - gh;
    RECT g{D.mr.left, top, D.mr.right, top + gh};
    D.dark = darkTheme();
    static Backdrop bd;
    static wstring sig;
    wstring now = wallpaperSignature();
    if (now != sig || !EqualRect(&bd.mon, &D.mr)) { bd = makeBackdrop(D.mon); sig = now; }
    std::unique_ptr<G::Bitmap> strip(bd.strip(g, D.dark, D.dark ? 120 : 105));
    D.glass = pixels(strip.get());
    makeSkin();
    if (autoHide()) appbarRemove(D.hwnd);
    else {
        RECT r{D.mr.left, D.mr.bottom - reserveH(), D.mr.right, D.mr.bottom};
        appbarSet(D.hwnd, ABE_BOTTOM, r);
    }
    D.dirty = true;
}
void dockLayout() {
    if (!D.hwnd) return;
    D.mon = primaryMonitor();
    D.mr = monInfo(D.mon).rcMonitor;
    D.s = dpiScale(D.mon);
    place();
    wake();
}

// ---------- Keeping up with open windows ----------
void dockRefreshApps() {
    if (!D.hwnd) return;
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
            vector<HWND> nw = f == next.end() ? vector<HWND>() : f->second;
            if (nw.size() > i->wins.size()) i->bounce = i->bounce ? min(i->bounce, nowSec() - 100) : 0; // it opened: settle
            i->wins = nw;
            i->dying = !i->pinned && i->wins.empty();
        }
        alive += !i->dying;
    }
    if (!fresh.empty()) {
        size_t at = 0;
        for (size_t k = 0; k < D.items.size(); k++) if (D.items[k]->kind == K_APP) at = k + 1;
        for (auto& f : fresh) { f->wins = next[f.get()]; D.items.insert(D.items.begin() + at++, f); alive++; }
    }
    float cell = D.cell;
    if (alive != was) { fitCell(); if (cell != D.cell) place(); }
    dockInvalidate();
}

// ---------- Drawing ----------
static void dot(G::Graphics& g, float cx, float cy, float r, G::Color c) {
    G::SolidBrush b(c);
    g.FillEllipse(&b, cx - r, cy - r, 2 * r, 2 * r);
}
static void bubble(G::Graphics& g, const wstring& text, float cx, float bottom) {
    float s = D.s, w = textWidth(text, F_TEXT, 13 * s) + 24 * s, h = 27 * s, a = 6 * s;
    float x = min(max(cx - w / 2, 4 * s), D.surf.w - w - 4 * s);
    G::RectF r(x, bottom - a - h, w, h);
    G::GraphicsPath p(G::FillModeWinding);
    roundRect(p, r, 7 * s);
    G::PointF tri[3] = {{cx - a, r.GetBottom() - .5f}, {cx + a, r.GetBottom() - .5f}, {cx, r.GetBottom() + a}};
    p.AddPolygon(tri, 3);
    G::SolidBrush b(D.dark ? G::Color(238, 52, 52, 56) : G::Color(240, 240, 240, 243));
    for (int i = 3; i > 0; i--) {
        G::Pen sh(G::Color(14, 0, 0, 0), i * 2 * s);
        sh.SetLineJoin(G::LineJoinRound);
        g.DrawPath(&sh, &p);
    }
    g.FillPath(&b, &p);
    drawText(g, text, F_TEXT, 13 * s, D.dark ? G::Color(255, 245, 245, 247) : G::Color(255, 28, 28, 30), r, G::StringAlignmentCenter);
}
static float bounceY(const Item& i, double now) {
    if (!i.bounce) return 0;
    double t = std::fmod(now - i.bounce, .62) / .62;
    return (float)(4 * t * (1 - t)) * D.cell * .42f;
}
static void render() {
    float s = D.s, gb = glassBottom(), gh = glassH(), off = D.hide * (gh + 14 * s);
    double now = nowSec();
    D.surf.clear();
    auto g = D.surf.gfx();
    if (D.hide < 1) {
        int l = (int)std::lround(D.left), r = (int)std::lround(D.right), top = (int)(gb + off) - (int)gh;
        drawPanel(l, r, top);
        // Nearly invisible strip down to the screen edge, so a click at the very bottom still counts.
        for (int y = max(0, top + (int)gh); y < D.surf.h; y++)
            for (int x = max(l, 0); x < min(r, D.surf.w); x++) {
                DWORD& p = ((DWORD*)D.surf.bits)[(size_t)y * D.surf.w + x];
                if (!(p >> 24)) p = 0x01000000;
            }
    }
    float base = gb - 6.5f * s + off;
    G::Color ink = D.dark ? G::Color(220, 255, 255, 255) : G::Color(200, 20, 20, 24);
    for (auto& i : D.items) {
        if (i == D.drag) continue;
        float x = i->x + i->slide, w = i->w;
        if (i->kind == K_SEP) {
            G::SolidBrush b(D.dark ? G::Color(70, 255, 255, 255) : G::Color(60, 0, 0, 0));
            g->FillRectangle(&b, x + w / 2 - .5f * s, gb - gh + 12 * s + off, max(1.f, s), gh - 24 * s);
            continue;
        }
        drawIcon(D.surf, iconFor(*i), x, base - w - bounceY(*i, now) + 2 * s, w, i->appear);
        if (!i->wins.empty()) dot(*g, x + w / 2, gb - 4.5f * s + off, 2 * s * min(1.f, i->appear), ink);
    }
    if (D.drag) {
        bool out = D.dragY < gb - gh - D.cell * .5f;
        float w = D.cell * 1.08f, x = D.dragX - w / 2, room = out ? 34 * s : 0; // room for the label
        float y = min(max(D.dragY - w / 2, room), D.surf.h - w);
        drawIcon(D.surf, iconFor(*D.drag), x, y, w, out ? .6f : 1);
        if (out && D.drag->pinned) bubble(*g, L"Remove", D.dragX, y + 6 * s);
    } else if (D.hot && D.hot->kind != K_SEP && D.mag > .3f && !menuOpen() && D.hide < .5f)
        bubble(*g, D.hot->kind == K_TRASH ? L"Recycle Bin" : D.hot->pin.name, D.hot->x + D.hot->w / 2, base - D.hot->w + 10 * s - bounceY(*D.hot, now));
    g.reset();
    D.surf.present(D.hwnd, D.x, D.y);
}

// ---------- Animation ----------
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
bool dockTick(double dt) {
    if (!D.hwnd || D.hidden) return false;
    double now = nowSec();
    bool busy = false;
    POINT p;
    GetCursorPos(&p);
    float mx = (float)(p.x - D.x), my = (float)(p.y - D.y), gb = glassBottom(), off = D.hide * (glassH() + 14 * D.s);

    bool was = D.hover, over = false;
    if (D.hide < .9f && p.y < D.mr.bottom && mx >= D.left && mx < D.right) {
        ItemPtr i = itemAt(mx);
        float top = gb - max(glassH(), i && D.mag > .1f ? i->w + 4 * D.s : 0.f) + off;
        over = my >= top;
        if (over) { // ignore the pointer when another window sits between it and the dock
            HWND w = WindowFromPoint(p);
            over = w == D.hwnd || D.drag || (was && my >= gb - glassH() + off && !w);
        }
    }
    if (menuOpen() && D.menuFor) over = was;
    else if (over && !D.drag) {
        if (mx != D.mouse) { D.mouse = mx; D.dirty = true; }
        ItemPtr i = itemAt(mx);
        if (i != D.hot) { D.hot = i; D.dirty = true; }
    }
    D.hover = over;
    if (was && !over) { D.leftAt = now; D.dirty = true; }
    if (!over && !(menuOpen() && D.menuFor) && D.mag < .3f) D.hot = nullptr;

    if (approach(D.mag, over && !D.drag ? 1.f : 0.f, 16, dt)) { D.dirty = busy = true; }

    bool wantHide = autoHide() && !D.hover && !D.atEdge && !D.drag && !(menuOpen() && D.menuFor) && now - D.leftAt > .35;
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
        if (i.dying && i.appear == 0) { D.items.erase(D.items.begin() + k); fitCell(); D.dirty = true; } else k++;
    }
    if (D.drag) busy = true;
    if (D.dirty) {
#ifdef FRAMELOG
        static double sum = 0, worst = 0; static int n = 0; double t0 = nowSec();
#endif
        fitWindow();
        computeLayout();
        render();
        D.dirty = false;
#ifdef FRAMELOG
        t0 = nowSec() - t0; sum += t0; worst = max(worst, t0);
        if (++n == 60) { fprintf(stderr, "frame avg %.1f ms, worst %.1f ms\n", sum / n * 1000, worst * 1000); sum = worst = 0; n = 0; }
#endif
    }
    return busy || D.hover || (autoHide() && D.hide < 1 && !D.atEdge);
}
// Slow poll, only needed to notice the pointer reaching the bottom edge of a hidden dock.
void dockPoll() {
    if (!D.hwnd || !autoHide()) return;
    POINT p;
    GetCursorPos(&p);
    bool e = !D.hidden && p.y >= D.mr.bottom - 2 && p.y < D.mr.bottom && p.x - D.x >= D.left && p.x - D.x < D.right && !(GetAsyncKeyState(VK_LBUTTON) & 0x8000);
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
    if (!i->launchpad()) i->bounce = nowSec();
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
    if (pin && !i->pinned) {
        // Keep pinned apps together, ahead of the ones that are only open.
        auto at = std::find(D.items.begin(), D.items.end(), i);
        if (at != D.items.end()) D.items.erase(at);
        size_t k = 0;
        while (k < D.items.size() && D.items[k]->kind == K_APP && D.items[k]->pinned) k++;
        D.items.insert(D.items.begin() + k, i);
    }
    i->pinned = pin;
    if (!pin && i->wins.empty()) i->dying = true;
    persist();
    dockInvalidate();
}
static MenuItem mi(const wstring& t, std::function<void()> f, bool chk = false, bool en = true) {
    MenuItem m;
    m.text = t; m.fn = f; m.checked = chk; m.enabled = en;
    return m;
}
vector<MenuItem> dockSettingsMenu() {
    vector<MenuItem> v;
    auto size = [](int k) { return [k] { regSet(L"Size", k); dockLayout(); }; };
    int cur = (int)regGet(L"Size", 1);
    v.push_back(mi(L"Small Icons", size(0), cur == 0));
    v.push_back(mi(L"Medium Icons", size(1), cur == 1));
    v.push_back(mi(L"Large Icons", size(2), cur == 2));
    v.push_back(menuSep());
    v.push_back(mi(L"Magnification", [] { regSet(L"Magnify", !magnify()); dockInvalidate(); }, magnify()));
    v.push_back(mi(L"Automatically Hide the Dock", [] { regSet(L"AutoHide", !autoHide()); D.leftAt = nowSec(); dockLayout(); }, autoHide()));
    v.push_back(menuSep());
    addCursorOptions(v);
    return v;
}
static void contextMenu(const ItemPtr& i) {
    vector<MenuItem> v;
    if (!i || i->kind == K_SEP) {
        v = dockSettingsMenu();
        v.push_back(menuSep());
        v.push_back(mi(L"Turn Off DockBar", turnOff));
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
        if (!i->wins.empty()) {
            v.push_back(menuSep());
            v.push_back(mi(L"Quit", [i] { for (HWND h : i->wins) PostMessageW(h, WM_SYSCOMMAND, SC_CLOSE, 0); }));
        }
    }
    float cx = i ? i->x + i->w / 2 : D.mouse, h = i && i->kind != K_SEP ? i->w : 0;
    POINT a{D.x + (LONG)cx, D.y + (LONG)(glassBottom() - max(glassH(), h) - 6 * D.s)};
    D.menuFor = i ? i : std::make_shared<Item>();
    openMenu(v, a, MENU_ABOVE, [] { D.menuFor = nullptr; D.leftAt = nowSec(); dockInvalidate(); });
    dockInvalidate();
}

static void dragMove(POINT c) {
    D.dragX = (float)c.x;
    D.dragY = (float)c.y;
    auto& v = D.items;
    int from = (int)(std::find(v.begin(), v.end(), D.drag) - v.begin()), n = 0;
    while (n < (int)v.size() && v[n]->kind == K_APP) n++;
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
    }
    dockInvalidate();
}
static void dragEnd(bool cancel) {
    ItemPtr d = D.drag;
    D.drag = nullptr;
    if (!d) return;
    bool out = !cancel && D.dragY < glassBottom() - glassH() - D.cell * .5f;
    if (out) {
        d->pinned = false;
        if (d->wins.empty()) { d->dying = true; d->appear = 0.01f; }
    } else if (!cancel) d->pinned = true;
    // Whatever was dragged, pinned apps stay ahead of the ones that are only open.
    auto end = std::find_if(D.items.begin(), D.items.end(), [](const ItemPtr& i) { return i->kind != K_APP; });
    std::stable_partition(D.items.begin(), end, [](const ItemPtr& i) { return i->pinned; });
    persist();
    dockInvalidate();
}

static void dropped(HDROP h) {
    POINT p;
    DragQueryPoint(h, &p);
    ItemPtr i = itemAt((float)p.x);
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
        if (!pinFromFile(f, pin)) continue;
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
    POINT c{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    switch (m) {
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_MOUSEMOVE:
        if (D.press && !D.drag && D.press->kind == K_APP && (w & MK_LBUTTON) &&
            std::abs(c.x - D.pressAt.x) + std::abs(c.y - D.pressAt.y) > 9 * D.s) {
            D.drag = D.press;
            D.hot = nullptr;
        }
        if (D.drag) dragMove(c);
        wake();
        return 0;
    case WM_LBUTTONDOWN:
        closeMenu();
        D.press = itemAt((float)c.x);
        D.pressAt = c;
        SetCapture(h);
        return 0;
    case WM_LBUTTONUP: {
        ItemPtr p = D.press;
        D.press = nullptr;
        bool dragged = D.drag != nullptr;
        if (dragged) dragEnd(false);
        ReleaseCapture();
        if (!dragged && p && p == itemAt((float)c.x)) clicked(p, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
        return 0;
    }
    case WM_CAPTURECHANGED:
        D.press = nullptr;
        if (D.drag) dragEnd(true);
        return 0;
    case WM_MBUTTONUP:
        if (ItemPtr i = itemAt((float)c.x)) clicked(i, true);
        return 0;
    case WM_RBUTTONUP: contextMenu(itemAt((float)c.x)); return 0;
    case WM_DROPFILES: dropped((HDROP)w); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void dockCreate() {
    D.hwnd = makeOverlay(L"DockBarDock", proc, nullptr);
    DragAcceptFiles(D.hwnd, TRUE);
    D.items.clear();
    for (auto& p : loadPins()) {
        auto i = std::make_shared<Item>();
        i->pin = p;
        i->pinned = true;
        D.items.push_back(i);
    }
    for (Kind k : {K_SEP, K_TRASH}) {
        auto i = std::make_shared<Item>();
        i->kind = k;
        D.items.push_back(i);
    }
    D.hidden = false;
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
    D.hot = D.press = D.drag = D.menuFor = nullptr;
    D.surf.release();
}
