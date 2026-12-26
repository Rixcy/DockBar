// Types keys while DockBar runs and checks what the app in front receives. Run it with tests/run.sh, under Wine only.
#include <windows.h>
#include <cstdio>
#include <string>
#include <vector>
using std::string;
using std::vector;

static vector<string> got;
static int failures = 0, checks = 0;

static string name(WPARAM k) {
    switch (k) {
    case VK_LEFT: return "Left"; case VK_RIGHT: return "Right"; case VK_UP: return "Up"; case VK_DOWN: return "Down";
    case VK_HOME: return "Home"; case VK_END: return "End"; case VK_BACK: return "Backspace"; case VK_TAB: return "Tab";
    case VK_F3: return "F3"; case VK_F4: return "F4"; case VK_SPACE: return "Space";
    }
    return string(1, (char)k);
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_KEYDOWN || m == WM_SYSKEYDOWN) {
        if (w == VK_CONTROL || w == VK_SHIFT || w == VK_MENU || w == 0xE8) return DefWindowProcW(h, m, w, l);
        string s;
        if (GetKeyState(VK_CONTROL) < 0) s += "Ctrl+";
        if (GetKeyState(VK_MENU) < 0) s += "Alt+";
        if (GetKeyState(VK_SHIFT) < 0) s += "Shift+";
        got.push_back(s + name(w));
        if (w == VK_F4 || w == VK_TAB || w == VK_SPACE) return 0;
    }
    // Letting go of a lone Alt opens the menu bar. With a letter it is only Windows looking for an underlined menu name.
    if (m == WM_SYSCOMMAND && (w & 0xFFF0) == SC_KEYMENU) { if (!l) got.push_back("MENU"); return 0; }
    return DefWindowProcW(h, m, w, l);
}
static void pump(int ms) {
    DWORD end = GetTickCount() + ms;
    MSG m;
    do {
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(2);
    } while ((int)(end - GetTickCount()) > 0);
}
static void key(WORD vk, bool up, bool ext = false) {
    INPUT i{};
    i.type = INPUT_KEYBOARD;
    i.ki.wVk = vk;
    i.ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    if (vk >= VK_PRIOR && vk <= VK_DOWN) ext = !ext; // real arrow keys are "extended"; pass true for the number pad
    i.ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (ext || vk == VK_RMENU ? KEYEVENTF_EXTENDEDKEY : 0);
    SendInput(1, &i, sizeof i);
    pump(6);
}
static void check(const string& what, const string& want) {
    pump(25);
    string s;
    for (auto& g : got) s += (s.empty() ? "" : " ") + g;
    got.clear();
    for (int k : {VK_MENU, VK_CONTROL, VK_SHIFT}) if (GetAsyncKeyState(k) & 0x8000) s += " [modifier stuck]";
    checks++;
    if (s != want) failures++;
    printf("%s  %-34s %s%s\n", s == want ? "ok  " : "FAIL", what.c_str(), s.c_str(), s == want ? "" : ("   wanted " + want).c_str());
}
static void press(vector<WORD> keys) {
    for (WORD k : keys) key(k, false);
    for (auto k = keys.rbegin(); k != keys.rend(); ++k) key(*k, true);
}
static HWND window(const wchar_t* cls, bool front = true) {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.hInstance = GetModuleHandleW(nullptr);
    c.lpszClassName = cls;
    RegisterClassW(&c);
    HWND h = CreateWindowExW(0, cls, cls, WS_OVERLAPPEDWINDOW | (front ? WS_VISIBLE : 0), 200, 200, 300, 200, nullptr, nullptr, c.hInstance, nullptr);
    if (front) { SetForegroundWindow(h); SetFocus(h); }
    pump(300);
    return h;
}
static void click(HWND h, int x, int y) {
    RECT r;
    GetWindowRect(h, &r);
    SetCursorPos(r.left + x, r.top + y);
    pump(150);
    for (DWORD f : {MOUSEEVENTF_LEFTDOWN, MOUSEEVENTF_LEFTUP}) {
        INPUT i{};
        i.type = INPUT_MOUSE;
        i.mi.dwFlags = f;
        SendInput(1, &i, sizeof i);
        pump(150);
    }
}
static void toggle() { // logo menu > Mac Keyboard Shortcuts, at 100% scale
    click(FindWindowW(L"DockBarMenuBar", nullptr), 20, 14);
    HWND menu = FindWindowW(L"DockBarMenu", nullptr);
    if (!menu) { puts("FAIL  the logo menu did not open"); failures++; return; }
    click(menu, 100, 234);
    pump(200);
    got.clear();
}

