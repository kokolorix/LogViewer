/**
 * @file Updater.h
 * @brief Notices a newer LogViewer build, reports it and replaces the running one on request.
 *
 * The same mechanism as in ClipWatch and, as in WinAlign, the GitHub releases
 * as the default source. LogViewer is a single EXE without an installer; this
 * replaces "copy the new EXE by hand and hope it is not running".
 *
 * @par Version stamp
 * The post-build step of a Release build writes LogViewer.version.json next
 * to the EXE (tools/WriteBuildInfo.ps1) and deploys both (tools/Deploy.ps1).
 * The stamp contains version, branch, commit and dirty state from Version.h,
 * size and SHA-256 of the EXE and its link time (TimeDateStamp of the PE
 * header). LogViewer reads the same stamp from its own image. The link time
 * and not the version decides: a larger stamp is a newer build even with the
 * same version (two builds of one commit, a dirty build after a clean one),
 * and it cannot be forgotten to bump.
 *
 * @par Update source
 * Set per machine in the update dialog (system menu "Check for updates...",
 * About dialog "Updates...") and stored in the Windows Credential Manager
 * (generic credential "LogViewer/Update source", see Credentials.h):
 * - empty or "github": the latest GitHub release of kokolorix/LogViewer, see
 *   "GitHub releases" below;
 * - a folder, e.g. `P:\Sachen\SW\Tools\LogViewer` or its subfolder x64;
 * - a public pCloud link (share link) to such a folder, for machines without
 *   pCloud Drive: read through the public pCloud API (showpublink,
 *   getpublinkdownload), region US or EU;
 * - any other https URL of a LogViewer.version.json; the EXE is expected next to it.
 *
 * A folder is first searched for the stamp itself, then its subfolder for
 * the own platform (x64, ARM64, Win32), like the deploy folders. Without a
 * stamp a local folder still works: version and link time then come from
 * the LogViewer.exe there.
 *
 * @par GitHub releases
 * @c GET https://api.github.com/repos/kokolorix/LogViewer/releases/latest
 * names the newest release that is neither a draft nor a pre-release. Its tag
 * (@c Version1.0.0.240) carries the version; a release is newer when that
 * version is larger than the running one (core/GitHubRelease.h). Each release
 * has one ZIP per platform (@c LogViewer.Version.<v>.x64.zip, @c ...ARM64.zip),
 * made by release/Release.vcxproj and tools/PublishRelease.ps1, with the folder
 * x64/ or ARM64/ holding LogViewer.exe, LogViewer.pdb and LogViewer.version.json.
 * The update downloads the ZIP of the own platform, checks it against the
 * SHA-256 GitHub publishes, reads it with core/Unzip.h, checks the EXE against
 * the marker (size, SHA-256, link time) and the processor of the running build,
 * and swaps every file of that folder via @c .new / @c .old. Where the folder
 * of the EXE is not writable, the update says so; "Release page" opens the
 * release in the browser.
 *
 * @par Checks
 * Unless switched off in the dialog (registry value CheckForUpdates under
 * HKCU\Software\LogViewer): the first 20 s after the start, then every six
 * hours (GitHub: 60 unauthenticated requests an hour), every 10 min (folder)
 * or hourly (link); the dialog checks right away. Every check runs in a thread of its
 * own, so a slow network never blocks the UI. A newer build appears as chip
 * "Update" in the toolbar and in the system menu; nothing is installed
 * without being asked.
 *
 * @par Update and restart
 * If the source is the folder of the running EXE, the file there already is
 * the new one (or will be as soon as pCloud has synced): LogViewer only
 * restarts. Otherwise the new EXE is copied or downloaded to LogViewer.exe.new
 * next to the running one and verified (size, SHA-256, link time); the
 * running file is renamed to LogViewer.exe.old (Windows allows that for a
 * running image, but not deleting or overwriting it) and the new one gets
 * its name.
 *
 * The restart starts the EXE with `--updated <pid> <linkTime>` and the open
 * logs, and closes the window. The new process waits for the end of the old
 * one (handleStartup()) and deletes LogViewer.exe.old.
 *
 * @par Waiting for pCloud Drive
 * If the file is not yet the expected build (the source is the own folder on
 * pCloud Drive: pCloud replaces a file only when no process has it loaded or
 * open), a copy of the EXE in %TEMP% is started instead, with `--launch <exe>`
 * and %TEMP% as current folder. It waits for the end of the old process
 * through its process handle, then watches the file only through the
 * directory listing of its folder (size, write time), which opens no handle
 * on the file. Only when these have changed and stayed for two seconds does
 * it read the link time, once per change. Polling with CreateFile twice a
 * second, as before, kept pCloud from replacing the file; after two minutes
 * the old version came up again. Now there is no time limit: after a few
 * seconds a dialog shows the wait and offers to start the file as it is or to
 * cancel. The started build waits for the end of the copy and deletes it.
 */

