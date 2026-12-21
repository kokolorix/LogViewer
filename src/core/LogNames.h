/**
 * @file LogNames.h
 * @brief Names of log files: the filter of the open logs, listing a folder, natural order.
 *
 * Applications that log per process leave one file per process id in a
 * folder ("infraDATA.exe-Debug(26212)1.log"), easily a hundred of them. What
 * the sidebar needs to cope with that works on file names only, so it is here
 * without UI and tested in core_tests.
 */

#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace lv {

/**
 * @brief The filter field above the open logs: which names to show.
 *
 * Ignores case. Words separated by spaces must all occur in the name, '|'
 * separates alternatives: "infra 262|113" is (infra and 262) or 113. No
 * regular expressions: names are full of '.', '(' and ')', which would have to
 * be escaped to find a process id as it is written in the name.
 */
class NameFilter {
public:
    NameFilter() = default;
    /// @param text As typed (UTF-8); blank text and empty alternatives ("262|") match nothing by themselves.
    explicit NameFilter(std::string_view text);

    /// @brief No filter: everything matches.
    bool empty() const { return alternatives_.empty(); }
    /// @brief Does the name (UTF-8) match?
    bool matches(std::string_view name) const;
    /// @brief Does the name of one of the files match (a merged log is found by each of its files)?
    bool matches(const std::vector<std::filesystem::path>& files) const;

private:
    std::vector<std::vector<std::string>> alternatives_;   ///< Lower-case words; one alternative must match completely.
};

/**
 * @brief Order of file names as in Explorer: ignoring case, digits by their value ("(8120)" before "(11316)").
 * @return @c true if @p a comes before @p b.
 */
bool naturalLess(std::string_view a, std::string_view b);

/**
 * @brief The log files directly in @p folder (not in subfolders), in naturalLess() order.
 *
 * All *.log files; only if there are none, *.txt, *.csv and *.tsv, so that
 * a readme.txt or an exported table beside the logs is not opened as a log.
 * An unreadable folder gives an empty list.
 */
std::vector<std::filesystem::path> logFilesIn(const std::filesystem::path& folder);

} // namespace lv
