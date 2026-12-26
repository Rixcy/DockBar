#include "common.h"
#include <shellscalingapi.h>
#include <cmath>

// ---------- Surface ----------
void Surface::release() {
    gb.reset();
    if (dc) { SelectObject(dc, old); DeleteObject(bmp); DeleteDC(dc); }
    dc = nullptr; bmp = nullptr; bits = nullptr; w = h = 0;
}
void Surface::ensure(int nw, int nh) {
    nw = max(nw, 1); nh = max(nh, 1);
    if (dc && nw == w && nh == h) return;
    release();
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = nw;
    bi.bmiHeader.biHeight = -nh;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    dc = CreateCompatibleDC(nullptr);
    bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, (void**)&bits, nullptr, 0);
    if (!bmp) { DeleteDC(dc); dc = nullptr; bits = nullptr; return; }
    old = (HBITMAP)SelectObject(dc, bmp);
    w = nw; h = nh;
    gb.reset(new G::Bitmap(w, h, w * 4, PixelFormat32bppPARGB, bits));
}
void Surface::clear() { if (bits) memset(bits, 0, (size_t)w * h * 4); }
std::unique_ptr<G::Graphics> Surface::gfx() {
    std::unique_ptr<G::Graphics> g(new G::Graphics(gb.get()));
    g->SetSmoothingMode(G::SmoothingModeAntiAlias);
    g->SetPixelOffsetMode(G::PixelOffsetModeHalf);
    g->SetTextRenderingHint(G::TextRenderingHintAntiAlias);
    return g;
}
void Surface::present(HWND hwnd, int x, int y) {
    if (!dc) return;
    GdiFlush();
    POINT dst{x, y}, src{0, 0};
    SIZE sz{w, h};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    HDC screen = GetDC(nullptr);
    UpdateLayeredWindow(hwnd, screen, &dst, &sz, dc, &src, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
}

// ---------- Fonts: Inter is embedded; other scripts use Segoe UI, which has font fallback ----------
static G::PrivateFontCollection* sFonts;
static std::unique_ptr<G::FontFamily> sInter[2], sSegoe;

static void addFont(int id) {
    HRSRC r = FindResourceW(gInst, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (r) sFonts->AddMemoryFont(LockResource(LoadResource(gInst, r)), SizeofResource(gInst, r));
}
void initFonts() {
    sFonts = new G::PrivateFontCollection;
    addFont(101);
    addFont(102);
    // Families are looked up by content, because names vary between GDI+ versions.
    int n = sFonts->GetFamilyCount(), got = 0;
    vector<G::FontFamily> fam(max(n, 1));
    sFonts->GetFamilies(n, fam.data(), &got);
    for (int i = 0; i < got; i++) {
        WCHAR name[LF_FACESIZE] = {};
        fam[i].GetFamilyName(name);
        int slot = wcsstr(name, L"Medium") ? F_TEXT : F_BOLD;
        sInter[slot].reset(fam[i].Clone());
    }
    sSegoe.reset(new G::FontFamily(L"Segoe UI"));
    if (sSegoe->GetLastStatus() != G::Ok) sSegoe.reset(G::FontFamily::GenericSansSerif()->Clone());
}
static std::unique_ptr<G::Font> makeFont(const wstring& s, FontKind k, float px) {
    bool plain = true;
    for (wchar_t c : s)
        if (c >= 0x0530 && !(c >= 0x2010 && c <= 0x2027)) { plain = false; break; }
    G::FontFamily* f = plain && sInter[k] ? sInter[k].get() : sSegoe.get();
    int style = k == F_BOLD ? G::FontStyleBold : G::FontStyleRegular;
    if (!f->IsStyleAvailable(style)) style = style ? G::FontStyleRegular : G::FontStyleBold;
    return std::unique_ptr<G::Font>(new G::Font(f, px, style, G::UnitPixel));
}
void drawText(G::Graphics& g, const wstring& s, FontKind k, float px, G::Color c, G::RectF r, G::StringAlignment ha) {
    auto f = makeFont(s, k, px);
    G::StringFormat sf(G::StringFormat::GenericTypographic());
    sf.SetFormatFlags(G::StringFormatFlagsNoWrap);
    sf.SetTrimming(G::StringTrimmingEllipsisCharacter);
    sf.SetAlignment(ha);
    sf.SetLineAlignment(G::StringAlignmentCenter);
    G::SolidBrush b(c);
    g.DrawString(s.c_str(), (int)s.size(), f.get(), r, &sf, &b);
}
float textWidth(const wstring& s, FontKind k, float px) {
    static G::Bitmap bmp(1, 1, PixelFormat32bppPARGB);
    static G::Graphics g(&bmp);
    g.SetTextRenderingHint(G::TextRenderingHintAntiAlias);
    auto f = makeFont(s, k, px);
    G::StringFormat sf(G::StringFormat::GenericTypographic());
    sf.SetFormatFlags(G::StringFormatFlagsNoWrap | G::StringFormatFlagsMeasureTrailingSpaces);
    G::RectF box;
    g.MeasureString(s.c_str(), (int)s.size(), f.get(), G::PointF(0, 0), &sf, &box);
    return std::ceil(box.Width) + 1;
}
float capMiddle(FontKind k, float px, int h) {
    // GDI+ moves text to whole pixels, so font metrics can be over a pixel out. Draw an H, which is symmetrical, and find its middle.
    Surface t;
    t.ensure((int)std::ceil(px * 2), h);
    if (!t.bits) return h / 2.f;
    t.clear();
    auto g = t.gfx();
    drawText(*g, L"H", k, px, G::Color(255, 255, 255, 255), G::RectF(0, 0, (float)t.w, (float)h));
    g.reset();
    float sum = 0, at = 0;
    for (int i = 0; i < t.w * h; i++) { float a = (float)(t.bits[i * 4 + 3]); sum += a; at += a * (i / t.w + .5f); }
    return sum > 0 ? at / sum : h / 2.f;
}
void roundRect(G::GraphicsPath& p, G::RectF r, float rad) {
    float d = min(rad * 2, min(r.Width, r.Height));
    if (d <= 0.01f) { p.AddRectangle(r); return; }
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.GetRight() - d, r.Y, d, d, 270, 90);
    p.AddArc(r.GetRight() - d, r.GetBottom() - d, d, d, 0, 90);
    p.AddArc(r.X, r.GetBottom() - d, d, d, 90, 90);
    p.CloseFigure();
}

static void blurLine(const DWORD* src, DWORD* dst, int n, int stride, int r) {
    int sum[4] = {}, win = 2 * r + 1;
    auto at = [&](int i) { return src[(size_t)min(max(i, 0), n - 1) * stride]; };
    for (int i = -r; i <= r; i++) { DWORD p = at(i); for (int c = 0; c < 4; c++) sum[c] += (p >> (8 * c)) & 255; }
    for (int i = 0; i < n; i++) {
        DWORD o = 0;
        for (int c = 0; c < 4; c++) o |= (DWORD)(sum[c] / win) << (8 * c);
        dst[(size_t)i * stride] = o;
        DWORD a = at(i + r + 1), b = at(i - r);
        for (int c = 0; c < 4; c++) sum[c] += (int)((a >> (8 * c)) & 255) - (int)((b >> (8 * c)) & 255);
    }
}
void boxBlur(vector<DWORD>& px, int w, int h, int r, int passes) {
    vector<DWORD> tmp(px.size());
    for (int k = 0; k < passes; k++) {
        for (int y = 0; y < h; y++) blurLine(&px[(size_t)y * w], &tmp[(size_t)y * w], w, 1, r);
        for (int x = 0; x < w; x++) blurLine(&tmp[x], &px[x], h, w, r);
    }
}

// ---------- System helpers ----------
float dpiScale(HMONITOR m) {
    UINT x = 96, y = 96;
    if (FAILED(GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &x, &y))) x = 96;
    return x / 96.0f;
}
MONITORINFO monInfo(HMONITOR m) {
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    GetMonitorInfoW(m, &mi);
    return mi;
}
HMONITOR primaryMonitor() { return MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY); }

