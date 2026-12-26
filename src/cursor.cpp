#define OEMRESOURCE
#include "common.h"

// The tip is the click point. Use the same outline for the menu samples and the system arrow.
static bool drawArrow(G::Graphics& g, float x, float y, float scale, bool white = false) {
    G::PointF points[] = {{0, 0}, {0, 19}, {5, 14.3f}, {9, 23.5f}, {13, 21.8f}, {9, 12.8f}, {16, 12.8f}};
    for (auto& p : points) {
        p.X = x + p.X * scale;
        p.Y = y + p.Y * scale;
    }
    G::Pen edge(white ? G::Color::Black : G::Color::White, 2.6f * scale);
    edge.SetLineJoin(G::LineJoinRound);
    G::SolidBrush fill(white ? G::Color::White : G::Color::Black);
    return g.DrawPolygon(&edge, points, ARRAYSIZE(points)) == G::Ok &&
           g.FillPolygon(&fill, points, ARRAYSIZE(points)) == G::Ok;
}

static HCURSOR makeArrow(int side) {
    Surface image;
    image.ensure(side, side);
    if (!image.bits) return nullptr;
    image.clear();
    float scale = side / 32.f;
    DWORD tip = (DWORD)(2 * scale + .5f);
    if (!drawArrow(*image.gfx(), tip + .5f, tip + .5f, scale)) return nullptr;

    HBITMAP mask = CreateBitmap(side, side, 1, 1, nullptr);
    if (!mask) return nullptr;
    // CreateIconIndirect copies the bitmaps and needs both deselected.
    SelectObject(image.dc, image.old);
    ICONINFO info{FALSE, tip, tip, mask, image.bmp};
    HCURSOR cursor = CreateIconIndirect(&info);
    DeleteObject(mask);
    return cursor;
}

static const struct {
    const wchar_t* label;
    int side;
} styles[] = {
    {L"Windows Cursor", 0},
    {L"Mac Cursor", 32},
    {L"Large Mac Cursor", 44},
    {L"Extra Large Mac Cursor", 56}
};

static constexpr DWORD custom = ARRAYSIZE(styles);

static const wchar_t* customName = L"Custom Cursor";

static wstring cursorFolder() { return dataDir() + L"\\Icons"; }

static wstring savedCursor() {
    switch (regGet(L"CursorFile", 0)) {
    case 1: return cursorFolder() + L"\\Custom.cur";
    case 2: return cursorFolder() + L"\\Custom.ani";
    default: return {};
    }
}

static DWORD preference() {
    DWORD style = regGet(L"CursorStyle", 0);
    return style <= custom ? style : 0;
}

static DWORD selectedCursor() {
    return gOn ? regGet(L"CursorActive", 0) : preference();
}

const wchar_t* cursorName() {
    DWORD active = selectedCursor();
    if (active == custom) return customName;
    return styles[active < custom ? active : 0].label;
}

// Only reload the user's saved scheme if DockBar took over the arrow.
bool cursorRestore() {
    if (!regGet(L"CursorActive", 0)) return true;
    if (!SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0)) return false;
    return regSet(L"CursorActive", 0);
}

static bool installArrow(DWORD style, HCURSOR arrow) {
    if (!arrow) return false;
    // Leave the watchdog a recovery marker before Windows takes ownership of the handle.
    DWORD previous = regGet(L"CursorActive", 0);
    if (!regSet(L"CursorActive", style)) {
        DestroyCursor(arrow);
        return false;
    }
    if (SetSystemCursor(arrow, OCR_NORMAL)) return true;
    regSet(L"CursorActive", previous);
    return false;
}

static bool apply(DWORD style) {
    if (!style) return cursorRestore();
    if (style == custom) {
        wstring path = savedCursor();
        return !path.empty() && installArrow(style, LoadCursorFromFileW(path.c_str()));
    }
    return installArrow(style, makeArrow(MulDiv(styles[style].side, GetDpiForSystem(), 96)));
}

static void warn(const wchar_t* message) {
    MessageBoxW(gCtl, message, APP_NAME, MB_ICONWARNING | MB_TOPMOST);
}

