// Exercise the shell bitmap conversion and tile renderer off screen.
#include "../src/icons.cpp"
#include <cstdio>

HINSTANCE gInst;
HWND gCtl;
Prefs gP;
void dockInvalidate() {}
void settingsRefresh() {}

static Bmp shellBitmap(const vector<DWORD>& image) {
    Surface s;
    s.ensure(N, N);
    memcpy(s.bits, image.data(), image.size() * sizeof(DWORD));
    SelectObject(s.dc, s.old);
    return fromHBitmap(s.bmp);
}

static bool checkTiles() {
    // The same two colours can be an app logo or the user's chosen photo.
    const DWORD blue = 0xff5865f2;
    vector<DWORD> image(N * N, blue);
    for (int y = 72; y < 184; y++) for (int x = 48; x < 208; x++) image[y * N + x] = 0xffffffff;
    auto src = fromPixels(image, N, N);
    auto tile = makeTile(src.get(), false), plain = makePlain(src.get()), photo = makeCustom(src.get());
    if (!tile || !plain || !photo) return false;
    auto at = [](const IconPtr& i, int x, int y) { return i->mip[0][y * N + x]; };
    auto red = [&](int x, int y) { return (int)(at(tile, x, y) >> 16 & 255); };
    if (red(128, 50) <= red(128, 204) + 12 || red(128, 95) <= red(128, 165) + 15 ||
        red(60, 128) < 200 || red(42, 128) > 150) {
        puts("FAIL: flat artwork should have a prominent white mark and softer light below");
        return false;
    }
    if (at(plain, 128, 50) != blue || at(photo, 128, 50) != blue || at(photo, 128, 155) != 0xffffffff) {
        puts("FAIL: Windows icons and custom pictures should keep their original colours");
        return false;
    }
    // A coloured detail in the logo must survive even if the rim is uniform.
    for (int y = 110; y < 146; y++) for (int x = 110; x < 146; x++) image[y * N + x] = 0xff32ca79;
    src = fromPixels(image, N, N);
    auto colour = makeTile(src.get(), true);
    if (!colour || at(colour, 128, 128) != 0xff32ca79 || at(colour, 128, 50) != blue) {
        puts("FAIL: multicolour artwork should keep the original mark and background");
        return false;
    }
    auto mono = toMono(tile);
    for (auto& mip : mono->mip) for (DWORD p : mip) {
        if ((p & 255) != (p >> 8 & 255) || (p & 255) != (p >> 16 & 255) || (p & 255) > (p >> 24)) {
            puts("FAIL: monochrome tiles should stay grey and premultiplied at every size");
            return false;
        }
    }
    puts("Flat logos lit, custom and multicolour art preserved, monochrome edges clean");
    return true;
}

int wmain() {
    ULONG_PTR token;
    G::GdiplusStartupInput in;
    if (G::GdiplusStartup(&token, &in, nullptr) != G::Ok) return 1;

    if (!checkTiles()) return 1;

    // A small icon with a soft edge, surrounded by the translucent frame Windows
    // adds when the program has no high-resolution image.
    vector<DWORD> icon(N * N), frame(N * N);
    const DWORD edge[] = {0x26000000, 0x26000000, 0x4D4D4D4D, 0x33333333, 0x1A1A1A1A};
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++) {
            int d = min(min(x, N - 1 - x), min(y, N - 1 - y));
            if (d < 5) frame[y * N + x] = edge[d];
            if (d >= 104) icon[y * N + x] = d == 104 ? 0x40103010 : 0xFF408030;
        }
    auto framed = icon;
    for (size_t i = 0; i < icon.size(); i++) framed[i] |= frame[i];
    auto src = shellBitmap(framed);
    if (!src || pixels(src.get()) != icon) {
        puts("FAIL: the shell frame should disappear without losing the soft edge");
        return 1;
    }
    for (bool dark : {false, true}) {
        auto tile = makeTile(src.get(), dark);
        int width = 0;
        if (tile) for (int x = 0; x < N; x++) {
            DWORD p = tile->mip[0][N / 2 * N + x];
            if ((p >> 8 & 255) > (p & 255) + 30) width++;
        }
        if (width < TILEW * .65f) {
            printf("FAIL: green artwork spans only %d pixels of the tile\n", width);
            return 1;
        }
    }
    auto decorated = icon;
    decorated[N / 2] = 0x40400000;
    auto badge = shellBitmap(decorated);
    if (!badge || pixels(badge.get()) != decorated) {
        puts("FAIL: an isolated detail is not a frame");
        return 1;
    }
    // An intentional translucent background extends from the drawing to the edge.
    for (DWORD& p : framed) if (!p) p = 0x40201000;
    auto full = shellBitmap(framed);
    if (!full || pixels(full.get()) != framed) {
        puts("FAIL: a full-size translucent icon should keep its background");
        return 1;
    }
    puts("Shell frame removed, soft edges and translucent background preserved");
    return 0;
}
