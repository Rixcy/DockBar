// The Settings window. Each paint lays the page out and records where its controls are; input then uses that list.
#include "common.h"
#include <cmath>
#include <set>

enum Page { P_DOCK, P_LOOK, P_BAR, P_ICONS, P_INPUT, P_GENERAL, P_COUNT };
static const wchar_t* PAGES[P_COUNT] = {L"Dock", L"Appearance", L"Menu Bar", L"Icons", L"Cursor & Keyboard", L"General"};

struct Ctl {
    wstring id;
    G::RectF r;
    std::function<void()> click;
    std::function<void(int, bool)> slide;   // new value; true when the pointer is released
    int lo = 0, hi = 0, value = 0;
    G::RectF track;
};
static struct Win {
    HWND hwnd = nullptr;
    float s = 1;
    int page = P_DOCK;
    Surface surf;
    vector<Ctl> ctls, prev;                  // prev: the list from the last finished paint
    vector<G::RectF> cards;                  // measured on the first of two layout passes
    wstring hot, press, focus;
    bool keys = false, dragging = false;     // keys: show the focus ring
    bool menu = false;
    UpdateResult update{UpdateStatus::Idle};
    float scroll = 0, content = 0;           // logical pixels
    std::map<wstring, float> anim;           // switch positions
    bool animating = false;
} W;

static const float WIDTH = 820, HEIGHT = 620, SIDE = 196, TOP = 58, PADX = 26;
static float viewH() { return W.surf.h / W.s; }

static const Ctl* find(const wstring& id);
static void settingsMenu(vector<MenuItem> items) {
    const Ctl* ctl = find(W.focus);
    if (!ctl) return;
    POINT at{(LONG)(ctl->r.X * W.s), (LONG)((ctl->r.GetBottom() + 4) * W.s)};
    ClientToScreen(W.hwnd, &at);
    openMenu(std::move(items), at, MENU_BELOW, [] { W.menu = false; });
    W.menu = menuOpen();
}

// ---------- Drawing helpers, all in logical pixels ----------
struct Paint {
    G::Graphics& g;
    Palette c;
    bool draw;                               // false while measuring
    float x, w, y;
    size_t card = 0;
    float cardTop = 0;
    bool first = true;

    void fill(G::RectF r, float rad, G::Color col) { if (!draw) return; G::GraphicsPath p; roundRect(p, r, rad); G::SolidBrush b(col); g.FillPath(&b, &p); }
    void line(G::RectF r, float rad, G::Color col, float px) { if (!draw) return; G::GraphicsPath p; roundRect(p, r, rad); G::Pen b(col, px); g.DrawPath(&b, &p); }
    void text(const wstring& s, FontKind k, float px, G::Color col, G::RectF r, G::StringAlignment a = G::StringAlignmentNear) {
        if (!draw) return;
        // Scaled by hand, so that letters are drawn at their real size instead of being stretched.
        G::Matrix m;
        g.GetTransform(&m);
        float e[6];
        m.GetElements(e);
        g.ResetTransform();
        drawText(g, s, k, px * e[0], col, G::RectF(r.X * e[0] + e[4], r.Y * e[3] + e[5], r.Width * e[0], r.Height * e[3]), a);
        g.SetTransform(&m);
    }
    static float width(const wstring& s, FontKind k, float px) { return textWidth(s, k, px * W.s) / W.s; }
    Ctl& add(const wstring& id, G::RectF r) {
        static Ctl none;
        if (!draw) return none = Ctl();
        W.ctls.push_back(Ctl());
        W.ctls.back().id = id;
        W.ctls.back().r = r;
        if (W.keys && W.focus == id) { G::RectF f = r; f.Inflate(3, 3); line(f, 9, G::Color(200, c.accent.GetR(), c.accent.GetG(), c.accent.GetB()), 2); }
        return W.ctls.back();
    }
    bool hot(const wstring& id) const { return W.hot == id; }

    void heading(const wchar_t* t) { text(t, F_BOLD, 12, c.sub, G::RectF(x + 4, y, w, 18)); y += 24; }
    void note(const wchar_t* t, int lines = 1) {
        if (draw) {
            // Wrapped by hand: the shared text routine draws one line.
            wstring rest = t;
            for (int i = 0; i < lines && !rest.empty(); i++) {
                size_t n = rest.size();
                while (n && width(rest.substr(0, n), F_TEXT, 11.5f) > w - 8) { n = rest.rfind(L' ', n - 1); if (n == wstring::npos) n = 0; }
                text(rest.substr(0, n), F_TEXT, 11.5f, c.sub, G::RectF(x + 4, y + i * 17, w, 17));
                rest = n < rest.size() ? rest.substr(n + 1) : L"";
            }
        }
        y += lines * 17 + 14;
    }
    void begin() {
        cardTop = y;
        first = true;
        if (draw && card < W.cards.size()) { fill(W.cards[card], 10, c.card); line(W.cards[card], 10, c.line, 1); }
    }
    void end() { if (!draw) W.cards.push_back(G::RectF(x, cardTop, w, y - cardTop)); card++; y += 18; }
    G::RectF row(const wchar_t* label, const wchar_t* sub = nullptr, float h = 44, bool on = true) {
        if (sub) h += 12;
        if (!first && draw) { G::SolidBrush b(c.line); g.FillRectangle(&b, x + 14, y, w - 28, 1.f); }
        first = false;
        G::RectF r(x + 14, y, w - 28, h);
        G::Color t = on ? c.text : c.sub;
        if (sub) {
            text(label, F_TEXT, 13, t, G::RectF(r.X, y + 9, r.Width, 18));
            text(sub, F_TEXT, 11.5f, c.sub, G::RectF(r.X, y + 27, r.Width, 18));
        } else text(label, F_TEXT, 13, t, G::RectF(r.X, y, r.Width, h));
        y += h;
        return r;
    }

