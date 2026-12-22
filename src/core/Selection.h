/**
 * @file Selection.h
 * @brief Multi-selection of the table: whole rows or single cells, also non-contiguous.
 *
 * The native list view selection was not used: with @c LVS_OWNERDATA it is
 * row based, knows nothing about cells and is lost or shifted when the rows
 * are re-sorted or new entries are merged in while tailing.
 *
 * Instead a column mask is stored per entry (index in the LogModel), not per
 * row: so the selection survives re-sorting, filtering and new entries.
 * For row selection the mask is kAllColumns, for cell selection one bit per
 * Column.
 *
 * Range selection (drag, Shift+click, Shift+arrow keys) works against a
 * base: the state before the anchor was set. Every change of the range first
 * restores the base for the old range and then applies the new one, so a
 * range can shrink again while dragging and Ctrl+drag over selected rows
 * deselects exactly the dragged range.
 *
 * Also: statistics for the status bar and copying as tab-separated text.
 * Everything is in the core, so it is covered by core_tests.
 */

#pragma once

#include "LogView.h"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lv {

/// @brief One bit per Column; 16 bits are enough for kColumnCount.
using ColumnMask = std::uint16_t;
static_assert(kColumnCount <= 16, "ColumnMask hat 16 Bit");
/// @brief Mask of a whole row: every bit, so columns added later are included too.
constexpr ColumnMask kAllColumns = 0xFFFF;
/// @brief Bit of one column.
constexpr ColumnMask columnBit(Column c) { return static_cast<ColumnMask>(1u << static_cast<unsigned>(c)); }
/// @brief Mask of several columns.
ColumnMask columnMask(std::span<const Column> columns);

/// @brief Selected rows or cells of a view, see the file description.
class Selection {
public:
    bool empty() const { return count_ == 0; }            ///< Nothing selected?
    std::size_t entryCount() const { return count_; }     ///< Entries with at least one selected cell.
    /// @brief Selected columns of an entry (0 = not selected).
    ColumnMask mask(std::uint32_t entry) const { return entry < masks_.size() ? masks_[entry] : 0; }
    /// @brief Is any cell of the entry selected?
    bool contains(std::uint32_t entry) const { return mask(entry) != 0; }
    /// @brief Is that cell selected?
    bool contains(std::uint32_t entry, Column c) const { return (mask(entry) & columnBit(c)) != 0; }

    /// @brief Deselects everything (also anchor and base).
    void clear();

    /**
     * @brief Sets a new anchor.
     *
     * @param view         The view the rows refer to.
     * @param anchorRow    Row of the anchor.
     * @param anchorColumn Column of the anchor (cell selection).
     * @param keep   The existing selection stays as base (Ctrl), otherwise it is discarded.
     * @param remove The following range deselects instead of selecting (Ctrl+click on a selected cell).
     */
    void beginRange(const LogView& view, std::size_t anchorRow, Column anchorColumn, bool keep, bool remove = false);
    /**
     * @brief Sets the range from the anchor to @p caretRow.
     * @param view     The view the rows refer to.
     * @param caretRow Row of the caret, the other end of the range.
     * @param mask Columns of the range (kAllColumns for rows).
     */
    void setRange(const LogView& view, std::size_t caretRow, ColumnMask mask);
    /**
     * @brief Makes the range permanent (it becomes part of the base).
     *
     * Needed e.g. before re-sorting: the rows between anchor and range end
     * change, and restoring "the old range" would hit other entries.
     */
    void commit();

    /// @brief Keeps only visible entries (after a filter change), so copy and status bar do not count hidden ones.
    void retainVisible(const LogView& view);

    /// @brief Sources (index in the LogModel, ascending) that at least one selected entry comes from.
    std::vector<std::uint16_t> sources(const LogModel& model) const;

    std::optional<std::uint32_t> anchor() const { return anchor_; }   ///< Anchor entry, if any.
    Column anchorColumn() const { return anchorColumn_; }             ///< Column of the anchor (cell selection).
    bool removing() const { return remove_; }                         ///< The current range deselects.

    /**
     * @brief Statistics over the visible selected rows, for the status bar.
     *
     * - @c rows: selected visible rows; @c blocks: contiguous row ranges;
     *   @c cells: selected cells; @c firstRow / @c lastRow: first and last selected row.
     * - @c columns: union of the selected visible columns.
     * - @c earliest / @c latest: entries with the smallest/largest time;
     *   @c span: their distance in ms.
     * - @c durations: entries with a duration; @c durationSum / @c durationMax over them.
     * - @c errors: Error and Fatal; @c warnings: Warning.
     */
    struct Stats {
        std::size_t rows = 0;
        std::size_t blocks = 0;
        std::size_t cells = 0;
        std::size_t firstRow = 0, lastRow = 0;
        ColumnMask columns = 0;
        std::optional<std::uint32_t> earliest, latest;
        std::int64_t span = 0;
        std::size_t durations = 0;
        double durationSum = 0.0, durationMax = 0.0;
        std::size_t errors = 0, warnings = 0;
    };
    /**
     * @brief Computes the Stats.
     * @param view    The view (only visible rows count).
     * @param visible Visible columns.
     * @param cells   Cell instead of row selection.
     */
    Stats stats(const LogView& view, std::span<const Column> visible, bool cells) const;

    /**
     * @brief The selection as tab-separated text (one line per entry, CRLF), in table order.
     *
     * @param view    The view; its order is the order of the lines.
     * @param columns Visible columns in display order. Row selection: all of
     *                them. Cell selection: the columns in which any cell is
     *                selected; unselected cells stay empty, so the block is
     *                rectangular and pastes cleanly into a spreadsheet.
     * @param cells   Cell instead of row selection.
     * @param header  Write the column titles as first line.
     * @param format  Format for the column titles.
     */
    std::string toTsv(const LogView& view, std::span<const Column> columns, bool cells, bool header,
                      LogFormat format) const;

private:
    /// Sets the mask of an entry and keeps #count_ up to date.
    void set(std::uint32_t entry, ColumnMask m);
    /// Mask of an entry in the base (the state before the current range).
    ColumnMask baseMask(std::uint32_t entry) const { return entry < base_.size() ? base_[entry] : 0; }
    /// Rows of the current range in the (possibly grown) view.
    std::optional<std::pair<std::size_t, std::size_t>> rangeRows(const LogView& view) const;

    std::vector<ColumnMask> masks_;   ///< Indexed by entry; grows on demand.
    std::size_t count_ = 0;           ///< Entries with a non-zero mask, kept so empty() is O(1).
    std::vector<ColumnMask> base_;
    std::optional<std::uint32_t> anchor_, rangeEnd_;   ///< Entries; empty rangeEnd_ = no range.
    ColumnMask rangeMask_ = 0;
    Column anchorColumn_ = Column::Line;
    bool remove_ = false;
};

/**
 * @brief A field for tab-separated text.
 *
 * Quoted if it contains a tab, a line break or '"', with '"' doubled: that
 * is how Excel and LibreOffice read it when pasting, so a multi-line message
 * stays in one cell.
 */
std::string tsvField(std::string_view s);

} // namespace lv
