// Hides the Windows taskbar and, above all, always gives it back.
#include "common.h"

static double sPeekUntil = 0;
static HANDLE sDog = nullptr;

static vector<HWND> trays() {
    vector<HWND> v;
    for (auto c : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, c, nullptr));) {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            if (pid != GetCurrentProcessId()) v.push_back(h); // not our own stand-in
        }
    return v;
}
static UINT trayState() { APPBARDATA a{}; a.cbSize = sizeof a; return (UINT)SHAppBarMessage(ABM_GETSTATE, &a); }
static void setTrayState(UINT st) {
    APPBARDATA a{};
    a.cbSize = sizeof a;
    a.hWnd = explorerTray();
    a.lParam = st;
    if (a.hWnd) SHAppBarMessage(ABM_SETSTATE, &a);
}

void taskbarHide() {
    // If an earlier run was cut off, the saved value is the user's real setting; do not overwrite it.
    if (!regGet(L"TaskbarHidden", 0)) {
        regSet(L"TaskbarState", trayState());
        regSet(L"TaskbarHidden", 1);
    }
    setTrayState(ABS_AUTOHIDE); // gives up the taskbar's reserved strip of screen
    for (HWND h : trays()) ShowWindow(h, SW_HIDE);
}
void restoreDesktop(bool showTaskbar) {
    cursorRestore();
    endPeek();
    sPeekUntil = 0;
    if (regGet(L"TaskbarHidden", 0)) {
        showTaskbar = true;
        setTrayState(regGet(L"TaskbarState", 0));
        regSet(L"TaskbarHidden", 0);
    }
    if (showTaskbar) for (HWND h : trays()) ShowWindow(h, SW_SHOWNOACTIVATE);
    flyoutsRestore();
}
void taskbarEnforce() {
    if (!gOn) return;
    if (sPeekUntil) {
        POINT p;
        GetCursorPos(&p);
        HWND u = GetAncestor(WindowFromPoint(p), GA_ROOT);
        DWORD shell = 0, a = 0;
        GetWindowThreadProcessId(explorerTray(), &shell);
        if (u) GetWindowThreadProcessId(u, &a);
        if (nowSec() < sPeekUntil || (a && a == shell && !isDesktopWindow(u) && !isAppWindow(u))) return;
        sPeekUntil = 0;
        dockSetHidden(false);
    }
    for (HWND h : trays()) if (IsWindowVisible(h)) ShowWindowAsync(h, SW_HIDE);
}
bool taskbarPeeking() { return sPeekUntil != 0; }
void taskbarPeek() {
    sPeekUntil = nowSec() + 10;
    dockSetHidden(true);
    for (HWND h : trays()) ShowWindow(h, SW_SHOWNOACTIVATE);
    if (HWND t = explorerTray()) SetForegroundWindow(t); // slides the auto-hidden bar into view
}

// ---------- Reserved screen space ----------
void appbarSet(HWND h, UINT edge, RECT want) {
    APPBARDATA a{};
    a.cbSize = sizeof a;
    a.hWnd = h;
    a.uCallbackMessage = WM_APPBAR;
    if (!GetPropW(h, L"DockBarAppbar")) {
        if (!SHAppBarMessage(ABM_NEW, &a)) return;
        SetPropW(h, L"DockBarAppbar", (HANDLE)1);
    }
    a.uEdge = edge;
    a.rc = want;
    SHAppBarMessage(ABM_QUERYPOS, &a);
    // Always claim the full thickness we need from the real screen edge.
    a.rc = want;
    SHAppBarMessage(ABM_SETPOS, &a);
}
void appbarRemove(HWND h) {
    if (!GetPropW(h, L"DockBarAppbar")) return;
    APPBARDATA a{};
    a.cbSize = sizeof a;
    a.hWnd = h;
    SHAppBarMessage(ABM_REMOVE, &a);
    RemovePropW(h, L"DockBarAppbar");
}

// ---------- Safety net: a tiny second process that restores the desktop if this one dies ----------
void watchdogStart() {
    if (sDog && WaitForSingleObject(sDog, 0) == WAIT_TIMEOUT) return;
    if (sDog) CloseHandle(sDog);
    sDog = nullptr;
    WCHAR exe[MAX_PATH * 2];
    GetModuleFileNameW(nullptr, exe, MAX_PATH * 2);
    wstring cmd = L"\"" + wstring(exe) + L"\" --watchdog " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(exe, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        sDog = pi.hProcess;
    }
}
int watchdogMain(DWORD pid) {
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (p) WaitForSingleObject(p, INFINITE);
    Sleep(300);
    // Another copy may have taken over already, for example during an update.
    if (!FindWindowW(L"DockBarController", nullptr)) restoreDesktop();
    return 0;
}
