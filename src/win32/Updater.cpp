/**
 * @file Updater.cpp
 * @brief Update check (GitHub release, folder, pCloud link, URL), download, verification, swap and restart.
 */

#include "Updater.h"

#include "Credentials.h"
#include "Resource.h"
#include "Theme.h"
#include "Version.h" // generated: tools/GenerateVersion.ps1 or cmake/GenerateVersion.cmake
#include "core/GitHubRelease.h"
#include "core/Json.h"
#include "core/Unzip.h"

#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>
#include <winver.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string_view>
#include <thread>
#include <utility>

namespace fs = std::filesystem;

namespace lvw {

namespace {

/// Name of the generic credential holding the update source of this machine.
constexpr wchar_t kCredentialName[] = L"LogViewer/Update source";
constexpr wchar_t kWindowClass[] = L"LvUpdater";
constexpr wchar_t kAppName[] = L"LogViewer";
/// Registry value (under HKCU\Software\LogViewer) that turns the automatic checks off.
constexpr wchar_t kRegKey[] = L"Software\\LogViewer";
constexpr wchar_t kRegAutomatic[] = L"CheckForUpdates";

/// The newest release that is neither a draft nor a pre-release.
constexpr wchar_t kLatestReleaseUrl[] = L"https://api.github.com/repos/kokolorix/LogViewer/releases/latest";
/// Shown when the release names no page of its own.
constexpr wchar_t kReleasesPage[] = L"https://github.com/kokolorix/LogViewer/releases";
/// Only pages there are opened in the browser.
constexpr wchar_t kGitHubPrefix[] = L"https://github.com/";
/// Typed into the source field, this means the GitHub releases as well as an empty field.
constexpr wchar_t kGitHubKeyword[] = L"github";

/// Posted to the helper window; lParam is a CheckResult/InstallResult the receiver deletes.
constexpr UINT kMsgChecked = WM_APP + 70;
constexpr UINT kMsgInstalled = WM_APP + 71;
/// To the open dialog: state changed.
constexpr UINT kMsgChanged = WM_APP + 72;
/// To the helper window: restart as soon as the dialog is closed; wParam = expected link time.
constexpr UINT kMsgRestart = WM_APP + 73;

constexpr UINT_PTR kCheckTimer = 1;
constexpr UINT kFirstCheckDelayMs = 20 * 1000;
constexpr UINT kFolderIntervalMs = 10 * 60 * 1000;
constexpr UINT kLinkIntervalMs = 60 * 60 * 1000;
/// GitHub allows 60 unauthenticated requests an hour; a release is rarer than that.
constexpr UINT kGitHubIntervalMs = 6 * 60 * 60 * 1000;

// Upper limits when downloading: a stamp has a few hundred bytes, the API answer a few
// kilobytes, the EXE or the ZIP a few MB
constexpr std::size_t kMarkerLimit = 64 * 1024;
constexpr std::size_t kApiLimit = 4 * 1024 * 1024;
constexpr std::size_t kExeLimit = 256 * 1024 * 1024;

/// Subfolder of the deploy folder for this build, as $(Platform) names it.
constexpr wchar_t kPlatform[] =
#if defined(_M_ARM64) || defined(__aarch64__)
    L"ARM64";
#elif defined(_M_X64) || defined(__x86_64__)
    L"x64";
#else
    L"Win32";
#endif

/// Where the new build is: determined by a check from the source, used by the update.
struct Location {
    enum class Kind { None, GitHub, Folder, PCloud, Url };
    Kind kind = Kind::None;
    fs::path exePath;             // Folder: the EXE
    std::wstring apiHost;         // PCloud: api.pcloud.com or eapi.pcloud.com
    std::wstring code;            // PCloud: code of the link
    std::uint64_t exeFileId = 0;  // PCloud: file id of the EXE in the folder link; 0 = none
    std::wstring exeUrl;          // Url: the EXE next to the stamp
    lv::github::Release release;  // GitHub: the latest release and its ZIP for this platform
};

struct CheckResult {
    std::wstring source;
    bool interactive = false;     // started in the dialog
    bool ok = false;
    std::wstring error;
    BuildInfo info;
    Location location;
};

struct InstallResult {
    bool ok = false;
    std::wstring error;
    std::uint32_t linkTime = 0;   // the build the restart should come up with
    std::vector<std::wstring> warnings; // GitHub: files beside the EXE that could not be replaced
};

enum class Status { Idle, Checking, UpToDate, Available, Failed, Installing };

struct State {
    Status status = Status::Idle;
    BuildInfo available;          // Available: the newer build; UpToDate: what the source has
    Location location;            // of the last successful check
    std::wstring message;         // Failed: why
};

HWND g_window = nullptr;
HWND g_dialog = nullptr;
updater::Host g_host;
State g_state;
bool g_busy = false;              // a check or an update is running
bool g_stopped = false;
bool g_automatic = true;          // periodic checks; the dialog checks either way

void debugLog(const std::wstring& what) { OutputDebugStringW((L"LogViewer update: " + what + L"\n").c_str()); }

// --- Helpers ----------------------------------------------------------------

std::wstring trimmed(std::wstring text) {
    auto notSpace = [](wchar_t c) { return !std::iswspace(c); };
    text.erase(text.begin(), std::find_if(text.begin(), text.end(), notSpace));
    text.erase(std::find_if(text.rbegin(), text.rend(), notSpace).base(), text.end());
    // A path copied from Explorer comes in quotes
    if (text.size() >= 2 && text.front() == L'"' && text.back() == L'"') text = text.substr(1, text.size() - 2);
    return text;
}

bool startsWithNoCase(std::wstring_view text, std::wstring_view prefix) {
    return text.size() >= prefix.size() && _wcsnicmp(text.data(), prefix.data(), prefix.size()) == 0;
}

bool equalsNoCase(std::wstring_view a, std::wstring_view b) {
    return a.size() == b.size() && _wcsnicmp(a.data(), b.data(), a.size()) == 0;
}

std::wstring systemErrorText(DWORD error) {
    wchar_t* buffer = nullptr;
    HMODULE winhttp = GetModuleHandleW(L"winhttp.dll");
    DWORD length = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                      FORMAT_MESSAGE_IGNORE_INSERTS | (winhttp ? FORMAT_MESSAGE_FROM_HMODULE : 0),
                                  winhttp, error, 0, reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
    std::wstring text = length > 0 ? trimmed(std::wstring(buffer, length)) : std::wstring();
    LocalFree(buffer);
    return text.empty() ? L"Error " + std::to_wstring(error) : text + L" (" + std::to_wstring(error) + L")";
}

fs::path ownExePath() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) return {};
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

/// TimeDateStamp of the PE header in data, or 0.
std::uint32_t linkTimeOfImage(const BYTE* data, std::size_t size) {
    if (size < sizeof(IMAGE_DOS_HEADER)) return 0;
    IMAGE_DOS_HEADER dos;
    memcpy(&dos, data, sizeof(dos));
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 ||
        static_cast<std::size_t>(dos.e_lfanew) + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) > size)
        return 0;
    const BYTE* nt = data + dos.e_lfanew;
    DWORD signature = 0;
    memcpy(&signature, nt, sizeof(signature));
    if (signature != IMAGE_NT_SIGNATURE) return 0;
    IMAGE_FILE_HEADER header;
    memcpy(&header, nt + sizeof(DWORD), sizeof(header));
    return header.TimeDateStamp;
}

/// An empty source or the keyword "github" means the GitHub releases.
bool isGitHubSource(const std::wstring& source) {
    const std::wstring s = trimmed(source);
    return s.empty() || equalsNoCase(s, kGitHubKeyword);
}

