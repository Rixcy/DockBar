// A manual check reads GitHub's latest release redirect without following it or downloading the app.
#include "common.h"
#include "dockbar-version.h"
#include <array>
#include <winhttp.h>

const wchar_t APP_VERSION[] = L"" DOCKBAR_VERSION;
static const wchar_t host[] = L"github.com";
static const wstring releases = L"/Rixcy/DockBar/releases";
static const wstring latest = releases + L"/latest";

void viewRelease() { openUri((wstring(L"https://") + host + latest).c_str()); }

using Version = std::array<unsigned, 4>;
static bool parseVersion(const wstring& text, Version& out) {
    out = {};
    size_t part = 0, digits = 0;
    for (wchar_t c : text) {
        if (c == L'.') {
            if (!digits || ++part == out.size()) return false;
            digits = 0;
        } else {
            if (c < L'0' || c > L'9' || (digits && !out[part])) return false;
            out[part] = out[part] * 10 + (c - L'0');
            if (out[part] > 65535) return false;
            ++digits;
        }
    }
    return part && digits;
}

static UpdateResult releaseResult(DWORD status, wstring location, const wstring& installed) {
    if (status == 404) return {UpdateStatus::Missing};
    if (status != 301 && status != 302 && status != 303 && status != 307 && status != 308) return {UpdateStatus::Failed};
    const wstring origin = wstring(L"https://") + host;
    if (ieq(location.substr(0, origin.size()), origin)) location.erase(0, origin.size());
    if (ieq(location, releases)) return {UpdateStatus::Missing};
    const wstring prefix = releases + L"/tag/v";
    if (!ieq(location.substr(0, prefix.size()), prefix)) return {UpdateStatus::Failed};
    wstring number = location.substr(prefix.size());
    Version remote, local;
    if (!parseVersion(number, remote) || !parseVersion(installed, local)) return {UpdateStatus::Failed};
    return remote > local ? UpdateResult{UpdateStatus::Available, number} : UpdateResult{UpdateStatus::Current};
}

UpdateResult checkForUpdates() {
    using Handle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
    Handle session(WinHttpOpen(APP_NAME, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0), WinHttpCloseHandle);
    if (!session || !WinHttpSetTimeouts(session.get(), 5000, 5000, 5000, 5000)) return {UpdateStatus::Failed};
    Handle server(WinHttpConnect(session.get(), host, INTERNET_DEFAULT_HTTPS_PORT, 0), WinHttpCloseHandle);
    if (!server) return {UpdateStatus::Failed};
    Handle request(WinHttpOpenRequest(server.get(), L"HEAD", latest.c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE), WinHttpCloseHandle);
    DWORD disable = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    DWORD status = 0, size = sizeof status;
    if (!request || !WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disable, sizeof disable) ||
        !WinHttpSendRequest(request.get(), nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request.get(), nullptr) ||
        !WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr))
        return {UpdateStatus::Failed};
    wchar_t location[256] = {};
    size = sizeof location;
    if (status != 404 && !WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_LOCATION, nullptr, location, &size, nullptr))
        return {UpdateStatus::Failed};
    return releaseResult(status, location, APP_VERSION);
}
