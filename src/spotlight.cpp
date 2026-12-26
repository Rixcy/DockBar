// Spotlight. Only the edit control sees keystrokes. The index contains names, never file contents or a search history.
#include "common.h"
#include "calculator.h"
#include <shlwapi.h>
#include <condition_variable>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>

namespace {
using View = std::wstring_view;
enum Kind { APP, WINDOW, SETTING, FOLDER, FILE_ITEM, COMMAND, SNIPPET, ANSWER, WEB };
// Order in All Commands. Put actions that aren't already on the home screen first.
enum Action { OPEN, MINIMIZE_OTHERS, SHOW_DESKTOP, MINIMIZE_WINDOW, ZOOM_WINDOW, LEFT_HALF, RIGHT_HALF,
              CLIPBOARD_HISTORY, EMOJI, SCREENSHOT, TASK_VIEW, NEW_SNIPPET,
              FIND_FILES, FIND_SNIPPETS, CALCULATE, SEARCH_WEB, ALL_COMMANDS };

wstring trim(const wstring& text) {
    size_t start = text.find_first_not_of(L" \t\r\n");
    return start == wstring::npos ? L"" : text.substr(start, text.find_last_not_of(L" \t\r\n") - start + 1);
}

// Fold once per name, rather than once per keystroke. Keep symbols such as the + in Notepad++.
wstring words(wstring s) {
    if (std::any_of(s.begin(), s.end(), [](wchar_t c) { return c > 127; })) {
        wstring decomp(s.size() * 3, 0);
        int n = FoldStringW(MAP_COMPOSITE, s.data(), (int)s.size(), decomp.data(), (int)decomp.size());
        if (n > 0) { decomp.resize(n); s = std::move(decomp); }
    }
    s = lower(std::move(s));
    size_t n = 0;
    for (wchar_t c : s) {
        if (c >= 0x300 && c <= 0x36f) continue;
        if (c <= L' ' || wcschr(L".-_/\\()[]:,\u2013\u2014", c)) {
            if (n && s[n - 1] != L' ') s[n++] = L' ';
        } else s[n++] = c;
    }
    if (n && s[n - 1] == L' ') n--;
    s.resize(n);
    return s;
}

struct Entry {
    Kind kind;
    Action action = OPEN;
    wstring name, target; // path, URI, app name, command description or text to copy/search
    wstring key, alias;
    HWND window = nullptr;
    std::shared_ptr<Pin> pin;
    ULONGLONG changed = 0;

    Entry(Kind k, const wstring& n, const wstring& t, const wstring& a = L"")
        : kind(k), name(n), target(t), key(words(n)), alias(words(a)) {}
    Entry(Action act, const wchar_t* n, const wchar_t* detail, const wchar_t* keywords)
        : Entry(COMMAND, n, detail, keywords) { action = act; }
};
using Entries = vector<Entry>;

const Entries home = {
    {FIND_FILES, L"Search Files", L"Browse recent files or type a name or extension", L"files find documents recent"},
    {FIND_SNIPPETS, L"Search Snippets", L"Find or create a reusable block of code or text", L"snippets find code templates"},
    {CALCULATE, L"Calculator", L"Try (48 + 12) / 5 or 15% of 80", L"calc calculate math percentage"},
    {SEARCH_WEB, L"Search the Web", L"Use your default browser", L"web internet online browser google"},
    {ALL_COMMANDS, L"All Commands", L"Window controls, clipboard history and more", L"commands list actions shortcuts"},
};

// ---------- Matching ----------
int takeScope(wstring& text) {
    for (auto [prefix, kind] : {std::pair{L"app:", APP}, {L"window:", WINDOW}, {L"file:", FILE_ITEM}, {L"folder:", FOLDER},
                               {L"settings:", SETTING}, {L">", COMMAND}, {L"command:", COMMAND}, {L";", SNIPPET},
                               {L"snippet:", SNIPPET}, {L"?", WEB}, {L"web:", WEB}, {L"=", ANSWER}, {L"calc:", ANSWER}}) {
        size_t n = wcslen(prefix);
        if (!_wcsnicmp(text.c_str(), prefix, n)) { text.erase(0, n); return kind; }
    }
    return -1;
}

// One insertion, deletion, substitution or adjacent swap in the word being typed, including an unfinished word.
bool typo(View q, View word) {
    if (word.size() + 1 < q.size()) return false;
    size_t i = 0;
    while (i < q.size() && i < word.size() && q[i] == word[i]) i++;
    q.remove_prefix(i);
    word.remove_prefix(i);
    if (q.empty() || word.empty()) return true;
    auto starts = [](View a, View b) { return a.substr(0, b.size()) == b; };
    return starts(word, q.substr(1)) || starts(word.substr(1), q) || starts(word.substr(1), q.substr(1)) ||
           (q.size() > 1 && word.size() > 1 && word[1] == q[0] && word[0] == q[1] && starts(word.substr(2), q.substr(2)));
}

int termScore(View text, View q) {
    size_t pos = text.find(q);
    if (pos == 0) return text.size() == q.size() ? 1200 : text[q.size()] == L' ' ? 1060 : 1000;
    if (pos != View::npos && text[pos - 1] == L' ') return 930;
    if (q.size() == 1) return pos == View::npos ? 0 : 650;

    // Match initials and short forms like "vsc" and "vscode" against Visual Studio Code.
    size_t initial = 0;
    int score = pos == View::npos ? 0 : 730;
    for (View rest = text; !rest.empty();) {
        View word = rest.substr(0, rest.find(L' '));
        if (word.substr(0, q.size()) == q) return 930;
        size_t i = 0;
        while (i < word.size() && word[i] == q[initial]) {
            if (++initial == q.size()) return 870;
            i++;
        }
        if (score < 560 && q.size() >= 4 && typo(q, word)) score = 560;
        // Let "ntpd" find Notepad, but don't piece "note" together from Windows Update.
        if (!score && q.size() >= 3 && word.size() > q.size() && word[0] == q[0]) {
            size_t j = 1;
            for (size_t k = 1; k < min(word.size(), q.size() * 3); k++) {
                if (word[k] == q[j] && ++j == q.size()) {
                    score = 480 - (int)min<size_t>((k + 1 - j) * 10, 200);
                    break;
                }
            }
        }
        if (word.size() == rest.size()) break;
        rest.remove_prefix(word.size() + 1);
    }
    return score;
}

Entries rank(wstring q, const Entries& live, const Entries& apps, const Entries& files) {
    int filter = takeScope(q);
    q = words(std::move(q));
    if (q.empty() && filter < 0) return {};
    vector<View> terms;
    for (size_t i = 0; i < q.size();) {
        size_t end = min(q.size(), q.find(L' ', i));
        terms.emplace_back(q.data() + i, end - i);
        i = end + 1;
    }
    struct Match { int score; const Entry* item; };
    vector<Match> matches;
    std::set<wstring> seen;
    vector<const Entries*> sources{&live};
    if (filter < 0 || filter == APP) sources.push_back(&apps);
    if (filter < 0 || filter == FILE_ITEM || filter == FOLDER) sources.push_back(&files);
    for (auto list : sources) for (auto& e : *list) {
        if (filter == COMMAND && e.action == ALL_COMMANDS) continue;
        if (filter == SNIPPET && e.action == NEW_SNIPPET && q.empty()) matches.push_back({-1, &e});
        if (filter >= 0 && filter != e.kind) continue;
        int score = 0;
        bool named = false;
        for (auto t : terms) {
            int part = termScore(e.key, t);
            if (part) named = true;
            if (e.kind == SNIPPET) {
                if (!part && e.alias.find(t) != wstring::npos) part = 400;
            } else if (!e.alias.empty() && (list != &files || terms.size() > 1)) part = max(part, termScore(e.alias, t) - 140);
            if (!part) { score = 0; break; }
            score += part;
        }
        if (!terms.empty()) {
            if (!score || (!named && list == &files)) continue;
            score /= (int)terms.size();
            // The first keyword is a short command ("desktop"). Prefer phrases like "minimize all" to scattered words.
            if (q == e.key || (e.kind == COMMAND && q == View(e.alias).substr(0, e.alias.find(L' ')))) score = 1250;
            else if (terms.size() > 1 && (e.key.find(q) == 0 || (e.kind == COMMAND && e.alias.find(q) != wstring::npos))) score = 1100;
        }
        // Prefer a pin to another copy of the same launcher in Start or AppsFolder.
        if ((e.kind == APP || e.kind == SETTING) && !seen.insert(e.key).second) continue;
        if (e.kind == APP) score += e.pin ? 90 : 70;
        if (e.kind == WINDOW || e.kind == SETTING) score += 40;
        if (e.kind == SNIPPET && named) score += 100;
        if (e.kind == COMMAND) {
            // Browse in command order. A deliberate command should beat an approximate filename match.
            if (q.empty()) score = -(int)e.action;
            else if (score >= 700) score += 110;
        }
        matches.push_back({score, &e});
    }
    size_t n = min<size_t>(matches.size(), 50);
    std::partial_sort(matches.begin(), matches.begin() + n, matches.end(), [](const Match& a, const Match& b) {
        if (a.score != b.score) return a.score > b.score;
        const Entry &x = *a.item, &y = *b.item;
        if (x.changed != y.changed) return x.changed > y.changed;
        if (x.key.size() != y.key.size()) return x.key.size() < y.key.size();
        if (x.key != y.key) return x.key < y.key;
        return x.target < y.target;
    });
    Entries result;
    for (size_t i = 0; i < n; i++) result.push_back(*matches[i].item);
    return result;
}

// ---------- Sources ----------
// A value per snippet keeps newlines and tabs intact and lets Windows remove them with DockBar's settings.
constexpr auto SNIPPETS = L"Software\\DockBar\\Snippets";
constexpr int NAME_LIMIT = 80, CODE_LIMIT = 32767;
void loadSnippets(Entries& v) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, SNIPPETS, 0, KEY_QUERY_VALUE, &key)) return;
    WCHAR name[NAME_LIMIT + 1];
    wstring body(CODE_LIMIT + 1, 0);
    for (DWORD i = 0;; i++) {
        DWORD len = ARRAYSIZE(name), bytes = (DWORD)body.size() * sizeof(WCHAR), type;
        LSTATUS status = RegEnumValueW(key, i, name, &len, nullptr, &type, (BYTE*)body.data(), &bytes);
        if (status == ERROR_MORE_DATA) continue;
        if (status != ERROR_SUCCESS) break;
        if (type != REG_SZ || !len || bytes < 2 * sizeof(WCHAR) || body[bytes / sizeof(WCHAR) - 1]) continue;
        v.emplace_back(SNIPPET, name, body.c_str());
        v.back().alias = words(v.back().target);
    }
    RegCloseKey(key);
}

