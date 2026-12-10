/**
 * @file LogView.cpp
 * @brief Filtering, sorting and cell texts of LogView; columns per format.
 */

#include "LogView.h"

#include "Json.h"

#include <algorithm>
#include <regex>

namespace lv {

namespace {

/// Substring search; the needle is lower-cased once, the text already is (LogEntry::search).
class PlainMatcher final : public TextMatcher {
public:
    explicit PlainMatcher(std::string needleLower) : needle_(std::move(needleLower)) {}
    bool matches(std::string_view t) const override { return t.find(needle_) != std::string_view::npos; }
private:
    std::string needle_;
};

/// ECMAScript regex, case-insensitive. Placeholder until a faster engine is needed.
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

/// Three-way comparison of strings (bytewise; UTF-8 sorts by code point).
int cmp(std::string_view a, std::string_view b) { return a.compare(b); }
/// Three-way comparison of numbers.
template <class T> int cmp3(T a, T b) { return a < b ? -1 : (b < a ? 1 : 0); }

} // namespace

std::string_view columnTitle(Column c, LogFormat f) {
    if (isEfConnector(f)) {
        const bool rest = f == LogFormat::EfRest;
        switch (c) {
        case Column::Duration: return "Duration (s)";
        case Column::Function: return rest ? "Resource" : "Operation";
        case Column::Message:  return rest ? "Query args" : "Arguments";
        default: break;
        }
    }
    if (f == LogFormat::BrServer) {
        switch (c) {
        case Column::Function:  return "Category";
        case Column::Detail:    return "Client";
        case Column::LogSource: return "App";
        default: break;
        }
    }
    if (f == LogFormat::Sqlite && c == Column::Function) return "Operation";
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
    case Column::Status:    return "HTTP status";
    case Column::Method:    return "Method";
    default:                return "";
    }
}

std::vector<Column> columnsFor(LogFormat f, bool multiFile) {
    using C = Column;
    std::vector<Column> v;
    switch (f) {
    case LogFormat::Tsv:
        v = {C::Line, C::Time, C::Level, C::Process, C::Thread, C::Duration, C::Function, C::Message,
             C::Detail, C::LogSource};
        break;
    case LogFormat::EfSoap:  // as the HTML viewer: line, thread, duration, operation, arguments (+ time)
        v = {C::Line, C::Time, C::Thread, C::Duration, C::Function, C::Message};
        break;
    case LogFormat::EfRest:  // line, thread, duration, HTTP status, method, resource, query (+ time)
        v = {C::Line, C::Time, C::Thread, C::Duration, C::Status, C::Method, C::Function, C::Message};
        break;
    case LogFormat::BrServer:  // no duration; category, client and app name in the TSV fields
        v = {C::Line, C::Time, C::Level, C::Process, C::Thread, C::Function, C::Message, C::Detail,
             C::LogSource};
        break;
    case LogFormat::Sqlite:  // no function, source or detail columns; the operation takes Function's place
        v = {C::Line, C::Time, C::Level, C::Process, C::Thread, C::Duration, C::Function, C::Message};
        break;
    case LogFormat::Text:  // "[time] [LEVEL] message": nothing else is in the file
        v = {C::Line, C::Time, C::Level, C::Message};
        break;
    }
    if (multiFile) v.push_back(C::File);
    return v;
}

std::optional<FilterColumn> filterColumnOf(Column c) {
    switch (c) {
    case Column::Level:    return FilterColumn::Level;
    case Column::Process:  return FilterColumn::Process;
    case Column::Thread:   return FilterColumn::Thread;
    case Column::Function: return FilterColumn::Function;
    case Column::File:     return FilterColumn::Source;
    case Column::Status:   return FilterColumn::Status;
    case Column::Method:   return FilterColumn::Method;
    default:               return std::nullopt;
    }
}

namespace {

/// Matcher for a search text; @c nullptr for an empty text or an invalid regex (then @p error is set).
std::unique_ptr<TextMatcher> makeMatcher(const std::string& pattern, bool regex, std::string& error) {
    if (pattern.empty()) return nullptr;
    if (!regex) return std::make_unique<PlainMatcher>(toLowerUtf8(pattern));
    try {
        return std::make_unique<StdRegexMatcher>(pattern);
    } catch (const std::regex_error& e) {
        error = e.what();
        if (error.empty()) error = "Invalid regex";
        return nullptr;
    }
}

} // namespace

bool LogView::setFilter(FilterState f, std::string* regexError) {
    filter_ = std::move(f);
    matcher_.reset();
    rules_.clear();
    std::string err;
    if (!(suspended_ && suspended_->search)) matcher_ = makeMatcher(filter_.search, filter_.regex, err);
    suspendedNode_ = suspended_ && !suspended_->search ? nodeAt(filter_.rules, suspended_->rule) : nullptr;
    for (const auto& r : filter_.rules) {
        std::string ruleErr;
        if (auto c = compile(r, ruleErr)) rules_.push_back(std::move(*c));
        if (err.empty() && !ruleErr.empty()) err = "Filter: " + ruleErr;
    }
    suspendedNode_ = nullptr;
    rebuild();
    if (!err.empty() && regexError) *regexError = err;
    return err.empty();
}

