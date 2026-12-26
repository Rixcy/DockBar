// Exercise the release responses offline. Never launch a browser from the test.
#include "../src/common.h"
#include <cassert>
#include <cstdio>

HINSTANCE gInst;
HWND gCtl;
static wstring opened;
static void rememberLink(const wchar_t* uri) { opened = uri; }
#define openUri rememberLink
#include "../src/update.cpp"

int main() {
    const wstring tag = L"https://github.com/Rixcy/DockBar/releases/tag/v";
    auto result = releaseResult(302, tag + L"2.10", L"2.9");
    assert(result.status == UpdateStatus::Available && result.version == L"2.10");
    assert(releaseResult(302, tag + L"2.0.1", L"2.0").status == UpdateStatus::Available);
    assert(releaseResult(302, tag + L"2.0.0.1", L"2.0.0").status == UpdateStatus::Available);
    assert(releaseResult(302, tag + L"2.0.0", L"2.0").status == UpdateStatus::Current);
    assert(releaseResult(302, tag + L"2.9", L"3.0").status == UpdateStatus::Current);
    assert(releaseResult(302, L"/rixcy/dockbar/releases/tag/v2.1", L"2.0").status == UpdateStatus::Available);
    assert(releaseResult(404, L"", APP_VERSION).status == UpdateStatus::Missing);
    assert(releaseResult(302, L"/Rixcy/DockBar/releases", APP_VERSION).status == UpdateStatus::Missing);
    for (DWORD status : {200, 403, 429, 500})
        assert(releaseResult(status, tag + L"3.0", APP_VERSION).status == UpdateStatus::Failed);
    for (auto text : {L"", L"3", L"+3.0", L"3..0", L"3.0.", L"3.0.0-rc.1", L"3.0.0.0.0", L"03.0", L"999999999999.1", L"3.0?x"})
        assert(releaseResult(302, tag + text, APP_VERSION).status == UpdateStatus::Failed);
    for (auto path : {L"", L"https://example.org/Rixcy/DockBar/releases/tag/v3.0", L"/Other/DockBar/releases/tag/v3.0"})
        assert(releaseResult(302, path, APP_VERSION).status == UpdateStatus::Failed);
    assert(releaseResult(302, tag + APP_VERSION, APP_VERSION).status == UpdateStatus::Current);
    assert(opened.empty());
    viewRelease();
    assert(opened == L"https://github.com/Rixcy/DockBar/releases/latest");
    std::puts("Passed version ordering, invalid responses, missing releases and the GitHub link");
}