    void toggle(const wchar_t* label, const wchar_t* sub, bool on, std::function<void(bool)> set, bool main = false) {
        G::RectF r = row(label, sub), sw(r.GetRight() - 38, r.Y + r.Height / 2 - 11, 38, 22);
        wstring id = wstring(L"t:") + label;
        if (!draw) return;
        auto it = W.anim.find(id);
        if (it == W.anim.end()) it = W.anim.insert({id, on ? 1.f : 0.f}).first;
        float& k = it->second;
        k = on ? min(k + .17f, 1.f) : max(k - .17f, 0.f);
        if (k != (on ? 1.f : 0.f)) W.animating = true;
        fill(sw, 11, c.track);
        G::Color lit = main ? c.on : c.accent;
        fill(sw, 11, G::Color((BYTE)(255 * k), lit.GetR(), lit.GetG(), lit.GetB()));
        G::SolidBrush sh(G::Color(40, 0, 0, 0)), kb(c.knob);
        float kx = sw.X + 2 + 16 * k;
        g.FillEllipse(&sh, kx - .5f, sw.Y + 2.5f, 19.f, 19.f);
        g.FillEllipse(&kb, kx, sw.Y + 2, 18.f, 18.f);
        add(id, sw).click = [set, on] { set(!on); };
        W.ctls.back().r = G::RectF(r.X, r.Y, r.Width, r.Height); // the whole row works, like a label
    }
    void slider(const wchar_t* label, const wchar_t* low, const wchar_t* high, int lo, int hi, int v, bool on, std::function<void(int, bool)> set) {
        G::RectF r = row(label, nullptr, 56, on);
        if (!draw) return;
        wstring id = wstring(L"s:") + label;
        G::RectF tr(r.GetRight() - 300, r.Y + 22, 300, 4);
        float k = (float)(v - lo) / (hi - lo), kx = tr.X + 9 + (tr.Width - 18) * k;
        fill(tr, 2, c.track);
        G::Color ac = on ? c.accent : c.track;
        fill(G::RectF(tr.X, tr.Y, kx - tr.X, 4), 2, ac);
        text(low, F_TEXT, 11, c.sub, G::RectF(tr.X, tr.Y + 13, 150, 14));
        text(high, F_TEXT, 11, c.sub, G::RectF(tr.X + 150, tr.Y + 13, 150, 14), G::StringAlignmentFar);
        G::SolidBrush sh(G::Color(50, 0, 0, 0)), kb(on ? c.knob : G::Color(255, 170, 170, 176));
        float d = W.press == id ? 20.f : 18.f;
        g.FillEllipse(&sh, kx - d / 2 - .5f, tr.Y + 2 - d / 2 + .5f, d + 1, d + 1);
        g.FillEllipse(&kb, kx - d / 2, tr.Y + 2 - d / 2, d, d);
        if (!on) return;
        Ctl& t = add(id, G::RectF(tr.X - 4, tr.Y - 11, tr.Width + 8, 26));
        t.slide = set;
        t.lo = lo; t.hi = hi; t.value = v;
        t.track = G::RectF(tr.X + 9, tr.Y, tr.Width - 18, 4);
    }
    void segments(const wchar_t* label, const vector<wstring>& names, int sel, std::function<void(int)> set) {
        G::RectF r = row(label);
        if (!draw) return;
        float each = 0;
        for (auto& n : names) each = max(each, width(n, F_TEXT, 12) + 26);
        G::RectF box(r.GetRight() - each * names.size() - 4, r.Y + 8, each * names.size() + 4, 28);
        fill(box, 8, c.track);
        for (int i = 0; i < (int)names.size(); i++) {
            G::RectF q(box.X + 2 + i * each, box.Y + 2, each, 24);
            if (i == sel) fill(q, 6, c.accent);
            text(names[i], F_TEXT, 12, i == sel ? c.onAccent : c.text, q, G::StringAlignmentCenter);
            add(wstring(L"g:") + label + names[i], q).click = [set, i] { set(i); };
        }
    }
    void action(G::RectF r, const wstring& id, const wstring& caption, std::function<void()> f, bool menu = false) {
        if (!draw) return;
        float bw = width(caption, F_TEXT, 12) + (menu ? 42 : 26);
        G::RectF q(r.GetRight() - bw, r.Y + r.Height / 2 - 14, bw, 28);
        fill(q, 7, c.track);
        if (f && hot(id)) fill(q, 7, c.line);
        text(caption, F_TEXT, 12, f ? c.text : c.sub, menu ? G::RectF(q.X + 12, q.Y, q.Width - 30, q.Height) : q, menu ? G::StringAlignmentNear : G::StringAlignmentCenter);
        if (menu) {
            G::Pen p(c.sub, 1.5f);
            float cx = q.GetRight() - 14, cy = q.Y + 14;
            G::PointF up[3] = {{cx - 3.5f, cy - 2}, {cx, cy - 5.5f}, {cx + 3.5f, cy - 2}}, dn[3] = {{cx - 3.5f, cy + 2}, {cx, cy + 5.5f}, {cx + 3.5f, cy + 2}};
            g.DrawLines(&p, up, 3);
            g.DrawLines(&p, dn, 3);
        }
        if (f) add(id, q).click = std::move(f);
    }
    void button(const wchar_t* label, const wchar_t* sub, const wstring& caption, std::function<void()> f, bool menu = false) {
        action(row(label, sub), wstring(L"b:") + label, caption, std::move(f), menu);
    }
    void scene(G::RectF q) { // a small desktop: DockBar's own wallpaper, simplified
        G::GraphicsPath path;
        roundRect(path, q, 8);
        G::LinearGradientBrush sky(G::PointF(q.X, q.Y - 1), G::PointF(q.X, q.GetBottom()), G::Color(255, 78, 163, 242), G::Color(255, 222, 238, 240));
        g.FillPath(&sky, &path);
        G::GraphicsState st = g.Save();
        G::Region round(&path);
        g.SetClip(&round, G::CombineModeIntersect);
        G::SolidBrush back(G::Color(255, 150, 206, 92)), front(G::Color(255, 46, 150, 78));
        g.FillEllipse(&back, q.X - q.Width * .35f, q.Y + q.Height * .56f, q.Width * 1.1f, q.Height);
        g.FillEllipse(&front, q.X + q.Width * .25f, q.Y + q.Height * .66f, q.Width * 1.2f, q.Height);
        g.Restore(st);
    }
    // A picture to choose from, with its name underneath.
    template <class F> void choice(const wstring& id, G::RectF r, const wstring& name, bool sel, F picture, std::function<void()> f) {
        if (!draw) return;
        picture(r);
        if (sel) { G::RectF o = r; o.Inflate(2.5f, 2.5f); line(o, 10.5f, c.accent, 2.5f); }
        else line(r, 8, hot(id) ? c.sub : c.line, 1);
        text(name, sel ? F_BOLD : F_TEXT, 11.5f, sel ? c.text : c.sub, G::RectF(r.X - 8, r.GetBottom() + 6, r.Width + 16, 16), G::StringAlignmentCenter);
        add(id, G::RectF(r.X, r.Y, r.Width, r.Height + 22)).click = f;
    }
    void icon(const IconPtr& i, float px, float py, float size) {
        if (!draw) return;
        G::RectF clip;
        g.GetClipBounds(&clip);
        if (py + size < clip.Y || py > clip.GetBottom()) return;
        G::Matrix m;
        g.GetTransform(&m);
        float e[6];
        m.GetElements(e);
        // Icons go straight into the window's pixels; a part-scrolled one is clipped by drawing the header afterwards.
        g.Flush(G::FlushIntentionSync);
        drawIcon(W.surf, i, px * e[0] + e[4], py * e[3] + e[5], size * e[0]);
    }
};