bool ieq(const wstring& a, const wstring& b) {
    return a.size() == b.size() && CompareStringOrdinal(a.c_str(), (int)a.size(), b.c_str(), (int)b.size(), TRUE) == CSTR_EQUAL;
}
wstring lower(wstring s) { if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size()); return s; }
wstring fileName(const wstring& p) { size_t i = p.find_last_of(L"\\/"); return i == wstring::npos ? p : p.substr(i + 1); }
wstring dirName(const wstring& p) { size_t i = p.find_last_of(L"\\/"); return i == wstring::npos ? L"" : p.substr(0, i); }
wstring stem(const wstring& p) { wstring f = fileName(p); size_t i = f.rfind(L'.'); return i == wstring::npos ? f : f.substr(0, i); }
bool fileExists(const wstring& p) {
    DWORD a = p.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}
wstring knownFolder(REFKNOWNFOLDERID id, DWORD flags) {
    PWSTR p = nullptr;
    wstring r;
    if (SUCCEEDED(SHGetKnownFolderPath(id, flags, nullptr, &p))) r = p;
    CoTaskMemFree(p);
    return r;
}
bool darkTheme() {
    DWORD v = 1, n = sizeof v;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &n);
    return v == 0;
}

static const wchar_t* KEY = L"Software\\DockBar";
wstring regGetStr(const wchar_t* name, const wstring& def) {
    DWORD n = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, KEY, name, RRF_RT_REG_SZ, nullptr, nullptr, &n)) return def;
    wstring s(n / 2 + 1, 0);
    n = (DWORD)s.size() * 2;
    if (RegGetValueW(HKEY_CURRENT_USER, KEY, name, RRF_RT_REG_SZ, nullptr, &s[0], &n)) return def;
    s.resize(wcslen(s.c_str()));
    return s;
}
void regSetStr(const wchar_t* name, const wstring& v) {
    RegSetKeyValueW(HKEY_CURRENT_USER, KEY, name, REG_SZ, v.c_str(), (DWORD)(v.size() + 1) * 2);
}
DWORD regGet(const wchar_t* name, DWORD def) {
    DWORD v = def, n = sizeof v;
    if (RegGetValueW(HKEY_CURRENT_USER, KEY, name, RRF_RT_REG_DWORD, nullptr, &v, &n)) return def;
    return v;
}
bool regSet(const wchar_t* name, DWORD v) {
    return RegSetKeyValueW(HKEY_CURRENT_USER, KEY, name, REG_DWORD, &v, sizeof v) == ERROR_SUCCESS;
}

