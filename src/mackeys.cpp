// Optional Mac-style shortcuts: Alt acts as the Command key, so Alt+C copies and Alt+V pastes.
#include "common.h"
#include <future>
#include <thread>

struct Shortcut {
    WORD key;
    bool shift;                  // pressed together with Alt
    vector<vector<WORD>> send;   // key combinations, one after another; empty for actions DockBar handles itself
    bool once = false;           // ignore auto-repeat, so holding the key cannot close or open several things
    bool shiftInTerminal = false;
};
static const WORD C = VK_CONTROL, SH = VK_SHIFT;
static const Shortcut SHORTCUTS[] = {
    {'A', false, {{C, 'A'}}},
    {'B', false, {{C, 'B'}}},
    {'C', false, {{C, 'C'}}, false, true}, // in a terminal, plain Ctrl+C would stop the running command
    {'F', false, {{C, 'F'}}},
    {'G', false, {{VK_F3}}},
    {'I', false, {{C, 'I'}}},
    {'L', false, {{C, 'L'}}},
    {'M', false, {}, true},
    {'N', false, {{C, 'N'}}, true},
    {'O', false, {{C, 'O'}}, true},
    {'P', false, {{C, 'P'}}, true},
    {'Q', false, {{VK_MENU, VK_F4}}, true},
    {'R', false, {{C, 'R'}}, true},
    {'S', false, {{C, 'S'}}, true},
    {'S', true, {{C, SH, 'S'}}, true},
    {'T', false, {{C, 'T'}}, true},
    {'T', true, {{C, SH, 'T'}}, true},
    {'U', false, {{C, 'U'}}},
    {'V', false, {{C, 'V'}}, false, true},
    {'W', false, {{C, 'W'}}, true},
    {'X', false, {{C, 'X'}}},
    {'Z', false, {{C, 'Z'}}},
    {'Z', true, {{C, 'Y'}}},
    {VK_LEFT, false, {{VK_HOME}}},
    {VK_RIGHT, false, {{VK_END}}},
    {VK_UP, false, {{C, VK_HOME}}},
    {VK_DOWN, false, {{C, VK_END}}},
    {VK_BACK, false, {{SH, VK_HOME}, {VK_BACK}}},
    {VK_SPACE, false, {}, true},
};

static std::thread sThread;
static DWORD sThreadId;
static DWORD sHeld[256];         // when each key we swallowed was last pressed; 0 = not held

static bool down(int vk) { return GetAsyncKeyState(vk) & 0x8000; }

// Deskflow shares one keyboard between computers. It shows this window only while another computer has the keyboard.
static bool keyboardIsElsewhere() {
    HWND h = FindWindowW(L"DeskflowDesk", nullptr);
    return h && IsWindowVisible(h);
}

static void perform(const Shortcut& s) {
    vector<KeyEvent> e;
    auto tap = [&](const vector<WORD>& keys) {
        for (WORD k : keys) e.push_back({k, false});
        for (auto k = keys.rbegin(); k != keys.rend(); ++k) e.push_back({*k, true});
    };
    // Apps open their menu bar when Alt goes up with no other key in between; an unassigned key prevents that.
    const vector<WORD> mask = {0xE8};
    HWND front = GetForegroundWindow();
    if (s.send.empty()) {
        tap(mask);
        sendKeyEvents(e);
        if (s.key == VK_SPACE) { PostMessageW(gCtl, WM_SPOTLIGHT, 0, 0); return; }
        HWND w = front ? GetAncestor(front, GA_ROOTOWNER) : nullptr;
        if (w && isAppWindow(w)) ShowWindowAsync(w, SW_MINIMIZE);
        return;
    }
    vector<WORD> held; // lifted for the shortcut, then put back, so Alt+C, Alt+Tab works without letting go
    for (WORD k : {VK_LMENU, VK_RMENU, VK_LSHIFT, VK_RSHIFT}) if (down(k)) held.push_back(k);
    tap(mask);
    for (WORD k : held) e.push_back({k, true});
    bool terminal = s.shiftInTerminal && isTerminal(front);
    for (auto keys : s.send) {
        if (terminal) keys.insert(keys.begin() + 1, SH);
        tap(keys);
    }
    for (WORD k : held) e.push_back({k, false});
    tap(mask);
    sendKeyEvents(e);
}

static bool handle(const KBDLLHOOKSTRUCT& k) { // true = swallow this key
    if (k.dwExtraInfo == OUR_KEYS || k.vkCode > 255) return false;
    DWORD& held = sHeld[k.vkCode];
    if (k.flags & LLKHF_UP) {
        bool ours = held != 0;
        held = 0;
        return ours;
    }
    // Windows waits at most a second before repeating a key. After longer than that, its release went unseen.
    bool repeat = held && k.time - held < 1500;
    held = 0;
    auto swallow = [&] { held = k.time ? k.time : 1; return true; };
    bool command = down(VK_MENU) && !down(VK_CONTROL) && !down(VK_LWIN) && !down(VK_RWIN);
    if (!command) return repeat && swallow(); // Alt was released first; do not type the letter
    bool arrow = k.vkCode >= VK_LEFT && k.vkCode <= VK_DOWN;
    if (arrow && !(k.flags & LLKHF_EXTENDED)) return false; // number pad, used for Alt codes
    for (auto& s : SHORTCUTS) {
        if (s.key != k.vkCode || s.shift != down(VK_SHIFT)) continue;
        if (keyboardIsElsewhere()) return false;
        if (!(repeat && s.once)) perform(s);
        return swallow();
    }
    return false;
}
static LRESULT CALLBACK onKey(int code, WPARAM w, LPARAM l) {
    if (code == HC_ACTION && handle(*(KBDLLHOOKSTRUCT*)l)) return 1;
    return CallNextHookEx(nullptr, code, w, l);
}

bool macKeysOn() { return gOn ? sThread.joinable() : regGet(L"MacKeys", 0) != 0; }
bool macKeysStart() {
    if (sThread.joinable()) return true;
    // Windows drops a keyboard hook that answers slowly, so it must not wait for the drawing on the main thread.
    std::promise<bool> ready;
    auto ok = ready.get_future();
    sThread = std::thread([ready = std::move(ready)]() mutable {
        sThreadId = GetCurrentThreadId();
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        memset(sHeld, 0, sizeof sHeld);
        MSG m;
        PeekMessageW(&m, nullptr, WM_USER, WM_USER, PM_NOREMOVE); // creates the queue that macKeysStop posts to
        HHOOK h = SetWindowsHookExW(WH_KEYBOARD_LL, onKey, gInst, 0);
        ready.set_value(h != nullptr);
        if (!h) return;
        while (GetMessageW(&m, nullptr, 0, 0) > 0) {}
        UnhookWindowsHookEx(h);
    });
    if (ok.get()) return true;
    sThread.join();
    return false;
}
void macKeysStop() {
    if (!sThread.joinable()) return;
    PostThreadMessageW(sThreadId, WM_QUIT, 0, 0);
    sThread.join();
}
