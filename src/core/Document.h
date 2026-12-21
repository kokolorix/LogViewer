/**
 * @file Document.h
 * @brief Open logs: LogDocument (one log with its own state) and Workspace (all of them).
 *
 * Every open log keeps its own model, filtered and sorted view, pause state,
 * selection and scroll position. Switching between logs in the sidebar is
 * therefore instant and loses nothing, and logs in the background keep
 * tailing.
 *
 * Independent of the UI, so the tab logic (which log becomes active after a
 * close, Ctrl+Tab) is tested in core_tests. The UI derives from LogDocument
 * to attach what is platform specific, e.g. its Watcher thread.
 */

#pragma once

#include "LogView.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lv {

/**
 * @brief Display text for the files of a log: "a.log", "a.log + b.log" (UTF-8).
 *
 * From five files on only the first by name: "a.log + 97 more". Selecting all
 * logs of a folder would otherwise give a title of several thousand characters.
 */
std::string titleOf(const std::vector<std::filesystem::path>& files);

/**
 * @brief Where the table stood: entry indices instead of rows.
 *
 * Rows change with every sort, filter and tailed entry; entry indices do not
 * (LogModel only appends). Remembering entries lets the position survive
 * re-sorting, filtering and switching between logs.
 *
 * - @c selected: entry with the caret; @c top: entry in the top visible row.
 * - @c atTop / @c atBottom: the table was scrolled to the very top or bottom.
 *   When sorted by time or line, that edge is where new entries appear (top for
 *   newest first, bottom for oldest first), and the table keeps following
 *   them instead of staying at the old top entry.
 */
struct ViewAnchor {
    std::optional<std::uint32_t> selected, top;
    bool atTop = true, atBottom = false;
};

/**
 * @brief One open log (one file or several merged ones) with its own state.
 *
 * New entries are collected and reach the view only with flush(). That is
 * what Pause needs (the table stays frozen while entries keep being read),
 * and it lets the UI throttle view updates while a large file is loading
 * instead of re-merging after every block.
 */
class LogDocument {
public:
    /**
     * @param files  Files of the log; made absolute, duplicates ignored.
     * @param forced Encoding override for all files.
     * @param filter Initial filter (e.g. taken over from the previous log).
     * @param sort   Initial sort order; none: defaultSort() for the number of files.
     */
    LogDocument(std::vector<std::filesystem::path> files, std::optional<Encoding> forced = {},
                FilterState filter = FilterState{}, std::optional<SortState> sort = {});
    /// Virtual: the UI derives from it and the Workspace owns the derived objects.
    virtual ~LogDocument() = default;
    LogDocument(const LogDocument&) = delete;
    LogDocument& operator=(const LogDocument&) = delete;

    /// @brief Unique id for the lifetime of the process; addresses the log in messages and the sidebar.
    unsigned id() const { return id_; }
    const std::vector<std::filesystem::path>& files() const { return files_; }  ///< The files, absolute.
    std::optional<Encoding> forcedEncoding() const { return forced_; }           ///< Encoding override, if any.
    /// @brief "a.log", "a.log + b.log" or "a.log + 97 more" (UTF-8), see titleOf().
    std::string title() const { return titleOf(files_); }

    /**
     * @brief Adds files (duplicates are ignored).
     *
     * Call reset() afterwards: a merged log is sorted over all files, so the
     * model is rebuilt rather than patched.
     * @return @c true if something changed.
     */
    bool addFiles(const std::vector<std::filesystem::path>& files);
    /**
     * @brief Removes a file (splitting a merged log in the sidebar).
     *
     * Call reset() afterwards, as after addFiles(): the source indices of the
     * remaining files change. The last file cannot be removed; close the log instead.
     * @return @c true if the file was removed.
     */
    bool removeFile(const std::filesystem::path& file);
    /// @brief Is @p file one of the files (see sameFile())?
    bool contains(const std::filesystem::path& file) const;

    /**
     * @brief Creates model and view anew (reload, files added).
     *
     * Filter and sort order are kept, because they are what the user set up;
     * only a default sort order follows the number of files (by line for one
     * file, by time for merged ones, see defaultSort()). Selection and position are reset, because the entries they refer to are gone.
     * A cleared view (clearView()) shows everything again: reloading reads the
     * file from the start, and that is what the user asked for.
     */
    void reset();

    LogModel& model() { return *model_; }                 ///< The model.
    const LogModel& model() const { return *model_; }     ///< The model.
    LogView& view() { return *view_; }                    ///< The view.
    const LogView& view() const { return *view_; }        ///< The view.

    /**
     * @brief Applies a batch from the reader.
     *
     * New entries reach the view only with flush() (pause, throttling while
     * loading). On ApplyResult::invalidated the view is rebuilt right away,
     * even when paused, and the remembered anchor is dropped: the view's
     * entry indices would otherwise point at removed entries. The boundary
     * of clearView() is moved down by the number of removed entries below it,
     * so a rotated file shows its new content while the other files of a
     * merged log stay cleared.
     */
    LogModel::ApplyResult apply(std::uint16_t source, SourceReader::Batch&& batch);
    /// @brief Changes waiting for flush()?
    bool hasPending() const { return pendingFirst_.has_value() || dirty_; }
    /// @brief Number of new entries waiting for flush() (shown while paused).
    std::size_t pendingCount() const { return pendingFirst_ ? model_->size() - *pendingFirst_ : 0; }
    /// @brief Brings pending changes into the view (incrementally if possible).
    void flush();

