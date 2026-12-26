// Other programs' notification icons (OneDrive, AutoHotkey and so on).
//
// Windows has no call that lists them. Programs send each icon to the first window of class Shell_TrayWnd, so DockBar
// keeps an invisible one in front of Explorer's, notes what arrives, and passes every message on. Explorer therefore
// still knows every icon, and the normal taskbar is complete whenever it comes back, even after a crash.
#include "common.h"
#include <shlwapi.h>
#include <cstddef>

// ---------- What programs send ----------
// The layout is the same for 32-bit and 64-bit programs: window and icon handles always travel as 32 bits.
struct Nid {
    DWORD size, hwnd, uid, flags, callback, icon;
    WCHAR tip[128];
    DWORD state, stateMask;
    WCHAR info[256];
    DWORD version;
    WCHAR infoTitle[64];
    DWORD infoFlags;
    GUID guid;
    DWORD balloonIcon;
};
struct NotifyMsg { DWORD magic, message; Nid nid; WCHAR exe[260]; };
struct RectMsg { DWORD magic, message, size, pad, hwnd, uid; GUID guid; };
struct AppbarMsg { BYTE data[40]; DWORD message, pad; HANDLE shared; DWORD pid, pad2; };
static_assert(sizeof(Nid) == 956 && sizeof(NotifyMsg) == 1484 && sizeof(RectMsg) == 40 && sizeof(AppbarMsg) == 64, "fixed by Windows");
enum { SEND_APPBAR = 0, SEND_NOTIFY = 1, SEND_RECT = 3 };
static const DWORD MAGIC = 0x34753423;

static HWND sTray = nullptr;
static vector<TrayIcon> sIcons;
static double sAskUntil = 0; // see trayPoll

HWND explorerTray() {
    for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, L"Shell_TrayWnd", nullptr));) if (h != sTray) return h;
    return nullptr;
}
static LRESULT forward(HWND h, UINT m, WPARAM w, LPARAM l) {
    DWORD_PTR r = 0;
    return h && SendMessageTimeoutW(h, m, w, l, SMTO_ABORTIFHUNG, 4000, &r) ? (LRESULT)r : 0;
}
static LRESULT toExplorer(UINT m, WPARAM w, LPARAM l) { return forward(explorerTray(), m, w, l); }

// ITaskbarList3 sends to the window named by the first tray's TaskbandHWND property.
// Keep that traffic separate from commands addressed to the tray itself.
static const wchar_t* TASKBAND = L"TaskbandHWND";
static LRESULT CALLBACK bandProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m < WM_USER || m >= 0xC000) return DefWindowProcW(h, m, w, l);
    if (m == WM_USER + 79) dockOverlay((HWND)w, (HICON)l); // SetOverlayIcon: the sender may destroy the icon on return
    HWND tray = explorerTray();
    HWND real = tray ? (HWND)GetPropW(tray, TASKBAND) : nullptr;
    if (!real || real == h) return 0;
    if (m == WM_USER + 64 || m == WM_USER + 65) return PostMessageW(real, m, w, l); // progress updates are posted
    return forward(real, m, w, l);
}

static bool startBand(HWND tray) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = bandProc;
    wc.hInstance = gInst;
    wc.lpszClassName = L"DockBarTaskband";
    RegisterClassW(&wc);
    HWND band = CreateWindowExW(0, wc.lpszClassName, L"", WS_CHILD, 0, 0, 0, 0, tray, nullptr, gInst, nullptr);
    return band && SetPropW(tray, TASKBAND, band);
}

// ---------- Pinned icons ----------
// Until the user pins or unpins an icon here, it follows Windows: Settings > Personalisation > Taskbar > Other system tray icons.
struct Choice {
    GUID guid; DWORD uid; wstring exe;
    bool operator==(const Choice& o) const { return guid == o.guid && uid == o.uid && exe == o.exe; }
};
static vector<Choice> sKept;
static HKEY sPinKey = nullptr;
static HANDLE sPinChange = nullptr;

