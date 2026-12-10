/**
 * @file TextSearch.h
 * @brief The search of the search bar: match case, whole word, regular expression.
 *
 * Kept apart from the filter on purpose. A filter (search field of the
 * filter bar, column popups, sidebar rules) decides which rows the table
 * shows and is part of what the user saves, copies and pastes; the search
 * only marks and walks through the rows that contain a text, as in ClipWatch
 * or an editor. Only when the user switches "show only matches" on does the
 * search hide rows too (LogView::setRowSearch()), and that ends when the
 * search bar closes.
 *
 * Unlike the filter, the search can match case and whole words, so it cannot
 * always work on LogEntry::search, which is lower case:
 * - ignoring case, it searches LogEntry::search directly (as fast as the filter);
 * - matching case, it first checks LogEntry::search for the lower-case
 *   pattern (cheap, rules out almost every row) and only then builds the
 *   text of the row in its original case.
 */

#pragma once

#include "LogEntry.h"

#include <memory>
#include <regex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lv {

class LogModel;

/// @brief Options of the search bar (the toggles Aa, W, .*).
struct SearchOptions {
    bool matchCase = false;   ///< Aa: upper and lower case differ.
    bool wholeWord = false;   ///< W: the match is not part of a longer word.
    bool regex = false;       ///< .*: the text is an ECMAScript regular expression.
    friend bool operator==(const SearchOptions&, const SearchOptions&) = default;
};

/// @brief A compiled search; immutable, so views and the UI can share it.
class TextSearch {
public:
    /**
     * @brief Compiles a search.
     * @return @c nullptr for an empty text or an invalid regular expression
     *         (then @p error says why).
     */
    static std::shared_ptr<const TextSearch> make(std::string text, SearchOptions options, std::string& error);

    const std::string& text() const { return text_; }       ///< The search text (UTF-8).
    const SearchOptions& options() const { return options_; } ///< The options.

    /// @brief Does the row of @p e contain a match (the same columns as the filter, see LogEntry::search)?
    bool matches(const LogEntry& e, const LogModel& model) const;
    /// @brief Does @p text (UTF-8, original case) contain a match?
    bool contains(std::string_view text) const;
    /**
     * @brief The matches in @p text (UTF-8, original case), as byte ranges [first, second).
     *
     * For marking the matches in a cell; at most @p max of them.
     */
    std::vector<std::pair<std::size_t, std::size_t>> find(std::string_view text, std::size_t max = 256) const;

    /**
     * @brief The text of a row in its original case, as LogEntry::search is in lower case.
     *
     * Line, the visible fields, the file tag and the EfConnector fields,
     * separated by tabs so a match cannot span two of them.
     */
    static std::string rowText(const LogEntry& e, std::string_view tag);

private:
    TextSearch() = default;
    /// The first match in @p t from @p from, or npos; @p end receives its end.
    std::size_t findFrom(std::string_view t, std::size_t from, std::size_t& end, bool lowered) const;
    /// Is [@p b, @p e) in @p t a whole word?
    static bool wordBounded(std::string_view t, std::size_t b, std::size_t e);

    std::string text_;
    std::string lower_;        ///< Lower-case text, for the search ignoring case and the quick check.
    SearchOptions options_;
    std::regex rx_;            ///< Regular expression search only.
};

} // namespace lv
