// DockBar - a Mac-style dock and menu bar for Windows 11.
#pragma once
#include <winsock2.h>
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <algorithm>
#include <atomic>
using std::min;
using std::max;
#include <gdiplus.h>
#include <shellapi.h>
#include <shlobj.h>
#include <dwmapi.h>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace G = Gdiplus;
using std::vector;
using std::wstring;

#define APP_NAME L"DockBar"
extern const wchar_t APP_VERSION[];

enum {
    WM_ICON_READY = WM_APP + 1, // lParam = IconResult*
    WM_APPBAR,                  // shell appbar callback
    WM_TRAY,                    // tray icon callback
    WM_TRASH_STATE,             // wParam = recycle bin has items
    WM_COMMAND_LINE,            // wParam = Cmd, sent by a second copy of the program
    WM_FILE_PICKED,             // lParam = FilePick*, from the file picker's thread
    WM_UPDATE_READY,           // lParam = UpdateResult*
    WM_SPOTLIGHT                // Alt+Space, posted by the keyboard thread
};
enum Timer { T_REFRESH = 1, T_SLOW, T_FAST, T_REBUILD, T_WALL, T_TRAY, T_MENU }; // all on the controller window
enum Cmd { CMD_ON = 1, CMD_OFF, CMD_TOGGLE, CMD_QUIT, CMD_SETTINGS };

extern HINSTANCE gInst;
extern HWND gCtl;           // hidden controller window
extern std::atomic<bool> gOn; // dock and menu bar are showing
extern bool gHotkey;        // Ctrl+Alt+F12 is ours (another program may already own it)

// ---------- util.cpp ----------
struct Surface {            // 32-bit premultiplied bitmap shown through UpdateLayeredWindow
    HDC dc = nullptr;
    HBITMAP bmp = nullptr, old = nullptr;
    BYTE* bits = nullptr;
    int w = 0, h = 0;
    std::unique_ptr<G::Bitmap> gb;
    ~Surface() { release(); }
    void release();
    void ensure(int nw, int nh);
    void clear();
    std::unique_ptr<G::Graphics> gfx();
    void present(HWND hwnd, int x, int y);
};

enum FontKind { F_TEXT, F_BOLD };
void initFonts();
void drawText(G::Graphics& g, const wstring& s, FontKind k, float px, G::Color c, G::RectF r,
              G::StringAlignment ha = G::StringAlignmentNear);
float textWidth(const wstring& s, FontKind k, float px);
float capMiddle(FontKind k, float px, int h);  // where the middle of a capital lands when drawText fills a row h tall
void roundRect(G::GraphicsPath& p, G::RectF r, float rad);
void boxBlur(vector<DWORD>& px, int w, int h, int radius, int passes = 3);

float dpiScale(HMONITOR m);
MONITORINFO monInfo(HMONITOR m);
HMONITOR primaryMonitor();
bool ieq(const wstring& a, const wstring& b);
wstring lower(wstring s);
wstring fileName(const wstring& path);
wstring dirName(const wstring& path);
wstring stem(const wstring& path);
bool fileExists(const wstring& p);
wstring knownFolder(REFKNOWNFOLDERID id, DWORD flags = 0);
bool darkTheme();

wstring regGetStr(const wchar_t* name, const wstring& def = L"");
void regSetStr(const wchar_t* name, const wstring& v);
DWORD regGet(const wchar_t* name, DWORD def);
bool regSet(const wchar_t* name, DWORD v);

void openUri(const wchar_t* uri, const wchar_t* args = nullptr);
struct KeyEvent { WORD vk; bool up; };
const ULONG_PTR OUR_KEYS = 0x446F636B;       // marks keys we send, so our own shortcuts ignore them
void sendKeyEvents(const vector<KeyEvent>& keys);
void sendKeys(const vector<WORD>& keys);     // presses them together, then lets go
double nowSec();
HWND makeOverlay(const wchar_t* cls, WNDPROC proc, void* self);