// Both starting DockBar in a fresh Wine prefix and indexing the first results take a variable amount of time.
template<class F> static bool expect(const char* what, F test, int timeout = 3000) {
    checks++;
    ULONGLONG end = GetTickCount64() + timeout;
    do {
        pump(20);
        if (test()) { printf("ok    %s\n", what); return true; }
    } while (GetTickCount64() < end);
    failures++;
    printf("FAIL  %s\n", what);
    return false;
}
static std::wstring clipboard() {
    std::wstring result;
    if (OpenClipboard(nullptr)) {
        HANDLE data = GetClipboardData(CF_UNICODETEXT);
        if (auto text = (const wchar_t*)GlobalLock(data)) { result = text; GlobalUnlock(data); }
        CloseClipboard();
    }
    return result;
}
static void spotlight(HWND app) {
    const WORD A = VK_LMENU, C = VK_LCONTROL;
    HWND target = window(L"Paper Crane Budget");
    SetForegroundWindow(app); pump(100); got.clear();
    std::wstring path = std::wstring(_wgetenv(L"USERPROFILE")) + L"\\Caf\u00e9 budget.pdf";
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) { puts("FAIL  could not create the sample PDF"); failures++; return; }
    CloseHandle(file);

    auto panel = [] { return FindWindowW(L"DockBarSpotlight", nullptr); };
    key(A, false); key(VK_SPACE, false); key(VK_SPACE, false); key(VK_SPACE, true); key(A, true);
    check("Alt+Space held down", "");
    if (expect("Spotlight opened once", [&] { return panel() && GetForegroundWindow() == panel(); })) {
        HWND edit = FindWindowExW(panel(), nullptr, L"Edit", nullptr);
        HWND list = FindWindowExW(panel(), nullptr, L"ListBox", nullptr);
        auto reopen = [&] {
            press({A, VK_SPACE});
            expect("Spotlight reopens", [&] { return panel() && GetForegroundWindow() == panel(); });
            edit = FindWindowExW(panel(), nullptr, L"Edit", nullptr);
            list = FindWindowExW(panel(), nullptr, L"ListBox", nullptr);
        };
        auto query = [&](const wchar_t* text) { SendMessageW(edit, WM_SETTEXT, 0, (LPARAM)text); };
        auto first = [&](const wchar_t* name) {
            WCHAR text[1024] = {};
            return SendMessageW(list, LB_GETTEXT, 0, (LPARAM)text) > 0 && !wcscmp(text, name);
        };
        for (char c : string("NOTPEAD")) press({(WORD)c});
        expect("Transposed letters find Notepad first", [&] { return first(L"Notepad"); });
        query(L"file:pdf cafe");
        expect("Reordered terms and accents find the PDF", [&] { return first(L"Caf\u00e9 budget.pdf"); });
        query(L"app:cafe");
        expect("App filter excludes files", [&] { return SendMessageW(list, LB_GETCOUNT, 0, 0) == 0; });
        query(L"settings:volume");
        expect("Volume finds Sound settings", [&] { return first(L"Sound"); });
        query(L"budget");
        expect("Window and file both match", [&] { return first(L"Paper Crane Budget") && SendMessageW(list, LB_GETCOUNT, 0, 0) == 2; });
        press({VK_DOWN});
        expect("Down selects the next match", [&] { return SendMessageW(list, LB_GETCURSEL, 0, 0) == 1; });
        press({C, 'F'});
        expect("Ctrl+F keeps the query and excludes windows", [&] { return first(L"Caf\u00e9 budget.pdf") && SendMessageW(list, LB_GETCOUNT, 0, 0) == 1; });
        press({VK_ESCAPE});
        expect("Esc returns focus", [&] { return !panel() && GetForegroundWindow() == app; });
        std::wstring renamed = std::wstring(_wgetenv(L"USERPROFILE")) + L"\\Caf\u00e9 spring.pdf";
        if (MoveFileW(path.c_str(), renamed.c_str())) path = renamed;
        else { puts("FAIL  could not rename the sample PDF"); failures++; }
        reopen();
        query(L"file:pdf cafe");
        expect("Renamed file appears on reopen", [&] { return first(L"Caf\u00e9 spring.pdf"); });
        press({C, VK_LSHIFT, 'C'});
        expect("Copy path keeps the full Unicode name", [&] { return !panel() && GetForegroundWindow() == app && clipboard() == path; });

        reopen();
        query(L"? C++ & C#");
        expect("Explicit web search", [&] { return first(L"Search the Web"); });
        query(L"2^3^2");
        expect("Powers group right to left", [&] { return first(L"512"); });
        query(L"= 9 / 0");
        press({VK_RETURN});
        expect("No stale answer on division by zero", [&] { return panel() && !SendMessageW(list, LB_GETCOUNT, 0, 0) && clipboard() == path; });
        query(L"12.5% of (320 - 8 * 5)");
        press({VK_RETURN});
        expect("Enter copies just the calculated answer", [&] { return !panel() && clipboard() == L"35" && GetForegroundWindow() == app; });

        reopen();
        press({C, 'N'});
        auto body = [&] {
            HWND h = FindWindowExW(panel(), nullptr, L"Edit", nullptr);
            return h == edit ? FindWindowExW(panel(), h, L"Edit", nullptr) : h;
        };
        if (expect("Ctrl+N opens the snippet editor", [&] { return body() != nullptr; })) {
            const wchar_t* code = L"if (ready) {\r\n\tlog(\"Caf\u00e9\");\r\n}";
            query(L"Log state");
            SendMessageW(body(), WM_SETTEXT, 0, (LPARAM)code);
            press({C, VK_RETURN});
            expect("Saved snippet is searchable immediately", [&] { return first(L"Log state"); });
            press({C, 'E'});
            expect("Ctrl+E edits the saved snippet", [&] { return body() != nullptr; });
            query(L"Report state");
            press({C, 'S'});
            expect("Renamed snippet", [&] { return first(L"Report state"); });
            press({VK_ESCAPE});
            reopen();
            query(L";ready");
            expect("Find the snippet by code after reopening", [&] { return first(L"Report state") && SendMessageW(list, LB_GETCOUNT, 0, 0) == 1; });
            got.clear();
            press({C, VK_RETURN});
            expect("Snippet keeps tabs, newlines and Unicode", [&] { return !panel() && clipboard() == code && !got.empty(); });
            check("Paste into the previous app", "Ctrl+V");
        }

        // The two test windows belong to the same app, Notepad is a different app.
        WinExec("notepad.exe", SW_SHOW);
        HWND other = nullptr;
        if (expect("Opened another app", [&] { other = FindWindowW(L"Notepad", nullptr); return IsWindowVisible(other); })) {
            SetForegroundWindow(app); pump(100);
            reopen();
            query(L"desktop");
            expect("Show Desktop ranks above the Desktop folder", [&] { return first(L"Show Desktop"); });
            query(L">minimize all");
            expect("Minimize all includes the current app", [&] { return first(L"Show Desktop"); });
            query(L"minimize");
            expect("Minimize Others ranks first", [&] { return first(L"Minimize Others"); });
            press({VK_RETURN});
            expect("Only the other app is minimized", [&] { return IsIconic(other) && !IsIconic(app) && !IsIconic(target) && GetForegroundWindow() == app; });
            SendMessageW(other, WM_CLOSE, 0, 0);
        }
        reopen();
        press({A, VK_SPACE});
        expect("Alt+Space closes Spotlight", [&] { return !panel() && GetForegroundWindow() == app; });
        reopen();
        for (char c : string("PCB")) press({(WORD)c});
        press({VK_RETURN});
        expect("Initials and Enter switch windows", [&] { return !panel() && GetForegroundWindow() == target; });
    }
    DeleteFileW(path.c_str());
    DestroyWindow(target); SetForegroundWindow(app); pump(100); got.clear();
}