/// Machine of the PE header in data, or 0.
WORD machineOfImage(const BYTE* data, std::size_t size) {
    if (size < sizeof(IMAGE_DOS_HEADER)) return 0;
    IMAGE_DOS_HEADER dos;
    memcpy(&dos, data, sizeof(dos));
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 ||
        static_cast<std::size_t>(dos.e_lfanew) + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) > size)
        return 0;
    IMAGE_FILE_HEADER header;
    memcpy(&header, data + dos.e_lfanew + sizeof(DWORD), sizeof(header));
    return header.Machine;
}

/// Link time of the running image from memory: what was loaded, whatever is on disk now.
std::uint32_t ownLinkTime() {
    auto* base = reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
    return base ? linkTimeOfImage(base, 4096) : 0; // the headers of an image are at least one page
}

std::uint32_t linkTimeOfFile(const fs::path& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return 0;
    BYTE header[4096]{};
    DWORD read = 0;
    BOOL ok = ReadFile(file, header, sizeof(header), &read, nullptr);
    CloseHandle(file);
    return ok ? linkTimeOfImage(header, read) : 0;
}

/// Build of an EXE without stamp: link time, version and FileDescription.
std::optional<BuildInfo> buildInfoOfFile(const fs::path& path) {
    BuildInfo info;
    info.linkTime = linkTimeOfFile(path);
    if (info.linkTime == 0) return std::nullopt;
    info.file = path.filename().wstring();
    std::error_code ec;
    info.size = fs::file_size(path, ec);
    if (ec) info.size = 0;

    DWORD handle = 0;
    DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    std::vector<BYTE> data(size);
    if (size != 0 && GetFileVersionInfoW(path.c_str(), 0, size, data.data())) {
        VS_FIXEDFILEINFO* fixed = nullptr;
        UINT length = 0;
        if (VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&fixed), &length) && fixed) {
            info.version = std::to_wstring(HIWORD(fixed->dwFileVersionMS)) + L"." +
                           std::to_wstring(LOWORD(fixed->dwFileVersionMS)) + L"." +
                           std::to_wstring(HIWORD(fixed->dwFileVersionLS)) + L"." +
                           std::to_wstring(LOWORD(fixed->dwFileVersionLS));
            info.dirty = (fixed->dwFileFlags & VS_FF_PRIVATEBUILD) != 0;
        }
        // "LogViewer - <branch>: <commit>[ (dirty)]", see res/LogViewer.rc
        wchar_t* text = nullptr;
        if (VerQueryValueW(data.data(), L"\\StringFileInfo\\040904b0\\FileDescription",
                           reinterpret_cast<void**>(&text), &length) &&
            text) {
            std::wstring d(text);
            if (auto dash = d.find(L" - "); dash != std::wstring::npos) d.erase(0, dash + 3);
            if (auto dirty = d.find(L" (dirty)"); dirty != std::wstring::npos) d.erase(dirty);
            if (auto colon = d.rfind(L": "); colon != std::wstring::npos) {
                info.branch = d.substr(0, colon);
                info.commit = d.substr(colon + 2);
            }
        }
    }
    if (info.version.empty()) info.version = L"?";
    return info;
}

/// Reads LogViewer.version.json.
std::optional<BuildInfo> parseMarker(std::string_view text, std::wstring& error) {
    std::string why;
    auto root = lv::json::parse(text, &why);
    if (!root || !root->isObject()) {
        error = L"The version marker is no valid JSON" + (why.empty() ? std::wstring() : L": " + widen(why));
        return std::nullopt;
    }
    BuildInfo info;
    info.version = widen(root->getString("version", "?"));
    info.branch = widen(root->getString("branch"));
    info.commit = widen(root->getString("commit"));
    info.dirty = root->getBool("dirty");
    double lt = root->getNumber("linkTime");
    info.linkTime = lt > 0 && lt < 4294967296.0 ? static_cast<std::uint32_t>(lt) : 0;
    info.file = widen(root->getString("file", "LogViewer.exe"));
    double size = root->getNumber("size");
    info.size = size > 0 ? static_cast<std::uint64_t>(size) : 0;
    info.sha256 = root->getString("sha256");
    std::transform(info.sha256.begin(), info.sha256.end(), info.sha256.begin(),
                   [](char c) { return static_cast<char>(c >= 'A' && c <= 'F' ? c - 'A' + 'a' : c); });
    if (info.linkTime == 0) {
        error = L"The version marker has no link time.";
        return std::nullopt;
    }
    // Only a name: a stamp must not redirect the update elsewhere
    if (info.file.empty() || info.file.find_first_of(L"\\/:") != std::wstring::npos) info.file = L"LogViewer.exe";
    return info;
}

std::optional<std::string> readFile(const fs::path& path, std::size_t limit) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) return std::nullopt;
    std::string text(limit, '\0');
    stream.read(text.data(), static_cast<std::streamsize>(limit));
    text.resize(static_cast<std::size_t>(stream.gcount()));
    return text;
}

std::string sha256Hex(const BYTE* data, std::size_t size) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0))) return {};
    BYTE digest[32]{};
    NTSTATUS status = BCryptHash(alg, nullptr, 0, const_cast<PUCHAR>(data), static_cast<ULONG>(size), digest,
                                 sizeof(digest));
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!BCRYPT_SUCCESS(status)) return {};
    static constexpr char kHex[] = "0123456789abcdef";
    std::string text;
    for (BYTE b : digest) {
        text += kHex[b >> 4];
        text += kHex[b & 0x0F];
    }
    return text;
}

// --- HTTP -------------------------------------------------------------------

class HttpHandle {
public:
    explicit HttpHandle(HINTERNET h) : h_(h) {}
    ~HttpHandle() {
        if (h_) WinHttpCloseHandle(h_);
    }
    HttpHandle(const HttpHandle&) = delete;
    HttpHandle& operator=(const HttpHandle&) = delete;
    HINTERNET get() const { return h_; }

private:
    HINTERNET h_;
};

/// GET of an https URL, follows redirects (a release asset to its storage host). false with error on
/// failure or status != 200; status holds the HTTP status if there was an answer.
bool httpGet(const std::wstring& url, std::string& body, std::size_t limit, std::wstring& error,
             const wchar_t* headers = nullptr, DWORD* statusOut = nullptr) {
    if (statusOut) *statusOut = 0;
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    parts.dwUrlPathLength = static_cast<DWORD>(-1);
    parts.dwExtraInfoLength = static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || parts.nScheme != INTERNET_SCHEME_HTTPS) {
        error = L"Not an https URL: " + url;
        return false;
    }
    std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);

    // GitHub's API refuses requests without a User-Agent
    const std::wstring agent = std::wstring(kAppName) + L"/" VER_WIDEN(VER_VERSION_STR);
    HINTERNET opened =
        WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!opened) // before Windows 8.1 there is no automatic proxy
        opened = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    HttpHandle session(opened);
    if (!session.get()) {
        error = L"WinHTTP: " + systemErrorText(GetLastError());
        return false;
    }
    WinHttpSetTimeouts(session.get(), 15000, 15000, 15000, 60000);
    HttpHandle connection(WinHttpConnect(session.get(), host.c_str(), parts.nPort, 0));
    if (!connection.get()) {
        error = L"Connecting to " + host + L": " + systemErrorText(GetLastError());
        return false;
    }
    HttpHandle request(WinHttpOpenRequest(connection.get(), L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                          WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request.get() ||
        !WinHttpSendRequest(request.get(), headers ? headers : WINHTTP_NO_ADDITIONAL_HEADERS,
                            headers ? static_cast<DWORD>(-1L) : 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) {
        error = host + L": " + systemErrorText(GetLastError());
        return false;
    }
    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX);
    if (statusOut) *statusOut = status;
    body.clear();
    for (;;) {
        DWORD avail = 0;
        if (!WinHttpQueryDataAvailable(request.get(), &avail)) {
            error = host + L": " + systemErrorText(GetLastError());
            return false;
        }
        if (avail == 0) break;
        if (body.size() + avail > limit) {
            error = host + L": the answer is larger than expected.";
            return false;
        }
        std::size_t offset = body.size();
        body.resize(offset + avail);
        DWORD read = 0;
        if (!WinHttpReadData(request.get(), body.data() + offset, avail, &read)) {
            error = host + L": " + systemErrorText(GetLastError());
            return false;
        }
        body.resize(offset + read);
    }
    if (status != 200) {
        error = host + L": HTTP " + std::to_wstring(status);
        return false;
    }
    return true;
}