// ---------- prefs.cpp ----------
enum Edge { EDGE_BOTTOM, EDGE_LEFT, EDGE_RIGHT };
enum BarItem { BAR_MENUS = 1, BAR_BATTERY = 2, BAR_PERCENT = 4, BAR_SOUND = 8, BAR_NET = 16, BAR_SEARCH = 32, BAR_CONTROL = 64,
               BAR_DATE = 128, BAR_SECONDS = 256 };
enum IconStyle { ICONS_MAC, ICONS_DARK, ICONS_MONO, ICONS_WINDOWS };
static const int ICON_MIN = 32, ICON_MAX = 96, ZOOM_MIN = 40, ZOOM_MAX = 160;
struct Prefs {              // everything the Settings window can change; sizes are in 96-dpi pixels
    int size = 58, zoom = 96, magnify = 1;
    int edge = EDGE_BOTTOM, locked = 0, autoHide = 0, dots = 1, bounce = 1;
    int theme = 0, dockClear = 55, barClear = 70; // clear: 0 solid, 100 only the blurred wallpaper
    int bar = 1, barAll = 1, barItems = 0xFF, clock = 0; // clock: 0 as Windows, 12 or 24
    int iconStyle = ICONS_MAC, titleBars = 0;
    wstring display;        // device name of the dock's monitor; empty for the main one
};
extern Prefs gP;
void loadPrefs();
void savePrefs();
struct Theme { const wchar_t* name; int tone; DWORD tint, accent; }; // tone: 0 as Windows, 1 light, 2 dark; accent 0: DockBar's own
extern const Theme THEMES[];
extern const int THEME_COUNT;
bool uiDark();
DWORD themeTint(bool dark);
struct Palette { G::Color bg, side, card, line, text, sub, accent, onAccent, track, knob, on; }; // on: the main switch
Palette palette();          // the one place that decides the Settings window's and menus' colours

// ---------- wallpaper.cpp ----------
struct Backdrop {           // small, blurred copy of the wallpaper on one monitor
    RECT mon{};
    int w = 0, h = 0;
    vector<DWORD> px;
    G::Bitmap* strip(RECT screenRect, DWORD tint, int tintAlpha, float* lum = nullptr, int step = 1) const;
};
Backdrop makeBackdrop(HMONITOR m);
wstring wallpaperSignature();

// ---------- icons.cpp ----------
struct IconSet {
    static constexpr int levels = 4;
    vector<DWORD> mip[levels]; // 256, 128, 64, 32 px, premultiplied
};
struct IconReq { wstring key, aumid, exe, iconPath; int iconIdx = 0, style = -1, gen = 0; }; // style -1: the chosen one
struct IconResult { wstring key; int style, gen; std::shared_ptr<IconSet> icon; };
enum class PickKind { Icon, Cursor };
struct FilePick { PickKind kind; wstring key, path; };
void pickFile(PickKind kind, const wstring& key = L"");
typedef std::shared_ptr<IconSet> IconPtr;
void initIcons();
IconPtr findIcon(IconReq r);                 // cached icon, or the previous one while it loads
void iconArrived(IconResult* r);
wstring customIcon(const wstring& key);      // a picture's path, "@windows", or empty
void setCustomIcon(const wstring& key, const wstring& value);
void pickIcon(const wstring& key);           // asks for a picture without blocking the dock
wstring dataDir();
void drawIcon(Surface& s, const IconPtr& i, float x, float y, float size, float alpha = 1, bool pressed = false);
vector<DWORD> pixels(G::Bitmap* b);
struct SmallIcon {
    std::shared_ptr<G::Bitmap> bmp;
    bool mono = false;      // one flat grey, white or black: drawn in the text colour so it always shows up
};
SmallIcon smallIcon(HICON h, bool tintMono = true);
IconPtr dockBadge(const SmallIcon& image); // null keeps a non-standard overlay as supplied
void drawSmallIcon(G::Graphics& g, const SmallIcon& i, G::RectF r, G::Color ink, float alpha = 1);

