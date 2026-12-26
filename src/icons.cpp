// Turns ordinary Windows app icons into Mac-style rounded tiles that are filled to the edge.
#include "common.h"
#include <shobjidl.h>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <emmintrin.h>
#include <mutex>
#include <set>
#include <thread>

static const int N = 256;                    // master icon size
static const float TILE0 = 23, TILEW = 210;  // the tile inside the master, as in Apple's icon grid
typedef std::unique_ptr<G::Bitmap> Bmp;

static Bmp newBmp(int n) { return Bmp(new G::Bitmap(n, n, PixelFormat32bppPARGB)); }
static std::unique_ptr<G::Graphics> gfx(G::Bitmap* b) {
    std::unique_ptr<G::Graphics> g(new G::Graphics(b));
    g->SetSmoothingMode(G::SmoothingModeAntiAlias);
    g->SetPixelOffsetMode(G::PixelOffsetModeHalf);
    g->SetInterpolationMode(G::InterpolationModeHighQualityBicubic);
    return g;
}
vector<DWORD> pixels(G::Bitmap* b) {
    int w = b->GetWidth(), h = b->GetHeight();
    vector<DWORD> v((size_t)w * h);
    G::BitmapData bd;
    G::Rect r(0, 0, w, h);
    if (b->LockBits(&r, G::ImageLockModeRead, PixelFormat32bppPARGB, &bd) == G::Ok) {
        for (int y = 0; y < h; y++) memcpy(&v[(size_t)y * w], (BYTE*)bd.Scan0 + (ptrdiff_t)y * bd.Stride, (size_t)w * 4);
        b->UnlockBits(&bd);
    }
    return v;
}
static Bmp fromPixels(const vector<DWORD>& v, int w, int h) {
    Bmp b(new G::Bitmap(w, h, PixelFormat32bppPARGB));
    G::BitmapData bd;
    G::Rect r(0, 0, w, h);
    if (b->LockBits(&r, G::ImageLockModeWrite, PixelFormat32bppPARGB, &bd) == G::Ok) {
        for (int y = 0; y < h; y++) memcpy((BYTE*)bd.Scan0 + (ptrdiff_t)y * bd.Stride, &v[(size_t)y * w], (size_t)w * 4);
        b->UnlockBits(&bd);
    }
    return b;
}

void squircle(G::GraphicsPath& p, G::RectF r) {
    G::PointF pt[128];
    float a = r.Width / 2, b = r.Height / 2, cx = r.X + a, cy = r.Y + b;
    for (int i = 0; i < 128; i++) {
        float t = i * 2 * (float)M_PI / 128, c = std::cos(t), s = std::sin(t);
        pt[i] = G::PointF(cx + a * std::copysign(std::pow(std::fabs(c), .4f), c), cy + b * std::copysign(std::pow(std::fabs(s), .4f), s));
    }
    p.AddPolygon(pt, 128);
}
static G::RectF tileRect() { return G::RectF(TILE0, TILE0, TILEW, TILEW); }

static void drawShadow(G::Graphics& g, const std::function<void(G::GraphicsPath&)>& shape, int alpha) {
    Bmp s = newBmp(N);
    {
        auto sg = gfx(s.get());
        G::GraphicsPath p;
        shape(p);
        G::Matrix m;
        m.Translate(0, 4);
        p.Transform(&m);
        G::SolidBrush b(G::Color(alpha, 0, 0, 0));
        sg->FillPath(&b, &p);
    }
    vector<DWORD> v = pixels(s.get());
    boxBlur(v, N, N, 4);
    Bmp blurred = fromPixels(v, N, N);
    g.DrawImage(blurred.get(), G::Rect(0, 0, N, N), 0, 0, N, N, G::UnitPixel);
}

static IconPtr finish(Bmp master) {
    IconPtr s(new IconSet);
    Bmp cur = std::move(master);
    s->mip[0] = pixels(cur.get());
    for (int i = 1; i < 3; i++) {
        int n = N >> i;
        Bmp half = newBmp(n);
        { auto g = gfx(half.get()); g->DrawImage(cur.get(), G::Rect(0, 0, n, n), 0, 0, n * 2, n * 2, G::UnitPixel); }
        s->mip[i] = pixels(half.get());
        cur = std::move(half);
    }
    return s;
}