// --- pCloud -----------------------------------------------------------------

/// Value of code in a public pCloud link, e.g. https://u.pcloud.link/publink/show?code=XZ...
std::wstring pcloudCode(const std::wstring& url) {
    std::size_t start = url.find(L"?code=");
    if (start == std::wstring::npos) start = url.find(L"&code=");
    if (start == std::wstring::npos) return {};
    start += 6;
    std::size_t end = url.find_first_of(L"&#", start);
    std::wstring code = url.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
    // A code consists of letters and digits; anything else does not belong into a query
    if (code.empty() || !std::all_of(code.begin(), code.end(), [](wchar_t c) { return std::iswalnum(c) != 0; }))
        return {};
    return code;
}

/// Calls a method of the pCloud API; false with error unless the answer has result 0.
bool pcloudCall(const std::wstring& apiHost, const std::wstring& method, lv::json::Value& answer,
                std::wstring& error) {
    std::string body;
    if (!httpGet(L"https://" + apiHost + L"/" + method, body, 4 * 1024 * 1024, error)) return false;
    auto parsed = lv::json::parse(body);
    if (!parsed) {
        error = apiHost + L": the answer is no JSON.";
        return false;
    }
    if (double r = parsed->getNumber("result", -1); r != 0) {
        error = L"pCloud: " + widen(parsed->getString("error", "error " + std::to_string(static_cast<long long>(r))));
        return false;
    }
    answer = std::move(*parsed);
    return true;
}

/// Entry name (file or folder) in the content of a folder, or nullptr.
const lv::json::Value* findEntry(const lv::json::Value& folder, std::wstring_view name, bool isFolder) {
    const lv::json::Value* contents = folder.find("contents");
    if (!contents) return nullptr;
    for (std::size_t i = 0; i < contents->size(); ++i) {
        const lv::json::Value* e = contents->at(i);
        if (e && e->getBool("isfolder") == isFolder && equalsNoCase(widen(e->getString("name")), name)) return e;
    }
    return nullptr;
}

std::uint64_t findFileId(const lv::json::Value& folder, std::wstring_view name) {
    const lv::json::Value* e = findEntry(folder, name, false);
    return e ? static_cast<std::uint64_t>(e->getNumber("fileid")) : 0;
}

/// Downloads a file of a public link: getpublinkdownload names server and path.
bool pcloudDownload(const Location& loc, std::uint64_t fileId, std::string& body, std::size_t limit,
                    std::wstring& error) {
    std::wstring method = L"getpublinkdownload?code=" + loc.code;
    if (fileId) method += L"&fileid=" + std::to_wstring(fileId);
    lv::json::Value answer;
    if (!pcloudCall(loc.apiHost, method, answer, error)) return false;
    std::wstring path = widen(answer.getString("path"));
    std::wstring host = widen(answer.getString("hosts.0"));
    if (path.empty() || host.empty()) {
        error = L"pCloud did not name a download server.";
        return false;
    }
    return httpGet(L"https://" + host + path, body, limit, error);
}

/// Resolves a public pCloud link and reads the stamp in it.
void checkPCloud(const std::wstring& url, CheckResult& result) {
    Location loc;
    loc.kind = Location::Kind::PCloud;
    loc.code = pcloudCode(url);
    if (loc.code.empty()) {
        result.error = L"The link has no code=..., copy it from \"Share link\" in pCloud.";
        return;
    }
    // A link of the EU region (e.pcloud.link) is known only to eapi, one of the US region only to api
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwHostNameLength = static_cast<DWORD>(-1);
    std::wstring linkHost;
    if (WinHttpCrackUrl(url.c_str(), 0, 0, &parts) && parts.lpszHostName)
        linkHost.assign(parts.lpszHostName, parts.dwHostNameLength);
    std::vector<std::wstring> apiHosts = {L"api.pcloud.com", L"eapi.pcloud.com"};
    if (startsWithNoCase(linkHost, L"e")) std::swap(apiHosts[0], apiHosts[1]);

    lv::json::Value answer;
    std::wstring firstError;
    bool found = false;
    for (const std::wstring& apiHost : apiHosts) {
        std::wstring attempt;
        if (pcloudCall(apiHost, L"showpublink?code=" + loc.code, answer, attempt)) {
            loc.apiHost = apiHost;
            found = true;
            break;
        }
        if (firstError.empty()) firstError = attempt;
    }
    if (!found) {
        result.error = firstError;
        return;
    }
    const lv::json::Value* metadata = answer.find("metadata");
    if (!metadata) {
        result.error = L"pCloud did not describe the link.";
        return;
    }

    std::string marker;
    if (metadata->getBool("isfolder")) {
        // The deploy folder itself or the folder above it with one subfolder per platform
        const lv::json::Value* folder = metadata;
        std::uint64_t markerId = findFileId(*folder, updater::kMarkerName);
        if (!markerId) {
            if (const lv::json::Value* platform = findEntry(*metadata, kPlatform, true)) {
                folder = platform;
                markerId = findFileId(*folder, updater::kMarkerName);
            }
        }
        if (!markerId) {
            result.error = std::wstring(L"No ") + updater::kMarkerName + L" in the shared folder, nor in its " +
                           kPlatform + L" subfolder.";
            return;
        }
        if (!pcloudDownload(loc, markerId, marker, kMarkerLimit, result.error)) return;
        auto info = parseMarker(marker, result.error);
        if (!info) return;
        loc.exeFileId = findFileId(*folder, info->file);
        result.location = loc;
        result.info = std::move(*info);
        result.ok = true;
        return;
    }
    // A link to the stamp only: enough to detect, not to update
    if (!equalsNoCase(widen(metadata->getString("name")), updater::kMarkerName)) {
        result.error = std::wstring(L"The link is for a single file; share the folder with ") +
                       updater::kMarkerName + L" instead.";
        return;
    }
    if (!pcloudDownload(loc, 0, marker, kMarkerLimit, result.error)) return;
    auto info = parseMarker(marker, result.error);
    if (!info) return;
    result.location = loc;
    result.info = std::move(*info);
    result.ok = true;
}

// --- Check ------------------------------------------------------------------

/// Stamp of a folder or the EXE in it: first the folder itself, then its platform subfolder.
void checkFolder(fs::path folder, CheckResult& result) {
    std::error_code ec;
    if (!fs::is_directory(folder, ec)) {
        if (fs::is_regular_file(folder, ec)) { // path to the stamp or to the EXE itself
            folder = folder.parent_path();
        } else {
            result.error = L"Not found: " + folder.wstring();
            return;
        }
    }
    const fs::path exeName = ownExePath().filename();
    for (const fs::path& candidate : {folder, folder / kPlatform}) {
        const fs::path markerPath = candidate / updater::kMarkerName;
        if (fs::is_regular_file(markerPath, ec)) {
            auto text = readFile(markerPath, kMarkerLimit);
            if (!text) {
                result.error = L"Cannot read " + markerPath.wstring();
                return;
            }
            auto info = parseMarker(*text, result.error);
            if (!info) return;
            result.location.kind = Location::Kind::Folder;
            result.location.exePath = candidate / info->file;
            result.info = std::move(*info);
            result.ok = true;
            return;
        }
        const fs::path exePath = candidate / exeName;
        if (fs::is_regular_file(exePath, ec)) {
            auto info = buildInfoOfFile(exePath);
            if (!info) {
                result.error = L"Cannot read the version of " + exePath.wstring();
                return;
            }
            result.location.kind = Location::Kind::Folder;
            result.location.exePath = exePath;
            result.info = std::move(*info);
            result.ok = true;
            return;
        }
    }
    result.error = std::wstring(L"Neither ") + updater::kMarkerName + L" nor " + exeName.wstring() + L" in " +
                   folder.wstring();
}

