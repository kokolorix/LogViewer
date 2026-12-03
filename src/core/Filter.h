#pragma once
// Zusammengesetzte Filter (wie die Filterknoten in LogViewPlus):
// Blaetter "Text enthaelt / Regex" und "Spalte in {Werte}", Gruppen AND/OR,
// jeder Knoten kann negiert und deaktiviert werden.
//
// Ein Filter laesst sich als Text serialisieren (Zwischenablage, Einfuegen in ein
// anderes Log), z.B.:
//     and(level not in ["TRACE"], or(text "hotkey", regex "clip(board)?"))
//
// Die Schnellfilter der Oberflaeche (Suchfeld, Spalten-Popups, Level-Badges) bleiben in
// FilterState; quickParts() stellt sie als einzelne Knoten dar, damit sie ebenfalls
// kopiert und kombiniert werden koennen.

#include "LogEntry.h"

#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace lv {

enum class Combine : std::uint8_t { And, Or };

struct FilterNode {
    enum class Kind : std::uint8_t { Text, Values, Group };

    Kind kind = Kind::Text;
    bool negate = false;
    bool enabled = true;

    // Kind::Text: Volltext (wie das Suchfeld) ueber die sichtbaren Spalten
    std::string pattern;
    bool regex = false;

    // Kind::Values: Wert der Spalte ist in `values` (negate: nicht in)
    FilterColumn column = FilterColumn::Level;
    std::set<std::string> values;

    // Kind::Group
    Combine op = Combine::And;
    std::vector<FilterNode> children;

    static FilterNode text(std::string pattern, bool regex = false, bool negate = false);
    static FilterNode valuesIn(FilterColumn c, std::set<std::string> values, bool negate = false);
    static FilterNode group(Combine op, std::vector<FilterNode> children, bool negate = false);

    bool isGroup() const { return kind == Kind::Group; }
    friend bool operator==(const FilterNode&, const FilterNode&) = default;
};

// Pfad im Regelbaum: Index in der Wurzelliste, dann Index in children usw.
using FilterPath = std::vector<std::size_t>;

std::string_view combineName(Combine op);           // "AND" / "OR"
std::string_view filterColumnKey(FilterColumn c);   // "level", "process", "thread", "function", "file", "status", "method"
std::optional<FilterColumn> parseFilterColumnKey(std::string_view s);

// Anzeigetext fuer den Baum, z.B. "Level ∉ {TRACE}", "Text contains “hotkey”", "OR".
std::string describe(const FilterNode& n);

// Serialisierung (UTF-8). parseFilter liefert nullopt + Fehlertext bei Syntaxfehlern.
std::string serialize(const FilterNode& n);
std::optional<FilterNode> parseFilter(std::string_view text, std::string* error = nullptr);

// --- Bearbeiten des Regelbaums (Wurzel = AND-verknuepfte Liste) ---

FilterNode* nodeAt(std::vector<FilterNode>& rules, const FilterPath& path);
const FilterNode* nodeAt(const std::vector<FilterNode>& rules, const FilterPath& path);

// Entfernt den Knoten. Gruppen mit nur noch einem Kind werden durch dieses ersetzt,
// leere Gruppen entfernt.
bool removeAt(std::vector<FilterNode>& rules, const FilterPath& path);

// Knoten := op(Knoten, other). Ist der Knoten bereits eine nicht negierte Gruppe mit
// demselben Operator, wird `other` nur angehaengt. Liefert den Pfad des Ergebnisses.
std::optional<FilterPath> combineAt(std::vector<FilterNode>& rules, const FilterPath& path, FilterNode other, Combine op);

// Knoten und seinen naechsten Geschwisterknoten zu op(a, b) zusammenfassen.
std::optional<FilterPath> combineWithNext(std::vector<FilterNode>& rules, const FilterPath& path, Combine op);

// Nicht negierte Gruppe durch ihre Kinder ersetzen. Nur, wenn die Bedeutung erhalten
// bleibt: in der (AND-)Wurzel bzw. einer Elterngruppe mit demselben Operator.
bool ungroupAt(std::vector<FilterNode>& rules, const FilterPath& path);

// Fuegt einen (z.B. eingefuegten) Filter als Regel an. Eine nicht negierte, aktive
// AND-Gruppe wird dabei aufgeloest, damit "alle Filter kopieren" + "einfuegen" in einem
// anderen Log dieselbe Struktur ergibt.
void appendRule(std::vector<FilterNode>& rules, FilterNode n);

} // namespace lv
