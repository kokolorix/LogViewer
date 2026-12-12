/**
 * @file EditorCommand.cpp
 * @brief Placeholder expansion for the editor command.
 */

#include "EditorCommand.h"

#include <cctype>

namespace lv {

namespace {

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    return true;
}

} // namespace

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