void LogView::setRowSearch(std::shared_ptr<const TextSearch> search) {
    rowSearch_ = std::move(search);
    rebuild();
}

void LogView::setSuspended(std::optional<Suspended> s) {
    if (s == suspended_) return;
    suspended_ = std::move(s);
    setFilter(FilterState(filter_));   // recompiles with or without the part
}

std::optional<LogView::Compiled> LogView::compile(const FilterNode& n, std::string& error) const {
    if (!n.enabled || &n == suspendedNode_) return std::nullopt;
    Compiled c;
    c.kind = n.kind;
    c.negate = n.negate;
    switch (n.kind) {
    case FilterNode::Kind::Text: {
        std::string err;
        if (n.matchCase || n.wholeWord) {
            // Options of the search bar: the lower-case search text is not enough
            c.search = TextSearch::make(n.pattern, SearchOptions{n.matchCase, n.wholeWord, n.regex}, err);
        } else {
            c.matcher = makeMatcher(n.pattern, n.regex, err);
        }
        if (!err.empty()) {
            if (error.empty()) error = err;
            return std::nullopt;     // an invalid regex does not filter (like the search field)
        }
        if (!c.matcher && !c.search) return std::nullopt; // empty text
        break;
    }
    case FilterNode::Kind::Values:
        c.column = n.column;
        c.values = &n.values;
        break;
    case FilterNode::Kind::Group:
        c.op = n.op;
        for (const auto& k : n.children)
            if (auto ck = compile(k, error)) c.children.push_back(std::move(*ck));
        if (c.children.empty()) return std::nullopt; // nothing active -> no restriction
        break;
    }
    return c;
}

void LogView::resolve(Compiled& c) const {
    if (c.kind == FilterNode::Kind::Values) {
        const auto& pool = model_.pool(c.column);
        c.ids.assign(pool.size(), 0);
        for (const auto& s : *c.values)
            if (auto id = pool.find(s)) c.ids[*id] = 1;
    }
    for (auto& k : c.children) resolve(k);
}

bool LogView::eval(const Compiled& c, const LogEntry& e) const {
    bool r = true;
    switch (c.kind) {
    case FilterNode::Kind::Text:
        r = c.search ? c.search->matches(e, model_) : c.matcher->matches(e.search);
        break;
    case FilterNode::Kind::Values: {
        auto id = e.ids[static_cast<std::size_t>(c.column)];
        r = id < c.ids.size() && c.ids[id];
        break;
    }
    case FilterNode::Kind::Group:
        if (c.op == Combine::And) {
            r = true;
            for (const auto& k : c.children)
                if (!eval(k, e)) { r = false; break; }
        } else {
            r = false;
            for (const auto& k : c.children)
                if (eval(k, e)) { r = true; break; }
        }
        break;
    }
    return r != c.negate;
}

SortState defaultSort(std::size_t fileCount) {
    return fileCount > 1 ? SortState{Column::Time, true} : SortState{Column::Line, true};
}

void LogView::setSort(SortState s) {
    sort_ = s;
    std::stable_sort(rows_.begin(), rows_.end(), [this](auto a, auto b) { return less(a, b); });
}

void LogView::resolveExcluded() {
    for (std::size_t c = 0; c < kFilterColumnCount; ++c) {
        const auto& pool = model_.pool(static_cast<FilterColumn>(c));
        auto& v = excludedIds_[c];
        if (const auto& inc = filter_.included[c]) {
            // Allow list: everything else is excluded, also values that appear later (resolved again then)
            v.assign(pool.size(), 1);
            for (const auto& s : *inc)
                if (auto id = pool.find(s)) v[*id] = 0;
        } else {
            v.assign(pool.size(), 0);
            for (const auto& s : filter_.excluded[c])
                if (auto id = pool.find(s)) v[*id] = 1;
        }
    }
    for (auto& r : rules_) resolve(r);
}

bool LogView::accept(const LogEntry& e) const {
    for (std::size_t c = 0; c < kFilterColumnCount; ++c) {
        const auto& v = excludedIds_[c];
        auto id = e.ids[c];
        if (id < v.size() && v[id]) return false;
    }
    if (matcher_ && !matcher_->matches(e.search)) return false;
    for (const auto& r : rules_)
        if (!eval(r, e)) return false;
    if (rowSearch_ && !rowSearch_->matches(e, model_)) return false;
    return true;
}

