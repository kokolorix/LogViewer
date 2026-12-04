/**
 * @file main.cpp
 * @brief LogViewer: Win32 entry point and command line.
 *
 * @verbatim
   LogViewer.exe [-e <encoding>] [-m] [file1.log file2.log ...] [--log "a.log|b.log" ...]
   @endverbatim
 *
 * Every file opens as a log of its own in the sidebar; with -m/--merge all
 * files are merged into one log by time. --log opens the files separated by
 * | as one merged log; that is how a restart after an update hands over the
 * open logs, merged ones included. New entries flow in live.
 *
 * `--updated <pid> <linkTime> [--launch <exe>]` is set by the update
 * mechanism, see Updater.h.
 */

#include "MainWindow.h"
#include "Updater.h"
#include "core/CoreLayout.h"

#include <shellapi.h>

/// @brief Entry point: command line, DPI awareness, COM, main window, message loop.
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int nCmdShow) {
    // Stale lvcore.lib (only the EXE rebuilt after a core header changed): the
    // program would crash later at a random place, typically on Reload. See CoreLayout.h.
    if (lv::coreLayout() != lv::libraryCoreLayout()) {
        MessageBoxW(nullptr,
                    L"lvcore.lib does not match LogViewer.exe: the core library was built with "
                    L"older headers.\n\nRebuild the solution (not only the LogViewer project).",
                    L"LogViewer", MB_ICONERROR | MB_OK);
        return 1;
    }

    std::vector<std::wstring> args;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
        LocalFree(argv);
    }

    // Started by an update: wait for the old process, which still writes settings while closing
    if (!lvw::updater::handleStartup(args)) return 0;

    // Fallback in case the manifest is missing (PerMonitorV2 is in the manifest too)
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // COM for ITaskbarList3 (progress in the taskbar icon)
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);

    // Logs in the order of the arguments; the last one becomes active
    std::vector<std::vector<std::filesystem::path>> logs;
    std::vector<std::size_t> plain; // indices in logs that come from single file arguments
    std::optional<lv::Encoding> forced;
    bool merge = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        if ((a == L"-e" || a == L"--encoding") && i + 1 < args.size()) {
            lv::Encoding e;
            if (lv::parseEncodingName(lvw::narrow(args[++i]), e)) forced = e;
            continue;
        }
        if (a == L"-m" || a == L"--merge") {
            merge = true;
            continue;
        }
        if (a == L"--log" && i + 1 < args.size()) {
            std::vector<std::filesystem::path> group;
            const std::wstring& list = args[++i];
            for (std::size_t from = 0; from <= list.size();) {
                std::size_t bar = std::min(list.find(L'|', from), list.size());
                if (bar > from) group.emplace_back(list.substr(from, bar - from));
                from = bar + 1;
            }
            if (!group.empty()) logs.push_back(std::move(group));
            continue;
        }
        plain.push_back(logs.size());
        logs.push_back({std::filesystem::path(a)});
    }
    // -m: merge all single files into one log (at the position of the first)
    if (merge && plain.size() > 1) {
        auto& target = logs[plain.front()];
        for (std::size_t k = 1; k < plain.size(); ++k) target.push_back(std::move(logs[plain[k]].front()));
        for (std::size_t k = plain.size() - 1; k >= 1; --k)
            logs.erase(logs.begin() + static_cast<std::ptrdiff_t>(plain[k]));
    }

    int rc = 1;
    {
        lvw::MainWindow win;
        if (win.create(std::move(logs), forced, nCmdShow)) {
            MSG msg;
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                if (win.preTranslate(msg)) continue;
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            rc = static_cast<int>(msg.wParam);
        }
    } // free MainWindow (and ITaskbarList3) before CoUninitialize
    if (com) CoUninitialize();
    return rc;
}