static void apply() { savePrefs(); settingsRefresh(); }
static void setDock(int Prefs::*f, int v) { gP.*f = v; dockLayout(); apply(); }
static void setBar(int Prefs::*f, int v) { gP.*f = v; rebuild(); apply(); }

// ---------- Pages ----------
static wstring displayName(const wstring& dev, int n) { return dev.empty() ? L"Main Display" : L"Display " + std::to_wstring(n); }
static vector<wstring> displays() { // device names, main display first as an empty name
    vector<wstring> v{L""};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM p) -> BOOL {
        MONITORINFOEXW mi;
        mi.cbSize = sizeof mi;
        if (GetMonitorInfoW(m, (MONITORINFO*)&mi) && !(mi.dwFlags & MONITORINFOF_PRIMARY)) ((vector<wstring>*)p)->push_back(mi.szDevice);
        return TRUE;
    }, (LPARAM)&v);
    return v;
}
static void pageDock(Paint& p) {
    p.begin();
    p.slider(L"Size", L"Small", L"Large", ICON_MIN, ICON_MAX, gP.size, true, [](int v, bool done) { dockLive(!done); gP.size = v; dockLayout(); if (done) apply(); });
    p.toggle(L"Magnification", L"Icons grow as the pointer passes over them", gP.magnify, [](bool v) { setDock(&Prefs::magnify, v); });
    p.slider(L"Magnified size", L"Min", L"Max", ZOOM_MIN, ZOOM_MAX, gP.zoom, gP.magnify, [](int v, bool done) {
        dockLive(!done);
        gP.zoom = v;
        dockPreviewZoom(!done); // the dock shows the effect while you drag
        dockLayout();
        if (done) apply();
    });
    p.end();

    p.heading(L"Position on screen");
    p.begin();
    static const wchar_t* N[3] = {L"Left", L"Bottom", L"Right"};
    static const int E[3] = {EDGE_LEFT, EDGE_BOTTOM, EDGE_RIGHT};
    for (int i = 0; i < 3; i++) {
        float cw = 132, gapx = (p.w - 3 * cw) / 4;
        G::RectF r(p.x + gapx + i * (cw + gapx), p.y + 16, cw, 78);
        int e = E[i];
        p.choice(wstring(L"e:") + N[i], r, N[i], gP.edge == e, [&](G::RectF q) {
            p.scene(q);
            G::Color glass(210, 255, 255, 255);
            if (e == EDGE_BOTTOM) p.fill(G::RectF(q.X + 30, q.GetBottom() - 15, q.Width - 60, 11), 3.5f, glass);
            else p.fill(G::RectF(e == EDGE_LEFT ? q.X + 4 : q.GetRight() - 15, q.Y + 14, 11, q.Height - 28), 3.5f, glass);
        }, [e] { setDock(&Prefs::edge, e); });
    }
    p.y += 128;
    p.first = false;
    vector<wstring> d = displays();
    if (d.size() > 1) {
        int cur = max(0, (int)(std::find(d.begin(), d.end(), gP.display) - d.begin()));
        if (cur == (int)d.size()) cur = 0;
        p.button(L"Show on", nullptr, displayName(d[cur], cur + 1), [d, cur] {
            vector<MenuItem> v;
            for (int i = 0; i < (int)d.size(); i++) {
                MenuItem m;
                m.text = displayName(d[i], i + 1);
                m.checked = i == cur;
                m.fn = [n = d[i]] { gP.display = n; dockLayout(); apply(); };
                v.push_back(m);
            }
            settingsMenu(std::move(v));
        }, true);
    }
    p.toggle(L"Lock the Dock", L"Dragging can no longer move, resize, reorder or remove anything", gP.locked, [](bool v) { setDock(&Prefs::locked, v); });
    p.end();

    p.begin();
    p.toggle(L"Automatically hide and show the Dock", nullptr, gP.autoHide, [](bool v) { setDock(&Prefs::autoHide, v); });
    p.toggle(L"Show dots under open apps", nullptr, gP.dots, [](bool v) { setDock(&Prefs::dots, v); });
    p.toggle(L"Bounce icons when opening apps", nullptr, gP.bounce, [](bool v) { setDock(&Prefs::bounce, v); });
    p.button(L"Separators", L"Group your apps with a thin line", L"Add Separator", dockAddSeparator);
    p.end();
    p.note(L"On the Dock itself: drag a separator up or down to resize it, along the Dock to move it. Drag the empty glass at either end to put "
           L"the Dock on another side of the screen. Right-click for more.", 2);
}
static void pageLook(Paint& p) {
    p.heading(L"Theme");
    p.begin();
    const float cw = 124, ch = 74;
    for (int i = 0; i < THEME_COUNT; i++) {
        float gapx = (p.w - 4 * cw) / 5;
        G::RectF r(p.x + gapx + i % 4 * (cw + gapx), p.y + 16 + i / 4 * (ch + 40), cw, ch);
        p.choice(wstring(L"th:") + THEMES[i].name, r, THEMES[i].name, gP.theme == i, [&](G::RectF q) {
            G::GraphicsPath path;
            roundRect(path, q, 8);
            p.scene(q);
            auto half = [&](DWORD tint, bool rightHalf) {
                G::GraphicsState st = p.g.Save();
                if (rightHalf) p.g.SetClip(G::RectF(q.X + q.Width / 2, q.Y, q.Width / 2, q.Height), G::CombineModeIntersect);
                G::Color t(215, tint >> 16 & 255, tint >> 8 & 255, tint & 255);
                G::Region round(&path);
                G::GraphicsState in = p.g.Save();
                p.g.SetClip(&round, G::CombineModeIntersect);
                G::SolidBrush bar(t);
                p.g.FillRectangle(&bar, q.X, q.Y, q.Width, 9.f);
                p.g.Restore(in);
                p.fill(G::RectF(q.X + 16, q.GetBottom() - 26, q.Width - 32, 20), 6, t);
                p.g.Restore(st);
            };
            const Theme& t = THEMES[i];
            half(t.tone ? t.tint : 0xFAFAFA, false);
            if (!t.tone) half(0x1C1C1E, true);
            const DWORD dot[5] = {0xFFFF5F57, 0xFFFFB02E, 0xFF34C759, 0xFF32ADE6, t.accent ? t.accent : 0xFF0F6FD6};
            for (int k = 0; k < 5; k++) p.fill(G::RectF(q.X + 22 + k * 16.8f, q.GetBottom() - 22.5f, 13, 13), 4, G::Color((G::ARGB)dot[k]));
        }, [i] { gP.theme = i; dockLayout(); barsRestyle(); apply(); });
    }
    p.y += 2 * (ch + 40) + 10;
    p.end();
    p.heading(L"Transparency");
    p.begin();
    p.slider(L"Dock", L"Solid", L"Clear", 0, 100, gP.dockClear, true, [](int v, bool done) { dockLive(!done); gP.dockClear = v; dockLayout(); if (done) apply(); });
    p.slider(L"Menu bar", L"Solid", L"Clear", 0, 100, gP.barClear, true, [](int v, bool done) { gP.barClear = v; barsRestyle(); if (done) apply(); });
    p.end();
}
static void item(Paint& p, const wchar_t* t, const wchar_t* sub, int bit) {
    p.toggle(t, sub, gP.barItems & bit, [bit](bool v) { gP.barItems = v ? gP.barItems | bit : gP.barItems & ~bit; barsStatus(); barsRestyle(); apply(); });
}
static void pageBar(Paint& p) {
    p.begin();
    p.toggle(L"Show the menu bar", nullptr, gP.bar, [](bool v) { setBar(&Prefs::bar, v); });
    if (displays().size() > 1) p.toggle(L"Show it on every display", nullptr, gP.barAll, [](bool v) { setBar(&Prefs::barAll, v); });
    p.end();
    p.heading(L"Items");
    p.begin();
    item(p, L"App menus", L"File, Edit, View, Window and Help", BAR_MENUS);
    item(p, L"Battery", L"Appears on PCs that have one", BAR_BATTERY);
    if (gP.barItems & BAR_BATTERY) item(p, L"Battery percentage", nullptr, BAR_PERCENT);
    item(p, L"Sound", nullptr, BAR_SOUND);
    item(p, L"Network", nullptr, BAR_NET);
    item(p, L"Search", L"Opens Spotlight. Right-click for Windows Search.", BAR_SEARCH);
    item(p, L"Quick Settings", nullptr, BAR_CONTROL);
    p.end();
    p.heading(L"Clock");
    p.begin();
    item(p, L"Date", nullptr, BAR_DATE);
    item(p, L"Seconds", nullptr, BAR_SECONDS);
    static const int C[3] = {0, 12, 24};
    p.segments(L"Time format", {L"As Windows", L"12-hour", L"24-hour"}, gP.clock / 12, [](int i) { gP.clock = C[i]; barsStatus(); barsRestyle(); apply(); });
    p.end();
}
static void pageIcons(Paint& p) {
    vector<DockApp> apps = dockApps();
    p.heading(L"Style");
    p.begin();
    static const wchar_t* N[4] = {L"Mac", L"Dark", L"Mono", L"Windows"};
    for (int i = 0; i < 4; i++) {
        float cw = 124, gapx = (p.w - 4 * cw) / 5;
        G::RectF r(p.x + gapx + i * (cw + gapx), p.y + 16, cw, 64);
        p.choice(wstring(L"st:") + N[i], r, N[i], gP.iconStyle == i, [&](G::RectF q) {
            p.fill(q, 8, p.c.bg);
            // Show it on the user's own apps, starting with the ones it changes most.
            for (int k = 0; k < 2; k++) {
                if (apps.empty()) break;
                IconReq rq = apps[min((size_t)k * 2, apps.size() - 1)].icon;
                rq.style = i;
                p.icon(findIcon(rq), q.X + 12 + k * 50, q.Y + 7, 50);
            }
        }, [i] { gP.iconStyle = i; dockInvalidate(); apply(); });
    }
    p.y += 112;
    p.end();
    p.heading(L"Your apps");
    p.begin();
    std::set<wstring> seen;
    int n = 0;
    const int COLS = 6;
    float cell = p.w / COLS, top = p.y;
    for (auto& a : apps) {
        if (!seen.insert(a.icon.key).second) continue;
        G::RectF r(p.x + n % COLS * cell + 3, top + 6 + n / COLS * 92, cell - 6, 88);
        n++;
        wstring id = L"i:" + a.icon.key, key = a.icon.key;
        if (p.draw) {
            if (p.hot(id)) p.fill(r, 8, p.c.line);
            p.icon(findIcon(a.icon), r.X + r.Width / 2 - 29, r.Y + 3, 58);
            p.text(a.name, F_TEXT, 11, p.c.text, G::RectF(r.X + 3, r.Y + 64, r.Width - 6, 16), G::StringAlignmentCenter);
        }
        p.add(id, r).click = [key] {
            wstring own = customIcon(key);
            MenuItem a, b, c;
            a.text = L"Choose Picture\u2026"; a.fn = [key] { pickIcon(key); }; a.checked = !own.empty() && own != L"@windows";
            b.text = L"Use DockBar Icon"; b.fn = [key] { setCustomIcon(key, L""); }; b.checked = own.empty();
            c.text = L"Use Windows Icon"; c.fn = [key] { setCustomIcon(key, L"@windows"); }; c.checked = own == L"@windows";
            c.enabled = key != L"@launchpad";
            settingsMenu({a, menuSep(), b, c});
        };
    }
    p.y += n ? (n + COLS - 1) / COLS * 92 + 10 : 0;
    if (!n) p.row(L"Turn DockBar on to see your apps here");
    p.end();
    p.note(L"Click an app to give it your own picture. PNG, ICO and JPG files work. Square pictures are cut to the Mac shape; pictures with a clear "
           L"background keep their own.", 2);
}
void settingsUpdateReady(UpdateResult result) {
    W.update = std::move(result);
    settingsRefresh();
}
static void startUpdateCheck() {
    if (W.update.status == UpdateStatus::Checking) return;
    W.update = {UpdateStatus::Checking};
    // The controller outlives Settings, which can be closed and reopened during the request.
    if (!TrySubmitThreadpoolCallback([](PTP_CALLBACK_INSTANCE, void*) {
        auto* result = new UpdateResult(checkForUpdates());
        if (!PostMessageW(gCtl, WM_UPDATE_READY, 0, (LPARAM)result)) delete result;
    }, nullptr, nullptr)) W.update = {UpdateStatus::Failed};
}

