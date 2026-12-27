// Checks the Mac title bars DockBar lays over other programs' windows, using real windows and real mouse input.
#include <windows.h>
#include <cstdio>
#include <string>
#include <vector>

static int failed = 0, closes = 0;
static void check(bool ok, const char* what) { printf("%s  %s\n", ok ? "ok  " : "FAIL", what); fflush(stdout); failed += !ok; }

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCALCSIZE && w && GetWindowLongPtrW(h, GWLP_USERDATA) == 1) return 0; // draws its own title bar
    if (m == WM_CLOSE) { closes++; return 0; }
    return DefWindowProcW(h, m, w, l);
}
static void pump(int ms) {
    for (DWORD end = GetTickCount() + ms; (int)(end - GetTickCount()) > 0; Sleep(5)) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
}
static HWND make(const wchar_t* title, int x, int y, int w, int h, DWORD style = WS_OVERLAPPEDWINDOW, HWND owner = nullptr, HMENU menu = nullptr) {
    HWND win = CreateWindowExW(0, L"TitleTest", title, style | WS_VISIBLE, x, y, w, h, owner, menu, nullptr, nullptr);
    SetForegroundWindow(win);
    return win;
}
// The two DockBar windows lie directly above the program's own: first the picture, then the part that takes clicks.
static bool covered(HWND h, RECT* at = nullptr) {
    HWND bar = GetWindow(h, GW_HWNDPREV), ends = bar ? GetWindow(bar, GW_HWNDPREV) : nullptr;
    RECT a{}, b{};
    for (HWND x : {bar, ends}) {
        WCHAR c[64] = {};
        if (!x || !GetClassNameW(x, c, 64) || wcscmp(c, L"DockBarTitle") || !IsWindowVisible(x)) return false;
        GetWindowRect(x, x == bar ? &a : &b);
    }
    POINT client{0, 0};
    ClientToScreen(h, &client);
    RECT w;
    GetWindowRect(h, &w);
    if (at) *at = a;
    return EqualRect(&a, &b) && a.left >= w.left && a.left - w.left < 12 && a.bottom <= client.y;
}
static void mouse(int x, int y, DWORD button = 0) {
    SetCursorPos(x, y);
    INPUT i{};
    i.type = INPUT_MOUSE;
    i.mi.dwFlags = button ? button : MOUSEEVENTF_MOVE;
    SendInput(1, &i, sizeof i);
}
struct Drag { int x, y, dx; };
static DWORD WINAPI dragger(void* p) {
    Drag d = *(Drag*)p;
    mouse(d.x, d.y); Sleep(100);
    mouse(d.x, d.y, MOUSEEVENTF_LEFTDOWN); Sleep(d.dx ? 300 : 60);
    for (int i = 1; d.dx && i <= 10; i++) { mouse(d.x + d.dx * i / 10, d.y + 4 * i); Sleep(30); }
    mouse(d.x + d.dx, d.dx ? d.y + 40 : d.y, MOUSEEVENTF_LEFTUP);
    return 0;
}
// The mouse needs a thread of its own: pressing a title bar keeps the window's thread in Windows' move loop until the button is let go.
static void drag(int x, int y, int dx) {
    Drag d{x, y, dx};
    HANDLE t = CreateThread(nullptr, 0, dragger, &d, 0, nullptr);
    while (WaitForSingleObject(t, 0) == WAIT_TIMEOUT) pump(20);
    CloseHandle(t);
    pump(500);
}
static void click(int x, int y) { drag(x, y, 0); }
static int movedBy(HWND h, int x, int y, int dx) {
    RECT a, b;
    GetWindowRect(h, &a);
    drag(x, y, dx);
    GetWindowRect(h, &b);
    return b.left - a.left;
}
static float scale() { HDC dc = GetDC(nullptr); float s = GetDeviceCaps(dc, LOGPIXELSX) / 96.f; ReleaseDC(nullptr, dc); return s; }
static void light(HWND h, int i) { // 0 close, 1 minimise, 2 zoom
    RECT r;
    if (covered(h, &r)) click(r.left + (int)((18 + i * 20) * scale()), (r.top + r.bottom) / 2);
}
int wmain(int argc, wchar_t** argv) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"TitleTest";
    RegisterClassW(&wc);
    for (int i = 0; i < 300 && !FindWindowW(L"DockBarDock", nullptr); i++) Sleep(100); // it may still be starting
    pump(1000);
    if (argc > 1 && !wcscmp(argv[1], L"off")) {
        HWND h = make(L"Plain", 100, 100, 600, 300);
        pump(800);
        check(!covered(h) && !FindWindowW(L"DockBarTitle", nullptr), "Turned off, windows keep their own title bars");
        return failed;
    }

    HWND own = make(L"Draws its own", 700, 420, 500, 260);
    SetWindowLongPtrW(own, GWLP_USERDATA, 1);
    SetWindowPos(own, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
    HMENU bar = CreateMenu();
    AppendMenuW(bar, MF_STRING, 1, L"File");
    HWND menu = make(L"Has a menu", 60, 440, 500, 240, WS_OVERLAPPEDWINDOW, nullptr, bar);
    HWND h = make(L"Build the wallpaper gallery", 120, 90, 640, 300);
    pump(1200);
    RECT r{}, m{};
    check(covered(h, &r), "A normal window gets a Mac title bar");
    MENUBARINFO mi{};
    mi.cbSize = sizeof mi;
    GetMenuBarInfo(menu, OBJID_MENU, 0, &mi);
    check(covered(menu, &m) && m.bottom <= mi.rcBar.top, "It stops above a window's menu");
    check(!covered(own), "A window that draws its own title bar keeps it");
    if (argc > 1) { mouse(r.left + (int)(18 * scale()), (r.top + r.bottom) / 2); pump(4000); } // time for a screenshot

    SetWindowPos(h, nullptr, 180, 130, 560, 280, SWP_NOZORDER | SWP_NOACTIVATE);
    pump(300);
    check(covered(h, &r) && r.right - r.left > 500 && r.right - r.left <= 560, "It follows a move and a resize");

    HWND over = make(L"In front", 260, 60, 500, 260);
    pump(500);
    bool above = false;
    for (HWND x = GetWindow(h, GW_HWNDPREV); x; x = GetWindow(x, GW_HWNDPREV)) above |= x == over;
    check(covered(h) && covered(over) && above, "It stays behind a window in front");
    DestroyWindow(over);
    pump(300);

    SetForegroundWindow(h);
    pump(300);
    light(h, 1);
    check(IsIconic(h) && !covered(h), "Yellow minimises");
    ShowWindow(h, SW_RESTORE);
    pump(500);
    light(h, 2);
    check(IsZoomed(h) && covered(h), "Green maximises");
    light(h, 2);
    check(!IsZoomed(h) && covered(h), "Green again restores");
    light(h, 0);
    check(closes == 1, "Red closes");

    covered(h, &r);
    int mid = (r.top + r.bottom) / 2;
    for (int x : {23, 69, 115}) click(r.right - (int)(x * scale()), mid);
    check(closes == 1 && !IsIconic(h) && !IsZoomed(h), "The Windows buttons underneath can't be clicked");

    HWND dialog = make(L"Save changes?", 300, 200, 300, 150, WS_POPUP | WS_CAPTION | WS_SYSMENU, h);
    EnableWindow(h, FALSE);
    pump(500);
    check(covered(dialog), "A dialog gets one too");
    light(h, 0);
    check(closes == 1, "Red can't close a window that is waiting for a dialog");
    EnableWindow(h, TRUE);
    DestroyWindow(dialog);
    pump(300);

    covered(h, &r);
    int moved = movedBy(h, (r.left + r.right) / 2, (r.top + r.bottom) / 2, 100);
    check(moved > 60 && covered(h, &r), "Dragging the middle moves the window");
    moved = movedBy(h, r.right - 40, (r.top + r.bottom) / 2, -100);
    check(moved < -60 && covered(h, &r), "Dragging the right end moves the window");

    DestroyWindow(h);
    pump(300);
    int left = 0;
    for (HWND x = nullptr; (x = FindWindowExW(nullptr, x, L"DockBarTitle", nullptr));) left++;
    check(left == 2, "A closed window takes its title bar with it"); // the menu window's pair remains
    return failed;
}
