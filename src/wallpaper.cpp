// The glass look uses a blurred copy of the wallpaper, so it needs no undocumented Windows effects.
#include "common.h"
#include <shobjidl.h>
#include <wincodec.h>

static const GUID CLSID_DesktopWallpaper_ = {0xC2CF3110, 0x460E, 0x4fc1, {0xB9, 0xD0, 0x8A, 0x1C, 0x0C, 0x9C, 0xC4, 0xBD}};
static const GUID IID_IDesktopWallpaper_ = {0xB92B56A9, 0x8B55, 0x4E14, {0x9A, 0x89, 0x01, 0x99, 0xBB, 0xB6, 0xF9, 0x3B}};

struct WallInfo { wstring path; int pos = 4; COLORREF bg = 0; };   // pos: 0 centre 1 tile 2 stretch 3 fit 4 fill 5 span

static WallInfo wallInfo(HMONITOR m) {
    WallInfo wi;
    wi.bg = GetSysColor(COLOR_BACKGROUND);
    RECT mr = monInfo(m).rcMonitor;
    IDesktopWallpaper* dw = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_DesktopWallpaper_, nullptr, CLSCTX_ALL, IID_IDesktopWallpaper_, (void**)&dw)) && dw) {
        DESKTOP_WALLPAPER_POSITION pos;
        if (SUCCEEDED(dw->GetPosition(&pos))) wi.pos = (int)pos;
        COLORREF c;
        if (SUCCEEDED(dw->GetBackgroundColor(&c))) wi.bg = c;
        UINT n = 0;
        dw->GetMonitorDevicePathCount(&n);
        for (UINT i = 0; i < n && wi.path.empty(); i++) {
            LPWSTR id = nullptr, p = nullptr;
            RECT r{};
            if (SUCCEEDED(dw->GetMonitorDevicePathAt(i, &id)) && id) {
                if (dw->GetMonitorRECT(id, &r) == S_OK && EqualRect(&r, &mr) && SUCCEEDED(dw->GetWallpaper(id, &p)) && p) wi.path = p;
                CoTaskMemFree(p);
                CoTaskMemFree(id);
            }
        }
        dw->Release();
    }
    if (!fileExists(wi.path)) {
        WCHAR buf[MAX_PATH] = {};
        SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, buf, 0);
        wi.path = buf;
    }
    return wi;
}

// Decodes with Windows' own codecs and scales to exactly w x h.
struct Decoded { UINT w = 0, h = 0; IWICBitmapSource* src = nullptr; IWICImagingFactory* f = nullptr;
    ~Decoded() { if (src) src->Release(); if (f) f->Release(); } };
