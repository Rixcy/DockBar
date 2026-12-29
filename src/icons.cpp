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
static const float TILEW = 196, TILE0 = (N - TILEW) / 2; // leave space between neighbouring tiles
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

static G::RectF tileRect() { return G::RectF(TILE0, TILE0, TILEW, TILEW); }
static float unit(float x) { return std::clamp(x, 0.f, 1.f); }

// Average premultiplied samples before the hover renderer interpolates between them.
// GDI+ can otherwise drop entire rows of fine details when halving a bitmap.
static vector<DWORD> halve(const vector<DWORD>& src, int w, int h) {
    int hw = w / 2, hh = h / 2;
    vector<DWORD> out((size_t)hw * hh);
    for (int y = 0; y < hh; y++) for (int x = 0; x < hw; x++) {
        const DWORD* p = &src[(size_t)y * 2 * w + x * 2];
        DWORD& result = out[(size_t)y * hw + x];
        for (int c = 0; c < 32; c += 8) {
            auto channel = [=](int j) { return p[j] >> c & 255; };
            DWORD sum = channel(0) + channel(1) + channel(w) + channel(w + 1);
            result |= (sum + 2) / 4 << c;
        }
    }
    return out;
}
static IconPtr finish(vector<DWORD> master) {
    auto icon = std::make_shared<IconSet>();
    icon->mip[0] = std::move(master);
    for (int i = 1; i < IconSet::levels; i++) icon->mip[i] = halve(icon->mip[i - 1], N >> (i - 1), N >> (i - 1));
    return icon;
}

// The corners ease into straight sides. Bake the coverage, reflected light and
// shadow once so the picture, its edge and the shadow share the same silhouette.
struct TileMask {
    struct Sample { float cover, light; };
    vector<Sample> samples;
    vector<DWORD> shadow;