void cursorSelect(DWORD style) { // while DockBar is off, only remembers the choice
    if (gOn && !apply(style)) warn(L"Windows could not change the cursor.");
    else if (!regSet(L"CursorStyle", style)) warn(L"DockBar could not save the cursor choice for next time.");
    settingsRefresh();
}

void resetCursor() { cursorSelect(0); }

void importCursor(const wstring& path) {
    wstring ext = lower(path.substr(min(path.rfind(L'.'), path.size())));
    if (ext != L".cur" && ext != L".ani") {
        warn(L"Choose a Windows cursor (.cur) or animated cursor (.ani).");
        return;
    }
    wstring dir = cursorFolder(), pending = dir + L"\\Pending" + ext, dest = dir + L"\\Custom" + ext;
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    if (!CopyFileW(path.c_str(), pending.c_str(), FALSE)) {
        warn(L"DockBar could not copy this cursor. Check that the file is accessible.");
        return;
    }
    DWORD previous = regGet(L"CursorActive", 0);
    wstring old = savedCursor();
    if (!installArrow(custom, LoadCursorFromFileW(pending.c_str()))) {
        DeleteFileW(pending.c_str());
        warn(L"Windows could not use this cursor. Try another .cur or .ani file.");
        return;
    }
    if (!MoveFileExW(pending.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING) ||
        !regSet(L"CursorFile", ext == L".cur" ? 1 : 2)) {
        DeleteFileW(pending.c_str());
        if (previous > custom || !apply(previous)) cursorRestore();
        warn(L"DockBar could not save this cursor.");
        return;
    }
    if (!old.empty() && old != dest) DeleteFileW(old.c_str());
    if (!regSet(L"CursorStyle", custom)) warn(L"DockBar could not save the cursor choice for next time.");
    if (!gOn) cursorRestore(); // it was only tried out
    settingsRefresh();
}

void cursorStart() {
    if (!apply(preference())) cursorRestore();
}

void drawCursorOption(G::Graphics& g, DWORD i, float cx, float cy) {
    if (i < custom) {
        float scale = i ? styles[i].side / 32.f : .85f;
        drawArrow(g, cx - 8 * scale, cy - 11.75f * scale, scale, !i);
        return;
    }
    HCURSOR cursor = LoadCursorFromFileW(savedCursor().c_str());
    if (!cursor) return;
    SmallIcon image = smallIcon(cursor);
    DestroyCursor(cursor);
    if (!image.bmp) return;
    G::Matrix m;
    g.GetTransform(&m);
    float e[6];
    m.GetElements(e);
    float side = min(image.bmp->GetWidth() / e[0], 64.f); // real size, unless it is huge
    g.SetInterpolationMode(G::InterpolationModeHighQualityBicubic);
    g.DrawImage(image.bmp.get(), G::RectF(cx - side / 2, cy - side / 2, side, side));
}

vector<MenuItem> cursorOptions() {
    vector<MenuItem> items;
    DWORD active = selectedCursor();
    for (DWORD i = 0; i < ARRAYSIZE(styles); ++i) {
        MenuItem item;
        item.text = styles[i].label;
        item.checked = active == i;
        item.fn = [i] { cursorSelect(i); };
        if (i) item.preview = [i](G::Graphics& g, G::RectF r) {
            float s = r.Height / 24, scale = s * styles[i].side / 72.f;
            drawArrow(g, r.GetRight() - 18 * s - 8 * scale, r.Y + r.Height / 2 - 11.75f * scale, scale);
        };
        items.push_back(std::move(item));
    }
    if (fileExists(savedCursor())) {
        MenuItem item;
        item.text = customName;
        item.checked = active == custom;
        item.fn = [] { cursorSelect(custom); };
        items.push_back(std::move(item));
    }
    MenuItem choose;
    choose.text = L"Choose Cursor\u2026";
    choose.fn = [] { pickFile(PickKind::Cursor); };
    items.push_back(std::move(choose));
    return items;
}
