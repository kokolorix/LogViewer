#pragma once
// Mehrfachselektion der Tabelle: ganze Zeilen oder einzelne Zellen, auch unzusammenhaengend.
//
// Gespeichert wird je Eintrag (Index im LogModel) eine Spaltenmaske, nicht je Zeile: so
// uebersteht die Selektion Neusortieren, Filtern und neue Eintraege beim Tailing. Bei der
// Zeilenselektion ist die Maske kAllColumns, bei der Zellenselektion ein Bit je Column.
//
// Bereichsselektion (Ziehen, Umschalt+Klick, Umschalt+Pfeiltasten) arbeitet gegen eine
// Basis: den Stand, bevor der Anker gesetzt wurde. Jede Aenderung des Bereichs stellt
// erst die Basis fuer den alten Bereich wieder her und wendet dann den neuen an, damit
// sich ein Bereich beim Ziehen auch wieder verkleinern laesst.
//
// Dazu Auswertungen fuer die Statuszeile und das Kopieren als Tab-getrennter Text.

#include "LogView.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lv {

using ColumnMask = std::uint16_t;
static_assert(kColumnCount <= 16, "ColumnMask hat 16 Bit");
constexpr ColumnMask kAllColumns = 0xFFFF;
constexpr ColumnMask columnBit(Column c) { return static_cast<ColumnMask>(1u << static_cast<unsigned>(c)); }
ColumnMask columnMask(std::span<const Column> columns);

class Selection {
public:
    bool empty() const { return count_ == 0; }
    std::size_t entryCount() const { return count_; }   // Eintraege mit mindestens einer Zelle
    ColumnMask mask(std::uint32_t entry) const { return entry < masks_.size() ? masks_[entry] : 0; }
    bool contains(std::uint32_t entry) const { return mask(entry) != 0; }
    bool contains(std::uint32_t entry, Column c) const { return (mask(entry) & columnBit(c)) != 0; }

    // Alles abwaehlen (auch Anker und Basis).
    void clear();

    // Neuer Anker: keep = vorhandene Selektion bleibt als Basis (Strg), sonst wird sie verworfen.
    // remove = der folgende Bereich waehlt ab statt an (Strg+Klick auf Selektiertes).
    void beginRange(const LogView& view, std::size_t anchorRow, Column anchorColumn, bool keep, bool remove = false);
    // Bereich vom Anker bis caretRow setzen; mask = Spalten des Bereichs (kAllColumns fuer Zeilen).
    void setRange(const LogView& view, std::size_t caretRow, ColumnMask mask);
    // Bereich festschreiben, z.B. vor dem Neusortieren (Zeilen des alten Bereichs aendern sich).
    void commit();

    // Nur sichtbare Eintraege behalten (nach einer Filteraenderung).
    void retainVisible(const LogView& view);

    std::optional<std::uint32_t> anchor() const { return anchor_; }
    Column anchorColumn() const { return anchorColumn_; }
    bool removing() const { return remove_; }

    // Auswertung ueber die sichtbaren Zeilen (Statuszeile)
    struct Stats {
        std::size_t rows = 0;                 // selektierte sichtbare Zeilen
        std::size_t blocks = 0;               // zusammenhaengende Zeilenbereiche
        std::size_t cells = 0;
        std::size_t firstRow = 0, lastRow = 0;
        ColumnMask columns = 0;               // Vereinigung der selektierten sichtbaren Spalten
        std::optional<std::uint32_t> earliest, latest;   // Eintraege mit kleinster/groesster Zeit
        std::int64_t span = 0;                // latest - earliest in ms
        std::size_t durations = 0;            // Eintraege mit Dauer
        double durationSum = 0.0, durationMax = 0.0;
        std::size_t errors = 0, warnings = 0; // Error+Fatal bzw. Warning
    };
    // visible = sichtbare Spalten; cells = Zellen- statt Zeilenselektion.
    Stats stats(const LogView& view, std::span<const Column> visible, bool cells) const;

    // Selektion als Tab-getrennter Text (eine Zeile je Eintrag, CRLF), in Tabellenreihenfolge.
    // columns = sichtbare Spalten in Anzeigereihenfolge. Zeilenselektion: alle diese Spalten;
    // Zellenselektion: die Spalten, in denen irgendeine Zelle selektiert ist, nicht
    // selektierte Zellen bleiben leer (rechteckig fuer Tabellenkalkulationen).
    std::string toTsv(const LogView& view, std::span<const Column> columns, bool cells, bool header,
                      LogFormat format) const;

private:
    void set(std::uint32_t entry, ColumnMask m);
    ColumnMask baseMask(std::uint32_t entry) const { return entry < base_.size() ? base_[entry] : 0; }
    // Zeilen des aktuellen Bereichs in der (evtl. inzwischen gewachsenen) Sicht
    std::optional<std::pair<std::size_t, std::size_t>> rangeRows(const LogView& view) const;

    std::vector<ColumnMask> masks_;
    std::size_t count_ = 0;
    std::vector<ColumnMask> base_;
    std::optional<std::uint32_t> anchor_, rangeEnd_;   // Eintraege; rangeEnd_ leer = kein Bereich
    ColumnMask rangeMask_ = 0;
    Column anchorColumn_ = Column::Line;
    bool remove_ = false;
};

// Feld fuer Tab-getrennten Text: mit Tab, Zeilenumbruch oder " in Anfuehrungszeichen,
// " verdoppelt (so liest es Excel/LibreOffice beim Einfuegen).
std::string tsvField(std::string_view s);

} // namespace lv
