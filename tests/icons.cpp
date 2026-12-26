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

int wmain() {
    ULONG_PTR token;
    G::GdiplusStartupInput in;
    if (G::GdiplusStartup(&token, &in, nullptr) != G::Ok) return 1;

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