static void fillTile(G::Graphics& g, G::Color top, G::Color bottom) {
    G::GraphicsPath p;
    squircle(p, tileRect());
    G::LinearGradientBrush b(G::PointF(0, TILE0 - 1), G::PointF(0, TILE0 + TILEW + 1), top, bottom);
    g.FillPath(&b, &p);
}
// A faint bevel instead of an outline: light along the top, shade along the bottom.
static void edgeTile(G::Graphics& g, bool pale) {
    G::GraphicsPath p;
    G::RectF r = tileRect();
    r.Inflate(-.75f, -.75f);
    squircle(p, r);
    G::LinearGradientBrush b(G::PointF(0, TILE0 - 1), G::PointF(0, TILE0 + TILEW + 1), pale ? G::Color(14, 0, 0, 0) : G::Color(74, 255, 255, 255),
                             pale ? G::Color(40, 0, 0, 0) : G::Color(26, 0, 0, 0));
    G::Pen pen(&b, 1.5f);
    g.DrawPath(&pen, &p);
}
static void tileShadow(G::Graphics& g) { drawShadow(g, [](G::GraphicsPath& p) { squircle(p, tileRect()); }, 105); }
static void fillWith(G::Graphics& g, G::Bitmap* art) { // art is a full N x N picture; keep only the tile shape
    G::TextureBrush tb(art, G::WrapModeClamp);
    G::GraphicsPath p;
    squircle(p, tileRect());
    g.FillPath(&tb, &p);
}

struct Box { int x0, y0, x1, y1; int w() const { return x1 - x0 + 1; } int h() const { return y1 - y0 + 1; } };
static bool bounds(const vector<DWORD>& v, int w, int h, DWORD alpha, Box& b) {
    b = {w, h, -1, -1};
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (v[(size_t)y * w + x] >> 24 > alpha) { b.x0 = min(b.x0, x); b.x1 = max(b.x1, x); b.y0 = min(b.y0, y); b.y1 = max(b.y1, y); }
    return b.x1 >= b.x0;
}
static void drawPart(G::Graphics& g, G::Bitmap* src, G::RectF to, const Box& b) {
    G::ImageAttributes ia;
    ia.SetWrapMode(G::WrapModeTileFlipXY);
    g.DrawImage(src, to, (float)b.x0, (float)b.y0, (float)b.w(), (float)b.h(), G::UnitPixel, &ia);
}

// Many icons (Discord, Spotify, Telegram) are a disc or rounded square in one colour. Those look best when that
// colour simply carries on to the edge of the tile. Returns false when the rim is not one smooth colour.
static const int RAYS = 96;
struct Rim { float r[RAYS]; float c[RAYS][3]; bool notch[RAYS]; }; // distance to the edge, colour just inside it, piece missing
static bool smoothRim(const vector<DWORD>& a, Rim& rim) {
    const float mid = N / 2.f, half = TILEW / 2;
    for (int i = 0; i < RAYS; i++) {
        float t = i * 2 * (float)M_PI / RAYS, dx = std::cos(t), dy = std::sin(t), r = half * 1.42f;
        auto at = [&](float q) {
            int x = (int)(mid + dx * q), y = (int)(mid + dy * q);
            return x < 0 || y < 0 || x >= N || y >= N ? 0 : a[(size_t)y * N + x];
        };
        while (r > 0 && at(r) >> 24 < 240) r -= .5f;
        rim.notch[i] = r < half * .93f;            // does not reach the edge of a disc here
        rim.r[i] = rim.notch[i] ? half : r;
        float sum[3] = {};
        for (int k = 0; k < 5; k++) {
            DWORD p = at(r - half * (.055f + k * .008f));
            if (p >> 24 < 240) rim.notch[i] = true;
            for (int c = 0; c < 3; c++) sum[c] += p >> (8 * c) & 255;
        }
        for (int c = 0; c < 3; c++) rim.c[i][c] = sum[c] / 5;
    }
    // Part of the drawing may run off the edge or leave a gap (the arm in Steam's icon). Those rays take the usual colour
    // around them. Many such rays mean the icon is some other shape.
    Rim raw = rim;
    int odd = 0;
    for (int i = 0; i < RAYS; i++) {
        bool off = rim.notch[i];
        for (int c = 0; c < 3; c++) {
            const int HALF = 14;
            float ring[2 * HALF + 1];
            for (int k = -HALF; k <= HALF; k++) ring[k + HALF] = raw.c[(i + k + RAYS) % RAYS][c];
            std::nth_element(ring, ring + HALF, ring + 2 * HALF + 1);
            rim.c[i][c] = ring[HALF];
            off |= std::fabs(raw.c[i][c] - ring[HALF]) > 40;
        }
        odd += off;
    }
    if (odd > RAYS / 5) return false;
    for (int i = 0; i < RAYS; i++)
        for (int c = 0; c < 3; c++)
            if (std::fabs(rim.c[i][c] - rim.c[(i + 1) % RAYS][c]) > 26) return false;
    return true;
}
static void extendRim(vector<DWORD>& a, const Rim& rim) {
    const float mid = N / 2.f, half = TILEW / 2;
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            float dx = x + .5f - mid, dy = y + .5f - mid, r = std::sqrt(dx * dx + dy * dy);
            float t = std::atan2(dy, dx) / (2 * (float)M_PI) * RAYS;
            if (t < 0) t += RAYS;
            int i = (int)t % RAYS, j = (i + 1) % RAYS;
            float f = t - std::floor(t), edge = rim.r[i] * (1 - f) + rim.r[j] * f;
            float k = min(max((edge - half * .02f - r) / (half * .035f), 0.f), 1.f); // 1 keeps the picture, 0 is all rim colour
            DWORD &p = a[(size_t)y * N + x], o = 0xFF000000;
            float hole = 1 - (p >> 24) / 255.f;
            // A see-through drawing inside the shape shows white, like the glyph on a Mac tile; a gap at the rim is filled in.
            bool cutout = r < half * .85f && !rim.notch[i] && !rim.notch[j];
            for (int c = 0; c < 3; c++) {
                float v = rim.c[i][c] * (1 - f) + rim.c[j][c] * f, behind = cutout ? 255 : v;
                float in = min((p >> (8 * c) & 255) + behind * hole, 255.f);
                o |= (DWORD)(v * (1 - k) + in * k + .5f) << (8 * c);
            }
            p = o;
        }
}

