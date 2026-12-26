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

enum {
    WM_ICON_READY = WM_APP + 1, // lParam = IconResult*
    WM_APPBAR,                  // shell appbar callback
    WM_TRAY,                    // tray icon callback
    WM_TRASH_STATE,             // wParam = recycle bin has items
    WM_COMMAND_LINE             // wParam = Cmd, sent by a second copy of the program
};
enum Timer { T_REFRESH = 1, T_SLOW, T_FAST, T_REBUILD, T_WALL, T_TRAY, T_MENU }; // all on the controller window
enum Cmd { CMD_ON = 1, CMD_OFF, CMD_TOGGLE, CMD_QUIT };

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
wstring knownFolder(REFKNOWNFOLDERID id);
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

// ---------- wallpaper.cpp ----------
struct Backdrop {           // small, blurred copy of the wallpaper on one monitor
    RECT mon{};
    int w = 0, h = 0;
    vector<DWORD> px;
    G::Bitmap* strip(RECT screenRect, bool dark, int tintAlpha, float* lum = nullptr) const;
};
Backdrop makeBackdrop(HMONITOR m);
wstring wallpaperSignature();

// ---------- icons.cpp ----------
struct IconSet { vector<DWORD> mip[3]; };    // 256, 128, 64 px, premultiplied
struct IconReq { wstring key, aumid, exe, iconPath; int iconIdx = 0; };
struct IconResult { wstring key; std::shared_ptr<IconSet> icon; };
typedef std::shared_ptr<IconSet> IconPtr;
void initIcons();
IconPtr launchpadIcon();
IconPtr trashIcon(bool full);
IconPtr genericIcon();
IconPtr findIcon(const IconReq& r);          // cached icon, or generic while it loads
void iconArrived(IconResult* r);
void drawIcon(Surface& s, const IconPtr& i, float x, float y, float size, float alpha = 1);
void squircle(G::GraphicsPath& p, G::RectF r);
vector<DWORD> pixels(G::Bitmap* b);
struct SmallIcon {
    std::shared_ptr<G::Bitmap> bmp;
    bool mono = false;      // one flat grey, white or black: drawn in the text colour so it always shows up
};
SmallIcon smallIcon(HICON h);
void drawSmallIcon(G::Graphics& g, const SmallIcon& i, G::RectF r, G::Color ink);

// ---------- apps.cpp ----------
struct Ident { wstring aumid, exe; };
struct Pin {
    wstring name, aumid, exe, target, args, workdir, iconPath;
    int iconIdx = 0;
    wstring key() const { return lower(!aumid.empty() ? aumid : !exe.empty() ? exe : target); }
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
vector<Pin> loadPins();
void savePins(const vector<Pin>& pins);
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
};
MenuItem menuSep();
enum MenuPlace { MENU_BELOW, MENU_ABOVE };
void openMenu(vector<MenuItem> items, POINT anchor, MenuPlace place, std::function<void()> onClose = nullptr);
void updateMenu(vector<MenuItem> items);     // new contents for the open menu
void closeMenu();
bool menuOpen();
void menuPoll();                             // closes the menu on outside click or Esc

// ---------- cursor.cpp ----------
void addCursorOptions(vector<MenuItem>& items);
void cursorStart();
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
vector<TrayIcon> trayIcons(bool pinnedOnly = false);
void trayClick(const TrayIcon& t, bool right);
void trayPin(const TrayIcon& t, bool on);    // remembered for that program, or that AutoHotkey script

// ---------- dock.cpp ----------
void dockCreate();
void dockDestroy();
void dockLayout();                           // monitor, DPI, theme or wallpaper changed
void dockRefreshApps();
bool dockTick(double dt);                    // one animation frame; true while it needs more
void dockPoll();
void dockSetHidden(bool hidden);
void dockTrash(bool full);
void dockInvalidate();
vector<MenuItem> dockSettingsMenu();

// ---------- menubar.cpp ----------
void barsCreate();
void barsDestroy();
void barsForeground(HWND h);
void barsStatus();                           // poll the clock, battery, sound and network
void barsHideFor(HMONITOR fullscreenOn);
void barsCheckWorkArea();
void barsTray();                             // other programs' icons changed
bool barsTrayRect(const TrayIcon& t, RECT& r); // where that icon is on screen

// ---------- mackeys.cpp ----------
bool macKeysOn();
bool macKeysStart();                         // false if Windows refused the keyboard hook
void macKeysStop();

// ---------- flyout.cpp ----------
void flyoutSeen(HWND h);                     // a window appeared; if it is a Windows panel, move it under the menu bar
void flyoutsRestore();                       // Windows does not put every panel back by itself

// ---------- main.cpp ----------
void turnOn();
void turnOff();
void quitApp();
void wake();                                 // make sure the animation loop is running
bool startsWithWindows();
void setStartWithWindows(bool on);
void toggleMacKeys();
