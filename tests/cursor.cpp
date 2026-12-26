// Run with MinGW after build.sh. Keep the real cursor handles, isolate desktop and registry writes.
#define OEMRESOURCE
#include "../src/common.h"
#include <cstdio>
#include <cstdlib>

HINSTANCE gInst;
HWND gCtl;
static std::map<wstring, DWORD> settings;
static int replacements, reloads, warnings, lastSize;
static bool rejectSwap, rejectRestore, rejectMarker;

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #expr); std::exit(1); } } while (0)

static DWORD readSetting(const wchar_t* name, DWORD fallback) {
    auto it = settings.find(name);
    return it == settings.end() ? fallback : it->second;
}
static bool writeSetting(const wchar_t* name, DWORD value) {
    if (rejectMarker && !wcscmp(name, L"CursorActive")) return false;
    settings[name] = value;
    return true;
}
static BOOL replaceArrow(HCURSOR cursor, DWORD role) {
    CHECK(role == OCR_NORMAL && settings[L"CursorActive"]);
    ICONINFO info{};
    BITMAP bitmap{};
    CHECK(GetIconInfo(cursor, &info) && !info.fIcon);
    CHECK(GetObjectW(info.hbmColor, sizeof bitmap, &bitmap));
    CHECK(bitmap.bmBitsPixel == 32 && bitmap.bmWidth == bitmap.bmHeight);
    lastSize = bitmap.bmWidth;
    CHECK(info.xHotspot == info.yHotspot && info.xHotspot == (DWORD)MulDiv(lastSize, 2, 32));
    Surface frame;
    frame.ensure(lastSize, lastSize);
    frame.clear();
    CHECK(DrawIconEx(frame.dc, 0, 0, cursor, lastSize, lastSize, 0, nullptr, DI_NORMAL));
    GdiFlush();
    auto pixels = (DWORD*)frame.bits;
    CHECK(pixels[info.yHotspot * lastSize + info.xHotspot] >> 24);
    CHECK(!pixels[lastSize * lastSize - 1]);
    CHECK(std::count(pixels, pixels + lastSize * lastSize, 0xff000000u) > 30);
    CHECK(std::count(pixels, pixels + lastSize * lastSize, 0xffffffffu) > 5);
    DeleteObject(info.hbmColor);
    DeleteObject(info.hbmMask);
    DestroyCursor(cursor);
    ++replacements;
    return !rejectSwap;
}
static BOOL reloadScheme(UINT action, UINT param, void* data, UINT flags) {
    CHECK(action == SPI_SETCURSORS && !param && !data && !flags);
    ++reloads;
    return !rejectRestore;
}

#define regGet readSetting
#define regSet writeSetting
#define SetSystemCursor replaceArrow
#define SystemParametersInfoW reloadScheme
#define MessageBoxW(...) (++warnings)
#include "../src/cursor.cpp"

static vector<MenuItem> menu(int selected) {
    vector<MenuItem> items;
    addCursorOptions(items);
    CHECK(items.size() == 4);
    for (int i = 0; i < 4; ++i) {
        CHECK(items[i].checked == (i == selected));
        CHECK(bool(items[i].preview) == (i != 0));
    }
    return items;
}

int main() {
    G::GdiplusStartupInput input;
    ULONG_PTR token;
    CHECK(G::GdiplusStartup(&token, &input, nullptr) == G::Ok);
    cursorStart();
    CHECK(cursorRestore() && !replacements && !reloads);
    int previousSize = 0;
    for (int i = 1; i <= 3; ++i) {
        menu(i - 1)[i].fn();
        CHECK(lastSize > previousSize && preference() == (DWORD)i);
        previousSize = lastSize;
    }
    CHECK(replacements == 3 && !reloads && !warnings);
    CHECK(cursorRestore() && cursorRestore() && reloads == 1);
    cursorStart();
    CHECK(replacements == 4 && lastSize == previousSize);
    rejectSwap = true;
    menu(3)[1].fn();
    CHECK(preference() == 3 && warnings == 1);
    rejectSwap = false;
    rejectRestore = true;
    menu(3)[0].fn();
    CHECK(preference() == 3 && warnings == 2);
    rejectRestore = false;
    menu(3)[0].fn();
    CHECK(!preference() && reloads == 3);
    rejectMarker = true;
    menu(0)[2].fn();
    CHECK(replacements == 5 && warnings == 3 && !preference());
    rejectMarker = false;
    settings[L"CursorStyle"] = 999;
    settings[L"CursorActive"] = 2;
    cursorStart();
    CHECK(reloads == 4 && !preference() && !settings[L"CursorActive"]);
    G::GdiplusShutdown(token);
    std::puts("Passed cursor artwork, hotspots, choices, restart, recovery and failure paths");
}