void checkUrl(const std::wstring& url, CheckResult& result) {
    std::string marker;
    if (!httpGet(url, marker, kMarkerLimit, result.error)) return;
    auto info = parseMarker(marker, result.error);
    if (!info) return;
    result.location.kind = Location::Kind::Url;
    // The EXE next to the stamp: replace the last path segment, drop the query
    std::wstring base = url.substr(0, url.find_first_of(L"?#"));
    base.erase(base.rfind(L'/') + 1);
    result.location.exeUrl = base + info->file;
    result.info = std::move(*info);
    result.ok = true;
}

/// Asks GitHub for the latest release and its ZIP for this platform.
void checkGitHub(CheckResult& result) {
    std::string body;
    DWORD status = 0;
    if (!httpGet(kLatestReleaseUrl, body, kApiLimit, result.error,
                 L"Accept: application/vnd.github+json\r\nX-GitHub-Api-Version: 2022-11-28", &status)) {
        if (status == 404) result.error = L"No release of LogViewer has been published on GitHub yet.";
        else if (status == 403 || status == 429)
            result.error = L"GitHub refuses more requests from this network for now (rate limit); try again later.";
        return;
    }
    lv::github::Release release;
    std::string why;
    if (!lv::github::parseLatestRelease(body, narrow(kPlatform), release, why)) {
        result.error = widen(why);
        return;
    }
    result.info = BuildInfo{};
    result.info.version = widen(release.version);
    result.info.file = ownExePath().filename().wstring();
    result.location.kind = Location::Kind::GitHub;
    result.location.release = std::move(release);
    result.ok = true;
}

/// One check; runs in the worker thread.
void check(CheckResult& result) {
    const std::wstring source = trimmed(result.source);
    if (isGitHubSource(source)) {
        checkGitHub(result);
    } else if (startsWithNoCase(source, L"https://") || startsWithNoCase(source, L"http://")) {
        if (source.find(L"pcloud") != std::wstring::npos && !pcloudCode(source).empty()) checkPCloud(source, result);
        else checkUrl(source, result);
    } else {
        std::wstring expanded(32768, L'\0');
        DWORD n = ExpandEnvironmentStringsW(source.c_str(), expanded.data(), static_cast<DWORD>(expanded.size()));
        if (n > 0 && n <= expanded.size()) expanded.resize(n - 1);
        else expanded = source;
        checkFolder(fs::path(expanded), result);
    }
}

// --- Update -----------------------------------------------------------------

fs::path withSuffix(fs::path path, const wchar_t* suffix) {
    path += suffix;
    return path;
}

