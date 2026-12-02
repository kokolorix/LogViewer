#pragma once
// Gefilterte + sortierte Sicht auf ein LogModel: liefert die Index-Liste fuer
// eine virtuelle Tabelle (Win32 LVS_OWNERDATA / QAbstractTableModel / ImGuiListClipper).

#include "LogModel.h"

#include <array>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace lv {

// Anzeigespalten (Reihenfolge wie im HTML-Viewer).
enum class Column : std::uint8_t {
    Line, Time, Level, Process, Thread, Duration, Function, Message, Detail, LogSource, File,
    Count
};
constexpr std::size_t kColumnCount = static_cast<std::size_t>(Column::Count);

std::string_view columnTitle(Column c);
std::optional<FilterColumn> filterColumnOf(Column c);

// Austauschbarer Matcher (std::regex ist langsam; PCRE2/RE2/Hyperscan koennen spaeter hier rein).
class TextMatcher {
public:
    virtual ~TextMatcher() = default;
    virtual bool matches(std::string_view lowerText) const = 0;
};

struct FilterState {
    std::string search;          // Volltext; leer = alles
    bool regex = false;
    // Ausgeschlossene Werte je Filterspalte. Bewusst "ausgeschlossen" statt
    // "erlaubt": neue Werte, die beim Tailing auftauchen, sind sichtbar.
    std::array<std::set<std::string>, kFilterColumnCount> excluded;

    static FilterState defaults() {   // wie im HTML-Viewer: TRACE ausgeblendet
        FilterState f;
        f.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("TRACE");
        return f;
    }
};

struct SortState {
    Column column = Column::Time;
    bool descending = true;      // Standard: neueste zuoberst
};

class LogView {
public:
    explicit LogView(const LogModel& model) : model_(model) {}

    // false + Fehlertext bei ungueltiger Regex (Filter bleibt dann ohne Suchtext aktiv,
    // wie die rote Markierung im HTML-Viewer).
    bool setFilter(FilterState f, std::string* regexError = nullptr);
    void setSort(SortState s);

    const FilterState& filter() const { return filter_; }
    const SortState& sort() const { return sort_; }

    // Komplett neu aufbauen (nach invalidated oder Filteraenderung).
    void rebuild();
    // Nur neue Eintraege [firstNew, model.size()) einsortieren: O(k log k + n).
    void appendFrom(std::size_t firstNew);

    std::size_t size() const { return rows_.size(); }
    std::uint32_t entryAt(std::size_t row) const { return rows_[row]; }
    const LogEntry& operator[](std::size_t row) const { return model_.entry(rows_[row]); }
    std::optional<std::size_t> rowOf(std::uint32_t entryIndex) const;

    // Anzeigetext einer Zelle (UTF-8). Line/Duration werden formatiert.
    std::string cellText(std::size_t row, Column c) const;

    // Fuer Filter-Popups: alle Werte einer Spalte (sortiert) mit Haeufigkeit.
    struct ValueCount { std::string value; std::size_t count; bool excluded; };
    std::vector<ValueCount> distinctValues(FilterColumn c) const;

private:
    bool accept(const LogEntry& e) const;
    bool less(std::uint32_t a, std::uint32_t b) const;
    void resolveExcluded();

    const LogModel& model_;
    FilterState filter_ = FilterState::defaults();
    SortState sort_;
    std::unique_ptr<TextMatcher> matcher_;
    std::array<std::vector<char>, kFilterColumnCount> excludedIds_;
    std::vector<std::uint32_t> rows_;
};

} // namespace lv
