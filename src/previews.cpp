// Live window previews for a grouped dock icon. DWM draws the windows directly over our client area.
#include "common.h"
#include <cmath>

namespace {
struct Card {
    HWND window;
    DWORD pid;
    G::RectF box, close, image;
    HTHUMBNAIL thumb;

    bool available() const {
        DWORD owner = 0;
        return GetWindowThreadProcessId(window, &owner) && owner == pid && IsWindowVisible(window);
    }
};
enum { NONE = -1, BACK = -2, NEXT = -3 };
struct Hit { int index = NONE; bool close = false; };
struct {
    HWND hwnd = nullptr;
    HWND peeking = nullptr;
    vector<HWND> windows;
    vector<Card> cards; // only the visible windows have thumbnail registrations
    IconPtr icon;
    Surface surf;
    const Backdrop* backdrop;
    std::unique_ptr<G::Bitmap> glass;
    Palette colors;
    POINT anchor;
    RECT monitor;
    int depth; // space between the magnified icon and the opposite screen edge
    float s;
    bool side, rounded;
    int first, wheel;
    G::RectF back, next;
    Hit hot, press;
} P;

int px(int n) { return (int)std::lround(n * P.s); }
int lastStart() { return (int)(P.windows.size() - P.cards.size()); }

// Windows 11's native taskbar Peek keeps the target in place, even when minimised.
// DwmpActivateLivePreview is an optional, undocumented DWM export. Only a click may take focus.
bool livePreview(HWND target) {
    using Activate = HRESULT (WINAPI*)(BOOL, HWND, HWND, UINT, UINT_PTR);
    static auto activate = (Activate)(void*)GetProcAddress(GetModuleHandleW(L"dwmapi.dll"), MAKEINTRESOURCEA(113));
    constexpr UINT windowPeek = 3;
    return activate && activate(target != nullptr, target, P.hwnd, windowPeek, 0) == S_OK;
}
void peek(HWND target) {
    if (target == P.peeking) return;
    if (target && livePreview(target)) {
        if (!P.peeking) regSet(L"Peeking", 1);
        P.peeking = target;
        return;
    }
    if (P.peeking) {
        livePreview(nullptr);
        regSet(L"Peeking", 0);
    }
    P.peeking = nullptr;
}

// Measure before placing the panel, so a narrow window doesn't need a landscape-sized slot.
Card thumbnail(HWND window, int w, int h) {
    Card c{};
    c.window = window;
    GetWindowThreadProcessId(window, &c.pid);
    SIZE size{};
    if (SUCCEEDED(DwmRegisterThumbnail(P.hwnd, window, &c.thumb)) && c.thumb &&
        SUCCEEDED(DwmQueryThumbnailSourceSize(c.thumb, &size)) && size.cx > 0 && size.cy > 0) {
        float scale = min({(float)w / size.cx, (float)h / size.cy, 1.f});
        w = max(1L, std::lround(size.cx * scale));
        h = max(1L, std::lround(size.cy * scale));
    } else {
        if (c.thumb) DwmUnregisterThumbnail(c.thumb);
        c.thumb = nullptr;
        w = min(w, px(216));
        h = min(h, px(104));
    }
    c.image = G::RectF(0, 0, (float)w, (float)h);
    return c;
}

void clearCards() {
    peek(nullptr);
    P.hot = P.press = {};
    if (GetCapture() == P.hwnd) ReleaseCapture();
    for (auto& c : P.cards) if (c.thumb) DwmUnregisterThumbnail(c.thumb);
    P.cards.clear();
}

Hit hit(POINT p) {
    if (P.first && P.back.Contains(p.x, p.y)) return {BACK};
    if (P.first < lastStart() && P.next.Contains(p.x, p.y)) return {NEXT};
    for (int i = 0; i < (int)P.cards.size(); i++) {
        auto& c = P.cards[i];
        if (c.box.Contains(p.x, p.y)) return {i, !!c.close.Contains(p.x, p.y)};
    }
    return {};
}

void hover(Hit at) {
    if (at.index == P.hot.index && at.close == P.hot.close) return;
    P.hot = at;
    const Card* card = at.index >= 0 && !at.close ? &P.cards[at.index] : nullptr;
    peek(card && card->thumb && card->available() ? card->window : nullptr);
    InvalidateRect(P.hwnd, nullptr, FALSE);
}

void layout() {
    clearCards();
    RECT m = P.monitor;
    int pad = px(6), gap = px(4), inset = px(8), header = px(36);
    int screenW = m.right - m.left, screenH = m.bottom - m.top;
    int target = std::clamp(screenH / 5, px(144), px(186));
    int w = target * 16 / 9 + 2 * inset, h = target + header + inset;
    // Keep small groups in one strip. Wrap before shrinking a crowded strip, then page if needed.
    // A side dock fills columns down the screen instead of rows across it.
    int room = (P.side ? screenH : screenW) - 4 * pad + gap;
    int depth = P.depth - 3 * pad + gap;
    int minW = px(240) + gap, minH = px(176) + gap;
    int n = (int)P.windows.size(), step = P.side ? minH : minW;
    int preferred = n <= 3 ? step : (P.side ? h : w) + gap;
    int lanes = n > room / preferred && depth >= 2 * (P.side ? minW : minH) ? 2 : 1;
    int nav = n > lanes * (room / step) ? px(28) : 0;
    int perLine = min((n + lanes - 1) / lanes, max(1, (room - 2 * nav) / step));
    int count = min(n, perLine * lanes);
    w = min(w, (P.side ? depth / lanes : (room - 2 * nav) / perLine) - gap);
    h = min(h, (P.side ? (room - 2 * nav) / perLine : depth / lanes) - gap);
    if (nav) { // Paging uses fixed slots. Avoid large gutters when one axis is constrained.
        w = min(w, (h - header - inset) * 16 / 9 + 2 * inset);
        h = min(h, (w - 2 * inset) * 2 / 3 + header + inset);
    }
    P.first = std::clamp(P.first, 0, n - count);
    int span[2] = {}, thick = 0;
    for (int i = 0; i < count; i++) {
        Card c = thumbnail(P.windows[P.first + i], w - 2 * inset, h - header - inset);
        int cw = nav ? w : min(w, max(px(184), (int)c.image.Width + 2 * inset)); // leave room for the title on portrait windows
        int ch = nav ? h : min(h, max(px(132), (int)c.image.Height + header + inset));
        c.box = G::RectF(0, 0, (float)cw, (float)ch);
        span[i / perLine] += (P.side ? ch : cw) + gap;
        thick = max(thick, P.side ? cw : ch);
        P.cards.push_back(c);
    }
    int along = max(span[0], span[1]), across = (thick + gap) * lanes;
    int width = 2 * pad - gap + (P.side ? across : along + 2 * nav);
    int height = 2 * pad - gap + (P.side ? along + 2 * nav : across);
    int x = P.anchor.x - (P.side ? (gP.edge == EDGE_LEFT ? 0 : width) : width / 2);
    int y = P.anchor.y - (P.side ? height / 2 : height);
    x = std::clamp(x, (int)m.left + pad, (int)m.right - width - pad);
    y = std::clamp(y, (int)m.top + pad, (int)m.bottom - height - pad);
    if (width != P.surf.w || height != P.surf.h) {
        P.surf.ensure(width, height);
        // Sample only the blurred wallpaper at quarter size. Titles and DWM thumbnails stay sharp.
        P.glass.reset(P.backdrop->strip({x, y, x + width, y + height}, P.colors.bg.GetValue(), 255 - gP.dockClear, nullptr, 4));
        SetWindowPos(P.hwnd, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | SWP_FRAMECHANGED);
        if (!P.rounded) {
            HRGN shape = CreateRoundRectRgn(0, 0, width + 1, height + 1, px(28), px(28));
            if (!SetWindowRgn(P.hwnd, shape, FALSE)) DeleteObject(shape);
        }
    }
    P.back = G::RectF(0, 0, (float)(P.side ? width : nav), (float)(P.side ? nav : height));
    P.next = P.back;
    P.next.Offset(P.side ? 0.f : width - P.back.Width, P.side ? height - P.back.Height : 0.f);
    int at = 0;
    for (int i = 0; i < count; i++) {
        Card& c = P.cards[i];
        int line = i / perLine, offset = pad + line * (thick + gap);
        if (i % perLine == 0) at = pad + nav + (along - span[line]) / 2;
        if (P.side) { c.box.Offset(offset, at); c.box.Width = (float)thick; }
        else { c.box.Offset(at, offset); c.box.Height = (float)thick; }
        at += (int)(P.side ? c.box.Height : c.box.Width) + gap;
        c.close = G::RectF(c.box.GetRight() - px(32), c.box.Y + px(4), (float)px(28), (float)px(28));
        c.image.X = std::round(c.box.X + (c.box.Width - c.image.Width) / 2);
        c.image.Y = std::round(c.box.Y + header + (c.box.Height - header - inset - c.image.Height) / 2);
        if (!c.thumb) continue;
        DWM_THUMBNAIL_PROPERTIES t{};
        t.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY;
        t.rcDestination = {(LONG)c.image.X, (LONG)c.image.Y, (LONG)c.image.GetRight(), (LONG)c.image.GetBottom()};
        t.fVisible = TRUE;
        t.opacity = 255;
        if (FAILED(DwmUpdateThumbnailProperties(c.thumb, &t))) {
            DwmUnregisterThumbnail(c.thumb);
            c.thumb = nullptr;
        }
    }
    POINT p{};
    if (IsWindowVisible(P.hwnd) && GetCursorPos(&p) && WindowFromPoint(p) == P.hwnd) {
        ScreenToClient(P.hwnd, &p);
        hover(hit(p));
    }
    InvalidateRect(P.hwnd, nullptr, FALSE);
}

void scroll(int by) {
    int first = std::clamp(P.first + by, 0, lastStart());
    if (first == P.first) return;
    P.first = first;
    layout();
}

void paint(HDC dc) {
    const auto& pal = P.colors;
    float s = P.s;
    auto g = P.surf.gfx();
    g->Clear(pal.bg);
    g->SetInterpolationMode(G::InterpolationModeNearestNeighbor);
    g->DrawImage(P.glass.get(), 0, 0, P.surf.w, P.surf.h);
    if (lastStart()) {
        auto arrow = [&](G::RectF r, int index, float d, bool enabled) {
            float x = r.X + r.Width / 2, y = r.Y + r.Height / 2;
            G::PointF q[3];
            for (int i = 0; i < 3; i++) {
                float a = (i == 1 ? 2 : -2) * d * s, b = (i - 1) * 5 * s;
                q[i] = P.side ? G::PointF(x + b, y + a) : G::PointF(x + a, y + b);
            }
            G::Pen pen(!enabled ? pal.track : P.hot.index == index ? pal.accent : pal.text, 2 * s);
            pen.SetLineJoin(G::LineJoinRound);
            g->DrawLines(&pen, q, 3);
        };
        arrow(P.back, BACK, -1, P.first > 0);
        arrow(P.next, NEXT, 1, P.first < lastStart());
    }
    for (int i = 0; i < (int)P.cards.size(); i++) {
        const Card& c = P.cards[i];
        bool hot = P.hot.index == i;
        if (hot) {
            G::GraphicsPath path;
            roundRect(path, c.box, 9 * s);
            G::SolidBrush fill(pal.line);
            g->FillPath(&fill, &path);
            G::Pen rim(pal.accent, 1.5f * s);
            g->DrawPath(&rim, &path);
        }
        float left = c.box.X + 8 * s;
        if (!c.thumb) { // Some windows cannot be previewed. Their titles and controls still work.
            float size = 72 * s;
            drawIcon(P.surf, P.icon, c.image.X + (c.image.Width - size) / 2, c.image.Y + (c.image.Height - size) / 2, size);
        } else if (P.icon) {
            drawIcon(P.surf, P.icon, left - 2 * s, c.box.Y + 8 * s, 20 * s);
            left += 24 * s;
        }
        WCHAR title[256] = {};
        GetWindowTextW(c.window, title, 256);
        drawText(*g, title, F_TEXT, 14 * s, pal.text, G::RectF(left, c.box.Y, c.close.X - left - 4 * s, 36 * s));
        if (!hot) continue;
        float x = c.close.X + c.close.Width / 2, y = c.close.Y + c.close.Height / 2, d = 4 * s;
        G::SolidBrush button(P.hot.close ? G::Color(255, 221, 49, 58) : pal.line);
        g->FillEllipse(&button, x - 11 * s, y - 11 * s, 22 * s, 22 * s);
        G::Pen cross(P.hot.close ? G::Color(G::Color::White) : pal.text, 1.6f * s);
        cross.SetStartCap(G::LineCapRound); cross.SetEndCap(G::LineCapRound);
        g->DrawLine(&cross, x - d, y - d, x + d, y + d);
        g->DrawLine(&cross, x - d, y + d, x + d, y - d);
    }
    g.reset();
    BitBlt(dc, 0, 0, P.surf.w, P.surf.h, P.surf.dc, 0, 0, SRCCOPY);
}

LRESULT CALLBACK previewProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCALCSIZE) return 0;
    if (m == WM_NCACTIVATE) return DefWindowProcW(h, m, w, -1);
    POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    if (h == P.hwnd) switch (m) {
    case WM_NCHITTEST: return HTCLIENT; // the title and close control belong to each card
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; paint(BeginPaint(h, &ps)); EndPaint(h, &ps); return 0; }
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT t{sizeof t, TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        hover(hit(p));
        return 0;
    }
    case WM_MOUSELEAVE: hover({}); wake(); return 0;
    case WM_MOUSEWHEEL:
        P.wheel += GET_WHEEL_DELTA_WPARAM(w);
        scroll(-P.wheel / WHEEL_DELTA);
        P.wheel %= WHEEL_DELTA;
        return 0;
    case WM_LBUTTONDOWN: P.press = hit(p); SetCapture(h); return 0;
    case WM_CAPTURECHANGED: P.press = {}; hover({}); return 0;
    case WM_LBUTTONUP: {
        Hit at = hit(p), press = P.press;
        ReleaseCapture();
        if (at.index != press.index || at.close != press.close || at.index == NONE) return 0;
        if (at.index == BACK || at.index == NEXT) { scroll(at.index == BACK ? -1 : 1); return 0; }
        const Card& c = P.cards[at.index];
        HWND window = c.window;
        if (!c.available()) return 0;
        if (at.close) PostMessageW(window, WM_SYSCOMMAND, SC_CLOSE, 0);
        else { closePreviews(); activateWindow(window); }
        return 0;
    }
    case WM_DPICHANGED: case WM_DISPLAYCHANGE:
        PostMessageW(h, WM_CLOSE, 0, 0); // SetWindowPos can send a DPI change during layout
        return 0;
    case WM_CLOSE: closePreviews(); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
} // namespace

