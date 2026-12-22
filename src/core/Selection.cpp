/**
 * @file Selection.cpp
 * @brief Row and cell selection, status bar statistics, TSV export.
 */

#include "Selection.h"

#include <algorithm>
#include <bit>

namespace lv {

ColumnMask columnMask(std::span<const Column> columns) {
    ColumnMask m = 0;
    for (Column c : columns) m = static_cast<ColumnMask>(m | columnBit(c));
    return m;
}

std::string tsvField(std::string_view s) {
    if (s.find_first_of("\t\r\n\"") == std::string_view::npos) return std::string(s);
    std::string out;
    out.reserve(s.size() + 8);
    out += '"';
    for (char c : s) {
        if (c == '"') out += '"';
        out += c;
    }
    out += '"';
    return out;
}

void Selection::set(std::uint32_t entry, ColumnMask m) {
    if (entry >= masks_.size()) {
        if (!m) return;
        masks_.resize(static_cast<std::size_t>(entry) + 1, 0);
    }
    ColumnMask& cur = masks_[entry];
    if (!cur && m) ++count_;
    else if (cur && !m) --count_;
    cur = m;
}

void Selection::clear() {
    masks_.clear();
    base_.clear();
    count_ = 0;
    anchor_.reset();
    rangeEnd_.reset();
    rangeMask_ = 0;
    remove_ = false;
}

void Selection::beginRange(const LogView& view, std::size_t anchorRow, Column anchorColumn, bool keep, bool remove) {
    if (anchorRow >= view.size()) return;
    if (keep) {
        base_ = masks_;
    } else {
        masks_.clear();
        base_.clear();
        count_ = 0;
    }
    anchor_ = view.entryAt(anchorRow);
    anchorColumn_ = anchorColumn;
    rangeEnd_.reset();
    rangeMask_ = 0;
    remove_ = keep && remove;
}

std::optional<std::pair<std::size_t, std::size_t>> Selection::rangeRows(const LogView& view) const {
    if (!anchor_ || !rangeEnd_) return std::nullopt;
    auto a = view.rowOf(*anchor_);
    auto b = view.rowOf(*rangeEnd_);
    if (!a || !b) return std::nullopt;
    return std::pair{std::min(*a, *b), std::max(*a, *b)};
}

void Selection::setRange(const LogView& view, std::size_t caretRow, ColumnMask mask) {
    if (!anchor_ || caretRow >= view.size()) return;
    auto anchorRow = view.rowOf(*anchor_);
    if (!anchorRow) return;
    // Old range -> base. Entries inserted in between since then (tailing) lie in
    // it as well and simply get their base value too.
    if (auto old = rangeRows(view))
        for (std::size_t r = old->first; r <= old->second; ++r) {
            const auto e = view.entryAt(r);
            set(e, baseMask(e));
        }
    rangeEnd_ = view.entryAt(caretRow);
    rangeMask_ = mask;
    const std::size_t lo = std::min(*anchorRow, caretRow), hi = std::max(*anchorRow, caretRow);
    for (std::size_t r = lo; r <= hi; ++r) {
        const auto e = view.entryAt(r);
        const ColumnMask b = baseMask(e);
        set(e, remove_ ? static_cast<ColumnMask>(b & ~mask) : static_cast<ColumnMask>(b | mask));
    }
}

void Selection::commit() {
    base_ = masks_;
    rangeEnd_.reset();
}

void Selection::retainVisible(const LogView& view) {
    std::vector<ColumnMask> kept;
    std::size_t n = 0;
    if (count_) {
        kept.assign(masks_.size(), 0);
        for (std::size_t r = 0; r < view.size(); ++r) {
            const auto e = view.entryAt(r);
            if (const ColumnMask m = mask(e)) {
                kept[e] = m;
                ++n;
            }
        }
    }
    masks_ = std::move(kept);
    count_ = n;
    if (anchor_ && !view.rowOf(*anchor_)) anchor_.reset();
    commit();
}

std::vector<std::uint16_t> Selection::sources(const LogModel& model) const {
    std::vector<std::uint16_t> out;
    if (!count_) return out;
    std::vector<char> seen(model.sourceCount(), 0);
    const std::size_t n = std::min(masks_.size(), model.size());
    for (std::size_t e = 0; e < n && out.size() < seen.size(); ++e) {
        if (!masks_[e]) continue;
        const std::uint16_t s = model.entry(static_cast<std::uint32_t>(e)).source;
        if (s >= seen.size() || seen[s]) continue;
        seen[s] = 1;
        out.push_back(s);
    }
    std::sort(out.begin(), out.end());
    return out;
}

Selection::Stats Selection::stats(const LogView& view, std::span<const Column> visible, bool cells) const {
    Stats st;
    if (!count_) return st;
    const ColumnMask vis = columnMask(visible);
    const auto visCount = static_cast<std::size_t>(std::popcount(vis));
    std::int64_t tMin = 0, tMax = 0;
    bool havePrev = false;
    std::size_t prev = 0;
    for (std::size_t r = 0; r < view.size(); ++r) {
        const auto entry = view.entryAt(r);
        ColumnMask m = mask(entry);
        if (cells) m = static_cast<ColumnMask>(m & vis);
        if (!m) continue;
        if (!havePrev || r != prev + 1) ++st.blocks;
        if (!st.rows) st.firstRow = r;
        st.lastRow = r;
        prev = r;
        havePrev = true;
        ++st.rows;
        if (cells) {
            st.cells += static_cast<std::size_t>(std::popcount(m));
            st.columns = static_cast<ColumnMask>(st.columns | m);
        } else {
            st.cells += visCount;
            st.columns = vis;
        }
        const LogEntry& e = view[r];
        if (e.timeKey >= 0) {
            if (!st.earliest || e.timeKey < tMin) { tMin = e.timeKey; st.earliest = entry; }
            if (!st.latest || e.timeKey > tMax) { tMax = e.timeKey; st.latest = entry; }
        }
        if (e.hasDuration) {
            ++st.durations;
            st.durationSum += e.duration;
            st.durationMax = std::max(st.durationMax, e.duration);
        }
        if (e.level == Level::Error || e.level == Level::Fatal) ++st.errors;
        else if (e.level == Level::Warning) ++st.warnings;
    }
    if (st.earliest) st.span = tMax - tMin;
    return st;
}

std::string Selection::toTsv(const LogView& view, std::span<const Column> columns, bool cells, bool header,
                             LogFormat format) const {
    std::string out;
    if (!count_) return out;
    // Determine the columns
    std::vector<Column> cols;
    if (cells) {
        const ColumnMask vis = columnMask(columns);
        ColumnMask used = 0;
        for (std::size_t r = 0; r < view.size() && used != vis; ++r)
            used = static_cast<ColumnMask>(used | (mask(view.entryAt(r)) & vis));
        for (Column c : columns)
            if (used & columnBit(c)) cols.push_back(c);
    } else {
        cols.assign(columns.begin(), columns.end());
    }
    if (cols.empty()) return out;
    const ColumnMask colMask = columnMask(cols);

    bool firstLine = true;
    auto newline = [&] {
        if (!firstLine) out += "\r\n";
        firstLine = false;
    };
    if (header) {
        newline();
        for (std::size_t i = 0; i < cols.size(); ++i) {
            if (i) out += '\t';
            out += tsvField(columnTitle(cols[i], format));
        }
    }
    for (std::size_t r = 0; r < view.size(); ++r) {
        const ColumnMask m = mask(view.entryAt(r));
        if (!m || (cells && !(m & colMask))) continue;
        newline();
        const LogEntry& e = view[r];
        for (std::size_t i = 0; i < cols.size(); ++i) {
            if (i) out += '\t';
            if (!cells || (m & columnBit(cols[i]))) out += tsvField(view.cellText(e, cols[i]));
        }
    }
    return out;
}

} // namespace lv