static void pageInput(Paint& p) {
    auto v = cursorOptions();
    int n = (int)v.size() - 1;
    p.heading(L"Cursor");
    p.begin();
    float cw = n > 4 ? 100 : 124, gapx = (p.w - n * cw) / (n + 1);
    for (int i = 0; i < n; i++) {
        wstring name = v[i].text.substr(0, v[i].text.rfind(L' ')); // without "Cursor"
        G::RectF r(p.x + gapx + i * (cw + gapx), p.y + 16, cw, 78);
        p.choice(L"cu:" + name, r, name, v[i].checked, [&](G::RectF q) {
            p.fill(q, 8, p.c.bg);
            drawCursorOption(p.g, i, q.X + q.Width / 2, q.Y + q.Height / 2);
        }, v[i].fn);
    }
    p.y += 128;
    p.first = false;
    p.button(L"Your own cursor", L"A Windows cursor file, .cur or .ani", v[n].text, v[n].fn);
    p.end();
    p.note(L"Changes the normal arrow across Windows. Text, link and resize pointers keep their usual shapes. Turning DockBar off brings your usual "
           L"cursor back.", 2);
    p.heading(L"Keyboard");
    p.begin();
    p.toggle(L"Mac keyboard shortcuts", L"Alt works like the Command key", macKeysOn(), [](bool) { toggleMacKeys(); });
    p.end();
    p.note(L"Alt+C copies, Alt+V pastes, Alt+Q quits and Alt+Space opens Spotlight. Alt+Tab stays as it is. The shortcuts don't reach programs that "
           L"run as administrator.", 2);
}
static void pageGeneral(Paint& p) {
    WCHAR exe[2048] = {};
    GetModuleFileNameW(nullptr, exe, 2048);
    const float big = 64 * 256 / 210.f; // the drawing fills 210 of its 256 pixels
    p.icon(findIcon({L"@dockbar", L"", exe, L"", 0}), p.x + 4 - (big - 64) / 2, p.y - (big - 64) / 2, big);
    p.text(L"DockBar", F_BOLD, 22, p.c.text, G::RectF(p.x + 84, p.y + 10, 300, 28));
    wstring version = wstring(L"Version ") + APP_VERSION;
    const wchar_t* caption = L"Check for Updates";
    void (*action)() = startUpdateCheck;
    switch (W.update.status) {
    case UpdateStatus::Idle: break;
    case UpdateStatus::Checking: caption = L"Checking\u2026"; action = nullptr; break;
    case UpdateStatus::Current: version += L"  \u00b7  Up to date"; break;
    case UpdateStatus::Available:
        version += L"  \u00b7  " + W.update.version + L" is available";
        caption = L"View Release on GitHub";
        action = viewRelease;
        break;
    case UpdateStatus::Missing: version += L"  \u00b7  No public release found on GitHub"; caption = L"Check Again"; break;
    case UpdateStatus::Failed: version += L"  \u00b7  Couldn\u2019t check for updates"; caption = L"Try Again"; break;
    }
    float room = p.w - 84 - 14 - Paint::width(caption, F_TEXT, 12) - 38;
    p.text(version, F_TEXT, 12, p.c.sub, G::RectF(p.x + 84, p.y + 37, room, 18));
    p.action(G::RectF(p.x + 14, p.y, p.w - 28, 64), L"b:Updates", caption, action);
    p.y += 84;
    p.begin();
    p.toggle(L"DockBar", L"Turning it off brings the Windows taskbar back", gOn, [](bool v) { v ? turnOn() : turnOff(); }, true);
    p.toggle(L"Start with Windows", nullptr, startsWithWindows(), [](bool v) { setStartWithWindows(v); settingsRefresh(); });
    p.end();
    p.begin();
    G::RectF r = p.row(L"Turn on or off from anywhere", gHotkey ? nullptr : L"Another program is using this shortcut");
    p.text(L"Ctrl + Alt + F12", F_TEXT, 12, p.c.sub, r, G::StringAlignmentFar);
    if (gOn) p.button(L"Windows taskbar", L"Reach icons that live by the Windows clock", L"Show for 10 Seconds", taskbarPeek);
    p.end();
    p.begin();
    p.button(L"Reset settings", L"Keeps your apps and their pictures", L"Reset\u2026", [] {
        if (MessageBoxW(W.hwnd, L"Put everything in this window back to how it started?\n\nYour apps and their pictures stay.", L"Reset DockBar settings",
                        MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
        gP = Prefs();
        resetCursor();
        if (macKeysOn()) toggleMacKeys();
        rebuild();
        barsStatus();
        apply();
    });
    p.end();
}

// ---------- The window ----------
static void glyph(Paint& p, int page, G::RectF r) { // small white pictures on coloured tiles
    static const DWORD COL[P_COUNT] = {0xFF1F7AF0, 0xFFA35BE0, 0xFF2C2D33, 0xFFF08A24, 0xFF14A3A0, 0xFF7C818C};
    p.fill(r, 5.5f, G::Color((G::ARGB)COL[page]));
    G::Color w(255, 255, 255, 255);
    G::SolidBrush b(w);
    G::Pen pen(w, 1.4f);
    float x = r.X, y = r.Y;
    if (page == P_DOCK) { p.line(G::RectF(x + 4.5f, y + 5.5f, 13, 11), 2.5f, w, 1.4f); p.fill(G::RectF(x + 7, y + 12, 8, 2.6f), 1, w); }
    else if (page == P_LOOK) { p.g.DrawEllipse(&pen, x + 5, y + 5, 12.f, 12.f); p.g.FillPie(&b, x + 5, y + 5, 12.f, 12.f, -90, 180); }
    else if (page == P_BAR) { p.line(G::RectF(x + 4.5f, y + 5.5f, 13, 11), 2.5f, w, 1.4f); p.fill(G::RectF(x + 5, y + 6, 12, 3.4f), 1, w); }
    else if (page == P_ICONS) for (int i = 0; i < 4; i++) p.fill(G::RectF(x + 5 + i % 2 * 6.5f, y + 5 + i / 2 * 6.5f, 5.5f, 5.5f), 1.6f, w);
    else if (page == P_INPUT) {
        G::PointF a[7] = {{x + 7, y + 4.5f}, {x + 7, y + 15.5f}, {x + 9.9f, y + 12.8f}, {x + 12.2f, y + 18}, {x + 14.4f, y + 17}, {x + 12.2f, y + 12}, {x + 16, y + 12}};
        p.g.FillPolygon(&b, a, 7);
    }
    else for (int i = 0; i < 2; i++) {
        float ly = y + 8 + i * 6, kx = x + (i ? 8 : 14);
        p.g.DrawLine(&pen, x + 5, ly, x + 17, ly);
        p.g.FillEllipse(&b, kx - 2.4f, ly - 2.4f, 4.8f, 4.8f);
    }
}
static void paint() {
    static void (*const PAGE[P_COUNT])(Paint&) = {pageDock, pageLook, pageBar, pageIcons, pageInput, pageGeneral};
    auto g = W.surf.gfx();
    Palette c = palette();
    float w = W.surf.w / W.s, h = viewH();
    g->Clear(c.bg);
    g->ScaleTransform(W.s, W.s);
    W.ctls.clear();
    W.cards.clear();
    W.animating = false;

    float x = SIDE + PADX, cw = w - SIDE - 2 * PADX;
    { Paint m{*g, c, false, x, cw, TOP}; PAGE[W.page](m); W.content = m.y - TOP + 8; }
    W.scroll = min(max(W.scroll, 0.f), max(0.f, W.content - (h - TOP)));
    for (auto& r : W.cards) r.Y -= W.scroll;
    { Paint p{*g, c, true, x, cw, TOP - W.scroll}; PAGE[W.page](p); }
    for (auto& t : W.ctls) if (t.r.Y < TOP) { float cutBy = TOP - t.r.Y; t.r.Y = TOP; t.r.Height = max(0.f, t.r.Height - cutBy); }
    W.ctls.erase(std::remove_if(W.ctls.begin(), W.ctls.end(), [](const Ctl& t) { return t.r.Height <= 0; }), W.ctls.end());

    // The title and sidebar go on top of whatever has scrolled under them.
    Paint p{*g, c, true, x, cw, 0};
    G::SolidBrush bg(c.bg), side(c.side), edge(c.line);
    g->FillRectangle(&bg, SIDE, 0.f, w - SIDE, TOP - 2);
    if (W.scroll > 1) g->FillRectangle(&edge, SIDE, TOP - 2, w - SIDE, 1.f);
    p.text(PAGES[W.page], F_BOLD, 17, c.text, G::RectF(x + 4, 16, cw, 28));
    if (W.content > h - TOP) {
        float view = h - TOP - 8, th = max(30.f, view * (h - TOP) / W.content), ty = TOP + (view - th) * W.scroll / (W.content - (h - TOP));
        p.fill(G::RectF(w - 10, ty, 5, th), 2.5f, c.track);
    }
    g->FillRectangle(&side, 0.f, 0.f, SIDE, h);
    g->FillRectangle(&edge, SIDE - 1, 0.f, 1.f, h);

    static const DWORD LIGHTS[2] = {0xFFFF5F57, 0xFFFEBC2E};
    bool over = W.hot == L"close" || W.hot == L"min";
    for (int i = 0; i < 3; i++) {
        G::RectF r(18.f + i * 21, 18, 13, 13);
        G::SolidBrush b(i < 2 ? G::Color((G::ARGB)LIGHTS[i]) : c.track);
        g->FillEllipse(&b, r);
        if (i == 2) continue;
        if (over) {
            G::Pen k(G::Color(150, 60, 20, 0), 1.3f);
            float mx = r.X + 6.5f, my = r.Y + 6.5f;
            if (i == 0) { g->DrawLine(&k, mx - 2.6f, my - 2.6f, mx + 2.6f, my + 2.6f); g->DrawLine(&k, mx + 2.6f, my - 2.6f, mx - 2.6f, my + 2.6f); }
            else g->DrawLine(&k, mx - 3.2f, my, mx + 3.2f, my);
        }
        G::RectF hit = r;
        hit.Inflate(4, 6);
        p.add(i ? L"min" : L"close", hit).click = i ? std::function<void()>([] { ShowWindow(W.hwnd, SW_MINIMIZE); }) : [] { PostMessageW(W.hwnd, WM_CLOSE, 0, 0); };
    }
    for (int i = 0; i < P_COUNT; i++) {
        wstring id = wstring(L"p:") + PAGES[i];
        G::RectF r(10, TOP + i * 38, SIDE - 21, 34);
        if (i == W.page) p.fill(r, 7, c.accent);
        else if (p.hot(id)) p.fill(r, 7, c.line);
        glyph(p, i, G::RectF(r.X + 8, r.Y + 6, 22, 22));
        p.text(PAGES[i], F_TEXT, 13, i == W.page ? c.onAccent : c.text, G::RectF(r.X + 39, r.Y, r.Width - 44, r.Height));
        p.add(id, r).click = [i] { W.page = i; W.scroll = 0; };
    }
    g.reset();
    GdiFlush();
}
static void present() {
    HDC dc = GetDC(W.hwnd);
    BitBlt(dc, 0, 0, W.surf.w, W.surf.h, W.surf.dc, 0, 0, SRCCOPY);
    ReleaseDC(W.hwnd, dc);
}
static void redraw() { if (W.hwnd) { paint(); present(); if (W.animating) SetTimer(W.hwnd, 1, 15, nullptr); } }
void settingsRefresh() { if (W.hwnd) InvalidateRect(W.hwnd, nullptr, FALSE); }

static const Ctl* find(const wstring& id) { for (auto& t : W.ctls) if (t.id == id) return &t; return nullptr; }
static wstring hitAt(LPARAM l) {
    float x = GET_X_LPARAM(l) / W.s, y = GET_Y_LPARAM(l) / W.s;
    for (auto t = W.ctls.rbegin(); t != W.ctls.rend(); ++t) if (t->r.Contains(x, y)) return t->id;
    return L"";
}
static void slideTo(LPARAM l, bool done) {
    const Ctl* t = find(W.press);
    if (!t || !t->slide) return;
    float k = min(max((GET_X_LPARAM(l) / W.s - t->track.X) / t->track.Width, 0.f), 1.f);
    int v = t->lo + (int)std::lround(k * (t->hi - t->lo));
    auto f = t->slide;
    if (v != t->value || done) f(v, done);
    redraw();
}
static void run(const wstring& id) {
    const Ctl* t = find(id);
    if (!t || !t->click) return;
    auto f = t->click; // the list is rebuilt while it runs
    f();
    redraw();
}
static bool keyDown(WPARAM k) {
    if (W.menu && menuKeyDown(k)) return true;
    if (k == 'W' && GetKeyState(VK_CONTROL) & 0x8000) { PostMessageW(W.hwnd, WM_CLOSE, 0, 0); return true; }
    if (k == VK_PRIOR || k == VK_NEXT) { W.scroll += k == VK_NEXT ? 300 : -300; redraw(); return true; }
    if (k == VK_TAB) {
        // Sidebar first, then the page from top to bottom; the window buttons have Alt+F4 instead.
        vector<wstring> v;
        for (auto& t : W.ctls) if (t.id.compare(0, 2, L"p:") == 0) v.push_back(t.id);
        for (auto& t : W.ctls) if (t.id != L"close" && t.id != L"min" && t.id.compare(0, 2, L"p:")) v.push_back(t.id);
        if (v.empty()) return true;
        int n = (int)v.size(), i = (int)(std::find(v.begin(), v.end(), W.focus) - v.begin()), d = GetKeyState(VK_SHIFT) & 0x8000 ? n - 1 : 1;
        W.focus = v[i == n ? 0 : (i + d) % n];
        W.keys = true;
        if (const Ctl* t = find(W.focus)) if (W.focus.compare(0, 2, L"p:")) { // bring it into view
            if (t->r.GetBottom() > viewH() - 10) W.scroll += t->r.GetBottom() - viewH() + 30;
            else if (t->r.Y < TOP + 6) W.scroll -= TOP + 30 - t->r.Y;
        }
        redraw();
        return true;
    }
    const Ctl* t = find(W.focus);
    if (!t) return false;
    if ((k == VK_SPACE || k == VK_RETURN) && t->click) { W.keys = true; run(W.focus); return true; }
    if ((k == VK_LEFT || k == VK_RIGHT) && t->slide) {
        int v = min(max(t->value + (k == VK_RIGHT ? 2 : -2), t->lo), t->hi);
        auto f = t->slide;
        f(v, true);
        redraw();
        return true;
    }
    return false;
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (!W.hwnd && m != WM_NCCREATE && m != WM_NCCALCSIZE) return DefWindowProcW(h, m, w, l);
    switch (m) {
    case WM_NCCALCSIZE: if (w) return 0; break;      // the whole window is ours to draw; Windows still adds the shadow
    case WM_NCACTIVATE: return DefWindowProcW(h, m, w, -1); // no classic title bar flashing through
    case WM_NCHITTEST: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(h, &p);
        return hitAt(MAKELPARAM(p.x, p.y)).empty() && (p.y < TOP * W.s || p.x < SIDE * W.s) ? HTCAPTION : HTCLIENT;
    }
    case WM_SIZE: if (w != SIZE_MINIMIZED) { W.surf.ensure(LOWORD(l), HIWORD(l)); InvalidateRect(h, nullptr, FALSE); } return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); EndPaint(h, &ps); redraw(); return 0; }
    case WM_TIMER: KillTimer(h, 1); redraw(); return 0;
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        if (W.dragging) { slideTo(l, false); return 0; }
        wstring i = hitAt(l);
        if (i != W.hot) { W.hot = i; redraw(); }
        return 0;
    }
    case WM_MOUSELEAVE: if (!W.hot.empty()) { W.hot.clear(); redraw(); } return 0;
    case WM_LBUTTONDOWN: {
        closeMenu();
        W.press = W.focus = hitAt(l);
        W.keys = false;
        SetCapture(h);
        const Ctl* t = find(W.press);
        if (t && t->slide) { W.dragging = true; slideTo(l, false); }
        return 0;
    }
    case WM_LBUTTONUP: {
        wstring i = W.press;
        if (W.dragging) slideTo(l, true);
        else if (!i.empty() && i == hitAt(l)) run(i);
        W.dragging = false;
        W.press.clear();
        ReleaseCapture();
        redraw();
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (W.dragging) { W.dragging = false; dockPreviewZoom(false); dockLive(false); savePrefs(); }
        W.press.clear();
        return 0;
    case WM_MOUSEWHEEL: closeMenu(); W.scroll -= GET_WHEEL_DELTA_WPARAM(w) / 120.f * 60; redraw(); return 0;
    case WM_KEYDOWN: if (keyDown(w)) return 0; break;
    case WM_DPICHANGED: {
        RECT* r = (RECT*)l;
        W.s = LOWORD(w) / 96.f;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
        W.hwnd = nullptr;
        if (W.update.status != UpdateStatus::Checking) W.update = {UpdateStatus::Idle};
        W.surf.release();
        closeMenu();
        SetTimer(gCtl, 1, 90, nullptr); // the dock forgets the window
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

void showSettings() {
    if (W.hwnd) { activateWindow(W.hwnd); return; }
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = gInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(gInst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = L"DockBarSettings";
    RegisterClassW(&wc);
    HMONITOR m = MonitorFromPoint([] { POINT p; GetCursorPos(&p); return p; }(), MONITOR_DEFAULTTONEAREST);
    RECT a = monInfo(m).rcWork;
    W.s = dpiScale(m);
    int w = min((int)(WIDTH * W.s), (int)(a.right - a.left)), h = min((int)(HEIGHT * W.s), (int)(a.bottom - a.top - 16 * W.s));
    W.surf.ensure(w, h);
    W.hot = W.press = W.focus = L"";
    W.scroll = 0;
    W.keys = W.dragging = false;
    W.anim.clear();
    HWND win = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"DockBar Settings", WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                               (a.left + a.right - w) / 2, (a.top + a.bottom - h) / 2, w, h, nullptr, nullptr, gInst, nullptr);
    if (!win) return;
    W.hwnd = win;
    int round = 2; // Windows 11 rounds the corners
    DwmSetWindowAttribute(win, 33, &round, sizeof round);
    MARGINS mg{0, 0, 0, 1};
    DwmExtendFrameIntoClientArea(win, &mg);
    SetWindowPos(win, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    ShowWindow(win, SW_SHOW);
    SetForegroundWindow(win);
    dockRefreshApps();
}
