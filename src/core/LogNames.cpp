/**
 * @file LogNames.cpp
 * @brief Name filter, natural order and folder listing, see LogNames.h.
 */

#include "LogNames.h"

#include "Encoding.h"

#include <algorithm>
#include <system_error>
#include <utility>

namespace lv {

namespace {

std::string utf8Name(const std::filesystem::path& p) {
    auto u8 = p.filename().u8string();
    return std::string(u8.begin(), u8.end());
}

bool isDigit(char c) { return c >= '0' && c <= '9'; }

} // namespace

NameFilter::NameFilter(std::string_view text) {
    const std::string lower = toLowerUtf8(text);
    std::vector<std::string> words;
    std::string word;
    auto endWord = [&] {
        if (!word.empty()) words.push_back(std::exchange(word, {}));
    };
    auto endAlternative = [&] {
        endWord();
        if (!words.empty()) alternatives_.push_back(std::exchange(words, {}));
    };
    for (char c : lower) {
        if (c == '|') endAlternative();
        else if (c == ' ' || c == '\t') endWord();
        else word += c;
    }
    endAlternative();
}

bool NameFilter::matches(std::string_view name) const {
    if (empty()) return true;
    const std::string lower = toLowerUtf8(name);
    return std::any_of(alternatives_.begin(), alternatives_.end(), [&](const auto& words) {
        return std::all_of(words.begin(), words.end(),
                           [&](const std::string& w) { return lower.find(w) != std::string::npos; });
    });
}

bool NameFilter::matches(const std::vector<std::filesystem::path>& files) const {
    return empty() || std::any_of(files.begin(), files.end(), [&](const auto& f) { return matches(utf8Name(f)); });
}

bool naturalLess(std::string_view a, std::string_view b) {
    const std::string la = toLowerUtf8(a), lb = toLowerUtf8(b);
    std::size_t i = 0, k = 0;
    while (i < la.size() && k < lb.size()) {
        if (isDigit(la[i]) && isDigit(lb[k])) {
            // Compare the numbers as text without leading zeros: any length, no overflow
            auto number = [](const std::string& s, std::size_t& pos) {
                while (pos < s.size() && s[pos] == '0') ++pos;
                const std::size_t from = pos;
                while (pos < s.size() && isDigit(s[pos])) ++pos;
                return std::string_view(s).substr(from, pos - from);
            };
            const auto na = number(la, i), nb = number(lb, k);
            if (na.size() != nb.size()) return na.size() < nb.size();
            if (na != nb) return na < nb;
            continue;
        }
        if (la[i] != lb[k]) return static_cast<unsigned char>(la[i]) < static_cast<unsigned char>(lb[k]);
        ++i;
        ++k;
    }
    if (i < la.size() || k < lb.size()) return i >= la.size();
    return a < b;   // differ only in case or leading zeros: still a fixed order
}

std::vector<std::filesystem::path> logFilesIn(const std::filesystem::path& folder) {
    namespace fs = std::filesystem;
    using Named = std::pair<std::string, fs::path>;
    std::vector<Named> logs, others;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code fileEc;
        if (!it->is_regular_file(fileEc)) continue;
        const auto u8 = it->path().extension().u8string();
        const std::string ext = toLowerUtf8(std::string(u8.begin(), u8.end()));
        if (ext == ".log") logs.emplace_back(utf8Name(it->path()), it->path());
        else if (ext == ".txt" || ext == ".csv" || ext == ".tsv") others.emplace_back(utf8Name(it->path()), it->path());
    }
    auto& found = logs.empty() ? others : logs;
    std::sort(found.begin(), found.end(), [](const Named& a, const Named& b) { return naturalLess(a.first, b.first); });
    std::vector<fs::path> files;
    files.reserve(found.size());
    for (auto& [name, path] : found) files.push_back(std::move(path));
    return files;
}

} // namespace lv
