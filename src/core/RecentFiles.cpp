/**
 * @file RecentFiles.cpp
 * @brief MRU list of opened logs.
 */

#include "RecentFiles.h"

#include "Document.h" // sameFile

#include <algorithm>

namespace lv {

namespace {

/// Path as UTF-8 (path::string() would be the ANSI code page on Windows).
std::string toUtf8(const std::filesystem::path& p) {
    auto u8 = p.u8string();
    return std::string(u8.begin(), u8.end());
}

/// Path from UTF-8.
std::filesystem::path fromUtf8(std::string_view s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

/// Absolute, normalised path; the path itself if that fails.
std::filesystem::path absolutePath(const std::filesystem::path& p) {
    std::error_code ec;
    auto a = std::filesystem::absolute(p, ec);
    return ec ? p : a.lexically_normal();
}

} // namespace

bool sameEntry(const RecentFiles::Entry& a, const RecentFiles::Entry& b) {
    if (a.size() != b.size()) return false;
    return std::all_of(a.begin(), a.end(), [&](const auto& f) {
        return std::any_of(b.begin(), b.end(), [&](const auto& g) { return sameFile(f, g); });
    });
}

void RecentFiles::touch(const Entry& files) {
    if (files.empty()) return;
    Entry e;
    for (const auto& f : files) e.push_back(absolutePath(f));
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(), [&](const Entry& x) { return sameEntry(x, e); }),
                   entries_.end());
    entries_.insert(entries_.begin(), std::move(e));
    if (entries_.size() > max_) entries_.resize(max_);
}

bool RecentFiles::remove(std::size_t index) {
    if (index >= entries_.size()) return false;
    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

std::size_t RecentFiles::prune(const std::function<bool(const std::filesystem::path&)>& exists) {
    const auto before = entries_.size();
    entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                  [&](const Entry& e) { return std::none_of(e.begin(), e.end(), exists); }),
                   entries_.end());
    return before - entries_.size();
}

std::string RecentFiles::serialize() const {
    std::string out;
    for (const auto& e : entries_) {
        for (std::size_t i = 0; i < e.size(); ++i) {
            if (i) out += '|';
            out += toUtf8(e[i]);
        }
        out += '\n';
    }
    return out;
}

void RecentFiles::deserialize(std::string_view text) {
    entries_.clear();
    std::size_t pos = 0;
    while (pos < text.size() && entries_.size() < max_) {
        std::size_t nl = text.find('\n', pos);
        std::string_view line = text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos);
        pos = nl == std::string_view::npos ? text.size() : nl + 1;
        Entry e;
        std::size_t p = 0;
        while (p <= line.size()) {
            std::size_t bar = line.find('|', p);
            std::string_view part = line.substr(p, bar == std::string_view::npos ? std::string_view::npos : bar - p);
            while (!part.empty() && (part.back() == '\r' || part.back() == ' ')) part.remove_suffix(1);
            if (!part.empty()) e.push_back(fromUtf8(part));
            if (bar == std::string_view::npos) break;
            p = bar + 1;
        }
        if (e.empty()) continue;
        if (std::any_of(entries_.begin(), entries_.end(), [&](const Entry& x) { return sameEntry(x, e); })) continue;
        entries_.push_back(std::move(e));
    }
}

std::string RecentFiles::label(const Entry& e) {
    std::string t;
    for (const auto& f : e) {
        if (!t.empty()) t += " + ";
        t += toUtf8(f.filename());
    }
    return t;
}

} // namespace lv
