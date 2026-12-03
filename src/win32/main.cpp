// LogViewer – Win32-Einstiegspunkt
//
//   LogViewer.exe [-e <encoding>] [-m] [datei1.log datei2.log ...] [--log "a.log|b.log" ...]
//
// Jede Datei wird als eigenes Log in der Seitenleiste geoeffnet; mit -m/--merge
// werden alle Dateien nach Zeit zu einem Log zusammengefuehrt. --log oeffnet die
// durch | getrennten Dateien als ein zusammengefuehrtes Log (so gibt ein Neustart
// nach einem Update die offenen Logs weiter). Neue Eintraege laufen live ein.
//
// --updated <pid> <linkTime> [--launch <exe>] setzt der Update-Mechanismus, siehe Updater.h.

#include "MainWindow.h"
#include "Updater.h"

#include <shellapi.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int nCmdShow) {
    std::vector<std::wstring> args;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
        LocalFree(argv);
    }

    // Von einem Update gestartet: auf den alten Prozess warten, der beim Schliessen noch Einstellungen schreibt
    if (!lvw::updater::handleStartup(args)) return 0;

    // Fallback, falls das Manifest fehlt (PerMonitorV2 steht auch im Manifest)
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // COM fuer ITaskbarList3 (Fortschritt im Taskleisten-Icon)
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);

    // Logs in der Reihenfolge der Argumente; das letzte wird aktiv
    std::vector<std::vector<std::filesystem::path>> logs;
    std::vector<std::size_t> plain; // Indizes in logs, die aus einzelnen Dateiargumenten stammen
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
    // -m: alle einzelnen Dateien zu einem Log zusammenfuehren (an der Stelle der ersten)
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
    } // MainWindow (und ITaskbarList3) vor CoUninitialize freigeben
    if (com) CoUninitialize();
    return rc;
}