static IconPtr makeTile(G::Bitmap* src, bool dark) {
    int w = src->GetWidth(), h = src->GetHeight();
    vector<DWORD> v = pixels(src);
    Box b;
    if (!bounds(v, w, h, 16, b)) return nullptr;
    int bw = b.w(), bh = b.h(), side = max(bw, bh);

    // How much of the tile would this picture cover by itself, and how light is it?
    long inside = 0, covered = 0, solid = 0;
    double lum = 0;
    for (int y = b.y0; y <= b.y1; y++)
        for (int x = b.x0; x <= b.x1; x++) {
            DWORD p = v[(size_t)y * w + x];
            float nx = std::fabs((x - b.x0 + .5f) / bw * 2 - 1), ny = std::fabs((y - b.y0 + .5f) / bh * 2 - 1);
            if (std::pow(nx, 5.f) + std::pow(ny, 5.f) <= .96f) { inside++; covered += (p >> 24) > 215; }
            int a = p >> 24;
            if (a > 128) { solid++; lum += (.114 * (p & 255) + .587 * (p >> 8 & 255) + .299 * (p >> 16 & 255)) / a; }
        }
    bool square = min(bw, bh) > side * .94, full = square && inside && covered > inside * .965;
    double light = solid ? lum / solid : 0;

    Bmp art = newBmp(N);
    { auto g = gfx(art.get()); drawPart(*g, src, tileRect(), b); }
    Rim rim;
    bool flush = false, paleRim = false;
    if (square) {
        vector<DWORD> a = pixels(art.get());
        flush = smoothRim(a, rim);
        paleRim = flush && min(rim.c[0][0], min(rim.c[0][1], rim.c[0][2])) > 185;
        if (paleRim && dark) flush = false;       // the Dark style puts it on a dark tile instead
        if (flush) { extendRim(a, rim); art = fromPixels(a, N, N); }
    }
    Bmp out = newBmp(N);
    {
        auto g = gfx(out.get());
        tileShadow(*g);
        bool pale = false;
        if (flush) {
            fillWith(*g, art.get());
            pale = paleRim;
        } else if (full && !paleRim) {
            { auto ag = gfx(art.get()); G::RectF d = tileRect(); d.Inflate(1.5f, 1.5f); drawPart(*ag, src, d, b); }
            fillWith(*g, art.get());
        } else {
            // A free-standing shape gets a tile behind it that it stands out from.
            bool night = dark ? light > .22 : light > .9;
            if (night) fillTile(*g, G::Color(255, 74, 76, 84), G::Color(255, 30, 31, 35));
            else fillTile(*g, G::Color(255, 255, 255, 255), G::Color(255, 236, 237, 241));
            pale = !night;
            float k = TILEW * .78f / side, dw = bw * k, dh = bh * k;
            drawPart(*g, src, G::RectF(N / 2.f - dw / 2, N / 2.f - dh / 2, dw, dh), b);
        }
        edgeTile(*g, pale);
    }
    return finish(std::move(out));
}