static void closePinWatch() {
    if (sPinKey) RegCloseKey(sPinKey);
    if (sPinChange) CloseHandle(sPinChange);
    sPinKey = nullptr;
    sPinChange = nullptr;
}

static wstring plainPath(const wstring& p) { // Windows writes C:\Program Files as {its folder id}
    size_t end = p.find(L'}');
    GUID id;
    if (p.empty() || p[0] != L'{' || end == wstring::npos || FAILED(CLSIDFromString(p.substr(0, end + 1).c_str(), &id))) return p;
    return knownFolder(id) + p.substr(end + 1);
}
static vector<Choice> readKept() {
    vector<Choice> v;
    closePinWatch();
    HKEY root;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Control Panel\\NotifyIconSettings", 0, KEY_READ, &root)) return v;
    // Arm before reading so a change during enumeration also triggers a refresh.
    // A missing key or an unavailable watch falls back to the normal one-second poll.
    sPinChange = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (sPinChange && !RegNotifyChangeKeyValue(root, TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET, sPinChange, TRUE))
        sPinKey = root;
    else closePinWatch();
    WCHAR name[64];
    for (DWORD i = 0, n = 64; !RegEnumKeyExW(root, i, name, &n, nullptr, nullptr, nullptr, nullptr); i++, n = 64) {
        DWORD on = 0, size = sizeof on;
        if (RegGetValueW(root, name, L"IsPromoted", RRF_RT_REG_DWORD, nullptr, &on, &size) || !on) continue;
        Choice c{};
        WCHAR s[1024] = {};
        size = sizeof c.uid;
        RegGetValueW(root, name, L"UID", RRF_RT_REG_DWORD, nullptr, &c.uid, &size);
        size = sizeof s;
        if (!RegGetValueW(root, name, L"IconGuid", RRF_RT_REG_SZ, nullptr, s, &size)) CLSIDFromString(s, &c.guid);
        size = sizeof s;
        if (!RegGetValueW(root, name, L"ExecutablePath", RRF_RT_REG_SZ, nullptr, s, &size)) c.exe = plainPath(s);
        v.push_back(c);
    }
    if (!sPinKey) RegCloseKey(root);
    return v;
}
static bool kept(const TrayIcon& t) {
    for (auto& c : sKept)
        if (t.guid != GUID_NULL ? c.guid == t.guid : c.guid == GUID_NULL && c.uid == t.uid && ieq(c.exe, t.exe)) return true;
    return false;
}

// The registry value that remembers the user's own choice. The program's folder is left out, as updates often change it.
static wstring pinValue(const TrayIcon& t) {
    WCHAR id[64] = {};
    if (t.guid != GUID_NULL) StringFromGUID2(t.guid, id, 64); else _snwprintf(id, 63, L"%u", t.uid);
    wstring name = L"TrayPin " + lower(fileName(t.exe)) + L" " + id;
    if (lower(fileName(t.exe)).find(L"autohotkey") == 0) { // one program runs every script; its window title starts with the script's path
        WCHAR title[1024] = {};
        GetWindowTextW(t.hwnd, title, 1024);
        wstring s = title;
        name += L" " + lower(s.substr(0, s.rfind(L" - AutoHotkey")));
    }
    return name;
}
static bool isPinned(const TrayIcon& t) {
    const DWORD unset = 2;
    DWORD v = regGet(pinValue(t).c_str(), unset);
    return v == unset ? kept(t) : v != 0;
}

// ---------- The list ----------
static void changed() { SetTimer(gCtl, T_TRAY, 30, nullptr); } // several changes at once are drawn once

static bool same(const TrayIcon& t, HWND h, UINT uid, const GUID& g) {
    return g != GUID_NULL ? t.guid == g : t.guid == GUID_NULL && t.hwnd == h && t.uid == uid;
}
static TrayIcon* find(HWND h, UINT uid, const GUID& g) {
    for (auto& t : sIcons) if (same(t, h, uid, g)) return &t;
    return nullptr;
}
static HWND wnd(DWORD h) { return (HWND)(LONG_PTR)(LONG)h; }
static GUID guidOf(const Nid& n) { return n.flags & NIF_GUID ? n.guid : GUID_NULL; }
static TrayIcon* find(const Nid& n) { return find(wnd(n.hwnd), n.uid, guidOf(n)); }

