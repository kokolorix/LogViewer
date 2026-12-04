/**
 * @file SingleInstance.h
 * @brief Hands the files of a second start to a running LogViewer.
 *
 * `LogViewer.exe a.log` while LogViewer is already running opens a.log in
 * that window, brings it to the front and ends; the files show up in its
 * sidebar exactly as if they had been opened there. Without files on the
 * command line, or with `-n`/`--new`, a new window starts as before. A
 * restart after an update never hands over (it restores the logs of its own
 * window).
 *
 * @par Protocol
 * The canonical command line (toArguments()) goes as WM_COPYDATA to the main
 * window (class kMainWindowClass) that is first in the Z order, i.e. the one
 * used last: UTF-16, the arguments separated by `\n` (not allowed in file
 * names), `dwData` = kCopyDataOpen. The receiver answers @c TRUE and opens the
 * files from a posted message, so a message box while opening never blocks
 * the sender. A window that does not answer @c TRUE (an older build, a hung
 * one, UIPI) leaves the files to the new process, which opens a window of
 * its own as before.
 *
 * @par Simultaneous starts
 * Explorer starts one process per file when several are opened at once.
 * StartupLock (a named mutex in the session) serialises the starts up to
 * the point where the first one has its main window, so the others find it
 * instead of each opening a window.
 *
 * @par Foreground
 * Windows lets only the foreground process take the foreground. The sender,
 * just started by the user, is it; AllowSetForegroundWindow() passes that
 * right on to the receiver before it calls SetForegroundWindow().
 */

#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <optional>
#include <string>
#include <vector>

namespace lvw {

/// Window class of the main window; how a second start finds a running instance.
inline constexpr wchar_t kMainWindowClass[] = L"LvMainWindow";

/// COPYDATASTRUCT::dwData of an "open these files" request ('LVO1').
inline constexpr ULONG_PTR kCopyDataOpen = 0x4C564F31;

/**
 * @brief Serialises the starts of LogViewer in this session until the first one has its window.
 *
 * Waits at most a few seconds: a start that blocks (e.g. a message box while
 * opening the files) must not keep others from starting at all.
 */
class StartupLock {
public:
    StartupLock();
    ~StartupLock();
    StartupLock(const StartupLock&) = delete;
    StartupLock& operator=(const StartupLock&) = delete;

    /// Lets the next start go on; call once the main window exists. Idempotent.
    void release();

private:
    HANDLE mutex_ = nullptr;
    bool owned_ = false;
};

/**
 * @brief Hands @p args to a running instance and brings its window to the front.
 * @param args canonical arguments, see toArguments()
 * @return @c true if a running instance took them; the caller ends then.
 */
bool forwardToRunningInstance(const std::vector<std::wstring>& args);

/**
 * @brief Arguments from a WM_COPYDATA request, for the receiving main window.
 * @return std::nullopt if @p cds is no kCopyDataOpen request.
 */
std::optional<std::vector<std::wstring>> receiveArguments(const COPYDATASTRUCT* cds);

} // namespace lvw