/// Puts target.new in place of target, which becomes target.old. Empty, or why it failed.
std::wstring swapIn(const fs::path& target) {
    const fs::path fresh = withSuffix(target, L".new");
    const fs::path old = withSuffix(target, L".old");
    DeleteFileW(old.c_str());
    const bool existed = GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES;
    // A running image (or an open PDB) cannot be overwritten, but it can be renamed
    if (existed && !MoveFileExW(target.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING))
        return L"Cannot rename " + target.filename().wstring() + L": " + systemErrorText(GetLastError());
    if (!MoveFileExW(fresh.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        std::wstring why =
            L"Cannot put the new " + target.filename().wstring() + L" in place: " + systemErrorText(GetLastError());
        if (existed) MoveFileExW(old.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING);
        return why;
    }
    return {};
}

/// A plain file name from the archive: no folder, no drive, no "." or "..".
bool isPlainName(std::string_view name) {
    return !name.empty() && name != "." && name != ".." && name.find_first_of("/\\:") == std::string_view::npos;
}

std::string lowerAscii(std::string text) {
    for (char& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return text;
}

/// Downloads the ZIP of the release, checks it and puts its platform folder in place of the
/// running files (LogViewer.exe, .pdb, .version.json); runs in the worker thread.
void installFromGitHub(const lv::github::Release& release, InstallResult& result) {
    if (release.assetUrl.empty()) {
        result.error = std::wstring(L"The release has no ZIP for ") + kPlatform + L"; see the release page.";
        return;
    }
    std::string zipData;
    if (!httpGet(widen(release.assetUrl), zipData, kExeLimit, result.error, L"Accept: application/octet-stream"))
        return;
    if (release.assetSize && zipData.size() != release.assetSize) {
        result.error = L"The download has " + std::to_wstring(zipData.size()) + L" bytes instead of " +
                       std::to_wstring(release.assetSize) + L".";
        return;
    }
    if (!release.assetSha256.empty() &&
        sha256Hex(reinterpret_cast<const BYTE*>(zipData.data()), zipData.size()) != release.assetSha256) {
        result.error = L"The SHA-256 of the download does not match the one GitHub publishes.";
        return;
    }

    lv::zip::Archive archive;
    if (!archive.Open(zipData, result.error)) return;

    // The platform folder, as tools/PublishRelease.ps1 packs it, or the root of the archive
    const std::string marker = narrow(updater::kMarkerName);
    std::string folder;
    for (const std::string& candidate : {narrow(kPlatform) + "/", std::string()}) {
        if (archive.Find(candidate + marker) || archive.Find(candidate + "LogViewer.exe")) {
            folder = candidate;
            break;
        }
    }
    const lv::zip::Entry* markerEntry = archive.Find(folder + marker);
    if (!markerEntry) {
        result.error = L"The download has no " + std::wstring(updater::kMarkerName) + L" for " + kPlatform + L".";
        return;
    }
    std::string markerText;
    if (!archive.Extract(*markerEntry, markerText, result.error)) return;
    auto info = parseMarker(markerText, result.error);
    if (!info) return;

    const fs::path ownExe = ownExePath();
    const fs::path ownFolder = ownExe.parent_path();
    struct File {
        fs::path target;
        std::string data;
    };
    std::optional<File> exe;
    std::vector<File> others;
    for (const lv::zip::Entry& e : archive.entries()) {
        if (e.isFolder() || e.name.size() <= folder.size() || lowerAscii(e.name.substr(0, folder.size())) != lowerAscii(folder))
            continue;
        const std::string name = e.name.substr(folder.size());
        if (!isPlainName(name)) continue; // nested folders and odd names stay out
        File file;
        if (!archive.Extract(e, file.data, result.error)) return;
        if (lowerAscii(name) == lowerAscii(narrow(info->file))) {
            file.target = ownExe; // under the name it runs with, even if renamed
            exe = std::move(file);
        } else {
            file.target = ownFolder / widen(name);
            others.push_back(std::move(file));
        }
    }
    if (!exe) {
        result.error = L"The download has no " + info->file + L" for " + kPlatform + L".";
        return;
    }

    // Only what the marker announces, built for this processor
    auto* bytes = reinterpret_cast<const BYTE*>(exe->data.data());
    const WORD machine = machineOfImage(bytes, exe->data.size());
    auto* own = reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
    if (machine == 0) {
        result.error = L"The executable in the download is no Windows program.";
        return;
    }
    if (own && machine != machineOfImage(own, 4096)) {
        result.error = std::wstring(L"The executable in the download is not built for ") + kPlatform + L".";
        return;
    }
    if (info->size && exe->data.size() != info->size) {
        result.error = L"The executable in the download does not have the size its marker names.";
        return;
    }
    if (!info->sha256.empty() && sha256Hex(bytes, exe->data.size()) != info->sha256) {
        result.error = L"The SHA-256 of the executable in the download does not match its marker.";
        return;
    }
    if (linkTimeOfImage(bytes, exe->data.size()) != info->linkTime) {
        result.error = L"The executable in the download is not the build its marker describes.";
        return;
    }

    // Write everything first, so a full disk or a read-only folder changes nothing
    std::vector<fs::path> written;
    auto writeNew = [&](const File& f) {
        const fs::path fresh = withSuffix(f.target, L".new");
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        out.write(f.data.data(), static_cast<std::streamsize>(f.data.size()));
        out.close();
        if (out) {
            written.push_back(fresh);
            return true;
        }
        result.error = L"Cannot write " + fresh.wstring() +
                       L". Without write access to this folder, download the ZIP from the release page and unpack "
                       L"it by hand.";
        for (const fs::path& p : written) DeleteFileW(p.c_str());
        DeleteFileW(fresh.c_str());
        return false;
    };
    if (!writeNew(*exe)) return;
    for (const File& f : others)
        if (!writeNew(f)) return;

    // The executable decides; a PDB held open by a debugger only costs symbols
    if (std::wstring why = swapIn(exe->target); !why.empty()) {
        result.error = why;
        for (const fs::path& p : written) DeleteFileW(p.c_str());
        return;
    }
    for (const File& f : others) {
        if (std::wstring why = swapIn(f.target); !why.empty()) {
            result.warnings.push_back(why);
            DeleteFileW(withSuffix(f.target, L".new").c_str());
        }
    }
    result.linkTime = info->linkTime;
    result.ok = true;
}

/// Gets the new EXE as LogViewer.exe.new, verifies it, swaps it in; runs in the worker thread.
void install(const Location& loc, const BuildInfo& info, InstallResult& result) {
    if (loc.kind == Location::Kind::GitHub) {
        installFromGitHub(loc.release, result);
        return;
    }
    const fs::path ownExe = ownExePath();
    result.linkTime = info.linkTime;
    std::error_code ec;

    // The source is the running file: it already is the new one, or pCloud will make it so shortly
    if (loc.kind == Location::Kind::Folder && fs::equivalent(loc.exePath, ownExe, ec)) {
        result.ok = true;
        return;
    }
    std::string data;
    switch (loc.kind) {
    case Location::Kind::Folder: {
        auto file = readFile(loc.exePath, kExeLimit);
        if (!file) {
            result.error = L"Cannot read " + loc.exePath.wstring();
            return;
        }
        data = std::move(*file);
        break;
    }
    case Location::Kind::PCloud:
        if (!loc.exeFileId) {
            result.error = L"The link shows no " + info.file + L"; share the folder that holds it.";
            return;
        }
        if (!pcloudDownload(loc, loc.exeFileId, data, kExeLimit, result.error)) return;
        break;
    case Location::Kind::Url:
        if (!httpGet(loc.exeUrl, data, kExeLimit, result.error)) return;
        break;
    case Location::Kind::GitHub:
    case Location::Kind::None:
        result.error = L"No update source.";
        return;
    }

    // Only what the stamp announced: no half-synced file, no other build
    auto* bytes = reinterpret_cast<const BYTE*>(data.data());
    if (info.size && data.size() != info.size) {
        result.error = L"The new executable has " + std::to_wstring(data.size()) + L" bytes instead of " +
                       std::to_wstring(info.size) + L"; it may still be syncing, try again later.";
        return;
    }
    if (!info.sha256.empty() && sha256Hex(bytes, data.size()) != info.sha256) {
        result.error = L"The SHA-256 of the new executable does not match the marker; it may still be syncing.";
        return;
    }
    if (linkTimeOfImage(bytes, data.size()) != info.linkTime) {
        result.error = L"The executable in the source is not the build the marker describes; try again later.";
        return;
    }

    fs::path newExe = ownExe;
    newExe += L".new";
    fs::path oldExe = ownExe;
    oldExe += L".old";
    {
        std::ofstream out(newExe, std::ios::binary | std::ios::trunc);
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.close();
        if (!out) {
            result.error = L"Cannot write " + newExe.wstring() + L" (no write access to the folder?).";
            DeleteFileW(newExe.c_str());
            return;
        }
    }
    // A running image cannot be overwritten, but it can be renamed
    DeleteFileW(oldExe.c_str());
    if (!MoveFileExW(ownExe.c_str(), oldExe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        result.error = L"Cannot rename the running executable: " + systemErrorText(GetLastError());
        DeleteFileW(newExe.c_str());
        return;
    }
    if (!MoveFileExW(newExe.c_str(), ownExe.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        result.error = L"Cannot put the new executable in place: " + systemErrorText(GetLastError());
        MoveFileExW(oldExe.c_str(), ownExe.c_str(), MOVEFILE_REPLACE_EXISTING);
        DeleteFileW(newExe.c_str());
        return;
    }
    result.ok = true;
}

void notifyChanged();

std::wstring joinArguments(const std::vector<std::wstring>& args) {
    std::wstring line;
    for (const auto& a : args) line += L" " + updater::quoteArgument(a);
    return line;
}

/// Starts exe with args, in folder if given (else in the current one). Empty, or why it failed.
std::wstring launch(const fs::path& exe, const std::vector<std::wstring>& args, const fs::path& folder = {}) {
    std::wstring commandLine = updater::quoteArgument(exe.wstring()) + joinArguments(args);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        folder.empty() ? nullptr : folder.c_str(), &startup, &process))
        return systemErrorText(GetLastError());
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    debugLog(L"started " + commandLine);
    return {};
}

/// Prefix of the copies in %TEMP% that wait for a file not yet replaced.
constexpr wchar_t kWaiterPrefix[] = L"LogViewer-update-";

fs::path tempFolder() {
    wchar_t temp[MAX_PATH + 1]{};
    DWORD n = GetTempPathW(static_cast<DWORD>(std::size(temp)), temp);
    return n > 0 && n <= MAX_PATH ? fs::path(temp) : fs::path();
}

/// Starts the new build with --updated and the open logs and closes the
/// window; the new process waits for this one. If the file is not the new build yet
/// (the source is the own folder on pCloud Drive, and pCloud replaces a file only
/// when no process has it loaded or open any more), a copy in %TEMP% is started,
/// with %TEMP% as its current folder: it waits for the end of this process and
/// for the new file without holding anything in the deploy folder, see waitForBuild().
void restart(std::uint32_t linkTime) {
    const fs::path exe = ownExePath();
    std::vector<std::wstring> args = {L"--updated", std::to_wstring(GetCurrentProcessId()), std::to_wstring(linkTime)};
    fs::path launcher = exe;
    fs::path folder;
    if (linkTime != 0 && linkTimeOfFile(exe) != linkTime) {
        if (fs::path temp = tempFolder(); !temp.empty()) {
            fs::path waiter = temp / (kWaiterPrefix + std::to_wstring(GetCurrentProcessId()) + L".exe");
            if (CopyFileW(exe.c_str(), waiter.c_str(), FALSE)) {
                launcher = waiter;
                folder = temp;
                args.insert(args.end(), {L"--launch", exe.wstring()});
            }
        }
    }
    if (g_host.restartArguments) {
        auto logs = g_host.restartArguments();
        args.insert(args.end(), logs.begin(), logs.end());
    }
    if (std::wstring error = launch(launcher, args, folder); !error.empty()) {
        debugLog(L"restart failed: " + error);
        g_state.status = Status::Failed;
        g_state.message = L"Cannot start the new version: " + error;
        notifyChanged();
        MessageBoxW(g_host.window, g_state.message.c_str(), kAppName, MB_OK | MB_ICONWARNING);
        return;
    }
    if (g_host.window) PostMessageW(g_host.window, WM_CLOSE, 0, 0);
}

// --- Waiting for pCloud Drive --------------------------------------------------

/// What the directory says about a file: size and last write time.
struct FileStamp {
    std::uint64_t size = 0;
    FILETIME written{};
    bool operator==(const FileStamp& o) const {
        return size == o.size && CompareFileTime(&written, &o.written) == 0;
    }
};

/// Size and write time of path from the directory listing of its folder. Unlike
/// CreateFile (also GetFileAttributesEx), this opens the folder, not the file:
/// pCloud Drive sees no open handle on it and can replace it.
std::optional<FileStamp> peekFile(const fs::path& path) {
    WIN32_FIND_DATAW found{};
    HANDLE search = FindFirstFileExW(path.c_str(), FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) return std::nullopt;
    FindClose(search);
    if (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return std::nullopt;
    FileStamp stamp;
    stamp.size = (static_cast<std::uint64_t>(found.nFileSizeHigh) << 32) | found.nFileSizeLow;
    stamp.written = found.ftLastWriteTime;
    return stamp;
}

/// Shared by the polling thread and the dialog of waitForBuild().
struct WaitState {
    fs::path target;
    std::uint32_t expected = 0;
    HANDLE stop = nullptr;           // manual-reset: end polling
    HANDLE arrivedEvent = nullptr;   // manual-reset: set when the new build is there
    std::atomic<bool> arrived{false};
    ULONGLONG started = 0;
    ULONGLONG shown = 0;             // second of the wait the dialog shows
};

/// Polls the directory once a second. Opens the file itself (to read the link
/// time) only after its size or write time has changed and stayed so for two
/// seconds, so once per replacement instead of twice a second as before; the
/// first look right after the old process ended counts as a change.
void pollForBuild(WaitState& w) {
    constexpr DWORD kPollMs = 1000;
    constexpr ULONGLONG kStableMs = 2000;
    std::optional<FileStamp> last;       // seen in the previous poll
    std::optional<FileStamp> examined;   // last one whose link time was read
    ULONGLONG since = 0;
    do {
        std::optional<FileStamp> now = peekFile(w.target);
        if (!now) {          // gone while pCloud swaps it
            last.reset();
            continue;
        }
        if (!last || !(*last == *now)) {
            last = now;
            since = GetTickCount64();
            continue;
        }
        if (GetTickCount64() - since < kStableMs || (examined && *examined == *now)) continue;
        examined = now;
        std::uint32_t found = linkTimeOfFile(w.target);
        debugLog(L"examined " + w.target.wstring() + L": link time " + std::to_wstring(found));
        if (found >= w.expected) {
            w.arrived = true;
            SetEvent(w.arrivedEvent);
            return;
        }
    } while (WaitForSingleObject(w.stop, kPollMs) == WAIT_TIMEOUT);
}

constexpr int kStartOldButton = 100;

std::wstring waitText(const WaitState& w) {
    ULONGLONG s = (GetTickCount64() - w.started) / 1000;
    wchar_t elapsed[32];
    swprintf_s(elapsed, L"%llu:%02llu", s / 60, s % 60);
    return L"pCloud Drive has not replaced the file yet:\n" + w.target.wstring() +
           L"\n\nLogViewer starts by itself as soon as the new version is there. Waiting for " + elapsed + L".";
}

HRESULT CALLBACK waitDialogProc(HWND dlg, UINT msg, WPARAM, LPARAM, LONG_PTR ref) {
    auto& w = *reinterpret_cast<WaitState*>(ref);
    switch (msg) {
    case TDN_CREATED: SendMessageW(dlg, TDM_SET_PROGRESS_BAR_MARQUEE, TRUE, 0); break;
    case TDN_TIMER:
        if (w.arrived) {
            PostMessageW(dlg, WM_CLOSE, 0, 0);
            break;
        }
        if (ULONGLONG second = (GetTickCount64() - w.started) / 1000; second != w.shown) {
            w.shown = second;
            std::wstring text = waitText(w);
            SendMessageW(dlg, TDM_SET_ELEMENT_TEXT, TDE_CONTENT, reinterpret_cast<LPARAM>(text.c_str()));
        }
        break;
    }
    return S_OK;
}

/// Waits in the copy in %TEMP% until target is the expected build, without
/// keeping the file open in between (pCloud Drive does not replace an open
/// file and retries only minutes later). After a few seconds a dialog shows
/// the wait; there one can start the file as it is or cancel.
/// @return @c true: start target (the new build, or the old one on request).
bool waitForBuild(const fs::path& target, std::uint32_t expected) {
    WaitState w;
    w.target = target;
    w.expected = expected;
    w.started = GetTickCount64();
    w.stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    w.arrivedEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!w.stop || !w.arrivedEvent) {
        if (w.stop) CloseHandle(w.stop);
        if (w.arrivedEvent) CloseHandle(w.arrivedEvent);
        return true;
    }
    std::thread poller([&w] { pollForBuild(w); });

    bool start = true;
    if (WaitForSingleObject(w.arrivedEvent, 5000) == WAIT_TIMEOUT) {
        const TASKDIALOG_BUTTON buttons[] = {{kStartOldButton, L"Start the current file now"}};
        std::wstring text = waitText(w);
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.dwFlags = TDF_SHOW_MARQUEE_PROGRESS_BAR | TDF_CALLBACK_TIMER | TDF_ALLOW_DIALOG_CANCELLATION;
        config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        config.pszWindowTitle = L"LogViewer update";
        config.pszMainIcon = TD_INFORMATION_ICON;
        config.pszMainInstruction = L"Waiting for the new version";
        config.pszContent = text.c_str();
        config.pButtons = buttons;
        config.cButtons = static_cast<UINT>(std::size(buttons));
        config.pfCallback = waitDialogProc;
        config.lpCallbackData = reinterpret_cast<LONG_PTR>(&w);
        int pressed = IDCANCEL;
        if (SUCCEEDED(TaskDialogIndirect(&config, &pressed, nullptr, nullptr))) {
            if (!w.arrived) start = pressed == kStartOldButton;
        } else {
            // No dialog: wait a quarter of an hour, then start whatever is there
            WaitForSingleObject(w.arrivedEvent, 15 * 60 * 1000);
        }
    }
    SetEvent(w.stop);
    poller.join();
    CloseHandle(w.stop);
    CloseHandle(w.arrivedEvent);
    if (start && !w.arrived) debugLog(L"starting without the new build: " + target.wstring());
    return start;
}

// --- State and UI -----------------------------------------------------------

void notifyChanged() {
    if (g_dialog) SendMessageW(g_dialog, kMsgChanged, 0, 0);
    if (g_host.changed) g_host.changed();
}

void scheduleNext(const std::wstring& source) {
    if (!g_window || g_stopped) return;
    if (!g_automatic) {
        KillTimer(g_window, kCheckTimer);
        return;
    }
    const UINT interval = isGitHubSource(source)                          ? kGitHubIntervalMs
                          : startsWithNoCase(trimmed(source), L"http") ? kLinkIntervalMs
                                                                         : kFolderIntervalMs;
    SetTimer(g_window, kCheckTimer, interval, nullptr);
}

/// Starts a check of source in a thread of its own, unless one is running already.
void startCheck(const std::wstring& source, bool interactive) {
    if (g_busy || !g_window) return;
    g_busy = true;
    if (interactive) g_state.status = Status::Checking;
    notifyChanged();
    auto job = std::make_unique<CheckResult>();
    job->source = source;
    job->interactive = interactive;
    std::thread([window = g_window, task = std::move(job)]() mutable {
        check(*task);
        CheckResult* raw = task.release();
        if (!PostMessageW(window, kMsgChecked, 0, reinterpret_cast<LPARAM>(raw))) delete raw;
    }).detach();
}

void onChecked(std::unique_ptr<CheckResult> result) {
    g_busy = false;
    scheduleNext(updater::storedSource());
    if (!result->ok) {
        debugLog(L"check failed: " + result->error);
        // A failed background check (offline, pCloud Drive not connected)
        // keeps what was found before
        if (result->interactive || g_state.status != Status::Available) {
            g_state.status = Status::Failed;
            g_state.message = result->error;
        }
        notifyChanged();
        return;
    }
    g_state.location = result->location;
    g_state.available = result->info;
    g_state.message.clear();
    // A release is newer by its version (the tag); a build by its link time, see Updater.h
    const bool newer = result->location.kind == Location::Kind::GitHub
                           ? lv::github::compareVersions(narrow(result->info.version),
                                                         narrow(updater::running().version)) > 0
                           : result->info.linkTime > updater::running().linkTime;
    if (newer) {
        g_state.status = Status::Available;
        debugLog(L"available: " + result->info.describe());
    } else {
        g_state.status = Status::UpToDate;
    }
    notifyChanged();
}

void startInstall() {
    if (g_busy || g_state.status != Status::Available) return;
    g_busy = true;
    g_state.status = Status::Installing;
    notifyChanged();
    auto job = std::make_unique<InstallResult>();
    std::thread([window = g_window, loc = g_state.location, info = g_state.available, task = std::move(job)]() mutable {
        install(loc, info, *task);
        InstallResult* raw = task.release();
        if (!PostMessageW(window, kMsgInstalled, 0, reinterpret_cast<LPARAM>(raw))) delete raw;
    }).detach();
}

void onInstalled(std::unique_ptr<InstallResult> result) {
    g_busy = false;
    if (!result->ok) {
        debugLog(L"update failed: " + result->error);
        // Still available: a new attempt may work as soon as pCloud has synced
        g_state.status = Status::Available;
        g_state.message = result->error;
        notifyChanged();
        if (!g_dialog)
            MessageBoxW(g_host.window, (L"The update failed:\n\n" + result->error).c_str(), kAppName,
                        MB_OK | MB_ICONWARNING);
        return;
    }
    for (const std::wstring& w : result->warnings) debugLog(L"file not replaced: " + w);
    // Not from inside the message loop of the dialog: closing the window would pull it away under it
    if (g_dialog) EndDialog(g_dialog, IDOK);
    PostMessageW(g_window, kMsgRestart, result->linkTime, 0);
}

LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_TIMER:
        if (w == kCheckTimer) {
            KillTimer(hwnd, kCheckTimer);
            startCheck(updater::storedSource(), false);
            return 0;
        }
        break;
    case kMsgChecked: onChecked(std::unique_ptr<CheckResult>(reinterpret_cast<CheckResult*>(l))); return 0;
    case kMsgInstalled: onInstalled(std::unique_ptr<InstallResult>(reinterpret_cast<InstallResult*>(l))); return 0;
    case kMsgRestart: restart(static_cast<std::uint32_t>(w)); return 0;
    }
    return DefWindowProcW(hwnd, msg, w, l);
}

