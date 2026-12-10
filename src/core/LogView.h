/**
 * @file LogView.h
 * @brief Filtered and sorted view on a LogModel.
 *
 * The view is nothing but a vector of entry indices in display order. A
 * virtual table (Win32 @c LVS_OWNERDATA, @c QAbstractTableModel,
 * @c ImGuiListClipper) asks it for row @c i and gets the entry; nothing is
 * copied, and only the rows on screen are ever turned into text.
 *
 * Sorting uses a strict total order (the chosen column, then time, source,
 * line). That makes the result deterministic when several files are merged,
 * lets tailing insert new entries with @c std::inplace_merge instead of
 * resorting everything (appendFrom()), and lets rowOf() find an entry by
 * binary search, which keeps the selection stable while entries flow in.
 */

#pragma once

#include "Filter.h"
#include "LogModel.h"
#include "TextSearch.h"

#include <array>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace lv {

/**
 * @brief Display columns.
 *
 * Which of them appear and in which order depends on the format
 * (columnsFor()). Append new columns at the end only: the values index the
 * column widths stored in the registry.
 */
enum class Column : std::uint8_t {
    Line, Time, Level, Process, Thread, Duration, Function, Message, Detail, LogSource, File,
    Status, Method,
    Count
};
/// Number of display columns.
constexpr std::size_t kColumnCount = static_cast<std::size_t>(Column::Count);

/// @brief Column title per format: for EfConnector logs Function is e.g. "Operation" or "Resource", for BrServer "Category", for SQLite "Operation".
std::string_view columnTitle(Column c, LogFormat f = LogFormat::Tsv);
/// @brief Filter column behind a display column (the ▼ in the header), if it has one.
std::optional<FilterColumn> filterColumnOf(Column c);
/**
 * @brief Visible columns in display order.
 *
 * The EfConnector formats follow the HTML viewer. Column::File only for
 * merged logs: with one file it would show the same tag in every row.
 */
std::vector<Column> columnsFor(LogFormat f, bool multiFile);

/**
 * @brief Exchangeable text matcher for the full-text search.
 *
 * @c std::regex is the placeholder and slow; PCRE2 (JIT), RE2 or Hyperscan
 * can be plugged in here later without touching the filter logic.
 */
class TextMatcher {
public:
    virtual ~TextMatcher() = default;
    /// @brief Does @p lowerText (LogEntry::search, already lower case) match?
    virtual bool matches(std::string_view lowerText) const = 0;
};

/**
 * @brief The complete filter of a view.
 *
 * The quick filters of the UI (search field, column popups, level badges)
 * are kept here in their simple form rather than as FilterNode trees: they
 * are edited all the time, and the simple form makes "is TRACE hidden?" a
 * lookup. quickParts() presents them as nodes when the sidebar needs that.
 */
struct FilterState {
    std::string search;          ///< Full text; empty = everything.
    bool regex = false;          ///< #search is a regular expression.
    /**
     * @brief Excluded values per filter column.
     *
     * Deliberately "excluded" instead of "allowed": values that first appear
     * while tailing (a new thread, a new function) are visible. The HTML
     * viewer uses an allow list and has a gap there. A value that is
     * excluded before it ever occurred (e.g. TRACE) stays hidden when
     * it arrives.
     */
    std::array<std::set<std::string>, kFilterColumnCount> excluded;
    /**
     * @brief Allow list per filter column: if set, only these values pass.
     *
     * The column popup stores whichever form is shorter: ticking 1 of 80
     * functions gives "function in [x]" instead of a 79-value exclusion
     * list, which is unreadable in the sidebar and lets every function that
     * appears later (tailing, a file merged in) slip through. Ticking 79 of
     * 80 keeps the exclusion list, where new values stay visible. At most one
     * of #excluded and #included is used per column (see setVisibleValues()).
     */
    std::array<std::optional<std::set<std::string>>, kFilterColumnCount> included;
    /// @brief Additional filter rules (sidebar: paste, combine), ANDed with search and exclusion lists.
    std::vector<FilterNode> rules;

    // No default filter: TRACE used to be hidden like in the HTML viewer, but
    // most logs do not write TRACE at all, so the rule was mostly noise in the
    // sidebar. A default-constructed FilterState shows everything.

    /// @brief Nothing filtered (no search, no exclusions, no allow lists, no rules)?
    bool empty() const;
    /// @brief Does column @p c restrict anything (exclusion or allow list)?
    bool columnFiltered(FilterColumn c) const;
    /// @brief Is value @p v of column @p c hidden by the quick filter?
    bool hidden(FilterColumn c, const std::string& v) const;
    /**
     * @brief Hides or shows a single value (level badges, source chips, "Hide this value").
     *
     * Edits whichever list the column uses, so an allow list stays an allow list.
     */
    void setHidden(FilterColumn c, const std::string& v, bool hide);
    /**
     * @brief Column popup result: @p shown ticked, @p hiddenValues not ticked.
     *
     * Picks the shorter form (allow list if fewer values are ticked than not),
     * see #included.
     */
    void setVisibleValues(FilterColumn c, std::set<std::string> shown, std::set<std::string> hiddenValues);
    friend bool operator==(const FilterState&, const FilterState&) = default;
};

