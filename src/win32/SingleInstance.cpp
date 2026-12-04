/**
 * @file SingleInstance.cpp
 * @brief Hand-over of a second start to a running instance, see SingleInstance.h.
 */

#include "SingleInstance.h"

#include <algorithm>
#include <string_view>

namespace lvw {

namespace {

/// Name of the startup mutex; Local\ = per logon session, like the windows it protects.
constexpr wchar_t kStartupMutex[] = L"Local\\LogViewer-startup";
/// How long a start waits for an earlier one to get its window.
constexpr DWORD kStartupWaitMs = 5000;
/// How long the sender waits for the running instance to take the files.
constexpr UINT kSendTimeoutMs = 5000;

/// @brief Sends @p payload to @p target; @c true if it answered @c TRUE.
bool sendOpen(HWND target, const std::wstring& payload) {
    // Pass the foreground right on before the receiver asks for it
    DWORD pid = 0;
    GetWindowThreadProcessId(target, &pid);
    if (pid) AllowSetForegroundWindow(pid);

    COPYDATASTRUCT cds{};
    cds.dwData = kCopyDataOpen;
    cds.cbData = static_cast<DWORD>(payload.size() * sizeof(wchar_t));
    cds.lpData = const_cast<wchar_t*>(payload.data());
    DWORD_PTR result = 0;
    return SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&cds), SMTO_ABORTIFHUNG | SMTO_BLOCK,
                               kSendTimeoutMs, &result) != 0 &&
           result == TRUE;
}

} // namespace

StartupLock::StartupLock() {
    mutex_ = CreateMutexW(nullptr, FALSE, kStartupMutex);
    if (!mutex_) return;
    // WAIT_ABANDONED: an earlier start died holding it; the mutex is ours anyway
    const DWORD r = WaitForSingleObject(mutex_, kStartupWaitMs);
    owned_ = r == WAIT_OBJECT_0 || r == WAIT_ABANDONED;
}

StartupLock::~StartupLock() {
    release();
    if (mutex_) CloseHandle(mutex_);
}

void StartupLock::release() {
    if (owned_) ReleaseMutex(mutex_);
    owned_ = false;
}

bool forwardToRunningInstance(const std::vector<std::wstring>& args) {
    std::wstring payload;
    for (const auto& a : args) {
        if (!payload.empty()) payload += L'\n';
        payload += a;
    }
    // Top-level windows come in Z order: the instance used last first. One
    // that refuses (older build without the protocol, hung) is skipped.
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, kMainWindowClass, nullptr)) != nullptr;)
        if (sendOpen(w, payload)) return true;
    return false;
}

std::optional<std::vector<std::wstring>> receiveArguments(const COPYDATASTRUCT* cds) {
    if (!cds || cds->dwData != kCopyDataOpen || cds->cbData % sizeof(wchar_t) != 0) return std::nullopt;
    if (cds->cbData != 0 && !cds->lpData) return std::nullopt;
    const std::wstring_view text(static_cast<const wchar_t*>(cds->lpData), cds->cbData / sizeof(wchar_t));
    std::vector<std::wstring> args;
    for (std::size_t from = 0; from <= text.size();) {
        std::size_t nl = std::min(text.find(L'\n', from), text.size());
        if (nl > from) args.emplace_back(text.substr(from, nl - from));
        from = nl + 1;
    }
    return args;
}

} // namespace lvw
