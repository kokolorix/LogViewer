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
    void clear() { entries_.clear(); }

    const std::vector<Entry>& entries() const { return entries_; }          ///< All entries, newest first.
    std::size_t size() const { return entries_.size(); }                    ///< Number of entries.
    bool empty() const { return entries_.empty(); }                         ///< No entries?
    const Entry& operator[](std::size_t i) const { return entries_[i]; }    ///< Entry @p i.
    std::size_t maxEntries() const { return max_; }                         ///< Maximum length.

    /// @brief The list as text, see the file description.
    std::string serialize() const;
    /// @brief Replaces the content from serialize() text; invalid lines and duplicates are ignored.
    void deserialize(std::string_view text);

    /// @brief Display text: "a.log" or "a.log + b.log" (UTF-8).
    static std::string label(const Entry& e);

private:
    std::size_t max_;
    std::vector<Entry> entries_;
};

/// @brief Same set of files (order does not matter, see sameFile())?
bool sameEntry(const RecentFiles::Entry& a, const RecentFiles::Entry& b);

} // namespace lv