    TileMask() : samples(N * N), shadow(N * N) {
        const float half = TILEW / 2, radius = half * .62f;
        for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
            float dx = x + .5f - N / 2, dy = y + .5f - N / 2;
            float u = max(0.f, std::abs(dx) - half + radius), v = max(0.f, std::abs(dy) - half + radius);
            float depth = radius - std::pow(std::pow(u, 2.5f) + std::pow(v, 2.5f), .4f);
            float cover = unit(depth + .5f);
            float sheen = .17f + .34f * unit(.15f - (dy + dx * .45f) / half);
            samples[y * N + x] = {cover, sheen * unit((3.3f - depth) / 2.f)};
            if (y + 5 < N) shadow[(y + 5) * N + x] = (DWORD)(92 * cover) << 24;
        }
        boxBlur(shadow, N, N, 6);
    }
};
static DWORD litPixel(DWORD p, float light, float cover, DWORD shadow) {
    float a = (p >> 24) * cover;
    DWORD result = (DWORD)(a + (shadow >> 24) * (1 - a / 255) + .5f) << 24;
    for (int c = 0; c < 24; c += 8) {
        float value = (p >> c & 255) * cover;
        result |= (DWORD)(value + (a - value) * light + .5f) << c;
    }
    return result;
}
static IconPtr finishTile(const vector<DWORD>& art) {
    static const TileMask mask;
    auto out = mask.shadow;
    for (size_t i = 0; i < out.size(); i++) {
        auto [cover, light] = mask.samples[i];
        if (cover) out[i] = litPixel(art[i], light, cover, out[i]);
    }
    return finish(std::move(out));
}
static void fillTile(G::Graphics& g, G::Color top, G::Color bottom) {
    G::LinearGradientBrush b(G::PointF(0, TILE0 - 1), G::PointF(0, TILE0 + TILEW + 1), top, bottom);
    g.FillRectangle(&b, tileRect());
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

static IconPtr pictureTile(G::Bitmap* src, const Box& b) {
    Bmp art = newBmp(N);
    G::RectF d = tileRect();
    d.Inflate(1.5f, 1.5f);
    { auto g = gfx(art.get()); drawPart(*g, src, d, b); }
    return finishTile(pixels(art.get()));
}
// Separate white ink from a flat colour without treating coloured artwork as a mask.
static bool whiteMask(vector<DWORD>& pixels, const float base[3]) {
    float low = min(base[0], min(base[1], base[2]));
    if (low > 160) return false;
    for (DWORD& p : pixels) {
        if ((p >> 24) < 250) { p = 0; continue; } // skip the translucent disc edge
        float value = (float)min(p & 255, min(p >> 8 & 255, p >> 16 & 255));
        float ink = unit((value - low) / (255 - low));
        for (int c = 0; c < 3; c++) {
            float expected = base[c] + (255 - base[c]) * ink;
            if (std::abs((p >> (8 * c) & 255) - expected) > 16) return false;
        }
        p = (DWORD)(ink * 255 + .5f) << 24;
    }
    return true;
}
static float sampleInk(const vector<DWORD>& mask, int w, int h, float x, float y) {
    int ix = (int)std::floor(x), iy = (int)std::floor(y);
    auto at = [&](int u, int v) { return u >= 0 && v >= 0 && u < w && v < h ? (mask[v * w + u] >> 24) / 255.f : 0.f; };
    auto row = [&](int j) { return at(ix, j) * (1 - (x - ix)) + at(ix + 1, j) * (x - ix); };
    return row(iy) * (1 - (y - iy)) + row(iy + 1) * (y - iy);
}

// Only lift a centred, flat white logo. Leave existing gradients and illustrations intact.
static void lightLogo(vector<DWORD>& art, const Rim& rim) {
    const float* base = rim.c[0];
    for (auto& ray : rim.c) for (int c = 0; c < 3; c++)
        if (std::abs(ray[c] - base[c]) > 5) return;

    auto mask = art;
    Box b;
    if (!whiteMask(mask, base) || !bounds(mask, N, N, 100, b)) return;
    int extent = max(b.w(), b.h());
    if (extent < TILEW * .45f || extent > TILEW * .88f ||
        std::abs(b.x0 + b.x1 + 1 - N) > 12 || std::abs(b.y0 + b.y1 + 1 - N) > 12) return;

    if (std::count_if(mask.begin(), mask.end(), [](DWORD p) { return (p >> 24) > 230; }) < 100) return;
    float scale = std::clamp(TILEW * .74f / extent, 1.f, 1.16f);
    if (scale > 1) {
        auto source = [scale](int i) { return (i + .5f - N / 2) / scale + N / 2 - .5f; };
        auto original = mask;
        for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
            float ink = sampleInk(original, N, N, source(x), source(y));
            mask[y * N + x] = (DWORD)(ink * 255 + .5f) << 24;
        }
    }
    auto shadow = mask;
    boxBlur(shadow, N, N, 4);
    for (int y = (int)TILE0; y < TILE0 + TILEW; y++) for (int x = (int)TILE0; x < TILE0 + TILEW; x++) {
        int i = y * N + x;
        float t = (y + .5f - TILE0) / TILEW;
        float ink = (mask[i] >> 24) / 255.f;
        float shade = (shadow[i - 4 * N] >> 24) / 255.f;
        float edge = unit(ink - (mask[i - 2 * N] >> 24) / 255.f);
        float tint = unit((y + .5f - N / 2) / (b.h() * scale) + .5f);
        DWORD p = 0xff000000;
        for (int c = 0; c < 3; c++) {
            float tile = base[c] + (255 - base[c]) * .15f * (1 - t);
            tile *= (1 - .05f * t) * (1 - .18f * shade);
            float logo = 255 - min(180.f, 255 - base[c]) * .38f * tint * tint * (1 - edge);
            p |= (DWORD)(tile * (1 - ink) + logo * ink + .5f) << (8 * c);
        }
        art[i] = p;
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
            if (std::pow(nx, 4.f) + std::pow(ny, 4.f) <= .96f) { inside++; covered += (p >> 24) > 215; }
            int a = p >> 24;
            if (a > 128) { solid++; lum += (.114 * (p & 255) + .587 * (p >> 8 & 255) + .299 * (p >> 16 & 255)) / a; }
        }
    bool square = min(bw, bh) > side * .94, full = square && inside && covered > inside * .965;
    double light = solid ? lum / solid : 0;

    Bmp art = newBmp(N);
    if (square) {
        { auto g = gfx(art.get()); drawPart(*g, src, tileRect(), b); }
        vector<DWORD> a = pixels(art.get());
        Rim rim;
        bool flush = smoothRim(a, rim);
        bool pale = flush && min(rim.c[0][0], min(rim.c[0][1], rim.c[0][2])) > 185;
        if (flush && !(dark && pale)) {
            extendRim(a, rim);
            lightLogo(a, rim);
            return finishTile(a);
        }
        if (full && !pale) return pictureTile(src, b);
    }
    // A free-standing shape gets a contrasting tile behind it.
    {
        auto g = gfx(art.get());
        bool night = dark ? light > .22 : light > .9;
        if (night) fillTile(*g, G::Color(255, 74, 76, 84), G::Color(255, 30, 31, 35));
        else fillTile(*g, G::Color(255, 255, 255, 255), G::Color(255, 236, 237, 241));
        float k = TILEW * .8f / side, dw = bw * k, dh = bh * k;
        drawPart(*g, src, G::RectF(N / 2.f - dw / 2, N / 2.f - dh / 2, dw, dh), b);
    }
    return finishTile(pixels(art.get()));
}