bool LogView::less(std::uint32_t ia, std::uint32_t ib) const {
    if (sort_.descending) std::swap(ia, ib);
    const LogEntry& a = model_.entry(ia);
    const LogEntry& b = model_.entry(ib);

    int r = 0;
    switch (sort_.column) {
    case Column::Line:      r = cmp3(a.line, b.line); break;
    case Column::Time:      break; // = natural order below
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
    case Column::Status:    r = cmp(a.field(Field::Status), b.field(Field::Status)); break;
    case Column::Method:    r = cmp(a.field(Field::Method), b.field(Field::Method)); break;
    default: break;
    }
    if (r) return r < 0;

    // Natural order: time, then source, then line -> deterministic and stable when
    // merging several files, and a strict total order (needed by rowOf() and
    // inplace_merge in appendFrom()).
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
    for (std::uint32_t i = firstEntry_; i < es.size(); ++i)
        if (accept(es[i])) rows_.push_back(i);
    std::sort(rows_.begin(), rows_.end(), [this](auto a, auto b) { return less(a, b); });
}

void LogView::appendFrom(std::size_t firstNew) {
    resolveExcluded(); // new values (e.g. the first TRACE) may already be excluded
    const auto& es = model_.entries();
    auto mid = static_cast<std::ptrdiff_t>(rows_.size());
    for (auto i = std::max(static_cast<std::uint32_t>(firstNew), firstEntry_); i < es.size(); ++i)
        if (accept(es[i])) rows_.push_back(i);
    auto cmpf = [this](auto a, auto b) { return less(a, b); };
    std::sort(rows_.begin() + mid, rows_.end(), cmpf);
    std::inplace_merge(rows_.begin(), rows_.begin() + mid, rows_.end(), cmpf);
}

void LogView::setFirstEntry(std::uint32_t first) {
    firstEntry_ = first;
    rebuild();
}

std::optional<std::size_t> LogView::rowOf(std::uint32_t entryIndex) const {
    // The sort order is a strict total order -> binary search is possible.
    auto it = std::lower_bound(rows_.begin(), rows_.end(), entryIndex,
                               [this](auto a, auto b) { return less(a, b); });
    if (it != rows_.end() && *it == entryIndex) return static_cast<std::size_t>(it - rows_.begin());
    return std::nullopt;
}

std::string LogView::cellText(std::size_t row, Column c) const { return cellText((*this)[row], c); }

std::string LogView::cellText(const LogEntry& e, Column c) const {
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
    case Column::Status:    return std::string(e.field(Field::Status));
    case Column::Method:    return std::string(e.field(Field::Method));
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
            out.push_back({pool.value(id), counts[id], filter_.hidden(c, pool.value(id))});
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.value < b.value; });
    return out;
}

std::vector<QuickPart> quickParts(const FilterState& f) {
    std::vector<QuickPart> out;
    if (!f.search.empty()) out.push_back({true, FilterColumn::Level});
    for (std::size_t c = 0; c < kFilterColumnCount; ++c)
        if (f.columnFiltered(static_cast<FilterColumn>(c))) out.push_back({false, static_cast<FilterColumn>(c)});
    return out;
}

FilterNode quickPartNode(const FilterState& f, QuickPart p) {
    if (p.search) return FilterNode::text(f.search, f.regex);
    const auto c = static_cast<std::size_t>(p.column);
    if (f.included[c]) return FilterNode::valuesIn(p.column, *f.included[c], false);
    return FilterNode::valuesIn(p.column, f.excluded[c], true);
}

void clearQuickPart(FilterState& f, QuickPart p) {
    if (p.search) f.search.clear();
    else {
        f.excluded[static_cast<std::size_t>(p.column)].clear();
        f.included[static_cast<std::size_t>(p.column)].reset();
    }
}

std::size_t pinQuickPart(FilterState& f, QuickPart p) {
    // insert at the front: in the sidebar the rules follow right after the quick filters
    f.rules.insert(f.rules.begin(), quickPartNode(f, p));
    clearQuickPart(f, p);
    return 0;
}

FilterNode combinedFilter(const FilterState& f) {
    std::vector<FilterNode> all;
    for (auto p : quickParts(f)) all.push_back(quickPartNode(f, p));
    for (const auto& r : f.rules) all.push_back(r);
    return FilterNode::group(Combine::And, std::move(all));
}

bool FilterState::empty() const {
    return search.empty() && rules.empty() &&
           std::all_of(excluded.begin(), excluded.end(), [](const auto& s) { return s.empty(); }) &&
           std::none_of(included.begin(), included.end(), [](const auto& s) { return s.has_value(); });
}

bool FilterState::columnFiltered(FilterColumn c) const {
    const auto i = static_cast<std::size_t>(c);
    return included[i].has_value() || !excluded[i].empty();
}