static bool ownStatus(const GUID& g) { // Explorer's volume, network and battery: the menu bar draws its own
    static const GUID first = {0x7820AE73, 0x23E3, 0x4229, {0x82, 0xC1, 0xE4, 0x1C, 0xB6, 0x7D, 0x5B, 0x9C}};
    GUID x = g;
    x.Data1 = first.Data1;
    return x == first && g.Data1 >= first.Data1 && g.Data1 <= first.Data1 + 2;
}
static void put(const NotifyMsg& m) {
    const Nid& n = m.nid;
    if (ownStatus(guidOf(n))) return;
    if (!find(n)) {
        TrayIcon t; // complete before it joins the list, because looking up a name can let other messages in
        t.hwnd = wnd(n.hwnd);
        t.uid = n.uid;
        t.guid = guidOf(n);
        t.exe = plainPath(m.exe);
        if (t.exe.empty()) t.exe = identOf(t.hwnd).exe;
        t.app = ieq(fileName(t.exe), L"explorer.exe") ? L"Windows" : appName({L"", t.exe});
        t.pinned = isPinned(t);
        if (!find(n)) sIcons.push_back(t);
    }
    TrayIcon* t = find(n);
    t->hwnd = wnd(n.hwnd);
    if (n.flags & NIF_MESSAGE) t->callback = n.callback;
    if (n.flags & NIF_ICON) t->image = smallIcon((HICON)wnd(n.icon));
    if (n.flags & NIF_TIP) t->tip.assign(n.tip, wcsnlen(n.tip, 128));
    if ((n.flags & NIF_STATE) && (n.stateMask & NIS_HIDDEN)) t->hidden = n.state & NIS_HIDDEN;
    changed();
}
static void drop(TrayIcon* t) {
    if (!t) return;
    sIcons.erase(sIcons.begin() + (t - sIcons.data()));
    changed();
}

wstring TrayIcon::label() const {
    wstring s = tip.substr(0, tip.find_first_of(L"\r\n"));
    if (s.empty()) return app;
    return s.size() > 48 ? s.substr(0, 47) + L"\u2026" : s;
}
static bool visible(const TrayIcon& t) { return !t.hidden && t.image.bmp; }
bool hasTrayIcons() { return std::any_of(sIcons.begin(), sIcons.end(), visible); }
vector<TrayIcon> trayIcons(bool pinnedOnly) {
    vector<TrayIcon> v;
    for (auto& t : sIcons) if (visible(t) && (t.pinned || !pinnedOnly)) v.push_back(t);
    // By program, so an icon keeps its place when its text changes.
    std::sort(v.begin(), v.end(), [](const TrayIcon& a, const TrayIcon& b) {
        int c = lstrcmpiW(a.app.c_str(), b.app.c_str());
        return c ? c < 0 : a.hwnd != b.hwnd ? a.hwnd < b.hwnd : a.uid < b.uid;
    });
    return v;
}

