// Spotlight. Only the edit control sees keystrokes. The index contains names, never file contents or a search history.
#include "common.h"
#include <condition_variable>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>

namespace {
using View = std::wstring_view;
enum Kind { APP, WINDOW, SETTING, FOLDER, FILE_ITEM };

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
    wstring name, target; // path, settings URI, or the app name for an open window
    wstring key, alias;
    HWND window = nullptr;
    std::shared_ptr<Pin> pin;
    ULONGLONG changed = 0;

    Entry(Kind k, const wstring& n, const wstring& t, const wstring& a = L"")
        : kind(k), name(n), target(t), key(words(n)), alias(words(a)) {}
};
using Entries = vector<Entry>;

// ---------- Matching ----------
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

Entries rank(const wstring& input, const Entries& live, const Entries& apps, const Entries& files) {
    wstring q = lower(input);
    int filter = -1;
    for (auto& f : {std::pair{L"app:", APP}, {L"window:", WINDOW}, {L"file:", FILE_ITEM}, {L"folder:", FOLDER}, {L"settings:", SETTING}})
        if (q.find(f.first) == 0) { filter = f.second; q.erase(0, wcslen(f.first)); break; }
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
    for (const Entries* list : {&live, &apps, &files}) for (auto& e : *list) {
        if (filter >= 0 && filter != e.kind) continue;
        int score = 0;
        bool named = false;
        for (auto t : terms) {
            int part = termScore(e.key, t);
            if (part) named = true;
            if (!e.alias.empty() && (list != &files || terms.size() > 1)) part = max(part, termScore(e.alias, t) - 140);
            if (!part) { score = 0; break; }
            score += part;
        }
        if (!terms.empty()) {
            if (!score || (!named && list == &files)) continue;
            score /= (int)terms.size();
            if (q == e.key) score = 1250;
            else if (terms.size() > 1 && e.key.find(q) == 0) score = 1100;
        }
        // Prefer a pin to another copy of the same launcher in Start or AppsFolder.
        if ((e.kind == APP || e.kind == SETTING) && !seen.insert(e.key).second) continue;
        if (e.kind == APP) score += e.pin ? 90 : 70;
        if (e.kind == WINDOW || e.kind == SETTING) score += 40;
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
// These change between openings. Read the window and app caches on their owning (UI) thread.
Entries currentItems() {
    Entries v;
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
    Entries live;
    std::shared_ptr<Entries> apps = std::make_shared<Entries>(), files = std::make_shared<Entries>();
    std::unique_ptr<Entries> answer;
};
std::shared_ptr<Search> search;

void matchLoop(std::shared_ptr<Search> s) {
    for (;;) {
        std::unique_lock<std::mutex> lock(s->mutex);
        s->cv.wait(lock, [&] { return s->dirty || s->stop; });
        if (s->stop) return;
        s->dirty = false;
        unsigned revision = s->revision;
        auto apps = s->apps, files = s->files;
        auto live = s->live;
        auto text = s->text;
        lock.unlock();
        auto hits = rank(text, live, *apps, *files);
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
struct Panel {
    HWND hwnd = nullptr, edit = nullptr, list = nullptr, previous = nullptr;
    WNDPROC editProc = nullptr, listProc = nullptr;
    HFONT font = nullptr;
    HBRUSH brush = nullptr;
    Palette c;
    G::Color bg;
    float s = 1;
    int width = 0, height = 0, header = 0, row = 0, pad = 0, page = 0;
    bool rounded = false, empty = true, pending = false, scanning = false, picked = false;
    int enter = 0, press = -1, wheel = 0;
    POINT mouse{};
    Entries items;
    Surface surf, line;
} P;

int px(float n) { return (int)(n * P.s + .5f); }
int selected() { return (int)SendMessageW(P.list, LB_GETCURSEL, 0, 0); }
bool localFile(const Entry& e) { return e.kind == FOLDER || e.kind == FILE_ITEM; }

// Draw files by type, without asking the shell to open or cache an icon for every document on disk.
void document(G::Graphics& g, const Entry& e, float x, float y, float s) {
    auto fill = [&](float l, float t, float w, float h, float r, DWORD col) {
        G::GraphicsPath p;
        roundRect(p, G::RectF(x + l * s, y + t * s, w * s, h * s), r * s);
        G::SolidBrush b(G::Color((G::ARGB)col));
        g.FillPath(&b, &p);
    };
    if (e.kind == FOLDER) {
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
                   e.kind == FOLDER ? L"Folder" : L"File";
    wstring detail = localFile(e) ? dirName(e.target) : e.kind == WINDOW ? e.target : L"";
    float tag = textWidth(type, F_TEXT, 12 * s) + 16 * s, left = 56 * s;
    float space = w - left - tag - 14 * s;
    drawText(*g, e.name, F_BOLD, 14 * s, ink, G::RectF(left, detail.empty() ? 0 : 4 * s, space, detail.empty() ? h : 21 * s));
    if (!detail.empty()) drawText(*g, detail, F_TEXT, 11.5f * s, sub, G::RectF(left, 24 * s, space, 18 * s));
    drawText(*g, type, F_TEXT, 12 * s, sub, G::RectF(w - tag - 14 * s, 0, tag, h), G::StringAlignmentFar);
    if (localFile(e)) document(*g, e, 12 * s, h / 2 - 16 * s, s);
    g.reset();
    if (!localFile(e)) drawIcon(P.line, findIcon(iconFor(e)), 8 * s, h / 2 - 20 * s, 40 * s);
    BitBlt(d.hDC, r.left, r.top, (int)w, P.row, P.line.dc, 0, 0, SRCCOPY);
}

void paint(HDC dc) {
    float w = (float)P.width, h = (float)P.height, top = (float)P.header, s = P.s;
    P.surf.ensure(P.width, P.height);
    auto g = P.surf.gfx();
    g->Clear(P.bg);
    G::Pen lens(P.c.sub, 2.3f * s);
    lens.SetEndCap(G::LineCapRound);
    g->DrawEllipse(&lens, 21 * s, top / 2 - 11 * s, 17 * s, 17 * s);
    g->DrawLine(&lens, 35.5f * s, top / 2 + 3.5f * s, 42 * s, top / 2 + 10 * s);
    G::RectF esc(w - 54 * s, top / 2 - 11 * s, 34 * s, 22 * s);
    G::GraphicsPath key;
    roundRect(key, esc, 5 * s);
    G::Pen edge(P.c.track, s);
    g->DrawPath(&edge, &key);
    drawText(*g, L"esc", F_TEXT, 12 * s, P.c.sub, esc, G::StringAlignmentCenter);
    if (h > top) {
        G::SolidBrush line(P.c.line);
        g->FillRectangle(&line, 0.f, top - s, w, s);
        if (P.items.empty()) {
            drawText(*g, P.scanning ? L"Looking for apps and files\u2026" : L"No matches", F_BOLD, 14 * s, P.c.text,
                     G::RectF(0, top + 10 * s, w, 24 * s), G::StringAlignmentCenter);
            drawText(*g, L"Try a shorter name, initials or a file extension.", F_TEXT, 12 * s, P.c.sub,
                     G::RectF(0, top + 34 * s, w, 22 * s), G::StringAlignmentCenter);
        } else {
            float y = h - 36 * s;
            g->FillRectangle(&line, 0.f, y, w, s);
            int i = selected();
            if (i >= 0) {
                bool file = localFile(P.items[i]);
                wstring hint = P.items[i].window ? L"Enter to switch" : L"Enter to open";
                if (file && w > 420 * s) hint += L"     Ctrl+Enter to show in Explorer";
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
    P.height = P.header + (P.empty ? 0 : rows ? P.pad * 2 + rows * P.row + px(36) : px(70));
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
    WCHAR text[257];
    GetWindowTextW(P.edit, text, ARRAYSIZE(text));
    P.empty = !text[wcsspn(text, L" \t")];
    P.pending = !P.empty;
    P.picked = false;
    P.enter = 0;
    {
        std::lock_guard<std::mutex> lock(search->mutex);
        search->text = P.empty ? L"" : text;
        search->revision++;
        search->answer.reset();
        search->dirty = !P.empty;
    }
    if (P.empty) showItems({});
    else search->cv.notify_one();
}

void dismiss(bool restore) {
    HWND h = P.hwnd;
    if (!h) return;
    P.hwnd = nullptr;
    {
        std::lock_guard<std::mutex> lock(search->mutex);
        search->hwnd = nullptr;
        search->text.clear();
        search->live.clear();
        search->answer.reset();
        search->revision++;
        search->dirty = false;
    }
    HWND prev = P.previous;
    bool front = GetForegroundWindow() == h;
    DestroyWindow(h);
    DeleteObject(P.font);
    DeleteObject(P.brush);
    P.items.clear();
    P.surf.release();
    P.line.release();
    if (restore && front && IsWindowVisible(prev) && !IsIconic(prev)) SetForegroundWindow(prev);
}

void accept(bool reveal) {
    // A quick Enter belongs to this edit, even if its first results are still being indexed.
    if (P.pending || (!P.empty && P.scanning && P.items.empty())) { P.enter = reveal ? 2 : 1; return; }
    int i = selected();
    if (i < 0) return;
    Entry e = P.items[i];
    dismiss(false);
    if (e.window) {
        if (isAppWindow(e.window)) { activateWindow(e.window); return; }
    } else if (e.pin) { launchPin(*e.pin); return; }
    else if (e.kind == SETTING && e.target.empty()) { showSettings(); return; }
    else if (reveal && localFile(e)) {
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
        SHELLEXECUTEINFOW si{};
        si.cbSize = sizeof si;
        si.fMask = SEE_MASK_FLAG_NO_UI;
        si.lpFile = e.target.c_str();
        si.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&si) || GetLastError() == ERROR_CANCELLED) return;
    }
    MessageBoxW(gCtl, (L"DockBar could not open \"" + e.name + L"\".").c_str(), APP_NAME, MB_ICONINFORMATION | MB_SETFOREGROUND);
}

void selectItem(int i) {
    if (P.pending || P.items.empty()) return;
    P.picked = true;
    SendMessageW(P.list, LB_SETCURSEL, std::clamp(i, 0, (int)P.items.size() - 1), 0);
    InvalidateRect(P.hwnd, nullptr, FALSE);
}

LRESULT CALLBACK inputProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    bool edit = h == P.edit;
    if (P.hwnd) switch (m) {
    case WM_KEYDOWN:
        if (w == VK_ESCAPE) { closeSpotlight(); return 0; }
        if (w == VK_RETURN) { accept(GetKeyState(VK_CONTROL) < 0); return 0; }
        if (w == VK_UP || w == VK_DOWN || w == VK_PRIOR || w == VK_NEXT || w == VK_TAB) {
            int step = w == VK_PRIOR || w == VK_NEXT ? P.page : 1;
            bool back = w == VK_UP || w == VK_PRIOR || (w == VK_TAB && GetKeyState(VK_SHIFT) < 0);
            selectItem(selected() + (back ? -step : step));
            return 0;
        }
        break;
    case WM_CHAR:
        if (w == 1) { SendMessageW(P.edit, EM_SETSEL, 0, -1); return 0; } // Ctrl+A
        if (w == VK_RETURN || w == VK_ESCAPE || w == VK_TAB || w == L'\n') return 0;
        break;
    case WM_MOUSEWHEEL:
        P.wheel += GET_WHEEL_DELTA_WPARAM(w);
        selectItem(selected() - P.wheel / WHEEL_DELTA);
        P.wheel %= WHEEL_DELTA;
        return 0;
    case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_LBUTTONUP: {
        if (edit) break;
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
            if (i >= 0 && i == P.press) accept(w & MK_CONTROL);
            P.press = -1;
        }
        return 0;
    }
    case WM_PAINT:
        if (edit && !GetWindowTextLengthW(h)) {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT r;
            GetClientRect(h, &r);
            FillRect(dc, &r, P.brush);
            HGDIOBJ old = SelectObject(dc, P.font);
            SetTextColor(dc, P.c.sub.ToCOLORREF());
            SetBkMode(dc, TRANSPARENT);
            r.left += px(3);
            DrawTextW(dc, L"Search apps, files and settings", -1, &r, DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SelectObject(dc, old);
            EndPaint(h, &ps);
            return 0;
        }
        break;
    }
    return CallWindowProcW(edit ? P.editProc : P.listProc, h, m, w, l);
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
    case WM_COMMAND: if (HIWORD(w) == EN_CHANGE && (HWND)l == P.edit) changed(); return 0;
    case RESULTS: {
        std::unique_ptr<Entries> answer;
        {
            std::lock_guard<std::mutex> lock(search->mutex);
            answer = std::move(search->answer);
            P.scanning = search->scanning;
        }
        if (!answer) return 0;
        P.pending = false;
        showItems(std::move(*answer));
        if (P.enter) { bool reveal = P.enter == 2; P.enter = 0; accept(reveal); }
        return 0;
    }
    case WM_LBUTTONDOWN:
        if (GET_X_LPARAM(l) > P.width - px(62) && GET_Y_LPARAM(l) < P.header) closeSpotlight();
        else SetFocus(P.edit);
        return 0;
    case WM_SETFOCUS: SetFocus(P.edit); return 0;
    case WM_ACTIVATE: if (LOWORD(w) == WA_INACTIVE) PostMessageW(h, WM_CLOSE, 0, 0); return 0;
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
    P.empty = true;
    P.picked = P.pending = false;
    P.enter = P.wheel = 0;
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
    showItems({});
    ShowWindow(h, SW_SHOW);
    activateWindow(h);
    SetFocus(P.edit);
    auto live = currentItems();
    std::lock_guard<std::mutex> lock(search->mutex);
    search->hwnd = h;
    search->live = std::move(live);
    auto& watches = search->watches;
    if (!search->scanning && (GetTickCount64() >= search->refreshAt ||
        (!watches.empty() && WaitForMultipleObjects((DWORD)watches.size(), watches.data(), FALSE, 0) != WAIT_TIMEOUT))) {
        search->scanning = true;
        search->rescan.notify_one();
    }
}