/**
 * @brief Text form of a complete FilterState (one line, UTF-8), e.g. for the history.
 *
 * JSON, because the parts differ in kind (search text, exclusion lists per
 * column, rule tree) and an existing parser (Json.h) reads it back; the rules
 * are embedded in their own text form (serialize()), so the filter language
 * stays the one format for filter trees. Control characters are escaped, so
 * the result contains neither line breaks nor tabs and can be stored in
 * line/tab separated lists. An empty filter gives an empty string.
 */
std::string serializeFilterState(const FilterState& f);
/**
 * @brief Inverse of serializeFilterState().
 *
 * Unknown keys and columns are ignored (newer versions may add some); an
 * empty text gives an empty filter.
 * @return @c std::nullopt if the text is not valid.
 */
std::optional<FilterState> parseFilterState(std::string_view text);

/**
 * @brief One active part of the quick filter (search field or exclusion list of a column).
 *
 * Lets the sidebar show it as a filter node of its own, so it can be copied,
 * negated and combined like any rule.
 */
struct QuickPart {
    bool search = false;                       ///< @c true: the search field, otherwise column #column.
    FilterColumn column = FilterColumn::Level; ///< The column, if not #search.
    friend bool operator==(const QuickPart&, const QuickPart&) = default;
};
/// @brief The active quick filter parts, search field first.
std::vector<QuickPart> quickParts(const FilterState& f);
/// @brief A quick filter part as a filter node (exclusion list = negated "in" node).
FilterNode quickPartNode(const FilterState& f, QuickPart p);
/// @brief Clears a quick filter part (search text or exclusion list).
void clearQuickPart(FilterState& f, QuickPart p);
/**
 * @brief Turns a quick filter part into the first rule (e.g. before combining it).
 *
 * Inserted at the front, because in the sidebar the rules follow right after
 * the quick filters, so the node stays where it was.
 * @return Index in @c f.rules.
 */
std::size_t pinQuickPart(FilterState& f, QuickPart p);
/// @brief All active filters (quick filters + rules) as one AND group, e.g. for copying.
FilterNode combinedFilter(const FilterState& f);

/**
 * @brief Sort order of a view.
 *
 * Default: by line, newest (last line) on top. Line, not time: a log that
 * runs past midnight has time stamps without a date in many formats, so
 * sorting by time would put the entries after midnight first. The line
 * order is the order in which the program wrote them.
 */
struct SortState {
    Column column = Column::Line;   ///< Sort column; ties are broken by time, source, line.
    bool descending = true;         ///< Default: newest on top, as in the HTML viewer.

    bool operator==(const SortState&) const = default;
};

/**
 * @brief Initial sort order of a log made of @p fileCount files.
 *
 * One file: by line (see SortState). Several merged files: by time, because
 * line numbers of different files say nothing about their order.
 */
SortState defaultSort(std::size_t fileCount);

/**
 * @brief Does a new entry show up at one edge of the table (top or bottom)?
 *
 * True when sorted by time or line: tailing then follows new entries at the
 * top (descending) or bottom (ascending) instead of staying put.
 */
inline bool sortFollowsNewEntries(const SortState& s) {
    return s.column == Column::Time || s.column == Column::Line;
}

/// @brief Filtered and sorted list of entry indices, see the file description.
class LogView {
public:
    /// @param model The model; must outlive the view.
    explicit LogView(const LogModel& model) : model_(model) {}

    /**
     * @brief Sets the filter and rebuilds the view.
     *
     * An invalid regex returns @c false with a message; the filter then stays
     * active without that search text instead of hiding everything, like the
     * red marking in the HTML viewer. The user sees the error while typing
     * and the table does not flicker to empty on every half-typed pattern.
     */
    bool setFilter(FilterState f, std::string* regexError = nullptr);
    /// @brief Sets the sort order (stable re-sort of the current rows).
    void setSort(SortState s);

    /**
     * @brief Shows only the rows with a match of @p search ("show only matches"
     *        of the search bar); @c nullptr shows all again. Rebuilds the view.
     *
     * Kept apart from the filter: it is not saved, copied or shown in the
     * sidebar, and it ends with the search bar (see TextSearch.h).
     */
    void setRowSearch(std::shared_ptr<const TextSearch> search);
    const std::shared_ptr<const TextSearch>& rowSearch() const { return rowSearch_; }   ///< See setRowSearch().

    /// @brief A part of the filter that is not applied for now, see setSuspended().
    struct Suspended {
        bool search = false;   ///< The quick search text (FilterState::search).
        FilterPath rule;       ///< A rule, if not #search.
        friend bool operator==(const Suspended&, const Suspended&) = default;
    };
    /**
     * @brief Leaves one part of the filter out until called again with @c std::nullopt. Rebuilds.
     *
     * While a rule is edited in the search bar it must not hide rows, or the
     * search would only see what the old rule lets through. The filter
     * itself (filter(), what is saved and shown in the sidebar) is unchanged;
     * the other parts keep filtering. A path that no longer names a rule
     * suspends nothing.
     */
    void setSuspended(std::optional<Suspended> s);
    const std::optional<Suspended>& suspended() const { return suspended_; }   ///< See setSuspended().