std::wstring formatSize(std::uint64_t bytes) {
    wchar_t text[32];
    swprintf_s(text, L"%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return text;
}

void showState(HWND dlg) {
    const bool github = g_state.location.kind == Location::Kind::GitHub;
    const lv::github::Release& r = g_state.location.release;
    const std::wstring published = github && !r.published.empty() ? L", published " + widen(r.published) : L"";
    std::wstring text;
    switch (g_state.status) {
    case Status::Idle: text = L"Not checked yet."; break;
    case Status::Checking: text = L"Checking…"; break;
    case Status::UpToDate:
        text = github ? L"Up to date. The latest release on GitHub is " + g_state.available.version + published + L"."
                      : L"Up to date. The source has " + g_state.available.describe() + L".";
        break;
    case Status::Available:
        if (!github) {
            text = L"New version: " + g_state.available.describe() + L".";
        } else {
            text = L"Version " + g_state.available.version + L" is available on GitHub" + published + L".\r\n";
            text += r.assetUrl.empty()
                        ? std::wstring(L"The release has no ZIP for ") + kPlatform + L"; see the release page."
                        : L"\"Update and restart\" downloads " + widen(r.assetName) +
                              (r.assetSize ? L" (" + formatSize(r.assetSize) + L")" : L"") + L".";
        }
        if (!g_state.message.empty()) text += L"\r\nThe last update failed: " + g_state.message;
        break;
    case Status::Failed: text = L"Check failed: " + g_state.message; break;
    case Status::Installing: text = github ? L"Downloading " + widen(r.assetName) + L" and installing it…" : L"Updating…"; break;
    }
    SetDlgItemTextW(dlg, IDC_UPDATE_STATUS, text.c_str());
    const bool canInstall =
        g_state.status == Status::Available && !g_busy && !(github && r.assetUrl.empty());
    EnableWindow(GetDlgItem(dlg, IDC_UPDATE_INSTALL), canInstall);
    EnableWindow(GetDlgItem(dlg, IDC_UPDATE_CHECK), !g_busy);
}

void openReleasePage(HWND dlg) {
    const std::wstring page = widen(g_state.location.release.page);
    const std::wstring url = startsWithNoCase(page, kGitHubPrefix) ? page : std::wstring(kReleasesPage);
    ShellExecuteW(dlg, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::wstring dialogSource(HWND dlg) {
    HWND edit = GetDlgItem(dlg, IDC_UPDATE_SOURCE);
    std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(edit)) + 1, L'\0');
    text.resize(static_cast<std::size_t>(GetWindowTextW(edit, text.data(), static_cast<int>(text.size()))));
    return trimmed(text);
}

INT_PTR CALLBACK dialogProc(HWND dlg, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_INITDIALOG: {
        g_dialog = dlg;
        SetDlgItemTextW(dlg, IDC_UPDATE_SOURCE, updater::storedSource().c_str());
        SendDlgItemMessageW(dlg, IDC_UPDATE_SOURCE, EM_SETCUEBANNER, TRUE,
                            reinterpret_cast<LPARAM>(L"GitHub releases of kokolorix/LogViewer"));
        CheckDlgButton(dlg, IDC_UPDATE_AUTOMATIC, g_automatic ? BST_CHECKED : BST_UNCHECKED);
        SetDlgItemTextW(dlg, IDC_UPDATE_RUNNING, (L"Running: " + updater::running().describe()).c_str());
        theme::applyDialog(dlg);
        showState(dlg);
        // Opened with a build found (chip, system menu): the button is what is wanted
        if (g_state.status == Status::Available) {
            SetFocus(GetDlgItem(dlg, IDC_UPDATE_INSTALL));
            return FALSE;
        }
        if (g_state.status == Status::Idle) startCheck(updater::storedSource(), true);
        return TRUE;
    }
    case kMsgChanged: showState(dlg); return TRUE;
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
        return reinterpret_cast<INT_PTR>(theme::ctlColor(msg, w, l));
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_UPDATE_CHECK: startCheck(dialogSource(dlg), true); return TRUE;
        case IDC_UPDATE_INSTALL: startInstall(); return TRUE;
        case IDC_UPDATE_PAGE: openReleasePage(dlg); return TRUE;
        case IDOK: {
            updater::setAutomatic(IsDlgButtonChecked(dlg, IDC_UPDATE_AUTOMATIC) == BST_CHECKED);
            std::wstring source = dialogSource(dlg);
            if (source != updater::storedSource()) {
                if (!credentials::write(kCredentialName, source)) {
                    MessageBoxW(dlg, L"The update source could not be stored in the Credential Manager.", kAppName,
                                MB_OK | MB_ICONWARNING);
                    return TRUE;
                }
                startCheck(source, false);
            }
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        case IDCANCEL: EndDialog(dlg, IDCANCEL); return TRUE;
        }
        break;
    case WM_DESTROY: g_dialog = nullptr; break;
    }
    return FALSE;
}

} // namespace