// ---------- Messages from programs ----------
static LRESULT onNotify(WPARAM w, const COPYDATASTRUCT& c) {
    NotifyMsg n{};
    memcpy(&n, c.lpData, min<size_t>(c.cbData, sizeof n));
    n.exe[259] = 0;
    // Explorer answers first. Other programs' messages can arrive while it does, so look icons up only afterwards.
    bool alone = !explorerTray();
    LRESULT r = toExplorer(WM_COPYDATA, w, (LPARAM)&c);
    TrayIcon* t = find(n.nid);
    if (alone) r = (n.message == NIM_ADD) != (t != nullptr);
    switch (n.message) {
    case NIM_ADD:
        if (!r) {
            // After each announcement programs add icons that Explorer already has. They must not see that as a failure.
            NotifyMsg again = n;
            again.message = NIM_MODIFY;
            COPYDATASTRUCT c2{SEND_NOTIFY, sizeof again, &again};
            r = toExplorer(WM_COPYDATA, w, (LPARAM)&c2);
        }
        if (r) put(n);
        break;
    case NIM_MODIFY: if (r) put(n); break; // some programs answer the announcement this way (AutoHotkey does)
    case NIM_DELETE: drop(t); break;
    case NIM_SETVERSION: if (t) t->version = n.nid.version; break;
    }
    return r;
}
// "Where is my icon?" Programs open their own panels next to the answer.
static LRESULT onRect(WPARAM w, const COPYDATASTRUCT& c) {
    const auto& q = *(const RectMsg*)c.lpData;
    TrayIcon* t = find(wnd(q.hwnd), q.uid, q.guid);
    RECT r;
    if (!t || !barsTrayRect(*t, r)) return toExplorer(WM_COPYDATA, w, (LPARAM)&c);
    return q.message == 1 ? MAKELPARAM(r.left, r.top) : MAKELPARAM(r.right - r.left, r.bottom - r.top);
}
// Questions about the taskbar and reserved screen space. The answer comes back in memory shared with the window that was
// asked, so Explorer needs its own copy.
static LRESULT onAppbar(WPARAM w, const COPYDATASTRUCT& c) {
    AppbarMsg a;
    if (c.cbData != sizeof a) return toExplorer(WM_COPYDATA, w, (LPARAM)&c);
    memcpy(&a, c.lpData, sizeof a);
    HWND tray = explorerTray();
    if (!tray) return 0;
    COPYDATASTRUCT c2{SEND_APPBAR, sizeof a, &a};
    void* asker = a.shared ? SHLockShared(a.shared, a.pid) : nullptr;
    if (!asker) return toExplorer(WM_COPYDATA, w, (LPARAM)&c2);
    DWORD pid = 0;
    GetWindowThreadProcessId(tray, &pid);
    LRESULT r = 0;
    a.shared = SHAllocShared(asker, sizeof a.data, pid);
    a.pid = pid;
    if (a.shared) {
        r = toExplorer(WM_COPYDATA, w, (LPARAM)&c2);
        if (void* reply = SHLockShared(a.shared, pid)) { memcpy(asker, reply, sizeof a.data); SHUnlockShared(reply); }
        SHFreeShared(a.shared, pid);
    }
    SHUnlockShared(asker);
    return r;
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_COPYDATA) {
        auto* c = (const COPYDATASTRUCT*)l;
        if (!c || !c->lpData) return 0;
        bool ours = c->cbData >= 8 && *(const DWORD*)c->lpData == MAGIC;
        if (c->dwData == SEND_APPBAR) return onAppbar(w, *c);
        if (c->dwData == SEND_NOTIFY && ours && c->cbData >= offsetof(NotifyMsg, exe)) return onNotify(w, *c);
        if (c->dwData == SEND_RECT && ours && c->cbData >= sizeof(RectMsg)) return onRect(w, *c);
        return toExplorer(m, w, l);
    }
    if (m == WM_WINDOWPOSCHANGING) { ((WINDOWPOS*)l)->flags &= ~SWP_SHOWWINDOW; return 0; } // never visible, whoever asks
    // Tools drive the taskbar with these: open Start, show the shut-down box, minimise everything.
    if (m == WM_CLOSE || m == WM_SYSCOMMAND || m == WM_COMMAND || (m >= WM_USER && m < 0xC000)) return toExplorer(m, w, l);
    return DefWindowProcW(h, m, w, l);
}