// These change between openings. Read the window and app caches on their owning (UI) thread.
Entries currentItems(HWND app) {
    Entries v = home;
    v.emplace_back(NEW_SNIPPET, L"Create Snippet", L"Save code or text under a short name", L"new add save code template");
    if (app) {
        wstring keep = L"Keep all windows of " + appName(identOf(app)) + L" visible";
        v.emplace_back(MINIMIZE_OTHERS, L"Minimize Others", keep.c_str(), L"minimise hide all but except frontmost current active application apps windows focus");
        v.emplace_back(MINIMIZE_WINDOW, L"Minimize Window", L"Hide the front window", L"current active minimise");
        v.emplace_back(ZOOM_WINDOW, IsZoomed(app) ? L"Restore Window" : L"Maximize Window", L"Toggle the size of the front window", L"maximise zoom restore maximize");
        v.emplace_back(LEFT_HALF, L"Left Half", L"Snap the front window to the left", L"tile split snap window");
        v.emplace_back(RIGHT_HALF, L"Right Half", L"Snap the front window to the right", L"tile split snap window");
    }
    v.emplace_back(SHOW_DESKTOP, L"Show Desktop", L"Hide all windows or bring them back", L"desktop minimize all windows minimise all windows go back to");
    v.emplace_back(CLIPBOARD_HISTORY, L"Clipboard History", L"Open Windows clipboard history", L"clipboard copy paste recent");
    v.emplace_back(EMOJI, L"Emoji & Symbols", L"Open the Windows emoji picker", L"insert emoticons characters");
    v.emplace_back(SCREENSHOT, L"Take Screenshot", L"Select an area to capture", L"screenshot snip screen capture region");
    v.emplace_back(TASK_VIEW, L"Task View", L"Switch windows and virtual desktops", L"overview mission control");
    loadSnippets(v);
    for (auto& slot : loadDockLayout()) {
        if (!slot.runningKey.empty()) continue;
        auto& p = slot.pin;
        if (p.aumid == L"@separator" || p.name.empty()) continue;
        v.emplace_back(APP, p.name, p.target, stem(p.exe));
        v.back().pin = std::make_shared<Pin>(std::move(p));
    }
    for (HWND h : appWindows()) {
        WCHAR title[512];
        if (!GetWindowTextW(h, title, ARRAYSIZE(title))) continue;
        auto p = pinFromIdent(identOf(h));
        v.emplace_back(WINDOW, title, p.name, p.name);
        v.back().window = h;
        v.back().pin = std::make_shared<Pin>(std::move(p));
    }
    v.emplace_back(SETTING, L"DockBar Settings", L"", L"preferences dock menu bar icons theme");
    v.emplace_back(SETTING, L"Settings", L"ms-settings:", L"windows system preferences");
    v.emplace_back(SETTING, L"Display", L"ms-settings:display", L"screen brightness resolution monitors");
    v.emplace_back(SETTING, L"Sound", L"ms-settings:sound", L"audio volume speakers microphone");
    v.emplace_back(SETTING, L"Bluetooth & devices", L"ms-settings:bluetooth", L"headphones pairing");
    v.emplace_back(SETTING, L"Wi-Fi", L"ms-settings:network-wifi", L"wifi wireless network internet");
    v.emplace_back(SETTING, L"Installed apps", L"ms-settings:appsfeatures", L"uninstall programs");
    v.emplace_back(SETTING, L"Power & battery", L"ms-settings:powersleep", L"sleep energy");
    v.emplace_back(SETTING, L"Personalisation", L"ms-settings:personalization", L"wallpaper background themes colours");
    v.emplace_back(SETTING, L"Windows Update", L"ms-settings:windowsupdate");
    return v;
}

// Store apps don't necessarily have a shortcut file. Their parsing name inside AppsFolder is their launch ID.
void storeApps(Entries& apps, const std::atomic<bool>& stop) {
    IShellItem* folder = nullptr;
    if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_IShellItem, (void**)&folder))) return;
    IEnumShellItems* items = nullptr;
    folder->BindToHandler(nullptr, BHID_EnumItems, IID_IEnumShellItems, (void**)&items);
    folder->Release();
    if (!items) return;
    IShellItem* item;
    while (!stop && items->Next(1, &item, nullptr) == S_OK) {
        PWSTR name = nullptr, id = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &id)) && id && wcschr(id, L'!') &&
            SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && name && *name)
            apps.emplace_back(APP, name, wstring(L"shell:AppsFolder\\") + id);
        CoTaskMemFree(id);
        CoTaskMemFree(name);
        item->Release();
    }
    items->Release();
}

