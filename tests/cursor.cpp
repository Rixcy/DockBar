// Run with MinGW after build.sh. Keep the real cursor handles, isolate desktop and registry writes.
#define OEMRESOURCE
#include "../src/common.h"
#include <cstdio>
#include <cstdlib>

HINSTANCE gInst;
HWND gCtl;
std::atomic<bool> gOn{true};
void settingsRefresh() {}
SmallIcon smallIcon(HICON, bool) { return {}; }
static std::map<wstring, DWORD> settings;
static wstring testDir;
wstring dataDir() { return testDir; }
static int refreshes;
void settingsRefresh() { ++refreshes; }
static bool picked;
void pickFile(PickKind kind, const wstring&) { picked = kind == PickKind::Cursor; }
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
    if (settings[L"CursorActive"] == 4) {
        CHECK(info.xHotspot == 3 && info.yHotspot == 7);
        DeleteObject(info.hbmColor);
        DeleteObject(info.hbmMask);
        DestroyCursor(cursor);
        ++replacements;
        return !rejectSwap;
    }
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
    auto items = cursorOptions();
    CHECK(items.at(selected).text == cursorName());
    CHECK(items.size() == (settings[L"CursorFile"] ? 6 : 5));
    CHECK(items.back().text == L"Choose Cursor\u2026");
    if (items.size() == 6) CHECK(items[4].checked == (selected == 4));
    for (int i = 0; i < 4; ++i) {
        CHECK(items[i].checked == (i == selected));
        CHECK(bool(items[i].preview) == (i != 0));
    }
    return items;
}

static void testImport() {
    wchar_t temp[MAX_PATH], dir[MAX_PATH];
    CHECK(GetTempPathW(MAX_PATH, temp) && GetTempFileNameW(temp, L"cur", 0, dir));
    CHECK(DeleteFileW(dir) && CreateDirectoryW(dir, nullptr));
    testDir = dir;
    menu(0).back().fn();
    CHECK(picked);
    wstring source = testDir + L"\\Test Cursor.CUR";
    FILE* f = _wfopen(source.c_str(), L"wb");
    CHECK(f);
    WORD header[] = {0, 2, 1, 0x2020, 0, 3, 7, 40 + 4096 + 128, 0, 22, 0};
    BITMAPINFOHEADER bitmap{40, 32, 64, 1, 32, BI_RGB};
    DWORD pixels[1024 + 32]{};
    std::fill_n(pixels, 1024, 0xff00ff00u);
    CHECK(fwrite(header, sizeof header, 1, f) && fwrite(&bitmap, sizeof bitmap, 1, f));
    CHECK(fwrite(pixels, sizeof pixels, 1, f) && !fclose(f));
    int previousRefreshes = refreshes;
    importCursor(source);
    CHECK(refreshes == previousRefreshes + 1);
    CHECK(preference() == custom && fileExists(savedCursor()) && DeleteFileW(source.c_str()));
    int count = replacements;
    CHECK(cursorRestore());
    cursorStart();
    CHECK(replacements == count + 1);
    menu(4);
    resetCursor();
    CHECK(!preference() && refreshes == previousRefreshes + 2);
    menu(0)[4].fn();
    CHECK(replacements == count + 2);
    f = _wfopen(source.c_str(), L"wb");
    CHECK(f && fputs("invalid", f) >= 0 && !fclose(f));
    int before = warnings;
    importCursor(source);
    CHECK(warnings == before + 1 && preference() == custom && replacements == count + 2);
    CHECK(cursorRestore());
    cursorStart();
    CHECK(replacements == count + 3);
    CHECK(DeleteFileW(source.c_str()) && DeleteFileW(savedCursor().c_str()));
    cursorStart();
    CHECK(!settings[L"CursorActive"]);
    CHECK(RemoveDirectoryW(cursorFolder().c_str()) && RemoveDirectoryW(dir));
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
    // Choices made in Settings while DockBar is off wait until it is on.
    int applied = replacements;
    gOn = false;
    menu(0)[2].fn();
    CHECK(menu(2).size() && preference() == 2 && replacements == applied && !settings[L"CursorActive"]);
    gOn = true;
    cursorStart();
    CHECK(replacements == applied + 1 && menu(2).size());
    menu(2)[0].fn();
    testImport();
    G::GdiplusShutdown(token);
    std::puts("Passed cursor artwork, hotspots, choices, restart, recovery and failure paths");
}