// Keep the original sizing for unframed Windows icons and transparent custom pictures.
static IconPtr makePlain(G::Bitmap* src) {
    int w = src->GetWidth(), h = src->GetHeight();
    vector<DWORD> v = pixels(src);
    Box b;
    if (!bounds(v, w, h, 128, b) && !bounds(v, w, h, 16, b)) return nullptr;
    float k = 210.f / max(b.w(), b.h());
    Bmp out = newBmp(N);
    {
        auto g = gfx(out.get());
        drawPart(*g, src, G::RectF(N / 2.f - (b.x0 + b.w() / 2.f) * k, N / 2.f - (b.y0 + b.h() / 2.f) * k, w * k, h * k), {0, 0, w - 1, h - 1});
    }
    return finish(pixels(out.get()));
}
// A picture the user picked: a full square is cut to the Mac shape, anything else keeps its own.
static IconPtr makeCustom(G::Bitmap* src) {
    int w = src->GetWidth(), h = src->GetHeight();
    vector<DWORD> v = pixels(src);
    size_t solid = 0;
    for (DWORD p : v) solid += p >> 24 > 250;
    if (solid < v.size() * .995) return makePlain(src);
    int n = min(w, h), x = (w - n) / 2, y = (h - n) / 2;
    return pictureTile(src, {x, y, x + n - 1, y + n - 1});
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
    Bmp src = resourceImage(id);
    return src ? pictureTile(src.get(), {0, 0, N - 1, N - 1}) : nullptr;
}
static IconPtr binIcon(bool full) {
    Bmp src = resourceImage(full ? 216 : 215), out = newBmp(N);
    if (!src) return nullptr;
    { auto g = gfx(out.get()); drawPart(*g, src.get(), G::RectF(14, 13, 228, 228), {0, 0, N - 1, N - 1}); }
    return finish(pixels(out.get()));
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
        fillTile(*g, G::Color(255, 250, 250, 252), G::Color(255, 222, 224, 230));
        G::Pen pen(G::Color(255, 150, 156, 168), 9);
        G::GraphicsPath p;
        roundRect(p, G::RectF(76, 84, 104, 88), 14);
        g->DrawPath(&pen, &p);
        g->DrawLine(&pen, 78, 110, 178, 110);
        g.reset();
        return finishTile(pixels(b.get()));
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
// The circle sits towards the upper right, leaving room for its shadow over the app.
static constexpr int badgeX = 138, badgeY = 118, badgeRadius = 102;
static constexpr DWORD badgeRed = 0xfff64137;
static vector<DWORD> redDisc(int radius) {
    vector<DWORD> face(N * N);
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        float dx = x + .5f - badgeX, dy = y + .5f - badgeY - 6;
        if (dx * dx + dy * dy < radius * radius) face[y * N + x] = 0x58000000;
    }
    boxBlur(face, N, N, 8);
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
        float dx = x + .5f - badgeX, dy = y + .5f - badgeY;
        float cover = unit(radius + .5f - std::sqrt(dx * dx + dy * dy));
        DWORD& p = face[y * N + x];
        p = litPixel(badgeRed, 0, cover, p);
    }
    return face;
}
static IconPtr unreadDot() {
    static IconPtr dot = finish(redDisc(60));
    return dot;
}
static const vector<DWORD>& badgeFace() {
    static const auto face = redDisc(badgeRadius);
    return face;
}
IconPtr notificationBadge(unsigned count) {
    if (!count) return nullptr;
    wstring text = count > 99 ? L"99+" : std::to_wstring(count);
    float px = count > 99 ? 78.f : 118.f;
    auto b = fromPixels(badgeFace(), N, N);
    {
        auto g = gfx(b.get());
        g->SetTextRenderingHint(G::TextRenderingHintAntiAlias);
        drawText(*g, text, F_BOLD, px, G::Color::White, G::RectF(badgeX - N / 2, badgeY - N / 2, N, N), G::StringAlignmentCenter);
    }
    return finish(pixels(b.get()));
}