// Breadth first, so one deep project cannot crowd out the other folders. Don't follow junctions or visit network drives.
void scan(Entries& v, bool programs, const std::atomic<bool>& stop, vector<HANDLE>& watches) {
    vector<wstring> dirs;
    std::set<wstring> roots;
    auto add = [&](REFKNOWNFOLDERID id) {
        wstring path = knownFolder(id);
        if (path.size() <= 3 || path[1] != L':' || GetDriveTypeW(path.substr(0, 3).c_str()) != DRIVE_FIXED) return;
        if (!roots.insert(lower(path)).second) return;
        // Only watch the top of the profile itself, or every change in AppData would trigger another scan.
        HANDLE watch = FindFirstChangeNotificationW(path.c_str(), id != FOLDERID_Profile, FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME);
        if (watch != INVALID_HANDLE_VALUE) watches.push_back(watch);
        dirs.push_back(path);
        if (!programs) v.emplace_back(FOLDER, fileName(path), path);
    };
    if (programs) { add(FOLDERID_StartMenu); add(FOLDERID_CommonStartMenu); }
    else {
        add(FOLDERID_Desktop); add(FOLDERID_PublicDesktop); add(FOLDERID_Documents); add(FOLDERID_Downloads);
        add(FOLDERID_Pictures); add(FOLDERID_Music); add(FOLDERID_Videos); add(FOLDERID_Profile);
    }
    const size_t limit = programs ? 5000 : 100000;
    for (size_t i = 0; i < dirs.size() && !stop && v.size() < limit; i++) {
        wstring dir = dirs[i] + L"\\", parent = fileName(dirs[i]);
        WIN32_FIND_DATAW fd;
        HANDLE f = FindFirstFileExW((dir + L"*").c_str(), FindExInfoBasic, &fd, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (f == INVALID_HANDLE_VALUE) continue;
        do {
            if (fd.cFileName[0] == L'.' || fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_OFFLINE)) continue;
            if ((fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(fd.dwReserved0)) continue;
            wstring name = fd.cFileName, path = dir + name;
            bool folder = fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
            if (folder) {
                if (ieq(name, L"AppData") || ieq(name, L"node_modules") || ieq(name, L"__pycache__") || roots.count(lower(path))) continue;
                if (dirs.size() < limit) dirs.push_back(path);
            }
            if (programs) {
                if (!folder && name.size() > 4 && ieq(name.substr(name.size() - 4), L".lnk")) v.emplace_back(APP, stem(name), path);
            } else {
                v.emplace_back(folder ? FOLDER : FILE_ITEM, name, path, parent);
                v.back().changed = ((ULONGLONG)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
            }
        } while (!stop && v.size() < limit && FindNextFileW(f, &fd));
        FindClose(f);
    }
}

// ---------- Index and queries ----------
// One matcher takes the latest edit, even while the indexer is waiting on the shell or disk. Only immutable
// snapshots cross threads. Closing the window invalidates outstanding answers without waiting for either thread.
constexpr UINT RESULTS = WM_APP + 20;
struct Search {
    std::mutex mutex;
    std::condition_variable cv, rescan;
    std::atomic<bool> stop{false};
    HWND hwnd = nullptr;
    unsigned revision = 0;
    bool dirty = false, scanning = false;
    ULONGLONG refreshAt = 0;
    vector<HANDLE> watches; // owned by the indexer while scanning, otherwise checked on open
    wstring text;
    std::shared_ptr<Entries> live;
    std::shared_ptr<Entries> apps = std::make_shared<Entries>(), files = std::make_shared<Entries>();
    std::unique_ptr<Entries> answer;

    void request(const wstring& input) { // under mutex; an empty request cancels a pending search
        text = input;
        revision++;
        answer.reset();
        dirty = !text.empty();
        if (dirty) cv.notify_one();
    }
};
std::shared_ptr<Search> search;

void matchLoop(std::shared_ptr<Search> s) {
    for (;;) {
        std::unique_lock<std::mutex> lock(s->mutex);
        s->cv.wait(lock, [&] { return s->dirty || s->stop; });
        if (s->stop) return;
        s->dirty = false;
        if (!s->live) continue; // the shell can pump messages while the window list is being built
        unsigned revision = s->revision;
        auto apps = s->apps, files = s->files;
        auto live = s->live;
        auto text = s->text;
        lock.unlock();
        auto hits = rank(std::move(text), *live, *apps, *files);
        // Drop the lock before releasing a possibly large, superseded index.
        std::lock_guard<std::mutex> publish(s->mutex);
        if (revision != s->revision || s->dirty || !s->hwnd) continue;
        s->answer = std::make_unique<Entries>(std::move(hits));
        PostMessageW(s->hwnd, RESULTS, 0, 0);
    }
}

void indexLoop(std::shared_ptr<Search> s) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    auto publish = [&](std::shared_ptr<Entries>& part, bool last) {
        std::lock_guard<std::mutex> lock(s->mutex);
        part.swap(last ? s->files : s->apps);
        if (last) { s->scanning = false; s->refreshAt = GetTickCount64() + 30000; }
        if (s->hwnd && !s->text.empty()) { s->answer.reset(); s->dirty = true; s->cv.notify_one(); }
    };
    for (;;) {
        // Keep the thread that requested directory notifications alive until the next search.
        std::unique_lock<std::mutex> lock(s->mutex);
        s->rescan.wait(lock, [&] { return s->scanning || s->stop; });
        lock.unlock();
        for (HANDLE h : s->watches) FindCloseChangeNotification(h);
        s->watches.clear();
        if (s->stop) return;

        auto apps = std::make_shared<Entries>();
        WCHAR sys[MAX_PATH] = {};
        GetSystemDirectoryW(sys, MAX_PATH);
        for (auto& a : {std::pair{L"Notepad", L"notepad"}, {L"Command Prompt", L"cmd"}, {L"Calculator", L"calc"},
                        {L"Task Manager", L"taskmgr"}, {L"Paint", L"mspaint"}, {L"Control Panel", L"control"}}) {
            wstring path = wstring(sys) + L"\\" + a.second + L".exe";
            if (fileExists(path)) apps->emplace_back(APP, a.first, path, a.second);
        }
        scan(*apps, true, s->stop, s->watches);
        if (!s->stop && SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
            storeApps(*apps, s->stop);
            CoUninitialize();
        }
        publish(apps, false);
        auto files = std::make_shared<Entries>();
        scan(*files, false, s->stop, s->watches);
        publish(files, true);
    }
}

// ---------- Panel ----------
// Unlike the dock menus, this window takes focus. Use a real edit for selection, paste and IME input, and
// keep the result names in a native list box even though we draw its rows with DockBar's icons and colours.
enum Intent { IDLE, PRIMARY, SECONDARY, COPY_PATH, EDIT_SNIPPET };
struct Panel {
    HWND hwnd = nullptr, edit = nullptr, list = nullptr, previous = nullptr, app = nullptr, code = nullptr;
    WNDPROC editProc = nullptr, listProc = nullptr, codeProc = nullptr;
    HFONT font = nullptr, codeFont = nullptr;
    HBRUSH brush = nullptr;
    Palette c;
    G::Color bg;
    float s = 1;
    int width = 0, height = 0, header = 0, row = 0, pad = 0, page = 0;
    bool rounded = false, empty = true, pending = false, scanning = false, picked = false;
    Intent enter = IDLE;
    WORD alt = 0;
    int press = -1, wheel = 0;
    POINT mouse{};
    wstring message, detail, originalName, previousQuery;
    Entries items;
    Surface surf, line;
} P;

int px(float n) { return (int)(n * P.s + .5f); }
int selected() { return (int)SendMessageW(P.list, LB_GETCURSEL, 0, 0); }
bool localFile(const Entry& e) { return e.kind == FOLDER || e.kind == FILE_ITEM; }

void refreshLive() {
    auto live = std::make_shared<Entries>(currentItems(P.app));
    std::lock_guard<std::mutex> lock(search->mutex);
    search->hwnd = P.hwnd;
    search->live = std::move(live);
    if (P.pending) search->request(search->text);
}

wstring editText(HWND edit) {
    wstring text(GetWindowTextLengthW(edit) + 1, 0);
    text.resize(GetWindowTextW(edit, text.data(), (int)text.size()));
    return text;
}

void setQuery(const wstring& text) {
    SetWindowTextW(P.edit, text.c_str());
    SendMessageW(P.edit, EM_SETSEL, text.size(), text.size());
    SetFocus(P.edit);
}

// Draw files by type, without asking the shell to open or cache an icon for every document on disk.
void document(G::Graphics& g, const Entry& e, float x, float y, float s) {
    auto fill = [&](float l, float t, float w, float h, float r, DWORD col) {
        G::GraphicsPath p;
        roundRect(p, G::RectF(x + l * s, y + t * s, w * s, h * s), r * s);
        G::SolidBrush b(G::Color((G::ARGB)col));
        g.FillPath(&b, &p);
    };
    if (e.kind == FOLDER || e.action == FIND_FILES) {
        fill(0, 4, 14, 11, 3, 0xff298fea);
        fill(0, 7, 32, 21, 3, 0xff298fea);
        fill(2, 9, 28, 10, 2, 0xffe5f6ff);
        fill(0, 11, 32, 18, 3, 0xff65c5fc);
        return;
    }
    fill(4, 1, 24, 30, 3, 0xffbbcbdd);
    fill(5, 2, 22, 28, 2, 0xffffffff);
    fill(9, 7, 14, 2, 1, 0xffbacada);
    fill(9, 11, 10, 2, 1, 0xffbacada);
    size_t dot = e.name.rfind(L'.');
    wstring ext = dot == wstring::npos ? L"" : e.name.substr(dot + 1, 4);
    if (!ext.empty()) CharUpperBuffW(ext.data(), (DWORD)ext.size());
    DWORD col = ext == L"PDF" ? 0xffd24747 : ext == L"XLSX" || ext == L"CSV" ? 0xff218552 : 0xff2879ce;
    fill(2, 16, 25, 11, 2, col);
    drawText(g, ext, F_BOLD, (ext.size() > 3 ? 7 : 8) * s, G::Color::White, G::RectF(x + 2 * s, y + 16 * s, 25 * s, 11 * s), G::StringAlignmentCenter);
}

IconReq iconFor(const Entry& e) {
    if (e.pin) {
        const Pin& p = *e.pin;
        return {p.key(), p.aumid, p.exe, p.iconPath, p.iconIdx};
    }
    if (e.kind == SETTING) {
        WCHAR path[2048] = {};
        if (e.target.empty()) { GetModuleFileNameW(nullptr, path, ARRAYSIZE(path)); return {L"@dockbar", L"", path}; }
        GetWindowsDirectoryW(path, ARRAYSIZE(path));
        return {L"@settings", L"", wstring(path) + L"\\ImmersiveControlPanel\\SystemSettings.exe"};
    }
    if (e.target.find(L"shell:AppsFolder\\") == 0) return {lower(fileName(e.target)), fileName(e.target)};
    return {lower(e.target), L"", e.target};
}

// Draw built-ins locally. In particular, don't hand a snippet or a web query to the shell's icon loader.
void actionIcon(G::Graphics& g, Action a, float x, float y, float s) {
    auto state = g.Save();
    g.TranslateTransform(x, y);
    g.ScaleTransform(s, s);
    DWORD color = a == FIND_SNIPPETS || a == NEW_SNIPPET ? 0xff8159dc : a == CALCULATE ? 0xffe88422 :
                  a == SEARCH_WEB ? 0xff099d9b : a == ALL_COMMANDS ? 0xff455674 : a == EMOJI ? 0xffe6a134 :
                  a == CLIPBOARD_HISTORY ? 0xff30966b : a == SCREENSHOT ? 0xffd05579 : 0xff387bd6;
    G::GraphicsPath tile;
    roundRect(tile, G::RectF(0, 0, 32, 32), 8);
    G::SolidBrush base(G::Color((G::ARGB)color)), white(G::Color::White);
    g.FillPath(&base, &tile);
    G::Pen pen(G::Color::White, 1.8f);
    pen.SetStartCap(G::LineCapRound);
    pen.SetEndCap(G::LineCapRound);
    auto line = [&](int l, int t, int r, int b) { g.DrawLine(&pen, l, t, r, b); };
    if (a == FIND_SNIPPETS || a == NEW_SNIPPET) {
        line(11, 11, 6, 16); line(6, 16, 11, 21); line(14, 24, 18, 8);
        line(21, 11, 26, 16); line(26, 16, 21, 21);
    } else if (a == CALCULATE) {
        line(7, 10, 13, 10); line(10, 7, 10, 13); line(19, 10, 25, 10);
        line(8, 20, 12, 24); line(8, 24, 12, 20); line(19, 20, 25, 20); line(19, 24, 25, 24);
    } else if (a == SEARCH_WEB) {
        g.DrawEllipse(&pen, 6, 6, 20, 20); g.DrawEllipse(&pen, 12, 6, 8, 20); line(6, 16, 26, 16);
    } else if (a == ALL_COMMANDS) {
        line(7, 10, 13, 16); line(13, 16, 7, 22); line(16, 22, 25, 22);
    } else if (a == CLIPBOARD_HISTORY) {
        g.DrawRectangle(&pen, 9, 8, 14, 18); g.FillRectangle(&white, 12, 5, 8, 6);
        line(13, 15, 19, 15); line(13, 20, 17, 20);
    } else if (a == EMOJI) {
        g.DrawEllipse(&pen, 6, 6, 20, 20); line(12, 13, 12, 14); line(20, 13, 20, 14);
        g.DrawArc(&pen, 11, 13, 10, 9, 25, 130);
    } else {
        g.DrawRectangle(&pen, 6, 8, 20, 15);
        if (a == SHOW_DESKTOP) { line(16, 23, 16, 26); line(11, 26, 21, 26); }
        else if (a == LEFT_HALF || a == RIGHT_HALF) g.FillRectangle(&white, a == LEFT_HALF ? 6 : 16, 8, 10, 15);
        else if (a == MINIMIZE_WINDOW) line(11, 19, 21, 19);
        else if (a == MINIMIZE_OTHERS || a == TASK_VIEW) {
            g.FillRectangle(&base, 12, 14, 15, 12); g.DrawRectangle(&pen, 12, 14, 15, 12);
        } else line(6, 12, 26, 12);
    }
    g.Restore(state);
}

void drawRow(const DRAWITEMSTRUCT& d) {
    if (d.itemID >= P.items.size()) return;
    auto& e = P.items[d.itemID];
    const RECT& r = d.rcItem;
    float w = (float)(r.right - r.left), h = (float)P.row, s = P.s;
    P.line.ensure((int)w, P.row);
    auto g = P.line.gfx();
    g->Clear(P.bg);
    bool sel = d.itemState & ODS_SELECTED;
    if (sel) {
        G::GraphicsPath p;
        roundRect(p, G::RectF(0, 0, w, h), 9 * s);
        G::SolidBrush brush(P.c.accent);
        g->FillPath(&brush, &p);
    }
    auto ink = sel ? P.c.onAccent : P.c.text, sub = sel ? ink : P.c.sub;
    wstring type = e.kind == APP ? L"Application" : e.kind == WINDOW ? L"Open window" : e.kind == SETTING ? L"Settings" :
                   e.kind == FOLDER ? L"Folder" : e.kind == FILE_ITEM ? L"File" : e.kind == SNIPPET ? L"Snippet" :
                   e.kind == ANSWER ? L"Calculator" : e.kind == WEB ? L"Browser" : L"Command";
    bool shell = e.kind == APP || e.kind == WINDOW || e.kind == SETTING;
    wstring detail = localFile(e) ? dirName(e.target) : e.kind == APP || e.kind == SETTING || e.kind == ANSWER ? L"" : e.target.substr(0, 160);
    if (e.kind == SNIPPET) {
        detail = trim(detail);
        size_t end = detail.find_first_of(L"\r\n");
        if (end != wstring::npos) detail = detail.substr(0, end) + L" \u2026";
    }
    for (auto& c : detail) if (c < L' ') c = L' ';
    const wchar_t* key = nullptr;
    switch (e.action) {
    case FIND_FILES: key = L"Ctrl+F"; break;
    case FIND_SNIPPETS: key = L";"; break;
    case NEW_SNIPPET: key = L"Ctrl+N"; break;
    case CALCULATE: key = L"="; break;
    case SEARCH_WEB: key = L"?"; break;
    case ALL_COMMANDS: key = L">"; break;
    case SHOW_DESKTOP: key = L"Win+D"; break;
    case LEFT_HALF: key = L"Win+Left"; break;
    case RIGHT_HALF: key = L"Win+Right"; break;
    case CLIPBOARD_HISTORY: key = L"Win+V"; break;
    case EMOJI: key = L"Win+."; break;
    case SCREENSHOT: key = L"Win+Shift+S"; break;
    case TASK_VIEW: key = L"Win+Tab"; break;
    default: break;
    }
    if (key) type = key;
    float tag = max(26 * s, textWidth(type, F_TEXT, 12 * s) + 16 * s), left = 56 * s;
    float space = w - left - tag - 14 * s;
    drawText(*g, e.name, F_BOLD, (e.kind == ANSWER ? 21 : 14) * s, ink, G::RectF(left, detail.empty() ? 0 : 4 * s, space, detail.empty() ? h : 21 * s));
    if (!detail.empty()) drawText(*g, detail, F_TEXT, 11.5f * s, sub, G::RectF(left, 24 * s, space, 18 * s));
    if (key) {
        G::RectF r(w - tag - 14 * s, h / 2 - 11 * s, tag, 22 * s);
        G::GraphicsPath border;
        roundRect(border, r, 5 * s);
        G::Pen edge(G::Color(75, sub.GetR(), sub.GetG(), sub.GetB()), s);
        g->DrawPath(&edge, &border);
        drawText(*g, type, F_TEXT, 12 * s, sub, r, G::StringAlignmentCenter);
    } else drawText(*g, type, F_TEXT, 12 * s, sub, G::RectF(w - tag - 14 * s, 0, tag, h), G::StringAlignmentFar);
    if (localFile(e) || e.action == FIND_FILES) document(*g, e, 12 * s, h / 2 - 16 * s, s);
    else if (!shell) actionIcon(*g, e.kind == SNIPPET ? FIND_SNIPPETS : e.kind == ANSWER ? CALCULATE : e.kind == WEB ? SEARCH_WEB : e.action,
                                12 * s, h / 2 - 16 * s, s);
    g.reset();
    if (shell) drawIcon(P.line, findIcon(iconFor(e)), 8 * s, h / 2 - 20 * s, 40 * s);
    BitBlt(d.hDC, r.left, r.top, (int)w, P.row, P.line.dc, 0, 0, SRCCOPY);
}

G::RectF snippetButton(bool remove) {
    return G::RectF(P.width - (remove ? 176 : 92) * P.s, P.height - 41 * P.s, 76 * P.s, 30 * P.s);
}

void paint(HDC dc) {
    float w = (float)P.width, h = (float)P.height, top = (float)P.header, s = P.s;
    P.surf.ensure(P.width, P.height);
    auto g = P.surf.gfx();
    g->Clear(P.bg);
    if (P.code) actionIcon(*g, FIND_SNIPPETS, 16 * s, top / 2 - 16 * s, s);
    else {
        G::Pen lens(P.c.sub, 2.3f * s);
        lens.SetEndCap(G::LineCapRound);
        g->DrawEllipse(&lens, 21 * s, top / 2 - 11 * s, 17 * s, 17 * s);
        g->DrawLine(&lens, 35.5f * s, top / 2 + 3.5f * s, 42 * s, top / 2 + 10 * s);
    }
    G::RectF esc(w - 54 * s, top / 2 - 11 * s, 34 * s, 22 * s);
    G::GraphicsPath key;
    roundRect(key, esc, 5 * s);
    G::Pen edge(P.c.track, s);
    g->DrawPath(&edge, &key);
    drawText(*g, L"esc", F_TEXT, 12 * s, P.c.sub, esc, G::StringAlignmentCenter);
    if (h > top) {
        G::SolidBrush line(P.c.line);
        g->FillRectangle(&line, 0.f, top - s, w, s);
        if (P.code) {
            g->FillRectangle(&line, 0.f, h - 52 * s, w, s);
            const wchar_t* hint = GetFocus() == P.edit ? L"Tab to enter code     Ctrl+Enter to save" : L"Ctrl+Enter to save     Esc to cancel";
            drawText(*g, P.message.empty() ? hint : P.message, F_TEXT, 12 * s, P.c.sub,
                     G::RectF(21 * s, h - 52 * s, w - (P.originalName.empty() ? 124 : 208) * s, 52 * s));
            for (bool remove : {false, true}) {
                if (remove && P.originalName.empty()) continue;
                G::RectF r = snippetButton(remove);
                G::GraphicsPath path;
                roundRect(path, r, 7 * s);
                G::SolidBrush fill(remove ? P.c.line : P.c.accent);
                g->FillPath(&fill, &path);
                drawText(*g, remove ? L"Delete" : L"Save", F_BOLD, 13 * s, remove ? P.c.text : P.c.onAccent, r, G::StringAlignmentCenter);
            }
        } else if (P.items.empty()) {
            drawText(*g, !P.message.empty() ? P.message : P.scanning ? L"Looking for apps and files\u2026" : L"No matches", F_BOLD, 14 * s, P.c.text,
                     G::RectF(0, top + 10 * s, w, 24 * s), G::StringAlignmentCenter);
            drawText(*g, P.detail.empty() ? L"Try initials, a file extension or ? followed by a web search." : P.detail, F_TEXT, 12 * s, P.c.sub,
                     G::RectF(0, top + 34 * s, w, 22 * s), G::StringAlignmentCenter);
        } else {
            float y = h - 36 * s;
            g->FillRectangle(&line, 0.f, y, w, s);
            int i = selected();
            if (i >= 0) {
                auto& e = P.items[i];
                wstring hint = e.window ? L"Enter to switch" : L"Enter to open";
                if (P.empty) hint += L"     Ctrl+N to create a snippet";
                else if (e.kind == COMMAND) hint = L"Enter to run";
                else if (e.kind == WEB) hint = L"Enter to search in your default browser";
                else if (e.kind == SNIPPET || e.kind == ANSWER) {
                    hint = L"Enter to copy";
                    if (P.app) hint += L"     Ctrl+Enter to paste";
                    if (e.kind == SNIPPET) hint += L"     Ctrl+E to edit";
                } else if (localFile(e)) {
                    if (w > 420 * s) hint += L"     Ctrl+Enter to show in Explorer";
                    if (w > 580 * s) hint += L"     Ctrl+Shift+C to copy path";
                }
                if (!P.message.empty()) hint = P.message;
                wstring pos = std::to_wstring(i + 1) + L" of " + std::to_wstring(P.items.size());
                drawText(*g, hint, F_TEXT, 12 * s, P.c.sub, G::RectF(21 * s, y, w - 120 * s, 36 * s));
                drawText(*g, pos, F_TEXT, 12 * s, P.c.sub, G::RectF(w - 100 * s, y, 79 * s, 36 * s), G::StringAlignmentFar);
            }
        }
    }
    g.reset();
    BitBlt(dc, 0, 0, P.width, P.height, P.surf.dc, 0, 0, SRCCOPY);
}

void showItems(Entries items) {
    int i = selected(), select = 0;
    if (P.picked && i >= 0) { // the file index arrived while the user was navigating the app results
        auto& old = P.items[i];
        for (size_t k = 0; k < items.size(); k++)
            if (items[k].window == old.window && items[k].target == old.target && items[k].name == old.name) select = (int)k;
    }
    P.press = -1;
    P.items = std::move(items);
    GetCursorPos(&P.mouse); // resizing under a stationary pointer must not change the first match
    int rows = min(P.page, (int)P.items.size());
    P.height = P.header + (rows ? P.pad * 2 + rows * P.row + px(36) : px(70));
    if (P.code) P.height = P.header + min(4, P.page) * P.row + px(52);
    SendMessageW(P.list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(P.list, LB_RESETCONTENT, 0, 0);
    for (auto& e : P.items) SendMessageW(P.list, LB_ADDSTRING, 0, (LPARAM)e.name.c_str());
    SetWindowPos(P.hwnd, nullptr, 0, 0, P.width, P.height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    if (!P.rounded) {
        HRGN shape = CreateRoundRectRgn(0, 0, P.width + 1, P.height + 1, px(28), px(28));
        if (!SetWindowRgn(P.hwnd, shape, TRUE)) DeleteObject(shape);
    }
    MoveWindow(P.list, P.pad, P.header + P.pad, P.width - 2 * P.pad, rows * P.row, FALSE);
    if (rows) SendMessageW(P.list, LB_SETCURSEL, select, 0);
    SendMessageW(P.list, WM_SETREDRAW, TRUE, 0);
    ShowWindow(P.list, rows ? SW_SHOWNA : SW_HIDE);
    RedrawWindow(P.hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void changed() {
    wstring text = trim(editText(P.edit));
    P.empty = text.empty();
    P.picked = false;
    P.enter = IDLE;
    P.message.clear();
    P.detail.clear();
    // These answers don't depend on the index. Invalidate any older result, including a queued Enter.
    Entries immediate;
    wstring query = text;
    int scope = takeScope(query);
    if (P.empty) immediate = home;
    else if (scope == WEB) {
        query = trim(query);
        if (query.empty()) {
            P.message = L"Search the Web";
            P.detail = L"Type your search, then press Enter to open it in your default browser.";
        } else immediate.emplace_back(WEB, L"Search the Web", query);
    } else if (scope < 0 || scope == ANSWER) {
        wstring expr = lower(trim(query));
        Calculation calc(expr.c_str(), scope == ANSWER);
        if (!calc.answer.empty()) immediate.emplace_back(ANSWER, calc.answer, expr);
        else if (scope == ANSWER || calc.undefined) {
            P.message = calc.undefined ? L"Undefined or out of range" : expr.empty() ? L"Calculator" : L"Check the expression";
            P.detail = L"Try (48 + 12) / 5, 2^8 or 15% of 80.";
        }
    } else if (scope == SNIPPET) P.detail = L"Search by name or text, or press Ctrl+N to create a snippet.";
    P.pending = immediate.empty() && P.message.empty();
    P.scanning = false;
    {
        std::lock_guard<std::mutex> lock(search->mutex);
        search->request(P.pending ? text : L"");
    }
    if (!P.pending) showItems(std::move(immediate));
}

void dismiss(bool restore) {
    HWND h = P.hwnd;
    if (!h) return;
    P.hwnd = nullptr;
    {
        std::lock_guard<std::mutex> lock(search->mutex);
        search->hwnd = nullptr;
        search->request(L"");
        search->live.reset();
    }
    HWND prev = P.previous;
    bool front = GetForegroundWindow() == h;
    DestroyWindow(h);
    P.code = nullptr;
    if (P.codeFont) { DeleteObject(P.codeFont); P.codeFont = nullptr; }
    DeleteObject(P.font);
    DeleteObject(P.brush);
    P.items.clear();
    P.previousQuery.clear();
    P.originalName.clear();
    P.surf.release();
    P.line.release();
    if (restore && front && IsWindowVisible(prev) && !IsIconic(prev)) SetForegroundWindow(prev);
}

// ---------- Snippet editor ----------
LRESULT CALLBACK inputProc(HWND, UINT, WPARAM, LPARAM);

void editSnippet(const Entry* snippet) {
    P.code = CreateWindowExW(0, L"EDIT", snippet ? snippet->target.c_str() : L"",
                             WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_WANTRETURN | ES_AUTOVSCROLL,
                             px(20), P.header + px(14), P.width - px(40), min(4, P.page) * P.row - px(28),
                             P.hwnd, nullptr, gInst, nullptr);
    if (!P.code) return;
    {
        std::lock_guard<std::mutex> lock(search->mutex);
        search->request(L"");
    }
    P.pending = P.picked = false;
    P.enter = IDLE;
    P.message.clear();
    P.previousQuery = editText(P.edit);
    P.originalName = snippet ? snippet->name : L"";
    P.codeFont = CreateFontW(-px(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH, L"Consolas");
    SendMessageW(P.code, WM_SETFONT, (WPARAM)P.codeFont, FALSE);
    SendMessageW(P.code, EM_SETLIMITTEXT, CODE_LIMIT, 0);
    P.codeProc = (WNDPROC)SetWindowLongPtrW(P.code, GWLP_WNDPROC, (LONG_PTR)inputProc);
    SendMessageW(P.edit, EM_SETLIMITTEXT, NAME_LIMIT, 0);
    SetWindowTextW(P.edit, P.originalName.c_str());
    showItems({});
    SetFocus(snippet ? P.code : P.edit);
}

void finishEditing(const wstring& query) {
    DestroyWindow(P.code);
    P.code = nullptr;
    DeleteObject(P.codeFont);
    P.codeFont = nullptr;
    SendMessageW(P.edit, EM_SETLIMITTEXT, 256, 0);
    setQuery(query);
    P.previousQuery.clear();
    P.originalName.clear();
}

void escape() {
    if (P.code) finishEditing(P.previousQuery);
    else closeSpotlight();
}

void feedback(const wchar_t* message) {
    P.message = message;
    InvalidateRect(P.hwnd, nullptr, FALSE);
}

void saveSnippet(bool remove) {
    wstring name = trim(editText(P.edit));
    if (remove) {
        if (P.originalName.empty() || MessageBoxW(P.hwnd, (L"Delete the snippet \"" + P.originalName + L"\"?").c_str(), APP_NAME,
                                                 MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION) != IDYES) return;
    } else {
        wstring body = editText(P.code);
        if (words(name).empty()) { SetFocus(P.edit); return feedback(L"Give the snippet a searchable name."); }
        if (trim(body).empty()) { SetFocus(P.code); return feedback(L"Type or paste some code or text."); }
        if (!ieq(name, P.originalName) && RegGetValueW(HKEY_CURRENT_USER, SNIPPETS, name.c_str(), RRF_RT_ANY, nullptr, nullptr, nullptr) == ERROR_SUCCESS) {
            SetFocus(P.edit);
            return feedback(L"That name is taken. Choose another.");
        }
        if (RegSetKeyValueW(HKEY_CURRENT_USER, SNIPPETS, name.c_str(), REG_SZ, body.c_str(), (DWORD)(body.size() + 1) * sizeof(WCHAR)))
            return feedback(L"Could not save this snippet.");
    }
    // When renaming, keep the old value until the new one is safely stored.
    if (!P.originalName.empty() && (remove || !ieq(name, P.originalName)) &&
        RegDeleteKeyValueW(HKEY_CURRENT_USER, SNIPPETS, P.originalName.c_str())) return feedback(L"Could not remove the old snippet.");
    refreshLive();
    finishEditing(remove ? L";" : L";" + name);
}

// ---------- Actions ----------
bool copyText(const wstring& text) {
    size_t bytes = (text.size() + 1) * sizeof(WCHAR);
    HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!data) return false;
    if (void* ptr = GlobalLock(data)) {
        memcpy(ptr, text.c_str(), bytes);
        GlobalUnlock(data);
        if (OpenClipboard(P.hwnd)) {
            bool copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data);
            CloseClipboard();
            if (copied) return true; // Windows owns the allocation now
        }
    }
    GlobalFree(data);
    return false;
}

wstring webTarget(const wstring& query, wstring& args) {
    // Both Chromium and Firefox understand the Windows "? terms" argument. Let the browser choose its engine.
    WCHAR path[2048];
    DWORD size = ARRAYSIZE(path);
    if (AssocQueryStringW(ASSOCF_IS_PROTOCOL, ASSOCSTR_EXECUTABLE, L"https", L"open", path, &size) == S_OK && !PathIsRelativeW(path)) {
        wstring exe = lower(fileName(path));
        if (exe == L"chrome.exe" || exe == L"msedge.exe" || exe == L"firefox.exe" || exe == L"brave.exe" || exe == L"vivaldi.exe" || exe == L"chromium.exe") {
            // Quote exactly one Windows argument, including literal quotes and trailing backslashes.
            args = L"\"? ";
            size_t slashes = 0;
            for (wchar_t c : query) {
                if (c == L'\\') { slashes++; continue; }
                args.append(c == L'\"' ? slashes * 2 + 1 : slashes, L'\\');
                args += c;
                slashes = 0;
            }
            args.append(slashes * 2, L'\\');
            args += L'\"';
            return path;
        }
    }
    // Unknown handlers still open HTTPS links. Encode the query as data, never a URL or command of its own.
    wstring url = L"https://duckduckgo.com/?q=";
    const wchar_t* hex = L"0123456789ABCDEF";
    std::string bytes(query.size() * 3, 0);
    bytes.resize(WideCharToMultiByte(CP_UTF8, 0, query.data(), (int)query.size(), bytes.data(), (int)bytes.size(), nullptr, nullptr));
    for (unsigned char c : bytes) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') url += c;
        else { url += L'%'; url += hex[c >> 4]; url += hex[c & 15]; }
    }
    return url;
}

// SetForegroundWindow queues activation on the other app's thread. Wait behind it before sending input,
// and never paste or snap if focus went somewhere else.
bool backInFront(HWND window) {
    if (!SendMessageTimeoutW(window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, 150, nullptr)) return false;
    if (GetForegroundWindow() != window || GetAsyncKeyState(VK_MENU) < 0) return false;
    // With Alt+Space, the other app can receive Alt-down but Spotlight gets Alt-up.
    if (P.alt) sendKeyEvents({{P.alt, true}});
    return true;
}

void runCommand(Action action) {
    switch (action) {
    case FIND_FILES: return setQuery(L"file:");
    case FIND_SNIPPETS: return setQuery(L";");
    case CALCULATE: return setQuery(L"= ");
    case SEARCH_WEB: return setQuery(L"? ");
    case ALL_COMMANDS: return setQuery(L">");
    case NEW_SNIPPET: return editSnippet(nullptr);
    default: break;
    }
    // Ctrl+Win+D creates a desktop instead of showing it. Never add our keys to a held modifier.
    if (GetAsyncKeyState(VK_CONTROL) < 0 || GetAsyncKeyState(VK_SHIFT) < 0 || GetAsyncKeyState(VK_MENU) < 0)
        return feedback(L"Release the modifier keys and press Enter.");
    HWND app = P.app;
    dismiss(true);
    switch (action) {
    case SHOW_DESKTOP: return sendKeys({VK_LWIN, 'D'});
    case CLIPBOARD_HISTORY: return sendKeys({VK_LWIN, 'V'});
    case EMOJI: return sendKeys({VK_LWIN, VK_OEM_PERIOD});
    case SCREENSHOT: return sendKeys({VK_LWIN, VK_SHIFT, 'S'});
    case TASK_VIEW: return sendKeys({VK_LWIN, VK_TAB});
    default: break;
    }
    if (!isAppWindow(app) || IsIconic(app)) return;
    if (action == MINIMIZE_OTHERS) {
        // Use the dock's app grouping, including Store apps and web apps that share a host executable.
        Pin keep = pinFromIdent(identOf(app));
        for (HWND h : appWindows()) {
            if (h == app || IsIconic(h)) continue;
            Ident id = identOf(h);
            if (!pinMatchesId(keep, id) && !pinMatchesExe(keep, id)) ShowWindowAsync(h, SW_SHOWMINNOACTIVE);
        }
    } else if (action == MINIMIZE_WINDOW) ShowWindowAsync(app, SW_MINIMIZE);
    else if (action == ZOOM_WINDOW) ShowWindowAsync(app, IsZoomed(app) ? SW_RESTORE : SW_MAXIMIZE);
    else if (action == LEFT_HALF || action == RIGHT_HALF) {
        if (backInFront(app)) sendKeys({VK_LWIN, (WORD)(action == LEFT_HALF ? VK_LEFT : VK_RIGHT)});
    }
}

void accept(Intent intent) {
    // A quick Enter belongs to this edit, even if its first results are still being indexed.
    if (P.pending || (P.scanning && P.items.empty() && P.message.empty())) { P.enter = intent; return; }
    int i = selected();
    if (i < 0) return;
    Entry e = P.items[i];
    if (intent == EDIT_SNIPPET) {
        if (e.kind == SNIPPET) editSnippet(&e);
        return;
    }
    if (intent == COPY_PATH && !localFile(e)) return;
    if (e.kind == COMMAND) return runCommand(e.action);
    if (intent == COPY_PATH || e.kind == ANSWER || e.kind == SNIPPET) {
        HWND paste = intent == SECONDARY && P.app ? P.previous : nullptr;
        // Finish Ctrl+Enter on release so the physical Ctrl-up can't split the simulated Ctrl+V.
        if (paste && GetKeyState(VK_CONTROL) < 0) { P.enter = intent; P.picked = true; return; }
        if (!copyText(e.kind == ANSWER ? e.name : e.target)) return feedback(L"Clipboard busy. Try again.");
        dismiss(true);
        if (paste && backInFront(paste)) {
            if (isTerminal(paste)) sendKeys({VK_CONTROL, VK_SHIFT, 'V'});
            else sendKeys({VK_CONTROL, 'V'});
        }
        return;
    }
    dismiss(false);
    if (e.window) {
        if (isAppWindow(e.window)) { activateWindow(e.window); return; }
    } else if (e.pin) { launchPin(*e.pin); return; }
    else if (e.kind == SETTING && e.target.empty()) { showSettings(); return; }
    else if (intent == SECONDARY && localFile(e)) {
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (SUCCEEDED(SHParseDisplayName(e.target.c_str(), nullptr, &pidl, 0, nullptr))) {
            HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
            CoTaskMemFree(pidl);
            // A restarting Explorer may not yet accept shell requests. Let it start with the item selected.
            if (FAILED(hr)) openUri(L"explorer.exe", (L"/select,\"" + e.target + L"\"").c_str());
            return;
        }
    } else {
        // Open the actual shortcut (including its arguments) or document, with Windows' normal security prompts.
        wstring args;
        if (e.kind == WEB) e.target = webTarget(e.target, args);
        SHELLEXECUTEINFOW si{};
        si.cbSize = sizeof si;
        si.fMask = SEE_MASK_FLAG_NO_UI;
        si.lpFile = e.target.c_str();
        si.lpParameters = args.empty() ? nullptr : args.c_str();
        si.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&si) || GetLastError() == ERROR_CANCELLED) return;
    }
    MessageBoxW(gCtl, (L"DockBar could not open \"" + e.name + L"\".").c_str(), APP_NAME, MB_ICONINFORMATION | MB_SETFOREGROUND);
}

void selectItem(int i) {
    if (P.pending || P.items.empty()) return;
    P.picked = true;
    P.enter = IDLE;
    P.message.clear();
    SendMessageW(P.list, LB_SETCURSEL, std::clamp(i, 0, (int)P.items.size() - 1), 0);
    InvalidateRect(P.hwnd, nullptr, FALSE);
}

LRESULT CALLBACK inputProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    bool edit = h == P.edit, code = h == P.code;
    if (P.hwnd) switch (m) {
    case WM_KEYDOWN: {
        bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
        if (w == VK_ESCAPE) { escape(); return 0; }
        if (P.code) {
            if (ctrl && (w == VK_RETURN || w == 'S')) { saveSnippet(false); return 0; }
            if (ctrl && w == 'D') { saveSnippet(true); return 0; }
            if (edit && (w == VK_TAB || w == VK_RETURN)) { SetFocus(P.code); return 0; }
            if (code && shift && w == VK_TAB) { SetFocus(P.edit); return 0; }
            break; // normal multiline editing, including arrows, tabs and Enter
        }
        if (w == VK_RETURN) { accept(ctrl ? SECONDARY : PRIMARY); return 0; }
        if (ctrl && w == 'N') { editSnippet(nullptr); return 0; }
        if (ctrl && w == 'E') { accept(EDIT_SNIPPET); return 0; }
        if (ctrl && shift && w == 'C') { accept(COPY_PATH); return 0; }
        if (ctrl && w == 'F') {
            wstring q = trim(editText(P.edit));
            int previous = takeScope(q);
            setQuery(L"file:" + trim(q));
            if (previous == FILE_ITEM) SendMessageW(P.edit, EM_SETSEL, 5, -1);
            return 0;
        }
        if (w == VK_UP || w == VK_DOWN || w == VK_PRIOR || w == VK_NEXT || w == VK_TAB) {
            int step = w == VK_PRIOR || w == VK_NEXT ? P.page : 1;
            bool back = w == VK_UP || w == VK_PRIOR || (w == VK_TAB && shift);
            selectItem(selected() + (back ? -step : step));
            return 0;
        }
        break;
    }
    case WM_KEYUP:
        if (w == VK_CONTROL && P.enter == SECONDARY && !P.pending) { P.enter = IDLE; accept(SECONDARY); return 0; }
        break;
    case WM_CHAR:
        if (w == 1) { SendMessageW(code ? h : P.edit, EM_SETSEL, 0, -1); return 0; } // Ctrl+A
        if (w == VK_ESCAPE || w == L'\n' || (!code && (w == VK_RETURN || w == VK_TAB))) return 0;
        if (code && w == VK_TAB && GetKeyState(VK_SHIFT) < 0) return 0;
        if (w == 4 || w == 5 || w == 6 || w == 14 || w == 19) return 0; // our Ctrl shortcuts
        break;
    case WM_MOUSEWHEEL:
        if (P.code) break;
        P.wheel += GET_WHEEL_DELTA_WPARAM(w);
        selectItem(selected() - P.wheel / WHEEL_DELTA);
        P.wheel %= WHEEL_DELTA;
        return 0;
    case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP: {
        if (edit || code) break;
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ClientToScreen(h, &p);
        if (m == WM_MOUSEMOVE && p.x == P.mouse.x && p.y == P.mouse.y) return 0;
        P.mouse = p;
        LRESULT at = SendMessageW(h, LB_ITEMFROMPOINT, 0, l);
        int i = HIWORD(at) ? -1 : LOWORD(at);
        if (i >= 0 && i != selected()) selectItem(i);
        if (m == WM_LBUTTONDOWN) { P.press = P.pending ? -1 : i; SetCapture(h); }
        if (m == WM_LBUTTONUP) {
            ReleaseCapture();
            if (i >= 0 && i == P.press) accept(w & MK_CONTROL ? SECONDARY : PRIMARY);
            P.press = -1;
        }
        return 0;
    }
    case WM_PAINT:
        if ((edit || code) && !GetWindowTextLengthW(h)) {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT r;
            GetClientRect(h, &r);
            FillRect(dc, &r, P.brush);
            HGDIOBJ old = SelectObject(dc, code ? P.codeFont : P.font);
            SetTextColor(dc, P.c.sub.ToCOLORREF());
            SetBkMode(dc, TRANSPARENT);
            r.left += px(3);
            const wchar_t* hint = code ? L"Type or paste code or text here" : P.code ? L"Snippet name" : L"Search apps, files and commands";
            DrawTextW(dc, hint, -1, &r, (code ? DT_TOP : DT_VCENTER) | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(dc, old);
            EndPaint(h, &ps);
            return 0;
        }
        break;
    }
    return CallWindowProcW(code ? P.codeProc : edit ? P.editProc : P.listProc, h, m, w, l);
}

LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_NCCALCSIZE) return 0; // the first layout and later resizes both use the whole window
    if (m == WM_NCACTIVATE) return DefWindowProcW(h, m, w, -1);
    if (h == P.hwnd) switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: { PAINTSTRUCT ps; paint(BeginPaint(h, &ps)); EndPaint(h, &ps); return 0; }
    case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX:
        SetTextColor((HDC)w, P.c.text.ToCOLORREF());
        SetBkColor((HDC)w, P.bg.ToCOLORREF());
        return (LRESULT)P.brush;
    case WM_MEASUREITEM: ((MEASUREITEMSTRUCT*)l)->itemHeight = P.row; return TRUE;
    case WM_DRAWITEM: drawRow(*(DRAWITEMSTRUCT*)l); return TRUE;
    case WM_COMMAND:
        if (P.code && HIWORD(w) == EN_SETFOCUS) InvalidateRect(h, nullptr, FALSE);
        if (HIWORD(w) == EN_CHANGE) {
            if (P.code) { if (!P.message.empty()) feedback(L""); }
            else if ((HWND)l == P.edit) changed();
        }
        if (HIWORD(w) == EN_MAXTEXT && P.code) feedback((HWND)l == P.edit ? L"Names can be up to 80 characters." : L"Snippet limit: 32,767 characters.");
        return 0;
    case RESULTS: {
        std::unique_ptr<Entries> answer;
        {
            std::lock_guard<std::mutex> lock(search->mutex);
            answer = std::move(search->answer);
            if (answer) P.scanning = search->scanning;
        }
        if (!answer) return 0;
        P.pending = false;
        showItems(std::move(*answer));
        if (P.enter) { Intent intent = P.enter; P.enter = IDLE; accept(intent); }
        return 0;
    }
    case WM_LBUTTONDOWN: {
        float x = (float)GET_X_LPARAM(l), y = (float)GET_Y_LPARAM(l);
        if (x > P.width - px(62) && y < P.header) escape();
        else if (P.code && snippetButton(false).Contains(x, y)) saveSnippet(false);
        else if (P.code && snippetButton(true).Contains(x, y)) saveSnippet(true);
        else SetFocus(P.code && y > P.header ? P.code : P.edit);
        return 0;
    }
    case WM_SETFOCUS: SetFocus(P.edit); return 0;
    case WM_ACTIVATE:
        // Let the user switch away to copy code without losing a draft or covering the other app.
        if (P.code) SetWindowPos(h, LOWORD(w) == WA_INACTIVE ? HWND_NOTOPMOST : HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        else if (LOWORD(w) == WA_INACTIVE) PostMessageW(h, WM_CLOSE, 0, 0);
        return 0;
    case WM_CLOSE: case WM_DPICHANGED: case WM_DISPLAYCHANGE: closeSpotlight(); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
} // namespace

