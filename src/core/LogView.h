#pragma once
// Gefilterte + sortierte Sicht auf ein LogModel: liefert die Index-Liste fuer
// eine virtuelle Tabelle (Win32 LVS_OWNERDATA / QAbstractTableModel / ImGuiListClipper).

#include "Filter.h"
#include "LogModel.h"

#include <array>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace lv {

// Anzeigespalten. Welche davon in welcher Reihenfolge erscheinen, haengt vom Format ab
// (columnsFor); neue Spalten nur hinten anfuegen (Indizes fuer gespeicherte Breiten).
enum class Column : std::uint8_t {
    Line, Time, Level, Process, Thread, Duration, Function, Message, Detail, LogSource, File,
    Status, Method,
    Count
};
constexpr std::size_t kColumnCount = static_cast<std::size_t>(Column::Count);

// Spaltentitel je Format: bei EfConnector-Logs heisst Function z.B. "Operation" bzw. "Resource".
std::string_view columnTitle(Column c, LogFormat f = LogFormat::Tsv);
std::optional<FilterColumn> filterColumnOf(Column c);
// Sichtbare Spalten in Anzeigereihenfolge; File nur bei zusammengefuehrten Logs.
std::vector<Column> columnsFor(LogFormat f, bool multiFile);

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
    // Zusaetzliche Filterregeln (Seitenleiste: einfuegen, kombinieren), UND-verknuepft
    // mit Suche und Ausschlusslisten.
    std::vector<FilterNode> rules;

    static FilterState defaults() {   // wie im HTML-Viewer: TRACE ausgeblendet
        FilterState f;
        f.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("TRACE");
        return f;
    }
};

// Ein aktiver Teil des Schnellfilters (Suchfeld bzw. Ausschlussliste einer Spalte),
// damit die Seitenleiste ihn als eigenen Filterknoten zeigen kann.
struct QuickPart {
    bool search = false;                       // true: Suchfeld, sonst Spalte `column`
    FilterColumn column = FilterColumn::Level;
    friend bool operator==(const QuickPart&, const QuickPart&) = default;
};
std::vector<QuickPart> quickParts(const FilterState& f);
FilterNode quickPartNode(const FilterState& f, QuickPart p);
void clearQuickPart(FilterState& f, QuickPart p);
// Schnellfilter als erste Regel uebernehmen (z.B. vor dem Kombinieren); liefert den Index in f.rules.
std::size_t pinQuickPart(FilterState& f, QuickPart p);
// Alle aktiven Filter (Schnellfilter + Regeln) als eine AND-Gruppe, z.B. zum Kopieren.
FilterNode combinedFilter(const FilterState& f);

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
    std::string cellText(const LogEntry& e, Column c) const;

    // Fuer Filter-Popups: alle Werte einer Spalte (sortiert) mit Haeufigkeit.
    struct ValueCount { std::string value; std::size_t count; bool excluded; };
    std::vector<ValueCount> distinctValues(FilterColumn c) const;

private:
    // Kompilierte Regel: Matcher bzw. Wert-IDs aufgeloest, deaktivierte Knoten entfernt.
    struct Compiled {
        FilterNode::Kind kind = FilterNode::Kind::Text;
        bool negate = false;
        Combine op = Combine::And;
        std::unique_ptr<TextMatcher> matcher;
        FilterColumn column = FilterColumn::Level;
        const std::set<std::string>* values = nullptr;   // zeigt in filter_.rules
        std::vector<char> ids;
        std::vector<Compiled> children;
    };
    std::optional<Compiled> compile(const FilterNode& n, std::string& error) const;
    void resolve(Compiled& c) const;
    static bool eval(const Compiled& c, const LogEntry& e);

    bool accept(const LogEntry& e) const;
    bool less(std::uint32_t a, std::uint32_t b) const;
    void resolveExcluded();

    const LogModel& model_;
    FilterState filter_ = FilterState::defaults();
    SortState sort_;
    std::unique_ptr<TextMatcher> matcher_;
    std::vector<Compiled> rules_;
    std::array<std::vector<char>, kFilterColumnCount> excludedIds_;
    std::vector<std::uint32_t> rows_;
};

} // namespace lv