int main(int argc, char** argv) {
    if (!GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version")) { puts("This test types keys, so it only runs under Wine."); return 2; }
    if (!expect("DockBar has drawn its first frame", [] {
        RECT r;
        return GetWindowRect(FindWindowW(L"DockBarDock", nullptr), &r) && r.right - r.left > 1;
    }, 30000)) return 1;
    const WORD A = VK_LMENU, S = VK_LSHIFT, C = VK_LCONTROL;
    HWND app = window(L"PlainApp");
    if (GetForegroundWindow() != app) { puts("FAIL  the test window is not in front"); return 1; }
    press({'X'}); check("X", "X");
    if (argc > 1 && string(argv[1]) == "off") {
        press({A, 'C'}); check("Alt+C", "Alt+C");
        press({A, VK_LEFT}); check("Alt+Left", "Alt+Left");
        press({A, VK_SPACE}); check("Alt+Space", "Alt+Space");
        press({A}); check("Alt alone", "MENU");
        toggle();
        press({A, 'C'}); check("Turned on in the menu: Alt+C", "Ctrl+C");
        printf("%d of %d checks passed\n", checks - failures, checks);
        return failures != 0;
    }
    for (char k : string("ABCFILNOPRSTUVWXZ")) { press({A, (WORD)k}); check(string("Alt+") + k, string("Ctrl+") + k); }
    press({A, 'G'}); check("Alt+G", "F3");
    press({A, 'Q'}); check("Alt+Q", "Alt+F4");
    press({A, S, 'Z'}); check("Alt+Shift+Z", "Ctrl+Y");
    press({A, S, 'S'}); check("Alt+Shift+S", "Ctrl+Shift+S");
    press({A, VK_RSHIFT, 'T'}); check("Alt+right Shift+T", "Ctrl+Shift+T");
    press({A, VK_LEFT}); check("Alt+Left", "Home");
    press({A, VK_RIGHT}); check("Alt+Right", "End");
    press({A, VK_UP}); check("Alt+Up", "Ctrl+Home");
    press({A, VK_DOWN}); check("Alt+Down", "Ctrl+End");
    press({A, VK_BACK}); check("Alt+Backspace", "Shift+Home Backspace");
    press({VK_RMENU, 'V'}); check("right Alt+V", "Ctrl+V");

    // Alt keeps working while it stays down.
    key(A, false); press({'C'}); press({VK_TAB}); press({'V'}); key(A, true);
    check("Alt held: C, Tab, V", "Ctrl+C Alt+Tab Ctrl+V");
    key(A, false); key('Z', false); key('Z', false); key('Z', false); key('Z', true); key(A, true);
    check("Alt+Z held down (repeats)", "Ctrl+Z Ctrl+Z Ctrl+Z");
    key(A, false); key('W', false); key('W', false); key('W', false); key('W', true); key(A, true);
    check("Alt+W held down (once)", "Ctrl+W");
    key(A, false); key('V', false); key(A, true); key('V', false); key('V', true);
    check("Alt let go before V", "Ctrl+V");
    press({'V'}); check("V afterwards", "V");
    key(A, false); key(S, false); key('Z', false); key('Z', true); press({'Z'}); key(S, true); press({'Z'}); key(A, true);
    check("Alt+Shift+Z twice, then Alt+Z", "Ctrl+Y Ctrl+Y Ctrl+Z");

    // Everything else is left alone.
    press({A}); check("Alt alone", "MENU");
    press({'C'}); check("C", "C");
    press({C, 'C'}); check("Ctrl+C", "Ctrl+C");
    press({C, A, 'C'}); check("Ctrl+Alt+C (also AltGr)", "Ctrl+Alt+C");
    press({A, S, 'C'}); check("Alt+Shift+C", "Alt+Shift+C");
    press({C, A, VK_SPACE}); check("Ctrl+Alt+Space", "Ctrl+Alt+Space");
    press({A, S, VK_SPACE}); check("Alt+Shift+Space", "Alt+Shift+Space");
    press({A, 'K'}); check("Alt+K", "Alt+K");
    press({A, VK_TAB}); check("Alt+Tab", "Alt+Tab");
    key(A, false); key(VK_LEFT, false, true); key(VK_LEFT, true, true); key(A, true);
    check("Alt+number pad 4", "Alt+Left");

    HWND desk = window(L"DeskflowDesk", false);
    press({A, 'C'}); check("Deskflow idle: Alt+C", "Ctrl+C");
    ShowWindow(desk, SW_SHOWNOACTIVATE); SetForegroundWindow(app); pump(200); got.clear();
    press({A, 'C'}); check("Deskflow on another PC: Alt+C", "Alt+C");
    press({A, VK_SPACE}); check("Deskflow on another PC: Alt+Space", "Alt+Space");
    DestroyWindow(desk); SetForegroundWindow(app); pump(200); got.clear();

    spotlight(app);
    press({A, 'M'}); pump(400);
    check("Alt+M", "");
    checks++;
    if (!IsIconic(app)) { failures++; puts("FAIL  Alt+M did not minimise the window"); } else puts("ok    Alt+M minimised the window");

    window(L"CASCADIA_HOSTING_WINDOW_CLASS"); got.clear();
    press({A, 'C'}); check("Terminal: Alt+C", "Ctrl+Shift+C");
    press({A, 'V'}); check("Terminal: Alt+V", "Ctrl+Shift+V");
    press({A, 'A'}); check("Terminal: Alt+A", "Ctrl+A");
    toggle();
    press({A, 'C'}); check("Turned off in the menu: Alt+C", "Alt+C");
    printf("%d of %d checks passed\n", checks - failures, checks);
    return failures != 0;
}