// Redraw a tiny antialiased mark at full size. Its soft pixels record how much of each one the shape covered, so the
// outline runs where a smooth surface through them crosses half cover. Stretching the pixels themselves only blurs them.
static vector<float> traceMark(const vector<DWORD>& mask, int w, int h, float cx, float cy, float scale, int side) {
    auto at = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h ? (mask[y * w + x] >> 24) / 255.f : 0.f; };
    // A thin stroke between two pixels covers neither fully. Lower its outline so it doesn't break up.
    vector<DWORD> level((size_t)w * h);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        float peak = 0;
        for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) peak = max(peak, at(x + i, y + j));
        level[y * w + x] = (DWORD)(peak * 255 + .5f) << 24;
    }
    auto cubic = [](float t, float* k) { // Mitchell-Netravali: smooth curves without ripples beside them
        for (int i = 0; i < 4; i++) {
            float d = std::fabs(t + 1 - i);
            k[i] = d < 1 ? (7 * d * d * d - 12 * d * d + 16 / 3.f) / 6 : (-7 / 3.f * d * d * d + 12 * d * d - 20 * d + 32 / 3.f) / 6;
        }
    };
    int stride = side + 2; // one more on each side, for the slope
    vector<float> field((size_t)stride * stride), cover((size_t)side * side);
    for (int y = 0; y < stride; y++) for (int x = 0; x < stride; x++) {
        float sx = cx + (x - .5f - side / 2.f) / scale, sy = cy + (y - .5f - side / 2.f) / scale;
        int ix = (int)std::floor(sx), iy = (int)std::floor(sy);
        float kx[4], ky[4], ink = 0;
        cubic(sx - ix, kx);
        cubic(sy - iy, ky);
        for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) ink += kx[i] * ky[j] * at(ix + i - 1, iy + j - 1);
        field[y * stride + x] = ink - (.2f + .3f * sampleInk(level, w, h, sx, sy));
    }
    for (int y = 0; y < side; y++) for (int x = 0; x < side; x++) {
        const float* f = &field[(y + 1) * stride + x + 1];
        float slope = std::hypot(f[1] - f[-1], f[stride] - f[-stride]) / 2;
        cover[y * side + x] = unit(*f / max(slope, 1e-4f) + .5f); // the distance to the outline, so every edge is one pixel wide
    }
    return cover;
}

