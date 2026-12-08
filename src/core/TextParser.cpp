/**
 * @file TextParser.cpp
 * @brief Line parser for "[time] [LEVEL] message" logs.
 */

#include "TextParser.h"

#include "LogEntry.h"

#include <cctype>

namespace lv {

namespace {

/// Longest text accepted as level, e.g. "WARNING" or "CRITICAL".
constexpr std::size_t kMaxLevel = 12;

std::string_view trimView(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

} // namespace

std::optional<TextLine> parseTextLine(std::string_view line) {
    if (line.empty() || line.front() != '[') return std::nullopt;
    const auto close = line.find(']');
    if (close == std::string_view::npos) return std::nullopt;
    TextLine r;
    r.time = trimView(line.substr(1, close - 1));
    if (r.time.empty() || parseTimeKey(r.time) < 0) return std::nullopt;

    std::string_view rest = line.substr(close + 1);
    const std::string_view afterTime = rest;
    while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
    if (!rest.empty() && rest.front() == '[') {
        const auto lclose = rest.find(']');
        if (lclose != std::string_view::npos && lclose - 1 <= kMaxLevel) {
            const std::string_view lv = trimView(rest.substr(1, lclose - 1));
            bool word = !lv.empty();
            for (char c : lv)
                if (!std::isalpha(static_cast<unsigned char>(c))) { word = false; break; }
            if (word) {
                r.level = lv;
                rest.remove_prefix(lclose + 1);
            }
        }
    }
    r.message = trimView(r.level.empty() ? afterTime : rest);
    return r;
}

} // namespace lv
