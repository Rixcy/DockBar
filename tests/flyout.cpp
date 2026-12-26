// Opens the real Quick Settings and Notifications panels for a few seconds and checks where they end up.
#include "../src/flyout.cpp"
#include <cstdio>

HINSTANCE gInst;
HWND gCtl;
std::atomic<bool> gOn{true};
bool taskbarPeeking() { return false; }
int barHeight(HMONITOR) { return 28; }

static int failures = 0;
static const WORD KEY[P_COUNT] = {'A', 'N'};
static const char* NAME[P_COUNT] = {"Quick Settings", "Notifications"};

static HWND panel(Panel want, bool open) {
    for (auto c : {L"ControlCenterWindow", L"Windows.UI.Core.CoreWindow"})
        for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, c, nullptr));) if (panelOf(h) == want && (!open || showing(h))) return h;
    return nullptr;
}
static void toggle(Panel p) { sendKeys({VK_LWIN, KEY[p]}); }
static bool under(IUIAutomation* ui, HWND h) {
    RECT r;
    HMONITOR m = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
    int top = contentTop(ui, h), want = monInfo(m).rcWork.top + (int)(8 * dpiScale(m) + .5f);
    if (top < 0 || !GetWindowRect(h, &r)) return false;
    printf("  visible part starts at %ld, wanted %d\n", r.top + top, want);
    return abs(r.top + top - want) <= 2 || r.top == naturalTop(h, r); // a full list of notifications already reaches the top
}
// Windows closes a panel when another program takes the focus, with or without this code. Such a try is repeated, and printed.
static void check(IUIAutomation* ui, const char* name, Panel p, std::function<void()> open) {
    for (int i = 1; i <= 6; i++) {
        for (int k = 0; k < 100 && (panel(P_QUICK, true) || panel(P_NOTIFY, true)); k++) Sleep(10);
        open();
        Sleep(800);
        HWND h = panel(p, true);
        if (!h) { printf("%s: try %d closed by Windows, focus on %ls\n", name, i, fileName(identOf(GetForegroundWindow()).exe).c_str()); Sleep(400); continue; }
        bool ok = under(ui, h);
        toggle(p);
        Sleep(400);
        printf("%s: %s\n", name, ok ? "ok" : "FAILED");
        failures += !ok;
        return;
    }
    printf("%s: FAILED, never stayed open\n", name);
    failures++;
}
static int script() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Com<IUIAutomation> ui;
    if (panel(P_QUICK, true) || panel(P_NOTIFY, true)) { puts("Close the open panel first."); return 2; }
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation), (void**)&ui.p))) return 2;
    for (Panel p : {P_QUICK, P_NOTIFY}) check(ui.p, NAME[p], p, [p] { toggle(p); });
    check(ui.p, "Open, close, open", P_QUICK, [] { toggle(P_QUICK); Sleep(350); toggle(P_QUICK); Sleep(250); toggle(P_QUICK); });
    check(ui.p, "Quick Settings, then Notifications", P_NOTIFY, [] { toggle(P_QUICK); Sleep(400); toggle(P_NOTIFY); });
    if (HWND h = panel(P_NOTIFY, false)) { // as if DockBar had crashed with the panel moved
        RECT r;
        GetWindowRect(h, &r);
        bool closed = r.top == naturalTop(h, r);
        moveTo(h, r.left, r.top - 900);
        flyoutsRestore();
        GetWindowRect(h, &r);
        bool ok = closed && r.top == naturalTop(h, r);
        printf("Put back after closing and after a crash: %s\n", ok ? "ok" : "FAILED");
        failures += !ok;
    }
    return failures != 0;
}
int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto seen = [](HWINEVENTHOOK, DWORD, HWND h, LONG obj, LONG child, DWORD, DWORD) { if (h && obj == OBJID_WINDOW && !child) flyoutSeen(h); };
    for (DWORD e : {EVENT_SYSTEM_FOREGROUND, EVENT_OBJECT_SHOW, EVENT_OBJECT_UNCLOAKED}) SetWinEventHook(e, e, nullptr, seen, 0, 0, WINEVENT_OUTOFCONTEXT);
    std::thread([] { ExitProcess(script()); }).detach();
    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
}
