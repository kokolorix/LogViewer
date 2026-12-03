// LogViewer – Win32-Einstiegspunkt
//
//   LogViewer.exe [-e <encoding>] [-m] [datei1.log datei2.log ...]
//
// Jede Datei wird als eigenes Log in der Seitenleiste geoeffnet; mit -m/--merge
// werden alle Dateien nach Zeit zu einem Log zusammengefuehrt. Neue Eintraege laufen live ein.

#include "MainWindow.h"

#include <shellapi.h>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int nCmdShow) {
    // Fallback, falls das Manifest fehlt (PerMonitorV2 steht auch im Manifest)
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // COM fuer ITaskbarList3 (Fortschritt im Taskleisten-Icon)
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&icc);

    std::vector<std::filesystem::path> files;
    std::optional<lv::Encoding> forced;
    bool merge = false;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; ++i) {
            std::wstring a = argv[i];
            if ((a == L"-e" || a == L"--encoding") && i + 1 < argc) {
                lv::Encoding e;
                if (lv::parseEncodingName(lvw::narrow(argv[++i]), e)) forced = e;
                continue;
            }
            if (a == L"-m" || a == L"--merge") {
                merge = true;
                continue;
            }
            files.emplace_back(a);
        }
        LocalFree(argv);
    }

    int rc = 1;
    {
        lvw::MainWindow win;
        if (win.create(std::move(files), forced, merge, nCmdShow)) {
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