void closeSpotlight() {
    dismiss(true);
    if (!gOn && search) {
        { std::lock_guard<std::mutex> lock(search->mutex); search->stop = true; }
        search->cv.notify_one();
        search->rescan.notify_one();
        search.reset();
    }
}
void spotlightRefresh() { if (P.hwnd) InvalidateRect(P.list, nullptr, FALSE); }

void toggleSpotlight() {
    if (P.code && GetForegroundWindow() != P.hwnd) { activateWindow(P.hwnd); return; }
    if (P.hwnd) { closeSpotlight(); return; }
    closeMenu();
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = gInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"DockBarSpotlight";
    RegisterClassW(&wc);
    POINT p;
    GetCursorPos(&p);
    HMONITOR monitor = MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    RECT a = monInfo(monitor).rcWork;
    P.previous = GetForegroundWindow();
    P.alt = GetAsyncKeyState(VK_LMENU) < 0 ? VK_LMENU : GetAsyncKeyState(VK_RMENU) < 0 ? VK_RMENU : 0;
    P.app = GetAncestor(P.previous, GA_ROOTOWNER);
    if (!isAppWindow(P.app)) P.app = isAppWindow(P.previous) ? P.previous : nullptr;
    P.s = dpiScale(monitor);
    P.c = palette();
    P.bg = uiDark() ? P.c.card : P.c.bg;
    P.width = min(px(648), (int)(a.right - a.left) - px(24));
    P.height = P.header = px(66);
    P.row = px(48);
    P.pad = px(8);
    int room = a.bottom - a.top - P.header - 2 * P.pad - px(36);
    P.page = std::clamp((room - px(36)) / P.row, 1, 7);
    int y = a.top + max(0, min((int)(a.bottom - a.top) / 4, room - P.page * P.row - px(12)));
    P.wheel = 0;
    HWND h = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"DockBar Spotlight", WS_POPUP | WS_CAPTION | WS_CLIPCHILDREN,
                             (a.left + a.right - P.width) / 2, y, P.width, P.height, nullptr, nullptr, gInst, nullptr);
    if (!h) return;
    P.hwnd = h;
    int round = 2; // prefer native rounded corners and shadow where available
    DwmSetWindowAttribute(h, 33, &round, sizeof round);
    P.rounded = SUCCEEDED(DwmGetWindowAttribute(h, 33, &round, sizeof round)) && round == 2;
    MARGINS mg{0, 0, 0, 1};
    DwmExtendFrameIntoClientArea(h, &mg);
    SetWindowPos(h, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    P.brush = CreateSolidBrush(P.bg.ToCOLORREF());
    P.font = CreateFontW(-px(23), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                         CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HDC dc = GetDC(h);
    HGDIOBJ old = SelectObject(dc, P.font);
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(h, dc);
    P.edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, px(56), (P.header - tm.tmHeight) / 2,
                             P.width - px(124), tm.tmHeight, h, nullptr, gInst, nullptr);
    P.list = CreateWindowExW(0, L"LISTBOX", L"", WS_CHILD | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT,
                             0, 0, 0, 0, h, nullptr, gInst, nullptr);
    SendMessageW(P.edit, WM_SETFONT, (WPARAM)P.font, FALSE);
    SendMessageW(P.edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    SendMessageW(P.edit, EM_SETLIMITTEXT, 256, 0);
    P.editProc = (WNDPROC)SetWindowLongPtrW(P.edit, GWLP_WNDPROC, (LONG_PTR)inputProc);
    P.listProc = (WNDPROC)SetWindowLongPtrW(P.list, GWLP_WNDPROC, (LONG_PTR)inputProc);
    if (!search) {
        search = std::make_shared<Search>();
        std::thread(matchLoop, search).detach();
        std::thread(indexLoop, search).detach();
    }
    changed();
    ShowWindow(h, SW_SHOW);
    activateWindow(h);
    SetFocus(P.edit);
    refreshLive();
    std::lock_guard<std::mutex> lock(search->mutex);
    auto& watches = search->watches;
    if (!search->scanning && (GetTickCount64() >= search->refreshAt ||
        (!watches.empty() && WaitForMultipleObjects((DWORD)watches.size(), watches.data(), FALSE, 0) != WAIT_TIMEOUT))) {
        search->scanning = true;
        search->rescan.notify_one();
    }
}
