/**
 * @file EditorCommand.cpp
 * @brief Presets and placeholder expansion for the source editor.
 */

#include "EditorCommand.h"

#include <array>
#include <cctype>

namespace lv {

namespace {

constexpr std::array kPresets{
    EditorPreset{"Visual Studio Code", R"(code -g "{file}:{line}:{column}")",
                 "Needs \"code\" on the PATH (the VS Code installer adds it)."},
    EditorPreset{"Visual Studio Code, with the folder as workspace", R"(code "{folder}" -g "{file}:{line}:{column}")",
                 "Opens the source folder as workspace, so IntelliSense and search work."},
    EditorPreset{"Visual Studio (devenv.exe)", R"(start "" devenv.exe /Edit "{file}" /Command "Edit.GoTo {line}")",
                 "Uses a running Visual Studio. \"start\" finds devenv.exe through App Paths; "
                 "Edit.GoTo needs the file to be the active document."},
    EditorPreset{"Notepad++", R"(start "" notepad++.exe -n{line} -c{column} "{file}")",
                 "\"start\" finds notepad++.exe through App Paths, no PATH entry needed."},
    EditorPreset{"Sublime Text", R"(subl "{file}:{line}:{column}")", "Needs \"subl\" on the PATH."},
    EditorPreset{"JetBrains CLion / Rider", R"(clion --line {line} --column {column} "{file}")",
                 "Needs the Toolbox shell script on the PATH; write \"rider\" for Rider."},
    EditorPreset{"Notepad", R"(notepad.exe "{file}")", "No line jump."},
    EditorPreset{"Explorer (show the file)", R"(start "" explorer.exe /select,"{file}")", ""},
};

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    return true;
}

} // namespace

std::span<const EditorPreset> editorPresets() { return kPresets; }

std::string expandEditorCommand(std::string_view command, std::string_view file, int line, int column) {
    std::string path(file);
    for (char& c : path)
        if (c == '/') c = '\\';
    const std::size_t slash = path.find_last_of('\\');
    const std::string folder = slash == std::string::npos ? std::string() : path.substr(0, slash);
    const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
    const std::string lineText = std::to_string(line < 1 ? 1 : line);
    const std::string columnText = std::to_string(column < 1 ? 1 : column);

    std::string out;
    out.reserve(command.size() + path.size());
    for (std::size_t i = 0; i < command.size();) {
        if (command[i] == '{') {
            const std::size_t close = command.find('}', i + 1);
            if (close != std::string_view::npos) {
                const std::string_view key = command.substr(i + 1, close - i - 1);
                const std::string* value = nullptr;
                if (equalsIgnoreCase(key, "file")) value = &path;
                else if (equalsIgnoreCase(key, "folder")) value = &folder;
                else if (equalsIgnoreCase(key, "name")) value = &name;
                else if (equalsIgnoreCase(key, "line")) value = &lineText;
                else if (equalsIgnoreCase(key, "column")) value = &columnText;
                if (value) {
                    out += *value;
                    i = close + 1;
                    continue;
                }
            }
        }
        out += command[i++];
    }
    return out;
}

} // namespace lv