// ---------- apps.cpp ----------
inline constexpr wchar_t EXPLORER_ID[] = L"Microsoft.Windows.Explorer";
inline constexpr wchar_t QUICK_ACCESS[] = L"shell:::{679F85CB-0220-4080-B29B-5540CC05AAB6}";
struct ExplorerFolder { wstring name, path; };
vector<ExplorerFolder> quickAccessFolders();
struct Ident { wstring aumid, exe; };
struct Pin {
    wstring name, aumid, exe, target, args, workdir, iconPath;
    int iconIdx = 0;
    wstring key() const { return lower(!aumid.empty() ? aumid : !exe.empty() ? exe : target); }
    bool explorer() const { return ieq(aumid, EXPLORER_ID) || ieq(fileName(exe), L"explorer.exe"); }
};
wstring className(HWND h);
Ident identOf(HWND h);
bool isCloaked(HWND h);
bool isAppWindow(HWND h);
bool isDesktopWindow(HWND h);
bool isTerminal(HWND h);
vector<HWND> appWindows();                   // front to back
bool pinMatchesId(const Pin& p, const Ident& id);
bool pinMatchesExe(const Pin& p, const Ident& id);
wstring appName(const Ident& id);
Pin pinFromIdent(const Ident& id);
bool pinFromFile(const wstring& path, Pin& out);
struct DockSlot {
    Pin pin;
    wstring runningKey; // only a position, never a launcher
};
vector<DockSlot> loadDockLayout();
void saveDockLayout(const vector<DockSlot>& slots);
void launchPin(const Pin& p, bool newWindow = false);
void activateWindow(HWND h);
bool launchElevatedAware(const wstring& file, const wstring& args, const wstring& dir);

// ---------- menu.cpp ----------
struct MenuItem {
    wstring text, key;
    std::function<void()> fn;
    bool enabled = true, checked = false, sep = false;
    SmallIcon image;
    std::function<void(bool right)> click;   // instead of fn: takes both buttons, and a left click leaves the menu open
    std::function<void()> pin;               // adds a pin button at the end of the row
    bool pinned = false;
    std::function<void(G::Graphics&, G::RectF)> preview;
    HMENU submenu = nullptr;                 // a tray app's native submenu
    bool bold = false;                       // its default command
};
MenuItem menuSep();
enum MenuPlace { MENU_BELOW, MENU_ABOVE, MENU_RIGHT, MENU_LEFT };
void openMenu(vector<MenuItem> items, POINT anchor, MenuPlace place, std::function<void()> onClose = nullptr);
void updateMenu(vector<MenuItem> items);     // new contents for the open menu
void watchTrayMenu(DWORD pid, POINT click);
void trayMenuSeen(HWND popup);
void closeMenu();
bool menuOpen();
bool menuKeyDown(WPARAM key);
void menuPoll();                             // closes the menu on outside click or Esc

// ---------- previews.cpp ----------
HWND previewWindow();                        // the non-activating window above a grouped dock icon
void openPreviews(const vector<HWND>& windows, IconPtr icon, POINT anchor, RECT monitor, float scale, const Backdrop& backdrop);
void updatePreviews(const vector<HWND>& windows);
void closePreviews();
void endPeek();

// ---------- cursor.cpp ----------
const wchar_t* cursorName();
vector<MenuItem> cursorOptions();
void resetCursor();
void drawCursorOption(G::Graphics& g, DWORD i, float cx, float cy); // a real-size sample of option i
void cursorStart();
void importCursor(const wstring& path);
bool cursorRestore();

// ---------- taskbar.cpp ----------
void taskbarHide();                          // remembers the user's own setting first
void restoreDesktop(bool showTaskbar = false);
void taskbarEnforce();                       // Explorer sometimes shows it again
void taskbarPeek();
bool taskbarPeeking();
void appbarSet(HWND h, UINT edge, RECT want);
void appbarRemove(HWND h);
void watchdogStart();
int watchdogMain(DWORD pid);