std::wstring formatLinkTime(std::uint32_t linkTime) {
    if (linkTime == 0) return L"unknown";
    // seconds since 1970 -> 100 ns since 1601
    ULONGLONG ticks = (static_cast<ULONGLONG>(linkTime) + 11644473600ULL) * 10000000ULL;
    FILETIME utc{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
    FILETIME local{};
    SYSTEMTIME t{};
    if (!FileTimeToLocalFileTime(&utc, &local) || !FileTimeToSystemTime(&local, &t)) return L"unknown";
    wchar_t date[64]{}, clock[32]{};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &t, nullptr, date, static_cast<int>(std::size(date)),
                    nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &t, nullptr, clock, static_cast<int>(std::size(clock)));
    return std::wstring(date) + L" " + clock;
}

std::wstring BuildInfo::describe() const {
    std::wstring t = version;
    if (!branch.empty() || !commit.empty()) t += L" (" + branch + L": " + commit + (dirty ? L", dirty" : L"") + L")";
    else if (dirty) t += L" (dirty)";
    return t + L", built " + formatLinkTime(linkTime);
}

namespace updater {

std::wstring quoteArgument(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring q = L"\"";
    for (auto it = arg.begin();; ++it) {
        std::size_t backslashes = 0;
        while (it != arg.end() && *it == L'\\') {
            ++it;
            ++backslashes;
        }
        if (it == arg.end()) {
            q.append(backslashes * 2, L'\\'); // double them before the closing quote
            break;
        }
        if (*it == L'"') {
            q.append(backslashes * 2 + 1, L'\\');
            q += L'"';
        } else {
            q.append(backslashes, L'\\');
            q += *it;
        }
    }
    return q + L"\"";
}

bool handleStartup(std::vector<std::wstring>& args) {
    auto at = std::find(args.begin(), args.end(), L"--updated");
    if (at == args.end()) return true;
    unsigned long pid = 0, expected = 0;
    auto number = [&](std::size_t offset, unsigned long& out) {
        if (static_cast<std::size_t>(args.end() - at) <= offset) return;
        out = wcstoul(at[static_cast<std::ptrdiff_t>(offset)].c_str(), nullptr, 10);
    };
    number(1, pid);
    number(2, expected);
    args.erase(at, at + std::min<std::ptrdiff_t>(3, args.end() - at));

    // Started as a copy in %TEMP%: the file to start as soon as it is the new build
    fs::path target;
    if (auto l = std::find(args.begin(), args.end(), L"--launch"); l != args.end()) {
        if (l + 1 != args.end()) target = l[1];
        args.erase(l, l + std::min<std::ptrdiff_t>(2, args.end() - l));
    }

    // The old process saves its settings while closing: continue only afterwards
    if (pid != 0) {
        if (HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
            if (WaitForSingleObject(process, 30000) == WAIT_TIMEOUT)
                debugLog(L"the old process " + std::to_wstring(pid) + L" did not end");
            CloseHandle(process);
        }
    }

    if (!target.empty()) {
        // pCloud replaces the file now that nobody has it loaded
        if (!waitForBuild(target, expected)) return false; // cancelled: start nothing
        // The new process waits for this one, then it can delete this copy
        std::vector<std::wstring> next = {L"--updated", std::to_wstring(GetCurrentProcessId()),
                                          std::to_wstring(expected)};
        next.insert(next.end(), args.begin(), args.end());
        if (std::wstring error = launch(target, next); !error.empty())
            MessageBoxW(nullptr, (L"LogViewer could not be started after the update:\n\n" + error).c_str(), kAppName,
                        MB_OK | MB_ICONWARNING);
        return false;
    }

    // What an update leaves behind: the renamed old EXE, the waiting copy
    fs::path oldExe = ownExePath();
    oldExe += L".old";
    for (int attempt = 0; attempt < 20 && GetFileAttributesW(oldExe.c_str()) != INVALID_FILE_ATTRIBUTES; ++attempt) {
        if (DeleteFileW(oldExe.c_str())) break;
        Sleep(250);
    }
    // ... and from a GitHub release the old PDB and version marker beside it
    for (const wchar_t* other : {L"LogViewer.pdb", kMarkerName}) {
        fs::path old = ownExePath().parent_path() / other;
        old += L".old";
        DeleteFileW(old.c_str());
    }
    if (fs::path temp = tempFolder(); !temp.empty()) {
        WIN32_FIND_DATAW found{};
        fs::path pattern = temp / (std::wstring(kWaiterPrefix) + L"*.exe");
        if (HANDLE search = FindFirstFileW(pattern.c_str(), &found); search != INVALID_HANDLE_VALUE) {
            do {
                DeleteFileW((temp / found.cFileName).c_str()); // if the copy is still ending, a later update cleans up
            } while (FindNextFileW(search, &found));
            FindClose(search);
        }
    }
    if (expected != 0 && ownLinkTime() != expected)
        debugLog(L"the new file did not arrive, running " + running().describe());
    return true;
}

void start(Host host) {
    g_host = std::move(host);
    g_automatic = automatic();
    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = windowProc;
    wc.hInstance = inst;
    wc.lpszClassName = kWindowClass;
    RegisterClassExW(&wc);
    g_window = CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);
    if (!g_window) {
        debugLog(L"not available, error " + std::to_wstring(GetLastError()));
        return;
    }
    if (g_automatic) SetTimer(g_window, kCheckTimer, kFirstCheckDelayMs, nullptr);
}