// ---------- On and off ----------
// As after an Explorer restart, ask for tray icons first and then for each taskbar button's overlay.
static void askPrograms() {
    EnumWindows([](HWND h, LPARAM band) -> BOOL {
        static UINT created = RegisterWindowMessageW(L"TaskbarCreated"), button = RegisterWindowMessageW(L"TaskbarButtonCreated");
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == GetCurrentProcessId()) return TRUE;
        if (created) SendNotifyMessageW(h, created, 0, 0);
        if (button && band && isAppWindow(h)) SendNotifyMessageW(h, button, 0, 0);
        return TRUE;
    }, (LPARAM)GetPropW(sTray, TASKBAND));
}
void trayStart() {
    if (sTray) return;
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = gInst;
    wc.lpszClassName = L"Shell_TrayWnd";
    RegisterClassW(&wc); // fails harmlessly when already registered
    sTray = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0,
                            nullptr, nullptr, gInst, nullptr);
    if (!sTray) return;
    sKept = readKept();
    ChangeWindowMessageFilterEx(sTray, WM_COPYDATA, MSGFLT_ALLOW, nullptr); // Store apps run with fewer rights
    trayPoll();
    startBand(sTray);
    askPrograms();
    sAskUntil = nowSec() + 5;
}
void trayStop() {
    if (!sTray) return;
    HWND h = sTray;
    sTray = nullptr;
    RemovePropW(h, TASKBAND);
    DestroyWindow(h);
    KillTimer(gCtl, T_TRAY);
    closePinWatch();
    sIcons.clear();
    sAskUntil = 0;
}
void trayPoll() {
    if (!sTray) return;
    // Programs that place themselves beside the taskbar measure this window.
    RECT r{}, now{};
    GetWindowRect(sTray, &now);
    if (HWND real = explorerTray()) GetWindowRect(real, &r); else r = now;
    bool behind = FindWindowW(L"Shell_TrayWnd", nullptr) != sTray;
    if (behind || !EqualRect(&r, &now))
        SetWindowPos(sTray, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE);
    // Explorer can bring its taskbar back in front just after we hide it. Programs that answered us then told only Explorer,
    // so once we have stayed in front, ask again.
    static bool missed = false;
    if (missed && !behind && nowSec() < sAskUntil) askPrograms();
    missed = behind;
}
void trayTidy() {
    if (!sTray) return;
    for (size_t i = sIcons.size(); i--;) if (!IsWindow(sIcons[i].hwnd)) drop(&sIcons[i]); // the program ended without tidying up
    if (sPinChange && WaitForSingleObject(sPinChange, 0) == WAIT_TIMEOUT) return;
    vector<Choice> k = readKept();
    if (k == sKept) return;
    sKept = k;
    for (auto& t : sIcons) t.pinned = isPinned(t);
    changed();
}
void trayPin(const TrayIcon& t, bool on) {
    regSet(pinValue(t).c_str(), on);
    for (auto& i : sIcons) i.pinned = isPinned(i);
    changed();
}

// ---------- Clicks ----------
void trayClick(const TrayIcon& t, bool right) {
    static TrayIcon last;
    static double at = -1;
    if (!IsWindow(t.hwnd)) { trayTidy(); return; }
    DWORD pid = 0;
    GetWindowThreadProcessId(t.hwnd, &pid);
    AllowSetForegroundWindow(pid); // so its window or menu can come to the front
    POINT p{};
    GetCursorPos(&p);
    if (right) watchTrayMenu(pid, p);
    auto send = [&](UINT msg) {
        bool v4 = t.version >= NOTIFYICON_VERSION_4;
        SendNotifyMessageW(t.hwnd, t.callback, v4 ? MAKEWPARAM(p.x, p.y) : t.uid, v4 ? MAKELPARAM(msg, t.uid) : msg);
    };
    bool twice = !right && nowSec() - at < GetDoubleClickTime() / 1000. && same(last, t.hwnd, t.uid, t.guid);
    last = t;
    at = right || twice ? -1 : nowSec();
    send(right ? WM_RBUTTONDOWN : twice ? WM_LBUTTONDBLCLK : WM_LBUTTONDOWN);
    send(right ? WM_RBUTTONUP : WM_LBUTTONUP);
    if (t.version >= NOTIFYICON_VERSION) send(right ? WM_CONTEXTMENU : NIN_SELECT);
}
