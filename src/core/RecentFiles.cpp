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

/// Files of one line ("a|b"), as stored by serialize().
RecentFiles::Entry parseEntry(std::string_view line) {
    RecentFiles::Entry e;
    std::size_t p = 0;
    while (p <= line.size()) {
        std::size_t bar = line.find('|', p);
        std::string_view part = line.substr(p, bar == std::string_view::npos ? std::string_view::npos : bar - p);
        while (!part.empty() && (part.back() == '\r' || part.back() == ' ')) part.remove_suffix(1);
        if (!part.empty()) e.push_back(fromUtf8(part));
        if (bar == std::string_view::npos) break;
        p = bar + 1;
    }
    return e;
}

/// Calls @p fn for every line of @p text (without the line break).
template <class F>
void forEachLine(std::string_view text, F fn) {
    std::size_t pos = 0;
    while (pos < text.size()) {
        std::size_t nl = text.find('\n', pos);
        std::string_view line = text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos);
        pos = nl == std::string_view::npos ? text.size() : nl + 1;
        if (!fn(line)) break;
    }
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
    // Opening a log again keeps the filter it had
    std::string filter;
    for (std::size_t i = 0; i < entries_.size();) {
        if (sameEntry(entries_[i], e)) {
            if (filter.empty()) filter = std::move(filters_[i]);
            remove(i);
        } else {
            ++i;
        }
    }
    entries_.insert(entries_.begin(), std::move(e));
    filters_.insert(filters_.begin(), std::move(filter));
    if (entries_.size() > max_) {
        entries_.resize(max_);
        filters_.resize(max_);
    }
}

void RecentFiles::touch(const Entry& files, std::string filter) {
    if (files.empty()) return;
    touch(files);
    filters_.front() = std::move(filter);
}

const std::string* RecentFiles::filterOf(const Entry& files) const {
    for (std::size_t i = 0; i < entries_.size(); ++i)
        if (sameEntry(entries_[i], files)) return &filters_[i];
    return nullptr;
}

bool RecentFiles::setFilter(const Entry& files, std::string filter) {
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        if (!sameEntry(entries_[i], files)) continue;
        if (filters_[i] == filter) return false;
        filters_[i] = std::move(filter);
        return true;
    }
    return false;
}

bool RecentFiles::remove(std::size_t index) {
    if (index >= entries_.size()) return false;
    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(index));
    filters_.erase(filters_.begin() + static_cast<std::ptrdiff_t>(index));
    return true;
}

std::size_t RecentFiles::prune(const std::function<bool(const std::filesystem::path&)>& exists) {
    const auto before = entries_.size();
    for (std::size_t i = entries_.size(); i-- > 0;)
        if (std::none_of(entries_[i].begin(), entries_[i].end(), exists)) remove(i);
    return before - entries_.size();
}

namespace {

/// "a|b" (UTF-8), see the file description.
std::string joinEntry(const RecentFiles::Entry& e) {
    std::string out;
    for (std::size_t i = 0; i < e.size(); ++i) {
        if (i) out += '|';
        out += toUtf8(e[i]);
    }
    return out;
}

} // namespace

std::string RecentFiles::serialize() const {
    std::string out;
    for (const auto& e : entries_) out += joinEntry(e) + '\n';
    return out;
}

void RecentFiles::deserialize(std::string_view text) {
    clear();
    forEachLine(text, [&](std::string_view line) {
        Entry e = parseEntry(line);
        if (!e.empty() && std::none_of(entries_.begin(), entries_.end(), [&](const Entry& x) { return sameEntry(x, e); })) {
            entries_.push_back(std::move(e));
            filters_.emplace_back();
        }
        return entries_.size() < max_;
    });
}

std::string RecentFiles::serializeFilters() const {
    std::string out;
    for (std::size_t i = 0; i < entries_.size(); ++i)
        if (!filters_[i].empty()) out += joinEntry(entries_[i]) + '\t' + filters_[i] + '\n';
    return out;
}

void RecentFiles::deserializeFilters(std::string_view text) {
    forEachLine(text, [&](std::string_view line) {
        const auto tab = line.find('\t');
        if (tab == std::string_view::npos) return true;
        std::string_view filter = line.substr(tab + 1);
        while (!filter.empty() && (filter.back() == '\r' || filter.back() == ' ')) filter.remove_suffix(1);
        Entry e = parseEntry(line.substr(0, tab));
        if (!e.empty()) setFilter(e, std::string(filter));
        return true;
    });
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