bool automatic() {
    DWORD value = 1;
    DWORD size = sizeof(value);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, kRegAutomatic, RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS)
        return true;
    return value != 0;
}

void setAutomatic(bool on) {
    if (on != automatic()) {
        HKEY key = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) ==
            ERROR_SUCCESS) {
            const DWORD value = on ? 1 : 0;
            RegSetValueExW(key, kRegAutomatic, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
            RegCloseKey(key);
        }
    }
    if (on == g_automatic) return;
    g_automatic = on;
    if (!g_window || g_stopped) return;
    if (!on) KillTimer(g_window, kCheckTimer);
    else if (!g_busy) SetTimer(g_window, kCheckTimer, kFirstCheckDelayMs, nullptr); // a running check schedules itself
}

void stop() noexcept {
    g_stopped = true;
    g_host = {};
    if (g_window) {
        DestroyWindow(g_window);
        g_window = nullptr;
    }
}

const BuildInfo& running() {
    static const BuildInfo info = [] {
        BuildInfo b;
        b.version = VER_WIDEN(VER_VERSION_STR);
        b.branch = VER_WIDEN(VER_BRANCH);
        b.commit = VER_WIDEN(VER_COMMIT_SHORT);
        b.dirty = VER_DIRTY != 0;
        b.linkTime = ownLinkTime();
        b.file = ownExePath().filename().wstring();
        return b;
    }();
    return info;
}

bool updateAvailable() noexcept {
    return g_state.status == Status::Available ||
           (g_state.status == Status::Installing &&
            (g_state.available.linkTime != 0 || g_state.location.kind == Location::Kind::GitHub));
}

const BuildInfo& available() { return g_state.available; }

std::wstring storedSource() { return credentials::read(kCredentialName).value_or(std::wstring()); }

void showDialog(HWND parent) {
    if (g_dialog) {
        SetForegroundWindow(g_dialog);
        return;
    }
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_UPDATE), parent, dialogProc, 0);
}

} // namespace updater
} // namespace lvw
