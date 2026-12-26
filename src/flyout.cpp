// Quick Settings and Notifications belong to Windows, which always opens them at the bottom of the screen, by its own taskbar.
// The taskbar is hidden, so this moves them up beneath the menu bar icons that open them.
#include "common.h"
#include <uiautomation.h>
#include <climits>
#include <thread>

enum Panel { P_NONE = -1, P_QUICK, P_NOTIFY, P_COUNT };

template <class T> struct Com { // releases a COM pointer at the end of its scope
    T* p = nullptr;
    ~Com() { if (p) p->Release(); }
    T* operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

static bool showing(HWND h) { return IsWindowVisible(h) && !isCloaked(h); }

static Panel panelOf(HWND h) {
    wstring c = className(h);
    if (c == L"ControlCenterWindow") return P_QUICK;
    if (c != L"Windows.UI.Core.CoreWindow" || !ieq(fileName(identOf(h).exe), L"ShellExperienceHost.exe")) return P_NONE;
    // The same program also shows toasts, which stay put. Only the notification panel is as tall as the screen.
    RECT r, w = monInfo(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST)).rcWork;
    return GetWindowRect(h, &r) && r.bottom - r.top > (w.bottom - w.top) * 3 / 4 ? P_NOTIFY : P_NONE;
}

// The window is a clear, screen-high strip. Returns how far down it the visible part starts, or -1 if unknown.
static int contentTop(IUIAutomation* ui, HWND h) {
    Com<IUIAutomationElement> root;
    Com<IUIAutomationCacheRequest> want;
    Com<IUIAutomationCondition> all;
    Com<IUIAutomationElementArray> found;
    if (FAILED(ui->ElementFromHandle(h, &root.p)) || !root || FAILED(ui->CreateCacheRequest(&want.p)) || FAILED(ui->CreateTrueCondition(&all.p))) return -1;
    want->AddProperty(UIA_BoundingRectanglePropertyId);
    want->AddProperty(UIA_AutomationIdPropertyId);
    if (FAILED(root->FindAllBuildCache(TreeScope_Descendants, all.p, want.p, &found.p)) || !found) return -1;
    int n = 0, top = INT_MAX;
    found->get_Length(&n);
    for (int i = 0; i < n; i++) {
        Com<IUIAutomationElement> e;
        RECT r{};
        BSTR id = nullptr;
        if (FAILED(found->GetElement(i, &e.p)) || !e) continue;
        e->get_CachedBoundingRectangle(&r);
        e->get_CachedAutomationId(&id);
        // The unnamed elements include the clear strip itself.
        if (SysStringLen(id) && r.bottom > r.top) top = min(top, (int)r.top);
        SysFreeString(id);
    }
    RECT w;
    return top == INT_MAX || !GetWindowRect(h, &w) ? -1 : top - (int)w.top;
}

static bool moveTo(HWND h, int x, int y) {
    RECT r;
    SetWindowPos(h, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE); // a new size would blank the panel
    return GetWindowRect(h, &r) && r.top == y;
}
// Where Windows itself puts the panel: the foot of the work area. Its current place is no guide, as an earlier run may have moved it.
static int naturalTop(HWND h, const RECT& r) {
    return monInfo(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST)).rcWork.bottom - (r.bottom - r.top);
}
static void putBack(HWND h) {
    RECT r;
    if (GetWindowRect(h, &r) && r.top != naturalTop(h, r)) moveTo(h, r.left, naturalTop(h, r));
}

// Keeps one panel in place until it closes. Returns false if the panel cannot be moved or measured.
static bool follow(HWND h) {
    Com<IUIAutomation> ui;
    int placed = INT_MIN, natural = 0, under = 0, last = -1;
    bool parked = false;
    double giveUp = 0;
    while (gOn && showing(h)) {
        RECT r;
        if (!GetWindowRect(h, &r)) return false;
        if (r.top != placed) { // just opened: keep it out of sight until it stops sliding and can be measured
            HMONITOR m = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
            natural = naturalTop(h, r);
            under = monInfo(m).rcWork.top + (int)(8 * dpiScale(m) + .5f);
            placed = GetSystemMetrics(SM_YVIRTUALSCREEN) - (r.bottom - r.top);
            if (!moveTo(h, r.left, placed)) return false;
            parked = true;
            last = -1;
            giveUp = nowSec() + .7;
        }
        if (!ui && FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IUIAutomation), (void**)&ui.p))) break;
        int top = contentTop(ui.p, h);
        bool still = top >= 0 && last >= 0 && abs(top - last) <= (parked ? 6 : 1); // the last few pixels of the slide may show
        last = top;
        if (still || (parked && nowSec() > giveUp)) {
            int y = still ? min(natural, under - top) : natural;
            if (y != placed && !moveTo(h, r.left, y)) break;
            placed = y;
            parked = false;
        }
        Sleep(parked ? 5 : 60); // the panel changes height, for example when music starts
    }
    bool closed = !showing(h);
    putBack(h);
    return closed;
}

void flyoutSeen(HWND h) {
    static std::atomic<bool> busy[P_COUNT];
    if (taskbarPeeking()) return; // the Windows taskbar is showing, so the panel belongs beside it
    if (!barHeight(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST))) return; // no menu bar there to sit under
    Panel p = panelOf(h);
    if (p == P_NONE || busy[p].exchange(true)) return;
    std::thread([h, p] { // the panel's program may answer slowly, which must not hold up the dock
        if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
            while (follow(h) && gOn && showing(h)) {} // reopened while it was being put back
            CoUninitialize();
        }
        busy[p] = false;
    }).detach();
}
void flyoutsRestore() {
    for (auto c : {L"ControlCenterWindow", L"Windows.UI.Core.CoreWindow"})
        for (HWND h = nullptr; (h = FindWindowExW(nullptr, h, c, nullptr));) if (panelOf(h) != P_NONE) putBack(h);
}