void openUri(const wchar_t* uri, const wchar_t* args) { ShellExecuteW(nullptr, nullptr, uri, args, nullptr, SW_SHOWNORMAL); }

void sendKeyEvents(const vector<KeyEvent>& keys) {
    vector<INPUT> in;
    for (auto& k : keys) {
        INPUT i{};
        i.type = INPUT_KEYBOARD;
        i.ki.wVk = k.vk;
        i.ki.wScan = (WORD)MapVirtualKeyW(k.vk, MAPVK_VK_TO_VSC);
        bool ext = k.vk == VK_LWIN || k.vk == VK_RMENU || (k.vk >= VK_PRIOR && k.vk <= VK_DOWN) || k.vk == VK_DELETE;
        i.ki.dwFlags = (k.up ? KEYEVENTF_KEYUP : 0) | (ext ? KEYEVENTF_EXTENDEDKEY : 0);
        i.ki.dwExtraInfo = OUR_KEYS;
        in.push_back(i);
    }
    SendInput((UINT)in.size(), in.data(), sizeof(INPUT));
}
void sendKeys(const vector<WORD>& keys) {
    vector<KeyEvent> e;
    for (WORD k : keys) e.push_back({k, false});
    for (auto k = keys.rbegin(); k != keys.rend(); ++k) e.push_back({*k, true});
    sendKeyEvents(e);
}
double nowSec() {
    static LARGE_INTEGER f{};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / f.QuadPart;
}
HWND makeOverlay(const wchar_t* cls, WNDPROC proc, void* self) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = proc;
    wc.hInstance = gInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = cls;
    RegisterClassExW(&wc); // fails harmlessly when already registered
    // NOACTIVATE keeps the user's app focused; TOOLWINDOW keeps us out of Alt+Tab and on every desktop.
    HWND h = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls, APP_NAME,
                             WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, gInst, self);
    SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)self);
    BOOL on = TRUE;
    DwmSetWindowAttribute(h, DWMWA_EXCLUDED_FROM_PEEK, &on, sizeof on); // stay visible while a preview shows its window
    return h;
}