#pragma once

#include "Util.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace lvw {

/**
 * @brief What makes a build: for the running one from Version.h and the image,
 *        for the source from the stamp.
 */
struct BuildInfo {
    std::wstring version;         ///< "major.minor.patch.count".
    std::wstring branch;          ///< Branch or "detached".
    std::wstring commit;          ///< Abbreviated commit hash.
    bool dirty = false;           ///< Built with uncommitted changes.
    std::uint32_t linkTime = 0;   ///< TimeDateStamp of the PE header (s since 1970, UTC); 0 = unknown.
    std::wstring file;            ///< File name of the EXE in the source.
    std::uint64_t size = 0;       ///< Size of the EXE; 0 = unknown.
    std::string sha256;           ///< SHA-256 of the EXE, lower-case hex; empty = unknown.

    /// @brief E.g. "1.0.0.130 (master: 1a2b3c4), built 25.11.2026 01:10" in local time.
    std::wstring describe() const;
};

/// @brief Link time in local time in the user's format, "unknown" for 0.
std::wstring formatLinkTime(std::uint32_t linkTime);

/// Update check and self-replacement, see the file description.
namespace updater {

/// File name of the version stamp.
inline constexpr wchar_t kMarkerName[] = L"LogViewer.version.json";

/// @brief Connection to the main window; the updater knows nothing else of the UI.
struct Host {
    HWND window = nullptr;                                    ///< Closed with WM_CLOSE for the restart (saves settings as usual).
    std::function<void()> changed;                            ///< State changed (update chip, system menu).
    std::function<std::vector<std::wstring>()> restartArguments; ///< Open logs for the new process.
};

/**
 * @brief Completes an update; call first thing in wWinMain.
 *
 * Without --updated nothing happens. Otherwise: wait for the end of the old
 * process, delete LogViewer.exe.old and remove the own arguments from @p args.
 * @return @c false: this process has started the expected build in its place and should end.
 */
bool handleStartup(std::vector<std::wstring>& args);

/// @brief Creates the helper window and schedules the checks.
void start(Host host);
/// @brief No further checks; a running one ends by itself.
void stop() noexcept;

/// @brief The running build.
const BuildInfo& running();
/// @brief Has a check found a newer build?
bool updateAvailable() noexcept;
/// @brief The newer build, valid if updateAvailable().
const BuildInfo& available();
/// @brief Stored source; empty = the GitHub releases.
std::wstring storedSource();

/// @brief Are the periodic checks on? (registry, default on)
bool automatic();
/// @brief Turns the periodic checks on or off and stores it; the dialog checks either way.
void setAutomatic(bool on);

/// @brief Update dialog: source, state, "Check now", "Update and restart". Brings an open one to the front.
void showDialog(HWND parent);

/// @brief Quotes an argument for CreateProcess so that CommandLineToArgvW returns it unchanged.
std::wstring quoteArgument(const std::wstring& arg);

} // namespace updater
} // namespace lvw