    const FilterState& filter() const { return filter_; }   ///< Current filter.
    const SortState& sort() const { return sort_; }         ///< Current sort order.

    /// @brief Rebuilds completely (after ApplyResult::invalidated or a filter change).
    void rebuild();
    /**
     * @brief Sorts in only the new entries [firstNew, model.size()): O(k log k + n).
     *
     * While tailing, k is a handful of entries and n can be hundreds of
     * thousands; a full sort per poll would be noticeable, a merge is not.
     */
    void appendFrom(std::size_t firstNew);

    std::size_t size() const { return rows_.size(); }                                   ///< Number of rows.
    std::uint32_t entryAt(std::size_t row) const { return rows_[row]; }                 ///< Entry index of a row.
    const LogEntry& operator[](std::size_t row) const { return model_.entry(rows_[row]); } ///< Entry of a row.
    /// @brief Row of an entry by binary search, or @c std::nullopt if it is filtered out.
    std::optional<std::size_t> rowOf(std::uint32_t entryIndex) const;

    /**
     * @brief Hides all entries with an index below @p first and rebuilds.
     *
     * This is "Clear view": the user wants to watch what happens from now on
     * without truncating the file the application is still writing to. Since
     * LogModel only appends, everything that existed at the moment of
     * clearing has a smaller index than everything that arrives later, so a
     * single index is an exact boundary, also for merged logs, and costs
     * nothing per entry. It is kept apart from FilterState on purpose: it is
     * not a filter the user builds, copies or pastes, and resetting the
     * filters must not bring the cleared entries back.
     */
    void setFirstEntry(std::uint32_t first);
    /// @brief Smallest visible entry index; 0 = nothing cleared.
    std::uint32_t firstEntry() const { return firstEntry_; }

    /// @brief Display text of a cell (UTF-8); Line is formatted, File is the source tag.
    std::string cellText(std::size_t row, Column c) const;
    /// @brief Display text of a cell of @p e (UTF-8).
    std::string cellText(const LogEntry& e, Column c) const;

    /// @brief A value of a filter column with its frequency, for the filter popup.
    struct ValueCount { std::string value; std::size_t count; bool excluded; };
    /// @brief All values of a column (sorted) with frequency, counted over all entries.
    std::vector<ValueCount> distinctValues(FilterColumn c) const;

private:
    /**
     * @brief A compiled rule: matcher built, value ids resolved, disabled nodes removed.
     *
     * Compiling once per filter change keeps the per-entry evaluation to id
     * lookups and one matcher call, without string comparisons.
     */
    struct Compiled {
        FilterNode::Kind kind = FilterNode::Kind::Text;
        bool negate = false;
        Combine op = Combine::And;
        std::unique_ptr<TextMatcher> matcher;
        std::shared_ptr<const TextSearch> search;   ///< Instead of #matcher with match case / whole word.
        FilterColumn column = FilterColumn::Level;
        const std::set<std::string>* values = nullptr;   ///< Points into filter_.rules.
        /// Id -> in values. Re-resolved on every rebuild/append, because new values get new ids while tailing.
        std::vector<char> ids;
        std::vector<Compiled> children;
    };
    /// Compiles a rule; @c std::nullopt if it restricts nothing (disabled, empty, invalid regex).
    std::optional<Compiled> compile(const FilterNode& n, std::string& error) const;
    /// Maps the values of Values nodes to ids of the current pools.
    void resolve(Compiled& c) const;
    /// Evaluates a compiled rule for one entry (with short-circuit AND/OR).
    bool eval(const Compiled& c, const LogEntry& e) const;

    /// Exclusion lists, search and rules: is @p e visible?
    bool accept(const LogEntry& e) const;
    /// Strict total order of two entries by index, see the file description.
    bool less(std::uint32_t a, std::uint32_t b) const;
    /// Maps FilterState::excluded to ids (and resolves the rules), see #excludedIds_.
    void resolveExcluded();

    const LogModel& model_;
    FilterState filter_ = FilterState{};
    SortState sort_;
    std::unique_ptr<TextMatcher> matcher_;
    std::shared_ptr<const TextSearch> rowSearch_;   ///< See setRowSearch().
    std::optional<Suspended> suspended_;            ///< See setSuspended().
    const FilterNode* suspendedNode_ = nullptr;     ///< The suspended rule in filter_.rules, while compiling.
    std::vector<Compiled> rules_;
    /// Per column: id -> excluded. @c char instead of @c bool, so the vector is a plain array, not bits.
    std::array<std::vector<char>, kFilterColumnCount> excludedIds_;
    std::vector<std::uint32_t> rows_;
    std::uint32_t firstEntry_ = 0;   ///< See setFirstEntry().
};

} // namespace lv