static bool decode(const wstring& path, Decoded& d) {
    if (!fileExists(path)) return false;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_IWICImagingFactory, (void**)&d.f))) return false;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* fr = nullptr;
    if (SUCCEEDED(d.f->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec))) {
        if (SUCCEEDED(dec->GetFrame(0, &fr))) { fr->GetSize(&d.w, &d.h); d.src = fr; }
        dec->Release();
    }
    return d.src && d.w && d.h;
}
static bool scaleTo(Decoded& d, int w, int h, vector<DWORD>& out) {
    IWICBitmapScaler* sc = nullptr;
    IWICFormatConverter* cv = nullptr;
    bool ok = false;
    out.assign((size_t)w * h, 0);
    // Convert first: the scaler does not accept every source format.
    if (SUCCEEDED(d.f->CreateFormatConverter(&cv)) &&
        SUCCEEDED(cv->Initialize(d.src, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(d.f->CreateBitmapScaler(&sc)) && SUCCEEDED(sc->Initialize(cv, w, h, WICBitmapInterpolationModeFant)))
        ok = SUCCEEDED(sc->CopyPixels(nullptr, w * 4, (UINT)out.size() * 4, (BYTE*)out.data()));
    if (sc) sc->Release();
    if (cv) cv->Release();
    return ok;
}

Backdrop makeBackdrop(HMONITOR m) {
    const int DIV = 8;
    Backdrop b;
    b.mon = monInfo(m).rcMonitor;
    int mw = b.mon.right - b.mon.left, mh = b.mon.bottom - b.mon.top;
    b.w = max(1, mw / DIV);
    b.h = max(1, mh / DIV);
    WallInfo wi = wallInfo(m);
    DWORD bg = 0xFF000000 | GetRValue(wi.bg) << 16 | GetGValue(wi.bg) << 8 | GetBValue(wi.bg);
    b.px.assign((size_t)b.w * b.h, bg);

    Decoded d;
    if (decode(wi.path, d)) {
        // Work out where the picture lands on this monitor, in real pixels.
        double aw = mw, ah = mh, ox = 0, oy = 0;
        if (wi.pos == 5) {
            aw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
            ah = GetSystemMetrics(SM_CYVIRTUALSCREEN);
            ox = GetSystemMetrics(SM_XVIRTUALSCREEN) - b.mon.left;
            oy = GetSystemMetrics(SM_YVIRTUALSCREEN) - b.mon.top;
        }
        double sx = aw / d.w, sy = ah / d.h, dw, dh;
        if (wi.pos == 2) { dw = aw; dh = ah; }
        else {
            double s = wi.pos == 0 || wi.pos == 1 ? 1 : wi.pos == 3 ? min(sx, sy) : max(sx, sy);
            dw = d.w * s; dh = d.h * s;
        }
        double x0 = wi.pos == 1 ? 0 : ox + (aw - dw) / 2, y0 = wi.pos == 1 ? 0 : oy + (ah - dh) / 2;
        int iw = max(1, (int)(dw / DIV + .5)), ih = max(1, (int)(dh / DIV + .5));
        vector<DWORD> img;
        if (iw < 8192 && ih < 8192 && scaleTo(d, iw, ih, img)) {
            int ix = (int)(x0 / DIV), iy = (int)(y0 / DIV);
            for (int y = 0; y < b.h; y++)
                for (int x = 0; x < b.w; x++) {
                    int u = x - ix, v = y - iy;
                    if (wi.pos == 1) { u %= iw; v %= ih; }
                    if (u >= 0 && v >= 0 && u < iw && v < ih) b.px[(size_t)y * b.w + x] = 0xFF000000 | img[(size_t)v * iw + u];
                }
        }
    }
    boxBlur(b.px, b.w, b.h, max(2, b.h / 40));
    // A little extra colour, as macOS does behind its glass.
    for (DWORD& p : b.px) {
        int c[3] = {(int)(p & 255), (int)(p >> 8 & 255), (int)(p >> 16 & 255)};
        int g = (c[0] + 6 * c[1] + 3 * c[2]) / 10;
        for (int& v : c) v = min(255, max(0, g + (v - g) * 14 / 10));
        p = 0xFF000000 | c[2] << 16 | c[1] << 8 | c[0];
    }
    return b;
}

G::Bitmap* Backdrop::strip(RECT r, DWORD tint, int alpha, float* lum, int step) const {
    int W = max(1L, (r.right - r.left + step - 1) / step), H = max(1L, (r.bottom - r.top + step - 1) / step);
    G::Bitmap* out = new G::Bitmap(W, H, PixelFormat32bppPARGB);
    G::BitmapData bd;
    G::Rect lock(0, 0, W, H);
    if (px.empty() || out->LockBits(&lock, G::ImageLockModeWrite, PixelFormat32bppPARGB, &bd) != G::Ok) return out;
    float fx = (float)w / (mon.right - mon.left), fy = (float)h / (mon.bottom - mon.top);
    double total = 0;
    for (int y = 0; y < H; y++) {
        DWORD* o = (DWORD*)((BYTE*)bd.Scan0 + (ptrdiff_t)y * bd.Stride);
        float v = min(max((r.top - mon.top + (y + .5f) * step) * fy - .5f, 0.f), h - 1.f);
        int y0 = (int)v, y1 = min(y0 + 1, h - 1), wy = (int)((v - y0) * 256);
        for (int x = 0; x < W; x++) {
            float u = min(max((r.left - mon.left + (x + .5f) * step) * fx - .5f, 0.f), w - 1.f);
            int x0 = (int)u, x1 = min(x0 + 1, w - 1), wx = (int)((u - x0) * 256);
            DWORD a = px[(size_t)y0 * w + x0], b = px[(size_t)y0 * w + x1], c = px[(size_t)y1 * w + x0], d = px[(size_t)y1 * w + x1];
            int ch[3];
            for (int k = 0; k < 3; k++) {
                int s = 8 * k;
                int top = (int)(a >> s & 255) * (256 - wx) + (int)(b >> s & 255) * wx;
                int bot = (int)(c >> s & 255) * (256 - wx) + (int)(d >> s & 255) * wx;
                int val = (top * (256 - wy) + bot * wy) >> 16;
                ch[k] = (val * (255 - alpha) + (int)(tint >> s & 255) * alpha) / 255;
            }
            if (lum) total += .114 * ch[0] + .587 * ch[1] + .299 * ch[2];
            o[x] = 0xFF000000 | ch[2] << 16 | ch[1] << 8 | ch[0];
        }
    }
    out->UnlockBits(&bd);
    if (lum) *lum = (float)(total / ((double)W * H) / 255);
    return out;
}

// Changes when the wallpaper does, including slideshows that reuse one file name.
wstring wallpaperSignature() {
    wstring s;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM p) -> BOOL {
        WallInfo wi = wallInfo(m);
        WIN32_FILE_ATTRIBUTE_DATA a{};
        GetFileAttributesExW(wi.path.c_str(), GetFileExInfoStandard, &a);
        *(wstring*)p += wi.path + L"|" + std::to_wstring(a.ftLastWriteTime.dwLowDateTime) + L"|" +
                        std::to_wstring(wi.pos) + L"|" + std::to_wstring(wi.bg) + L"\n";
        return TRUE;
    }, (LPARAM)&s);
    return s;
}
