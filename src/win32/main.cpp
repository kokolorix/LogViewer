/**
 * @file main.cpp
 * @brief LogViewer: Win32 entry point and command line.
 *
 * @verbatim
   LogViewer.exe [-n] [-e <encoding>] [-m] [file1.log file2.log ...] [--log "a.log|b.log" ...]
   @endverbatim
 *
 * Every file opens as a log of its own in the sidebar; with -m/--merge all
 * files are merged into one log by time. --log opens the files separated by
 * | as one merged log; that is how a restart after an update hands over the
 * open logs, merged ones included. New entries flow in live.
 *
 * If LogViewer is already running, the files open in its window, which comes
 * to the front, and this process ends; -n/--new opens a window of its own
 * instead. See SingleInstance.h; parsing in CommandLine.h.
 *
 * `--updated <pid> <linkTime> [--launch <exe>]` is set by the update
 * mechanism, see Updater.h.
 */

#include "CommandLine.h"
#include "MainWindow.h"
#include "SingleInstance.h"
#include "Updater.h"

#include <ole2.h>
#include <shellapi.h>

#include <algorithm>

/// @brief Entry point: command line, DPI awareness, COM, main window, message loop.
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int nCmdShow) {
    std::vector<std::wstring> args;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
        LocalFree(argv);
    }

    // A restart after an update restores the logs of its own window: never hand them over
    const bool updated = std::find(args.begin(), args.end(), L"--updated") != args.end();

    // Started by an update: wait for the old process, which still writes settings while closing
    if (!lvw::updater::handleStartup(args)) return 0;

    const lvw::CommandLine cl = lvw::parseCommandLine(args);

    // Files for a running LogViewer: open them there and end. The lock keeps
    // simultaneous starts (Explorer starts one process per file) from each
    // opening a window, see SingleInstance.h.
    lvw::StartupLock lock;
    if (!updated && !cl.newInstance && !cl.logs.empty() && lvw::forwardToRunningInstance(lvw::toArguments(cl)))
        return 0;

    // Fallback in case the manifest is missing (PerMonitorV2 is in the manifest too)
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // COM for ITaskbarList3 (progress in the taskbar icon); OLE (not only COM) for drag and drop in the sidebar
    const bool com = SUCCEEDED(OleInitialize(nullptr));

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);

    int rc = 1;
    {
        lvw::MainWindow win;
        const bool created = win.create(cl.logs, cl.forced, nCmdShow);
        lock.release(); // the window exists (or never will): the next start may look for it
        if (created) {
            MSG msg;
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                if (win.preTranslate(msg)) continue;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            rc = static_cast<int>(msg.wParam);
        }
    } // free MainWindow (and ITaskbarList3) before OleUninitialize
    if (com) OleUninitialize();
    return rc;
}