HWND previewWindow() { return P.hwnd; }
void endPeek() { // a run that was cut off while peeking leaves every other window invisible
    if (!regGet(L"Peeking", 0)) return;
    livePreview(nullptr);
    regSet(L"Peeking", 0);
}

void openPreviews(const vector<HWND>& windows, IconPtr icon, POINT anchor, RECT monitor, float scale, const Backdrop& backdrop) {
    P.side = gP.edge != EDGE_BOTTOM;
    P.depth = !P.side ? anchor.y - monitor.top : gP.edge == EDGE_LEFT ? monitor.right - anchor.x : anchor.x - monitor.left;
    if (P.depth <= 0) return;
    WNDCLASSW wc{};
    wc.lpfnWndProc = previewProc;
    wc.hInstance = gInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"DockBarPreviews";
    RegisterClassW(&wc);
    // Unlike the layered dock, a normal top-level window can host DWM thumbnails.
    HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"DockBar Previews",
                             WS_POPUP | WS_CAPTION, anchor.x, anchor.y, 1, 1, nullptr, nullptr, gInst, nullptr);
    if (!h) return;
    P.hwnd = h;
    P.windows = windows;
    P.icon = std::move(icon);
    P.backdrop = &backdrop;
    P.colors = palette();
    P.anchor = anchor;
    P.monitor = monitor;
    // Fit one card and both navigation buttons without covering the icon, even at high DPI.
    int length = P.side ? monitor.bottom - monitor.top : monitor.right - monitor.left;
    P.s = min({scale, length / (P.side ? 288.f : 368.f), P.depth / (P.side ? 232.f : 168.f)});
    P.first = P.wheel = 0;
    BOOL on = TRUE;
    DwmSetWindowAttribute(h, DWMWA_TRANSITIONS_FORCEDISABLED, &on, sizeof on);
    DwmSetWindowAttribute(h, DWMWA_EXCLUDED_FROM_PEEK, &on, sizeof on);
    int round = 2;
    DwmSetWindowAttribute(h, 33, &round, sizeof round);
    P.rounded = SUCCEEDED(DwmGetWindowAttribute(h, 33, &round, sizeof round)) && round == 2;
    MARGINS mg{0, 0, 0, 1};
    DwmExtendFrameIntoClientArea(h, &mg);
    GetAsyncKeyState(VK_ESCAPE); // ignore a tap from before the popup opened
    layout();
    ShowWindow(h, SW_SHOWNOACTIVATE);
    UpdateWindow(h);
}

void updatePreviews(const vector<HWND>& windows) {
    if (windows.size() < 2) { closePreviews(); return; }
    // Focus changes reorder the dock's list. Don't move another window under the pointer.
    if (std::is_permutation(windows.begin(), windows.end(), P.windows.begin(), P.windows.end())) {
        InvalidateRect(P.hwnd, nullptr, FALSE); // titles can change
        return;
    }
    P.windows = windows;
    layout();
}

void closePreviews() {
    if (!P.hwnd) return;
    clearCards();
    HWND h = P.hwnd;
    P.hwnd = nullptr;
    DestroyWindow(h);
    P.surf.release();
    P.glass.reset();
    P.windows.clear();
    P.icon.reset();
    dockInvalidate();
}