bool FilterState::hidden(FilterColumn c, const std::string& v) const {
    const auto i = static_cast<std::size_t>(c);
    if (included[i]) return !included[i]->count(v);
    return excluded[i].count(v) > 0;
}

void FilterState::setHidden(FilterColumn c, const std::string& v, bool hide) {
    const auto i = static_cast<std::size_t>(c);
    if (included[i]) {
        if (hide) included[i]->erase(v);
        else included[i]->insert(v);
    } else if (hide) {
        excluded[i].insert(v);
    } else {
        excluded[i].erase(v);
    }
}

void FilterState::setVisibleValues(FilterColumn c, std::set<std::string> shown, std::set<std::string> hiddenValues) {
    const auto i = static_cast<std::size_t>(c);
    excluded[i].clear();
    included[i].reset();
    if (hiddenValues.empty()) return;   // everything ticked: no filter
    // Ties go to the exclusion list: there new values stay visible
    if (shown.size() < hiddenValues.size()) included[i] = std::move(shown);
    else excluded[i] = std::move(hiddenValues);
}

namespace {

/// Appends @p s as a JSON string literal; control characters escaped, so the result stays on one line.
void jsonString(std::string& out, std::string_view s) {
    out += '"';
    for (char c : s) {
        const auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (u < 0x20) {
            static const char* hex = "0123456789abcdef";
            out += "\\u00";
            out += hex[u >> 4];
            out += hex[u & 15];
        } else {
            out += c;   // UTF-8 passes through unchanged
        }
    }
    out += '"';
}

} // namespace

std::string serializeFilterState(const FilterState& f) {
    if (f.empty()) return {};
    std::string out = "{";
    bool first = true;
    auto key = [&](std::string_view k) {
        if (!first) out += ',';
        first = false;
        jsonString(out, k);
        out += ':';
    };
    if (!f.search.empty()) {
        key("search");
        jsonString(out, f.search);
        key("regex");
        out += f.regex ? "true" : "false";
    }
    // Per column a list of values: "excluded" (hidden) and "included" (allow lists)
    auto valueMap = [&](std::string_view name, auto&& listOf) {
        bool any = false;
        for (std::size_t c = 0; c < kFilterColumnCount; ++c) {
            const std::set<std::string>* values = listOf(c);
            if (!values) continue;
            if (!any) {
                key(name);
                out += '{';
            } else {
                out += ',';
            }
            any = true;
            jsonString(out, filterColumnKey(static_cast<FilterColumn>(c)));
            out += ":[";
            bool firstValue = true;
            for (const auto& v : *values) {
                if (!firstValue) out += ',';
                firstValue = false;
                jsonString(out, v);
            }
            out += ']';
        }
        if (any) out += '}';
    };
    valueMap("excluded", [&](std::size_t c) { return f.excluded[c].empty() ? nullptr : &f.excluded[c]; });
    valueMap("included", [&](std::size_t c) { return f.included[c] ? &*f.included[c] : nullptr; });
    if (!f.rules.empty()) {
        // One filter text per rule: the filter language stays the one format for trees
        key("rules");
        out += '[';
        for (std::size_t i = 0; i < f.rules.size(); ++i) {
            if (i) out += ',';
            jsonString(out, serialize(f.rules[i]));
        }
        out += ']';
    }
    out += '}';
    return out;
}

std::optional<FilterState> parseFilterState(std::string_view text) {
    FilterState f;
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    if (text.empty()) return f;
    auto v = json::parse(text);
    if (!v || !v->isObject()) return std::nullopt;
    f.search = v->getString("search");
    f.regex = v->getBool("regex");
    auto readMap = [&](std::string_view name, auto&& listFor) {
        const auto* map = v->find(name);
        if (!map || !map->isObject()) return;
        for (std::size_t i = 0; i < map->size(); ++i) {
            auto col = parseFilterColumnKey(map->keyAt(i));
            const auto* list = map->at(i);
            if (!col || !list || !list->isArray()) continue;   // column of a newer version
            std::set<std::string>& values = listFor(static_cast<std::size_t>(*col));
            for (std::size_t k = 0; k < list->size(); ++k)
                if (list->at(k)->type() == json::Value::Type::String) values.insert(list->at(k)->string());
        }
    };
    readMap("excluded", [&](std::size_t c) -> std::set<std::string>& { return f.excluded[c]; });
    readMap("included", [&](std::size_t c) -> std::set<std::string>& { return f.included[c].emplace(); });
    if (const auto* rules = v->find("rules"); rules && rules->isArray()) {
        for (std::size_t i = 0; i < rules->size(); ++i) {
            const auto* r = rules->at(i);
            if (r->type() != json::Value::Type::String) return std::nullopt;
            auto n = parseFilter(r->string());
            if (!n) return std::nullopt;
            f.rules.push_back(std::move(*n));
        }
    }
    return f;
}

} // namespace lv
