/**
 * @file Callstack.cpp
 * @brief Callstack parser.
 */

#include "Callstack.h"

#include <cctype>
#include <regex>

namespace lv {

namespace {

/// Strips leading and trailing whitespace.
std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

/// Splits at runs of >= 2 whitespace characters (a tab counts as separator on its
/// own). Single blanks stay, they occur inside function signatures and paths.
std::vector<std::string_view> splitWide(std::string_view s) {
    std::vector<std::string_view> parts;
    std::size_t i = 0, start = 0;
    while (i < s.size()) {
        if (s[i] == '\t' || (s[i] == ' ' && i + 1 < s.size() && s[i + 1] == ' ')) {
            if (i > start) parts.push_back(s.substr(start, i - start));
            while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
            start = i;
        } else {
            ++i;
        }
    }
    if (start < s.size()) parts.push_back(s.substr(start));
    return parts;
}

/// Non-empty and decimal digits only.
bool isNumber(std::string_view s) {
    if (s.empty()) return false;
    for (char c : s)
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
    return true;
}

/// Parses one frame; returns a frame with only StackFrame::raw if it does not start with "<nr> #".
StackFrame parseFrame(std::string_view t) {
    StackFrame f;
    f.raw.assign(t);
    // "<nr>" [ws] "#" [ws] rest
    std::size_t i = 0;
    while (i < t.size() && std::isdigit(static_cast<unsigned char>(t[i]))) ++i;
    if (i == 0) return f;
    std::size_t j = i;
    while (j < t.size() && std::isspace(static_cast<unsigned char>(t[j]))) ++j;
    if (j >= t.size() || t[j] != '#') return f;
    f.number.assign(t.substr(0, i));
    auto parts = splitWide(trim(t.substr(j + 1)));
    if (parts.empty()) return f;
    // The module may be separated from the rest by a single blank only -> split at the first blank then.
    if (parts.size() == 1) {
        auto p = parts[0].find(' ');
        f.module.assign(parts[0].substr(0, p));
        if (p != std::string_view::npos) f.function.assign(trim(parts[0].substr(p + 1)));
        return f;
    }
    f.module.assign(parts[0]);
    f.function.assign(parts[1]);
    if (parts.size() >= 3) {
        std::string loc;
        for (std::size_t k = 2; k < parts.size(); ++k) {
            if (!loc.empty()) loc += "  ";
            loc.append(parts[k]);
        }
        f.location = std::move(loc);
        splitLocation(f.location, f.file, f.line);
    }
    return f;
}

} // namespace

bool splitLocation(std::string_view loc, std::string& file, int& line) {
    loc = trim(loc);
    if (loc.size() < 3 || loc.back() != ')') return false;
    auto open = loc.rfind('(');
    if (open == std::string_view::npos) return false;
    auto num = loc.substr(open + 1, loc.size() - open - 2);
    if (!isNumber(num)) return false;
    file.assign(loc.substr(0, open));
    line = std::stoi(std::string(num));
    return true;
}

std::string findInCallstack(std::string_view file, std::string_view callstack) {
    file = trim(file);
    if (file.empty()) return {};
    auto same = [](char a, char b) {
        if (a == '/') a = '\\';
        if (b == '/') b = '\\';
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    };
    for (const auto& f : parseCallstack(callstack)) {
        const std::string_view path = f.file;
        if (path.size() < file.size()) continue;
        const std::size_t start = path.size() - file.size();
        // The match must begin at a separator (or be the whole path): "Log.cpp" is not "DialogLog.cpp"
        if (start > 0 && path[start - 1] != '\\' && path[start - 1] != '/') continue;
        bool match = true;
        for (std::size_t i = 0; i < file.size() && match; ++i) match = same(path[start + i], file[i]);
        if (match) return f.file;
    }
    return {};
}

std::vector<StackFrame> parseCallstack(std::string_view cs) {
    std::vector<StackFrame> out;
    cs = trim(cs);
    if (cs.empty()) return out;

    std::vector<std::string_view> lines;
    std::size_t s = 0;
    for (std::size_t i = 0; i <= cs.size(); ++i) {
        if (i == cs.size() || cs[i] == '\r' || cs[i] == '\n') {
            auto l = trim(cs.substr(s, i - s));
            if (!l.empty()) lines.push_back(l);
            s = i + 1;
        }
    }

    if (lines.size() == 1) {
        // Everything on one line: split before each "<nr> # " (as fCS in the HTML viewer).
        static const std::regex rx(R"(\s+(?=\d+\s+#\s))");
        std::string one(lines[0]);
        std::sregex_token_iterator it(one.begin(), one.end(), rx, -1), end;
        for (; it != end; ++it) {
            std::string piece = it->str();
            auto t = trim(piece);
            if (!t.empty()) out.push_back(parseFrame(t));
        }
        return out;
    }

    for (auto l : lines) out.push_back(parseFrame(l));
    return out;
}

} // namespace lv