// ---------- tray.cpp ----------
struct TrayIcon {
    HWND hwnd = nullptr;
    UINT uid = 0, callback = 0, version = 0;
    GUID guid{};
    wstring tip, exe, app;
    SmallIcon image;
    bool hidden = false;
    bool pinned = false;    // shown in the bar itself, as well as in the list
    wstring label() const;
};
HWND explorerTray();                         // the real taskbar, never our stand-in
void trayStart();
void trayStop();
void trayPoll();                             // stay in front of Explorer's taskbar window
void trayTidy();                             // drop icons of ended programs, reread the user's choices
bool hasTrayIcons();
vector<TrayIcon> trayIcons(bool pinnedOnly = false);
void trayClick(const TrayIcon& t, bool right);
void trayPin(const TrayIcon& t, bool on);    // remembered for that program, or that AutoHotkey script

// ---------- dock.cpp ----------
HMONITOR dockMonitor();
struct DockApp { wstring name; IconReq icon; };
vector<DockApp> dockApps();
void dockAddSeparator();
void dockLive(bool on);                      // while a size is being dragged, leave other windows alone
void dockPreviewZoom(bool on);
void dockCreate();
void dockDestroy();
void dockLayout();                           // monitor, DPI, theme or wallpaper changed
void dockRefreshApps();
void dockOverlay(HWND window, HICON icon);    // null clears this window's taskbar badge
bool dockTick(double dt);                    // one animation frame; true while it needs more
void dockPoll();
void dockSetHidden(bool hidden);
void dockTrash(bool full);
void dockInvalidate();

// ---------- menubar.cpp ----------
void barsCreate();
void barsDestroy();
void barsForeground(HWND h);
void barsStatus(bool itemsChanged = false);  // poll the visible status items, redraw if their selection changed
void barsHideFor(HMONITOR fullscreenOn);
void barsCheckWorkArea();
void barsRestyle();                          // theme or transparency changed
int barHeight(HMONITOR m);                   // 0 when that monitor has no menu bar
void barsTray();                             // other programs' icons changed
bool barsTrayRect(const TrayIcon& t, RECT& r); // where that icon is on screen

// ---------- titlebars.cpp ----------
void drawLight(G::Graphics& g, int i, G::RectF r, bool lit, bool glyph, bool pressed = false); // 0 close, 1 minimise, 2 zoom
void titlebarsApply();                       // turned on or off, here or with DockBar itself
void titlebarSeen(HWND h);                   // a window appeared, changed or went away
void titlebarsSync();                        // check every window

// ---------- mackeys.cpp ----------
bool macKeysOn();                            // while DockBar is off: whether they start with it
bool macKeysStart();                         // false if Windows refused the keyboard hook
void macKeysStop();

// ---------- spotlight.cpp ----------
void toggleSpotlight();
void closeSpotlight();
void spotlightRefresh();                     // an icon has arrived

// ---------- flyout.cpp ----------
void flyoutSeen(HWND h);                     // a window appeared; if it is a Windows panel, move it under the menu bar
void flyoutsRestore();                       // Windows does not put every panel back by itself

// ---------- update.cpp ----------
enum class UpdateStatus { Idle, Checking, Current, Available, Missing, Failed };
struct UpdateResult { UpdateStatus status; wstring version; };
UpdateResult checkForUpdates();
void viewRelease();

// ---------- settings.cpp ----------
void showSettings();
void settingsRefresh();                      // something it shows changed elsewhere
void settingsUpdateReady(UpdateResult result);

// ---------- main.cpp ----------
void turnOn();
void turnOff();
void rebuild();                              // recreate the menu bars and lay the dock out again
void quitApp();
void wake();                                 // make sure the animation loop is running
bool startsWithWindows();
void setStartWithWindows(bool on);
void toggleMacKeys();
