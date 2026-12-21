/**
 * @file RecentFiles.h
 * @brief Recently opened logs (MRU list).
 *
 * An entry is a log as it was opened: one file or several merged ones, so
 * reopening a merged log from the history merges the same files again.
 * Newest first, without duplicates; two entries with the same set of files
 * (in any order) are the same entry.
 *
 * Persisted as text (one entry per line, files separated by '|', UTF-8): '|'
 * cannot occur in a Windows path, and the same syntax is used for
 * @c --log "a.log|b.log" on the command line. The core stays free of the
 * registry; the UI stores the text there.
 *
 * Every entry can carry the filter the log had when it was last open (as
 * opaque text, see lv::serializeFilterState()), so reopening a log from the
 * history brings its filters back. The filters are persisted in a text of
 * their own (serializeFilters()) rather than appended to the file lines:
 * older builds read the file list and would take an appended filter for part
 * of a path. Filters are matched to entries by their files, not by position,
 * so the two texts cannot get out of step.
 */

#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace lv {

/// @brief The list of recently opened logs.
class RecentFiles {
public:
    /// @brief One log: the files it consists of.
    using Entry = std::vector<std::filesystem::path>;

    /// @param maxEntries Length of the list (at least 1).
    explicit RecentFiles(std::size_t maxEntries = 15) : max_(maxEntries ? maxEntries : 1) {}

    /**
     * @brief A log was opened: moves it to the front or inserts it there.
     *
     * Paths are made absolute, so the same file opened from different working
     * directories is one entry. The list is cut to maxEntries().
     */
    void touch(const Entry& files);
    /**
     * @brief As touch(files), and remembers @p filter for the entry.
     *
     * Used when a log changes its files (merged, split): the new file set is
     * a new entry, and it should keep the filter the log has.
     */
    void touch(const Entry& files, std::string filter);
    /// @brief Removes entry @p index; @c false if there is none.
    bool remove(std::size_t index);
    /**
     * @brief Removes entries for which @p exists is @c true for none of their files.
     *
     * The check is passed in so the core does not touch the file system here
     * and the tests can fake it.
     * @return Number of removed entries.
     */
    std::size_t prune(const std::function<bool(const std::filesystem::path&)>& exists);
    /// @brief Empties the list.
    void clear() {
        entries_.clear();
        filters_.clear();
    }

    /// @brief Remembered filter of entry @p i (empty: none).
    const std::string& filter(std::size_t i) const { return filters_[i]; }
    /// @brief Remembered filter of the entry with these files, or @c nullptr if there is no such entry.
    const std::string* filterOf(const Entry& files) const;
    /**
     * @brief Remembers @p filter for the entry with these files.
     * @return @c true if the entry exists and its filter changed (worth saving).
     */
    bool setFilter(const Entry& files, std::string filter);

    const std::vector<Entry>& entries() const { return entries_; }          ///< All entries, newest first.
    std::size_t size() const { return entries_.size(); }                    ///< Number of entries.
    bool empty() const { return entries_.empty(); }                         ///< No entries?
    const Entry& operator[](std::size_t i) const { return entries_[i]; }    ///< Entry @p i.
    std::size_t maxEntries() const { return max_; }                         ///< Maximum length.

    /// @brief The list as text, see the file description.
    std::string serialize() const;
    /// @brief Replaces the content from serialize() text; invalid lines and duplicates are ignored.
    void deserialize(std::string_view text);
    /// @brief The remembered filters as text: "file|file<TAB>filter" per line, only entries that have one.
    std::string serializeFilters() const;
    /// @brief Applies serializeFilters() text to the current entries; lines for unknown entries are ignored.
    void deserializeFilters(std::string_view text);

    /// @brief Display text: "a.log" or "a.log + b.log" (UTF-8), see titleOf().
    static std::string label(const Entry& e);

private:
    std::size_t max_;
    std::vector<Entry> entries_;
    std::vector<std::string> filters_;   ///< Parallel to #entries_.
};

/// @brief Same set of files (order does not matter, see sameFile())?
bool sameEntry(const RecentFiles::Entry& a, const RecentFiles::Entry& b);

} // namespace lv
