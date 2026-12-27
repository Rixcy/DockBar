// The user's choices, and the colours that follow from them.
#include "common.h"

Prefs gP;

static struct { const wchar_t* name; int Prefs::*at; int lo, hi; } const FIELDS[] = {
    {L"IconSize", &Prefs::size, ICON_MIN, ICON_MAX}, {L"ZoomSize", &Prefs::zoom, ZOOM_MIN, ZOOM_MAX}, {L"Magnify", &Prefs::magnify, 0, 1},
    {L"Edge", &Prefs::edge, 0, 2}, {L"Locked", &Prefs::locked, 0, 1}, {L"AutoHide", &Prefs::autoHide, 0, 1},
    {L"Dots", &Prefs::dots, 0, 1}, {L"Bounce", &Prefs::bounce, 0, 1},
    {L"Theme", &Prefs::theme, 0, 7}, {L"DockClear", &Prefs::dockClear, 0, 100}, {L"BarClear", &Prefs::barClear, 0, 100},
    {L"Bar", &Prefs::bar, 0, 1}, {L"BarAll", &Prefs::barAll, 0, 1}, {L"BarItems", &Prefs::barItems, 0, 0x1FF},
    {L"Clock", &Prefs::clock, 0, 24}, {L"IconStyle", &Prefs::iconStyle, 0, 3}, {L"TitleBars", &Prefs::titleBars, 0, 1},
};
void loadPrefs() {
    // Version 1 stored one of three sizes.
    static const int OLD[3] = {46, 58, 72};
    gP.size = OLD[min<DWORD>(regGet(L"Size", 1), 2)];
    for (auto& f : FIELDS) gP.*f.at = min(max((int)regGet(f.name, gP.*f.at), f.lo), f.hi);
    gP.display = regGetStr(L"Display");
}
void savePrefs() {
    for (auto& f : FIELDS) regSet(f.name, gP.*f.at);
    regSetStr(L"Display", gP.display);
}

const Theme THEMES[] = {
    {L"Automatic", 0, 0, 0},
    {L"Light", 1, 0xFAFAFA, 0},
    {L"Dark", 2, 0x1C1C1E, 0},
    {L"Graphite", 2, 0x4A4C52, 0xFF8A8F9A},
    {L"Midnight", 2, 0x10163A, 0xFF5E7CFF},
    {L"Ocean", 2, 0x08546E, 0xFF12A5C0},
    {L"Rose", 1, 0xFFD3DE, 0xFFD02C64},
    {L"Plum", 2, 0x4A1C5C, 0xFFB45CE0},
};
const int THEME_COUNT = sizeof THEMES / sizeof *THEMES;

static const Theme& theme() { return THEMES[gP.theme]; }
bool uiDark() { return theme().tone ? theme().tone == 2 : darkTheme(); }
DWORD themeTint(bool dark) { return theme().tone ? theme().tint : dark ? 0x1C1C1E : 0xFAFAFA; }

static G::Color mix(G::Color a, DWORD b, float k) {
    auto m = [&](int x, int y) { return (BYTE)(x + (y - x) * k); };
    return G::Color(a.GetA(), m(a.GetR(), b >> 16 & 255), m(a.GetG(), b >> 8 & 255), m(a.GetB(), b & 255));
}
Palette palette() {
    bool dark = uiDark();
    DWORD t = themeTint(dark);
    float k = gP.theme > 2 ? dark ? .30f : .22f : 0; // coloured themes tint the window a little
    Palette p;
    if (dark) {
        p.bg = mix(G::Color(255, 15, 29, 39), t, k);
        p.side = mix(G::Color(255, 11, 23, 32), t, k);
        p.card = mix(G::Color(255, 23, 42, 54), t, k);
        p.line = G::Color(31, 255, 255, 255);
        p.text = G::Color(255, 234, 243, 245);
        p.sub = G::Color(255, 157, 178, 188);
        p.onAccent = G::Color(255, 7, 26, 40);
        p.track = G::Color(46, 255, 255, 255);
        p.on = G::Color(255, 61, 187, 108);
    } else {
        p.bg = mix(G::Color(255, 243, 247, 248), t, k);
        p.side = mix(G::Color(255, 230, 238, 240), t, k);
        p.card = G::Color(255, 255, 255, 255);
        p.line = G::Color(31, 12, 34, 51);
        p.text = G::Color(255, 12, 34, 51);
        p.sub = G::Color(255, 81, 100, 113);
        p.onAccent = G::Color(255, 255, 255, 255);
        p.track = G::Color(40, 12, 34, 51);
        p.on = G::Color(255, 30, 154, 80);
    }
    p.accent = G::Color((G::ARGB)(theme().accent ? theme().accent : dark ? 0xFF4AA8F7 : 0xFF0F6FD6));
    p.knob = G::Color(255, 255, 255, 255);
    return p;
}
