#pragma once
// Zerlegt die Callstack-Spalte in Frames, wie fCS() im HTML-Viewer.
// Format pro Frame: "<nr>  # <modul>  <funktion>  <datei>(<zeile>)" (Trenner: >= 2 Leerzeichen),
// Frames getrennt durch CR/LF -- oder, falls alles auf einer Zeile steht, vor "<nr> # ".

#include <string>
#include <string_view>
#include <vector>

namespace lv {

struct StackFrame {
    std::string number;     // "1"
    std::string module;     // "ClipWatch.exe"
    std::string function;   // "wWinMain"
    std::string location;   // "D:\Projects\ClipWatch\ClipWatch.cpp(199)"
    std::string file;       // "D:\Projects\ClipWatch\ClipWatch.cpp" (leer, wenn nicht erkennbar)
    int line = 0;           // 199
    std::string raw;        // Originaltext, falls nicht parsebar
};

std::vector<StackFrame> parseCallstack(std::string_view cs);

// "D:\x\y.cpp(122)" -> file + line. false, wenn kein "(zahl)" am Ende.
bool splitLocation(std::string_view loc, std::string& file, int& line);

} // namespace lv