    /**
     * @brief Sets the filter.
     *
     * @return @c false for an invalid regex; the message is also kept in regexError().
     */
    bool setFilter(FilterState f);
    /**
     * @brief "Show only matches" of the search bar, see LogView::setRowSearch().
     *
     * Kept across reset() like the filter.
     */
    void setRowSearch(std::shared_ptr<const TextSearch> search);
    /// @brief See LogView::setSuspended(); kept across reset(), not saved with the filter.
    void setSuspended(std::optional<LogView::Suspended> s);
    /// @brief Message of the last invalid regex, empty if the filter is valid.
    const std::string& regexError() const { return regexError_; }

    /**
     * @brief Clears the view: hides every entry read so far, the file stays as it is.
     *
     * Meant for following one operation in a live log: clear, trigger the
     * operation, and only its entries are shown. Entries waiting for flush()
     * (pause, throttling) are cleared too, because they were read before the
     * click even if they were not on screen yet. Filter and sort order are
     * untouched; the anchor is dropped, its entries are gone from the view.
     *
     * Entries replaced in place later (EfConnector: the response to a call
     * that was still running) stay hidden: the call started before clearing.
     */
    void clearView();
    /// @brief Undoes clearView(): shows all entries again.
    void showAll();
    /// @brief Has the view been cleared (are entries hidden by clearView())?
    bool cleared() const { return view_->firstEntry() > 0; }
    /// @brief Number of entries hidden by clearView() (independent of the filter).
    std::size_t clearedCount() const { return view_->firstEntry(); }

    bool paused = false;            ///< Pause: collect new entries, do not flush().
    ViewAnchor anchor;              ///< Remembered position while the log is not active.

private:
    static unsigned nextId_;
    unsigned id_;
    std::vector<std::filesystem::path> files_;
    std::optional<Encoding> forced_;
    std::unique_ptr<LogModel> model_;
    std::unique_ptr<LogView> view_;
    std::optional<std::size_t> pendingFirst_;   ///< First entry not yet in the view.
    bool dirty_ = false;            ///< Entries replaced (ApplyResult::updated) -> rebuild on flush().
    std::string regexError_;
};

/**
 * @brief The open logs of the sidebar and which one is active.
 *
 * Owns the documents; ids rather than pointers or indices are used to
 * address them, because indices shift when a log is closed.
 */
class Workspace {
public:
    /// @brief Adds a log; it becomes active if @p activate or if it is the first.
    LogDocument& add(std::unique_ptr<LogDocument> doc, bool activate = true);
    /**
     * @brief Closes the log; afterwards its neighbour becomes active (as with tabs).
     * @return @c false if the id is unknown.
     */
    bool close(unsigned id);

    std::size_t size() const { return docs_.size(); }                    ///< Number of open logs.
    bool empty() const { return docs_.empty(); }                         ///< No log open?
    LogDocument& at(std::size_t i) { return *docs_[i]; }                 ///< Log at sidebar position @p i.
    const LogDocument& at(std::size_t i) const { return *docs_[i]; }     ///< Log at sidebar position @p i.
    LogDocument* find(unsigned id);                                      ///< Log with this id, or @c nullptr.
    std::optional<std::size_t> indexOf(unsigned id) const;               ///< Sidebar position of a log.
    /// @brief Log that consists of exactly this one file (opening it again switches there instead of opening it twice).
    LogDocument* findSingleFile(const std::filesystem::path& file);

    LogDocument* active() { return activeIndex_ ? docs_[*activeIndex_].get() : nullptr; }              ///< Active log, or @c nullptr.
    const LogDocument* active() const { return activeIndex_ ? docs_[*activeIndex_].get() : nullptr; }  ///< Active log, or @c nullptr.
    /**
     * @brief Moves a log to sidebar position @p index (drag and drop); the active log stays active.
     *
     * @p index is the position in the list as it is before the move, i.e. the
     * log is inserted in front of the log that is at @p index now; size()
     * moves it to the end.
     * @return @c false if the id is unknown.
     */
    bool move(unsigned id, std::size_t index);
    /**
     * @brief Sorts the logs by title in naturalLess() order; equal titles keep their order, the active log stays active.
     * @return @c true if the order changed.
     */
    bool sortByTitle(bool descending);
    /// @brief Makes a log active; @c false if the id is unknown.
    bool activate(unsigned id);
    /// @brief Ctrl+Tab / Ctrl+Shift+Tab: moves the active log by @p delta, cyclically.
    void activateNext(int delta);

private:
    std::vector<std::unique_ptr<LogDocument>> docs_;
    std::optional<std::size_t> activeIndex_;
};

/**
 * @brief Do two paths name the same file?
 *
 * Uses @c std::filesystem::equivalent, so different spellings, case and
 * links match; for files that do not exist (yet) the normalised absolute
 * paths are compared. Two different names in the same folder count as
 * different files without asking the file system (a link beside its target
 * is a log of its own): with many open logs that comparison is the usual one.
 */
bool sameFile(const std::filesystem::path& a, const std::filesystem::path& b);

} // namespace lv
