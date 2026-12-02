#include "LogView.h"

#include <algorithm>
#include <regex>

namespace lv {

namespace {

class PlainMatcher final : public TextMatcher {
public:
    explicit PlainMatcher(std::string needleLower) : needle_(std::move(needleLower)) {}
    bool matches(std::string_view t) const override { return t.find(needle_) != std::string_view::npos; }
private:
    std::string needle_;
};

class StdRegexMatcher final : public TextMatcher {
public:
    explicit StdRegexMatcher(const std::string& pattern)
        : rx_(pattern, std::regex::ECMAScript | std::regex::icase | std::regex::optimize) {}
    bool matches(std::string_view t) const override {
        return std::regex_search(t.data(), t.data() + t.size(), rx_);
    }
private:
    std::regex rx_;
};

int cmp(std::string_view a, std::string_view b) { return a.compare(b); }
template <class T> int cmp3(T a, T b) { return a < b ? -1 : (b < a ? 1 : 0); }

} // namespace

std::string_view columnTitle(Column c) {
    switch (c) {
    case Column::Line:      return "Line";
    case Column::Time:      return "Time";
    case Column::Level:     return "Level";
    case Column::Process:   return "Process";
    case Column::Thread:    return "Thread";
    case Column::Duration:  return "Duration (ms)";
    case Column::Function:  return "Function";
    case Column::Message:   return "Message";
    case Column::Detail:    return "Details";
    case Column::LogSource: return "Source";
    case Column::File:      return "File";
    default:                return "";
    }
}

std::optional<FilterColumn> filterColumnOf(Column c) {
    switch (c) {
    case Column::Level:    return FilterColumn::Level;
    case Column::Process:  return FilterColumn::Process;
    case Column::Thread:   return FilterColumn::Thread;
    case Column::Function: return FilterColumn::Function;
    case Column::File:     return FilterColumn::Source;
    default:               return std::nullopt;
    }
}

bool LogView::setFilter(FilterState f, std::string* regexError) {
    filter_ = std::move(f);
    matcher_.reset();
    bool ok = true;
    if (!filter_.search.empty()) {
        if (filter_.regex) {
            try {
                matcher_ = std::make_unique<StdRegexMatcher>(filter_.search);
            } catch (const std::regex_error& e) {
                ok = false;
                if (regexError) *regexError = e.what();
            }
        } else {
            matcher_ = std::make_unique<PlainMatcher>(toLowerUtf8(filter_.search));
        }
    }
    rebuild();
    return ok;
}

void LogView::setSort(SortState s) {
    sort_ = s;
    std::stable_sort(rows_.begin(), rows_.end(), [this](auto a, auto b) { return less(a, b); });
}

void LogView::resolveExcluded() {
    for (std::size_t c = 0; c < kFilterColumnCount; ++c) {
        const auto& pool = model_.pool(static_cast<FilterColumn>(c));
        auto& v = excludedIds_[c];
        v.assign(pool.size(), 0);
        for (const auto& s : filter_.excluded[c])
            if (auto id = pool.find(s)) v[*id] = 1;
    }
}

bool LogView::accept(const LogEntry& e) const {
    for (std::size_t c = 0; c < kFilterColumnCount; ++c) {
        const auto& v = excludedIds_[c];
        auto id = e.ids[c];
        if (id < v.size() && v[id]) return false;
    }
    return !matcher_ || matcher_->matches(e.search);
}

bool LogView::less(std::uint32_t ia, std::uint32_t ib) const {
    if (sort_.descending) std::swap(ia, ib);
    const LogEntry& a = model_.entry(ia);
    const LogEntry& b = model_.entry(ib);

    int r = 0;
    switch (sort_.column) {
    case Column::Line:      r = cmp3(a.line, b.line); break;
    case Column::Time:      break; // = natuerliche Ordnung unten
    case Column::Level:
        r = cmp3(a.level, b.level);
        if (!r) r = cmp(a.field(Field::Level), b.field(Field::Level));
        break;
    case Column::Process:   r = cmp(a.field(Field::Process), b.field(Field::Process)); break;
    case Column::Thread:    r = cmp(a.field(Field::Thread), b.field(Field::Thread)); break;
    case Column::Duration:
        r = cmp3(a.hasDuration, b.hasDuration);
        if (!r) r = cmp3(a.duration, b.duration);
        break;
    case Column::Function:  r = cmp(a.field(Field::Function), b.field(Field::Function)); break;
    case Column::Message:   r = cmp(a.field(Field::Message), b.field(Field::Message)); break;
    case Column::Detail:    r = cmp(a.field(Field::Detail), b.field(Field::Detail)); break;
    case Column::LogSource: r = cmp(a.field(Field::LogSource), b.field(Field::LogSource)); break;
    case Column::File:      r = cmp(model_.source(a.source).tag, model_.source(b.source).tag); break;
    default: break;
    }
    if (r) return r < 0;

    // Natuerliche Ordnung: Zeit, dann Quelle, dann Zeile -> deterministisch und stabil
    // beim Mergen mehrerer Dateien.
    if (a.timeKey >= 0 && b.timeKey >= 0) r = cmp3(a.timeKey, b.timeKey);
    else r = cmp(a.field(Field::Time), b.field(Field::Time));
    if (!r) r = cmp3(a.source, b.source);
    if (!r) r = cmp3(a.line, b.line);
    return r < 0;
}

void LogView::rebuild() {
    resolveExcluded();
    rows_.clear();
    const auto& es = model_.entries();
    for (std::uint32_t i = 0; i < es.size(); ++i)
        if (accept(es[i])) rows_.push_back(i);
    std::sort(rows_.begin(), rows_.end(), [this](auto a, auto b) { return less(a, b); });
}

void LogView::appendFrom(std::size_t firstNew) {
    resolveExcluded(); // neue Werte (z.B. erstes TRACE) koennten bereits ausgeschlossen sein
    const auto& es = model_.entries();
    auto mid = static_cast<std::ptrdiff_t>(rows_.size());
    for (auto i = static_cast<std::uint32_t>(firstNew); i < es.size(); ++i)
        if (accept(es[i])) rows_.push_back(i);
    auto cmpf = [this](auto a, auto b) { return less(a, b); };
    std::sort(rows_.begin() + mid, rows_.end(), cmpf);
    std::inplace_merge(rows_.begin(), rows_.begin() + mid, rows_.end(), cmpf);
}

std::optional<std::size_t> LogView::rowOf(std::uint32_t entryIndex) const {
    // Die Sortierung ist eine strikte Totalordnung -> binaere Suche moeglich.
    auto it = std::lower_bound(rows_.begin(), rows_.end(), entryIndex,
                               [this](auto a, auto b) { return less(a, b); });
    if (it != rows_.end() && *it == entryIndex) return static_cast<std::size_t>(it - rows_.begin());
    return std::nullopt;
}

std::string LogView::cellText(std::size_t row, Column c) const {
    const LogEntry& e = (*this)[row];
    switch (c) {
    case Column::Line:      return std::to_string(e.line);
    case Column::Time:      return std::string(e.field(Field::Time));
    case Column::Level:     return std::string(e.field(Field::Level));
    case Column::Process:   return std::string(e.field(Field::Process));
    case Column::Thread:    return std::string(e.field(Field::Thread));
    case Column::Duration:  return std::string(e.field(Field::Duration));
    case Column::Function:  return std::string(e.field(Field::Function));
    case Column::Message:   return std::string(e.field(Field::Message));
    case Column::Detail:    return std::string(e.field(Field::Detail));
    case Column::LogSource: return std::string(e.field(Field::LogSource));
    case Column::File:      return model_.source(e.source).tag;
    default:                return {};
    }
}

std::vector<LogView::ValueCount> LogView::distinctValues(FilterColumn c) const {
    const auto ci = static_cast<std::size_t>(c);
    const auto& pool = model_.pool(c);
    std::vector<std::size_t> counts(pool.size(), 0);
    for (const auto& e : model_.entries()) ++counts[e.ids[ci]];
    std::vector<ValueCount> out;
    for (std::uint32_t id = 0; id < pool.size(); ++id)
        if (counts[id])
            out.push_back({pool.value(id), counts[id], filter_.excluded[ci].count(pool.value(id)) > 0});
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.value < b.value; });
    return out;
}

} // namespace lv