// The icon exactly as given, sized so that its solid part matches the other tiles.
static IconPtr makePlain(G::Bitmap* src) {
    int w = src->GetWidth(), h = src->GetHeight();
    vector<DWORD> v = pixels(src);
    Box b;
    if (!bounds(v, w, h, 128, b) && !bounds(v, w, h, 16, b)) return nullptr;
    float k = TILEW / max(b.w(), b.h());
    Bmp out = newBmp(N);
    {
        auto g = gfx(out.get());
        drawPart(*g, src, G::RectF(N / 2.f - (b.x0 + b.w() / 2.f) * k, N / 2.f - (b.y0 + b.h() / 2.f) * k, w * k, h * k), {0, 0, w - 1, h - 1});
    }
    return finish(std::move(out));
}
// A picture the user picked: a full square is cut to the Mac shape, anything else keeps its own.
static IconPtr makeCustom(G::Bitmap* src) {
    int w = src->GetWidth(), h = src->GetHeight();
    vector<DWORD> v = pixels(src);
    size_t solid = 0;
    for (DWORD p : v) solid += p >> 24 > 250;
    if (solid < v.size() * .995) return makePlain(src);
    int n = min(w, h);
    Bmp art = newBmp(N), out = newBmp(N);
    { auto g = gfx(art.get()); G::RectF d = tileRect(); d.Inflate(1.5f, 1.5f); drawPart(*g, src, d, {(w - n) / 2, (h - n) / 2, (w - n) / 2 + n - 1, (h - n) / 2 + n - 1}); }
    { auto g = gfx(out.get()); tileShadow(*g); fillWith(*g, art.get()); edgeTile(*g, false); }
    return finish(std::move(out));
}
static IconPtr toMono(const IconPtr& i) {
    if (!i) return i;
    IconPtr m(new IconSet(*i));
    for (auto& mip : m->mip)
        for (DWORD& p : mip) {
            DWORD g = ((p & 255) * 29 + (p >> 8 & 255) * 150 + (p >> 16 & 255) * 77) >> 8;
            p = (p & 0xFF000000) | g << 16 | g << 8 | g;
        }
    return m;
}

// ---------- Built-in artwork ----------
static Bmp resourceImage(int id) {
    HRSRC r = FindResourceW(gInst, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!r) return nullptr;
    DWORD n = SizeofResource(gInst, r);
    HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, n);
    memcpy(GlobalLock(m), LockResource(LoadResource(gInst, r)), n);
    GlobalUnlock(m);
    IStream* st = nullptr;
    if (FAILED(CreateStreamOnHGlobal(m, TRUE, &st))) return nullptr;
    Bmp b(G::Bitmap::FromStream(st)), out;
    if (b && b->GetLastStatus() == G::Ok) { out = newBmp(N); gfx(out.get())->DrawImage(b.get(), 0, 0, N, N); }
    b.reset(); // GDI+ may read from the stream until the picture is gone
    st->Release();
    return out;
}
static IconPtr artTile(int id) {
    Bmp src = resourceImage(id), art = newBmp(N), out = newBmp(N);
    if (!src) return nullptr;
    { auto g = gfx(art.get()); drawPart(*g, src.get(), tileRect(), {0, 0, N - 1, N - 1}); }
    { auto g = gfx(out.get()); tileShadow(*g); fillWith(*g, art.get()); edgeTile(*g, false); }
    return finish(std::move(out));
}
static IconPtr binIcon(bool full) {
    Bmp src = resourceImage(full ? 216 : 215), out = newBmp(N);
    if (!src) return nullptr;
    { auto g = gfx(out.get()); drawPart(*g, src.get(), G::RectF(14, 13, 228, 228), {0, 0, N - 1, N - 1}); }
    return finish(std::move(out));
}
// Windows' own apps, by program name or by part of their Store id.
static int artFor(const IconReq& r) {
    static const struct { const wchar_t *exe, *id; int art; } A[] = {
        {L"explorer.exe", L"microsoft.windows.explorer", 201}, {L"systemsettings.exe", L"immersivecontrolpanel", 202},
        {L"windowsterminal.exe", L"microsoft.windowsterminal", 203}, {L"wt.exe", nullptr, 203}, {L"cmd.exe", nullptr, 203},
        {L"notepad.exe", L"microsoft.windowsnotepad", 204}, {L"calculatorapp.exe", L"microsoft.windowscalculator", 205}, {L"calc.exe", nullptr, 205},
        {L"photos.exe", L"microsoft.windows.photos", 206}, {L"winstore.app.exe", L"microsoft.windowsstore", 207},
        {L"windowscamera.exe", L"microsoft.windowscamera", 208}, {nullptr, L"microsoft.windowsalarms", 209},
        {L"mspaint.exe", L"microsoft.paint", 210}, {L"snippingtool.exe", L"microsoft.screensketch", 211}, {L"taskmgr.exe", nullptr, 212},
        {L"microsoft.media.player.exe", L"microsoft.zunemusic", 213}, {nullptr, L"@launchpad", 214},
    };
    wstring id = lower(r.aumid), exe = lower(fileName(r.exe));
    bool store = id.find(L'!') != wstring::npos;
    for (auto& a : A) {
        if (a.id && id.find(a.id) == 0) return a.art;
        if (a.id && a.art == 202 && id.find(a.id) != wstring::npos) return a.art;
        if (a.exe && exe == a.exe && !store) return a.art;
    }
    return 0;
}
static IconPtr genericIcon() {
    static IconPtr ic = [] {
        Bmp b = newBmp(N);
        auto g = gfx(b.get());
        tileShadow(*g);
        fillTile(*g, G::Color(255, 250, 250, 252), G::Color(255, 222, 224, 230));
        G::Pen pen(G::Color(255, 150, 156, 168), 9);
        G::GraphicsPath p;
        roundRect(p, G::RectF(76, 84, 104, 88), 14);
        g->DrawPath(&pen, &p);
        g->DrawLine(&pen, 78, 110, 178, 110);
        edgeTile(*g, true);
        g.reset();
        return finish(std::move(b));
    }();
    return ic;
}