// Windows gives us pixels, not an unread count. Rebuild only round red badges
// and keep the sender's actual white marks, including symbols and multiple digits.
IconPtr dockBadge(const SmallIcon& image) {
    if (!image.bmp) return unreadDot();
    auto v = pixels(image.bmp.get());
    int w = image.bmp->GetWidth(), h = image.bmp->GetHeight();
    Box disc;
    if (!bounds(v, w, h, 127, disc)) return bounds(v, w, h, 0, disc) ? nullptr : unreadDot();
    if (disc.w() < 8 || std::abs(disc.w() - disc.h()) > 1) return nullptr;
    float base[3] = {};
    int reds = 0;
    for (int y = disc.y0; y <= disc.y1; y++) for (int x = disc.x0; x <= disc.x1; x++) {
        float dx = (x - disc.x0 + .5f) * 2 / disc.w() - 1, dy = (y - disc.y0 + .5f) * 2 / disc.h() - 1;
        float d2 = dx * dx + dy * dy;
        DWORD p = v[y * w + x];
        int a = p >> 24, r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
        if ((d2 < .68f && a < 250) || (d2 > 1.2f && a > 127)) return nullptr;
        if (a >= 250 && r >= 180 && r - max(g, b) > 100 && std::abs(g - b) < 55) {
            base[0] += b;
            base[1] += g;
            base[2] += r;
            reds++;
        }
    }
    if (reds < disc.w() * disc.h() / 3) return nullptr;
    for (float& c : base) c /= reds;
    if (!whiteMask(v, base)) return nullptr;
    DWORD peak = *std::max_element(v.begin(), v.end()) >> 24;
    if (peak < 16) return unreadDot();
    Box mark;
    if (peak < 160 || !bounds(v, w, h, 64, mark) || mark.h() < 2) return nullptr;
    // Some apps send a small badge already stretched. Average out its steps before tracing the outline.
    while (mark.h() > 48) {
        v = halve(v, w, h);
        w /= 2;
        h /= 2;
        if (!bounds(v, w, h, 64, mark)) return nullptr;
    }
    // Cache the face and trace the original mark once when the overlay arrives.
    auto out = badgeFace();
    constexpr int side = 2 * badgeRadius;
    float scale = side * min(.42f / mark.h(), .7f / mark.w());
    auto ink = traceMark(v, w, h, (mark.x0 + mark.x1) / 2.f, (mark.y0 + mark.y1) / 2.f, scale, side);
    for (int y = 0; y < side; y++) for (int x = 0; x < side; x++) {
        DWORD& p = out[(badgeY - badgeRadius + y) * N + badgeX - badgeRadius + x];
        if (float cover = ink[y * side + x]) p = litPixel(p, cover, 1, 0);
    }
    return finish(std::move(out));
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
// One axis of the hover scaler: the source pixels behind each output pixel, and their Catmull-Rom weights.
// Bilinear weights blur an icon that is close to the size of its stored copy or larger, and skip pixels when it is much smaller.
struct Taps {
    static constexpr int most = 10; // four source pixels, or twice that when halving; smaller still, the ends are cut
    struct Tap { int from; alignas(4) short w[most]; };
    int count = 0;              // even, so weights are applied in pairs
    vector<Tap> at;

    void fit(int first, int last, float origin, float size, int n) {
        float step = n / size, wide = max(1.f, step * .75f);
        count = min(most, ((int)std::ceil(4 * wide) + 1) & ~1);
        at.resize(max(0, last - first));
        for (int i = first; i < last; i++) {
            Tap& t = at[i - first];
            float centre = (i + .5f - origin) * step - .5f, k[most], sum = 0;
            t.from = (int)std::floor(centre) - count / 2 + 1;
            for (int j = 0; j < count; j++) {
                float d = std::fabs(t.from + j - centre) / wide;
                sum += k[j] = d < 1 ? (1.5f * d - 2.5f) * d * d + 1 : d < 2 ? ((-.5f * d + 2.5f) * d - 4) * d + 2 : 0;
            }
            int left = 1 << 14;
            for (int j = 0; j < count; j++) left -= t.w[j] = (short)std::lround(k[j] / sum * (1 << 14));
            t.w[count / 2 - 1] += (short)left; // flat colours stay exactly as they are
        }
    }
    static __m128i pair(const Tap& t, int j) { int v; memcpy(&v, t.w + j, 4); return _mm_set1_epi32(v); }
};
// Scale straight into the window's pixels, one axis at a time. This runs for every icon on every hover
// frame, and is several times faster than GDI+ on a 4K screen.
void drawIcon(Surface& s, const IconPtr& ic, float x, float y, float size, float alpha, bool pressed) {
    if (!ic || size < 1 || !s.bits) return;
    GdiFlush();
    int lvl = 0;
    while (lvl + 1 < IconSet::levels && size <= (N >> (lvl + 1))) lvl++;
    int n = N >> lvl;
    const DWORD* src = ic->mip[lvl].data();
    int x0 = max(0, (int)std::floor(x)), x1 = min(s.w, (int)std::ceil(x + size));
    int y0 = max(0, (int)std::floor(y)), y1 = min(s.h, (int)std::ceil(y + size));
    if (x0 >= x1 || y0 >= y1) return;
    static Taps across, down;
    across.fit(x0, x1, x, size, n);
    down.fit(y0, y1, y, size, n);
    static const DWORD empty[N] = {};
    const int pad = Taps::most + 1; // reads beside the picture find transparent pixels
    alignas(16) short line[(N + 2 * pad) * 4] = {};
    const __m128i zero = _mm_setzero_si128(), half1 = _mm_set1_epi32(1 << 7), half2 = _mm_set1_epi32(1 << 19);
    short opacity = (short)(min(max(alpha, 0.f), 1.f) * 256);
    short rgb = pressed ? (short)(opacity * .72f) : opacity;
    const __m128i fade = _mm_set_epi16(0, 0, 0, 0, opacity, rgb, rgb, rgb);
    for (int py = y0; py < y1; py++) {
        const auto& v = down.at[py - y0];
        auto row = [&](int j) { int r = v.from + j; return r < 0 || r >= n ? empty : src + (size_t)r * n; };
        for (int i = 0; i < n; i += 4) {
            __m128i sum[4] = {half1, half1, half1, half1};
            for (int j = 0; j < down.count; j += 2) {
                __m128i a = _mm_loadu_si128((const __m128i*)(row(j) + i)), b = _mm_loadu_si128((const __m128i*)(row(j + 1) + i));
                __m128i lo = _mm_unpacklo_epi8(a, b), hi = _mm_unpackhi_epi8(a, b), w = Taps::pair(v, j);
                sum[0] = _mm_add_epi32(sum[0], _mm_madd_epi16(_mm_unpacklo_epi8(lo, zero), w));
                sum[1] = _mm_add_epi32(sum[1], _mm_madd_epi16(_mm_unpackhi_epi8(lo, zero), w));
                sum[2] = _mm_add_epi32(sum[2], _mm_madd_epi16(_mm_unpacklo_epi8(hi, zero), w));
                sum[3] = _mm_add_epi32(sum[3], _mm_madd_epi16(_mm_unpackhi_epi8(hi, zero), w));
            }
            for (int k = 0; k < 4; k += 2) // six extra bits, with room for the filter's overshoot
                _mm_storeu_si128((__m128i*)(line + (pad + i + k) * 4),
                                 _mm_packs_epi32(_mm_srai_epi32(sum[k], 8), _mm_srai_epi32(sum[k + 1], 8)));
        }
        DWORD* out = (DWORD*)s.bits + (size_t)py * s.w;
        for (int px = x0; px < x1; px++) {
            const auto& u = across.at[px - x0];
            const short* p = line + (pad + min(max(u.from, -pad), n)) * 4;
            __m128i sum = half2;
            for (int j = 0; j < across.count; j += 2) {
                __m128i two = _mm_loadu_si128((const __m128i*)(p + j * 4));
                sum = _mm_add_epi32(sum, _mm_madd_epi16(_mm_unpacklo_epi16(two, _mm_srli_si128(two, 8)), Taps::pair(u, j)));
            }
            __m128i m = _mm_max_epi16(_mm_packs_epi32(_mm_srai_epi32(sum, 20), zero), zero);
            m = _mm_min_epi16(m, _mm_set1_epi16(255));
            m = _mm_min_epi16(m, _mm_shufflelo_epi16(m, 0xFF)); // stay premultiplied where the filter overshoots
            m = _mm_srli_epi16(_mm_mullo_epi16(m, fade), 8);
            int a = _mm_extract_epi16(m, 3);
            if (!a) continue;
            __m128i d = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)out[px]), zero);
            d = _mm_srli_epi16(_mm_mullo_epi16(d, _mm_set1_epi16((short)(256 - a - (a >> 7)))), 8);
            out[px] = (DWORD)_mm_cvtsi128_si32(_mm_packus_epi16(_mm_add_epi16(m, d), zero));
        }
    }
}