// ---------- Reading icons from Windows ----------
// Windows sometimes centres a small icon in a large, faint frame. Only remove
// the outer strip when a wide transparent gap separates it from the artwork.
static void stripShellFrame(vector<DWORD>& v, int w, int h) {
    if (w != h || w < 64) return;
    const int strip = w / 16, inset = w / 4;
    bool left = false, right = false, top = false, bottom = false;
    auto depth = [=](int x, int y) { return min(min(x, w - 1 - x), min(y, h - 1 - y)); };
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int d = depth(x, y);
            DWORD a = v[(size_t)y * w + x] >> 24;
            if (!a || d >= inset) continue;
            if (d >= strip || a > 128) return;
            left |= x < strip;
            right |= x >= w - strip;
            top |= y < strip;
            bottom |= y >= h - strip;
        }
    if (!left || !right || !top || !bottom) return;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (depth(x, y) < strip) v[(size_t)y * w + x] = 0;
}
static Bmp fromHBitmap(HBITMAP hb) {
    BITMAP bm{};
    if (!GetObjectW(hb, sizeof bm, &bm) || bm.bmWidth < 1) return nullptr;
    int w = bm.bmWidth, h = std::abs(bm.bmHeight);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    vector<DWORD> v((size_t)w * h);
    HDC dc = GetDC(nullptr);
    GetDIBits(dc, hb, 0, h, v.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    bool anyAlpha = false, straight = false, anything = false;
    for (DWORD p : v) {
        anything |= p != 0;
        DWORD a = p >> 24;
        anyAlpha |= a != 0;
        straight |= (p & 255) > a || (p >> 8 & 255) > a || (p >> 16 & 255) > a;
    }
    if (!anything) return nullptr; // an empty picture means the icon could not be read
    for (DWORD& p : v) {
        if (!anyAlpha) p |= 0xFF000000;
        else if (straight) {
            DWORD a = p >> 24;
            p = a << 24 | (p >> 16 & 255) * a / 255 << 16 | (p >> 8 & 255) * a / 255 << 8 | (p & 255) * a / 255;
        }
    }
    stripShellFrame(v, w, h);
    return fromPixels(v, w, h);
}
static Bmp fromHIcon(HICON hi, int limit = 0) {
    ICONINFO ii{};
    if (!hi || !GetIconInfo(hi, &ii)) return nullptr;
    BITMAP bm{};
    GetObjectW(ii.hbmColor ? ii.hbmColor : ii.hbmMask, sizeof bm, &bm);
    int n = bm.bmWidth, h = ii.hbmColor ? bm.bmHeight : bm.bmHeight / 2; // a black-and-white icon stacks its two masks
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    if (n <= 0 || h <= 0) return nullptr;
    if (limit && max(n, h) > limit) { // bound both temporary surfaces even for oversized tray artwork
        int side = max(n, h);
        n = max(1, MulDiv(n, limit, side));
        h = max(1, MulDiv(h, limit, side));
    }
    // Drawn over black and over white, the difference gives exact alpha for any icon format.
    Surface s[2];
    for (int k = 0; k < 2; k++) {
        s[k].ensure(n, h);
        if (!s[k].bits) return nullptr;
        memset(s[k].bits, k ? 255 : 0, (size_t)n * h * 4);
        if (!DrawIconEx(s[k].dc, 0, 0, hi, n, h, 0, nullptr, DI_NORMAL)) return nullptr;
    }
    GdiFlush();
    vector<DWORD> v((size_t)n * h);
    for (size_t i = 0; i < v.size(); i++) {
        BYTE *k = s[0].bits + i * 4, *w = s[1].bits + i * 4;
        int a = 255 - max(max(w[0] - k[0], w[1] - k[1]), max(w[2] - k[2], 0));
        v[i] = (DWORD)a << 24 | min<int>(k[2], a) << 16 | min<int>(k[1], a) << 8 | min<int>(k[0], a);
    }
    return fromPixels(v, n, h);
}
SmallIcon smallIcon(HICON hi, bool tintMono) {
    SmallIcon s;
    s.bmp = fromHIcon(hi, 256);
    if (!s.bmp || !tintMono) return s;
    int lo = 255, top = 0, tint = 0;
    for (DWORD p : pixels(s.bmp.get())) {
        int a = p >> 24;
        if (a < 160) continue; // soft edges can be off-colour
        int r = min<int>((p >> 16 & 255) * 255 / a, 255), g = min<int>((p >> 8 & 255) * 255 / a, 255), b = min<int>((p & 255) * 255 / a, 255);
        tint = max(tint, max(max(r, g), b) - min(min(r, g), b));
        lo = min(lo, g);
        top = max(top, g);
    }
    s.mono = tint < 40 && top - lo < 90;
    return s;
}
void drawSmallIcon(G::Graphics& g, const SmallIcon& i, G::RectF r, G::Color ink, float alpha) {
    if (!i.bmp) return;
    G::ImageAttributes ia;
    ia.SetWrapMode(G::WrapModeTileFlipXY);
    if (i.mono) {
        G::ColorMatrix m = {{{0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, {0, 0, 0, alpha, 0},
                             {ink.GetR() / 255.f, ink.GetG() / 255.f, ink.GetB() / 255.f, 0, 1}}};
        ia.SetColorMatrix(&m);
    } else if (alpha < 1) {
        G::ColorMatrix m = {{{1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0}, {0, 0, 0, alpha, 0}, {0, 0, 0, 0, 1}}};
        ia.SetColorMatrix(&m);
    }
    g.SetInterpolationMode(G::InterpolationModeHighQualityBicubic);
    g.DrawImage(i.bmp.get(), r, 0, 0, (float)i.bmp->GetWidth(), (float)i.bmp->GetHeight(), G::UnitPixel, &ia);
}
static Bmp shellImage(const wstring& name) {
    IShellItemImageFactory* f = nullptr;
    HBITMAP hb = nullptr;
    Bmp out;
    if (SUCCEEDED(SHCreateItemFromParsingName(name.c_str(), nullptr, IID_IShellItemImageFactory, (void**)&f)) && f) {
        SIZE sz{N, N};
        if (SUCCEEDED(f->GetImage(sz, SIIGBF_ICONONLY, &hb)) && hb) { out = fromHBitmap(hb); DeleteObject(hb); }
        f->Release();
    }
    return out;
}
static Bmp fileIcon(const wstring& path, int idx) {
    HICON hi = nullptr;
    UINT id = 0;
    if (path.empty() || (int)PrivateExtractIconsW(path.c_str(), idx, N, N, &hi, &id, 1, 0) < 1 || !hi) return nullptr;
    Bmp b = fromHIcon(hi);
    DestroyIcon(hi);
    return b;
}

static IconPtr customPicture(const wstring& path) {
    wstring f = lower(path);
    if (f.size() > 4 && f.substr(f.size() - 4) == L".ico") { Bmp b = fileIcon(path, 0); return b ? makeCustom(b.get()) : nullptr; }
    Bmp b(G::Bitmap::FromFile(path.c_str()));
    return b && b->GetLastStatus() == G::Ok ? makeCustom(b.get()) : nullptr;
}
static IconPtr loadIcon(const IconReq& r) {
    if (r.key == L"@bin-empty" || r.key == L"@bin-full") return binIcon(r.key == L"@bin-full");
    WCHAR self[2048] = {};
    GetModuleFileNameW(nullptr, self, 2048);
    if (ieq(r.exe, self)) if (Bmp b = fileIcon(self, 0)) return makePlain(b.get()); // our own is already a finished tile
    wstring own = customIcon(r.key);
    if (!own.empty() && own != L"@windows") if (IconPtr i = customPicture(own)) return i;
    bool plain = r.style == ICONS_WINDOWS || own == L"@windows";
    if (int art = artFor(r)) if (!plain || art == 214) if (IconPtr i = artTile(art)) return i; // Launchpad has no Windows icon
    IconPtr res;
    auto attempt = [&](Bmp b) { if (!res && b) res = plain ? makePlain(b.get()) : makeTile(b.get(), r.style == ICONS_DARK); };
    if (!r.iconPath.empty()) attempt(fileIcon(r.iconPath, r.iconIdx));
    if (!res && !r.aumid.empty()) attempt(shellImage(L"shell:AppsFolder\\" + r.aumid));
    if (!res && !r.exe.empty()) attempt(shellImage(r.exe));
    if (!res) attempt(fileIcon(r.exe, 0));
    if (!res && !r.exe.empty()) {
        SHFILEINFOW fi{};
        if (SHGetFileInfoW(r.exe.c_str(), 0, &fi, sizeof fi, SHGFI_ICON | SHGFI_LARGEICON) && fi.hIcon) {
            attempt(fromHIcon(fi.hIcon));
            DestroyIcon(fi.hIcon);
        }
    }
    return res;
}

// Icons load on a helper thread so a slow disk never freezes the dock.
static std::mutex sMx;
static std::condition_variable sCv;
static std::deque<IconReq> sQueue;
typedef std::pair<wstring, int> IconKey;     // app and style
static std::map<IconKey, IconPtr> sCache;    // the rest is used on the UI thread only
static std::set<IconKey> sAsked;
static std::map<wstring, IconPtr> sLast;     // most recent icon of each app, shown while another one loads
static std::map<wstring, int> sGen;          // counts changes to an app's own picture, so late results are dropped

void initIcons() {
    std::thread([] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        for (;;) {
            IconReq r;
            {
                std::unique_lock<std::mutex> l(sMx);
                sCv.wait(l, [] { return !sQueue.empty(); });
                r = sQueue.front();
                sQueue.pop_front();
            }
            // Spotlight indexes shortcut names. Resolve only visible shortcuts, so they use the app's dock artwork.
            Pin p;
            IconPtr i;
            if (r.exe.size() > 4 && ieq(r.exe.substr(r.exe.size() - 4), L".lnk") && pinFromFile(r.exe, p))
                i = loadIcon({p.key(), p.aumid, p.exe, p.iconPath, p.iconIdx, r.style});
            else i = loadIcon(r);
            if (r.style == ICONS_MONO) i = toMono(i);
            auto* res = new IconResult{r.key, r.style, r.gen, i};
            if (!PostMessageW(gCtl, WM_ICON_READY, 0, (LPARAM)res)) delete res;
        }
    }).detach();
}
IconPtr findIcon(IconReq r) {
    bool current = r.style < 0;
    if (current) r.style = gP.iconStyle;
    IconKey k{r.key, r.style};
    auto it = sCache.find(k);
    if (it != sCache.end()) return current ? sLast[r.key] = it->second : it->second;
    if (sAsked.insert(k).second) {
        r.gen = sGen[r.key];
        { std::lock_guard<std::mutex> l(sMx); sQueue.push_back(r); }
        sCv.notify_one();
    }
    auto last = sLast.find(r.key);
    return last != sLast.end() ? last->second : genericIcon();
}
void iconArrived(IconResult* r) {
    if (r->gen == sGen[r->key]) sCache[{r->key, r->style}] = r->icon ? r->icon : genericIcon();
    delete r;
}

// ---------- The user's own pictures ----------
wstring dataDir() { return knownFolder(FOLDERID_LocalAppData) + L"\\DockBar"; }
wstring customIcon(const wstring& key) { return regGetStr((L"Icon:" + key).c_str()); }
void setCustomIcon(const wstring& key, const wstring& value) {
    wstring old = customIcon(key), v = value;
    if (!v.empty() && v[0] != L'@') { // keep a copy, so it survives the original being moved
        wstring dir = dataDir() + L"\\Icons", ext = lower(v.substr(min(v.rfind(L'.'), v.size())));
        SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
        SYSTEMTIME t;
        GetLocalTime(&t);
        WCHAR n[64];
        swprintf(n, 64, L"\\%04d%02d%02d-%02d%02d%02d%03d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
        wstring to = dir + n + ext;
        if (!CopyFileW(v.c_str(), to.c_str(), FALSE)) return;
        v = to;
    }
    regSetStr((L"Icon:" + key).c_str(), v);
    if (!old.empty() && old[0] != L'@') DeleteFileW(old.c_str());
    sGen[key]++;
    for (int st = 0; st < 4; st++) { sCache.erase({key, st}); sAsked.erase({key, st}); }
    dockInvalidate();
    settingsRefresh();
}
void pickIcon(const wstring& key) {
    pickFile(PickKind::Icon, key);
}
void pickFile(PickKind kind, const wstring& key) {
    static std::atomic<bool> open{false};
    if (open.exchange(true)) return;
    std::thread([kind, key] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        IFileOpenDialog* d = nullptr;
        auto* res = new FilePick{kind, key, L""};
        if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_IFileOpenDialog, (void**)&d)) && d) {
            bool cursor = kind == PickKind::Cursor;
            COMDLG_FILTERSPEC f = cursor ? COMDLG_FILTERSPEC{L"Windows cursors", L"*.cur;*.ani"}
                                         : COMDLG_FILTERSPEC{L"Pictures", L"*.png;*.ico;*.jpg;*.jpeg;*.bmp;*.gif"};
            d->SetFileTypes(1, &f);
            d->SetTitle(cursor ? L"Choose a Cursor" : L"Choose an Icon");
            IShellItem* it = nullptr;
            PWSTR p = nullptr;
            if (SUCCEEDED(d->Show(nullptr)) && SUCCEEDED(d->GetResult(&it)) && it) {
                if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &p)) && p) res->path = p;
                CoTaskMemFree(p);
                it->Release();
            }
            d->Release();
        }
        CoUninitialize();
        open = false;
        if (!PostMessageW(gCtl, WM_FILE_PICKED, 0, (LPARAM)res)) delete res;
    }).detach();
}
// Bilinear scaling straight into the window's pixels. This runs for every icon on every hover
// frame, and is several times faster than GDI+ on a 4K screen.
void drawIcon(Surface& s, const IconPtr& ic, float x, float y, float size, float alpha, bool pressed) {
    if (!ic || size < 1 || !s.bits) return;
    GdiFlush();
    int lvl = size <= 64 ? 2 : size <= 128 ? 1 : 0, n = N >> lvl;
    const DWORD* src = ic->mip[lvl].data();
    int x0 = max(0, (int)std::floor(x)), x1 = min(s.w, (int)std::ceil(x + size));
    int y0 = max(0, (int)std::floor(y)), y1 = min(s.h, (int)std::ceil(y + size));
    float step = n / size;
    const __m128i zero = _mm_setzero_si128();
    short opacity = (short)(min(max(alpha, 0.f), 1.f) * 256);
    short rgb = pressed ? (short)(opacity * .72f) : opacity;
    const __m128i fade = _mm_set_epi16(0, 0, 0, 0, opacity, rgb, rgb, rgb);
    int ustep = (int)(step * 65536), ustart = (int)(((x0 + .5f - x) * step - .5f) * 65536);
    for (int py = y0; py < y1; py++) {
        float v = (py + .5f - y) * step - .5f;
        if (v < 0 || v >= n - 1) continue; // the outermost ring of every icon is empty
        int iy = (int)v, wy = (int)((v - iy) * 256);
        const DWORD *r0 = src + (size_t)iy * n, *r1 = r0 + n;
        DWORD* out = (DWORD*)s.bits + (size_t)py * s.w;
        const __m128i fy = _mm_set1_epi16((short)wy), gy = _mm_set1_epi16((short)(256 - wy));
        for (int px = x0, u = ustart; px < x1; px++, u += ustep) {
            int iu = u >> 16;
            if (u < 0 || iu >= n - 1) continue;
            if (!((r0[iu] | r0[iu + 1] | r1[iu] | r1[iu + 1]) >> 24)) continue;
            int wx = (u >> 8) & 255;
            __m128i t = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)(r0 + iu)), zero);
            __m128i b = _mm_unpacklo_epi8(_mm_loadl_epi64((const __m128i*)(r1 + iu)), zero);
            __m128i m = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(t, gy), _mm_mullo_epi16(b, fy)), 8);
            m = _mm_srli_epi16(_mm_add_epi16(_mm_mullo_epi16(m, _mm_set1_epi16((short)(256 - wx))),
                                             _mm_mullo_epi16(_mm_srli_si128(m, 8), _mm_set1_epi16((short)wx))), 8);
            m = _mm_srli_epi16(_mm_mullo_epi16(m, fade), 8);
            int a = _mm_extract_epi16(m, 3);
            __m128i d = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)out[px]), zero);
            d = _mm_srli_epi16(_mm_mullo_epi16(d, _mm_set1_epi16((short)(256 - a - (a >> 7)))), 8);
            out[px] = (DWORD)_mm_cvtsi128_si32(_mm_packus_epi16(_mm_add_epi16(m, d), zero));
        }
    }
}
