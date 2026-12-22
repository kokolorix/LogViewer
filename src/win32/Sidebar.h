/**
 * @file Sidebar.h
 * @brief Sidebar on the left: tree of the open logs, their filters and the history.
 *
 * Below each log the files it merges (only if more than one) and its
 * active filters (quick filters from search field and column popups, and the
 * filter rules, AND/OR groups nested). Checkboxes switch filters on and off.
 * At the end the section "Recent" with the recently opened logs (open ones
 * are marked), each with the filters it had when it was last open.
 *
 * Drag and drop (carried out by the main window) works on these nodes:
 * filters are moved or copied between and within logs, logs and files are
 * merged and split. The sidebar only provides hit testing with drop zones and
 * the drop feedback (insert mark, highlighted target).
 *
 * The class only wraps the TreeView (building it, mapping item -> node).
 * Notifications go to the main window, which carries out the actions: they
 * change documents and filters, which the main window owns.
 *
 * The tree is rebuilt completely on every change instead of patched: it has
 * a few dozen nodes, and rebuilding avoids keeping a second structure in
 * sync with the filter trees.
 */

#pragma once

#include "Theme.h"
#include "Util.h"
#include "core/Document.h"
#include "core/LogNames.h"
#include "core/RecentFiles.h"

#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lvw {

/**
 * @brief What a tree item stands for.
 *
 * Kept by value (document id, quick part, rule path) rather than as
 * pointers: it must stay meaningful across rebuilds of the tree and edits of
 * the filters.
 */
struct SidebarRef {
    /// Kind of item.
    enum class Kind {
        Doc,           ///< An open log.
        Quick,         ///< A quick filter of an open log.
        Rule,          ///< A filter rule of an open log.
        RecentHeader,  ///< The section "Recent" (also its placeholder line).
        Recent,        ///< An entry of the history.
        File,          ///< One file of a merged log.
        RecentFilter,  ///< A remembered filter of a history entry (read only; #path empty: quick part #quick).
    };
    Kind kind = Kind::Doc;
    unsigned doc = 0;               ///< Document id (Doc, Quick, Rule, File).
    lv::QuickPart quick{};          ///< Kind::Quick, Kind::RecentFilter.
    lv::FilterPath path;            ///< Kind::Rule, Kind::RecentFilter.
    std::size_t recent = 0;         ///< Kind::Recent, Kind::RecentFilter: index in RecentFiles.
    std::size_t file = 0;           ///< Kind::File: index in LogDocument::files().
    bool enabled = true;            ///< For painting (disabled filters grey).
    bool group = false;             ///< For painting (groups in the accent colour).
    int color = -1;                 ///< For painting: source colour index of a Kind::File (as the source chips).

    /// @brief Same node, ignoring the painting state?
    bool sameNode(const SidebarRef& o) const {
        if (kind != o.kind || doc != o.doc) return false;
        switch (kind) {
        case Kind::Quick: return quick == o.quick;
        case Kind::Rule: return path == o.path;
        case Kind::Recent: return recent == o.recent;
        case Kind::File: return file == o.file;
        case Kind::RecentFilter: return recent == o.recent && path == o.path && (!path.empty() || quick == o.quick);
        default: return true;
        }
    }
};

/// @brief The sidebar tree, see the file description.
class Sidebar {
public:
    /// @brief Item under a point during a drag and where on it (drop zones).
    struct DropHit {
        HTREEITEM item = nullptr;   ///< @c nullptr: empty area below the items.
        double frac = 0;            ///< Vertical position within the row, 0 = top edge, 1 = bottom edge.
        bool hasChildren = false;   ///< Item has visible children (expanded): "after" would look like "first child".
    };
    /// @brief Drop feedback: what the drop would do, drawn the Windows way.
    enum class Feedback { None, Into, Before, After };

    /// @brief Creates the TreeView.
    HWND create(HWND parent, int id, HFONT font);
    /// @brief The TreeView window.
    HWND hwnd() const { return tree_; }
    /// @brief Sets the font (DPI change).
    void setFont(HFONT font);
    /// Touch mode: big check boxes and taller rows. Call again after a theme or DPI change (colours, size).
    void setTouch(bool on);
    /// @brief Colours, scroll bars and tooltips of the current theme.
    void applyTheme();
    /// @brief History for the section "Recent"; @p missing[i]: file(s) of entry i not found (grey).
    void setRecent(const lv::RecentFiles* recent, std::vector<char> missing);

    /// @brief Filter of the open logs (field in the caption); takes effect with the next rebuild().
    void setNameFilter(lv::NameFilter f) { nameFilter_ = std::move(f); }
    bool filtered() const { return !nameFilter_.empty(); }   ///< Is there a filter?
    /// @brief Does the filter show this log? Hidden logs stay open, they only have no item.
    bool shows(const lv::LogDocument& d) const { return nameFilter_.matches(d.files()); }

    /**
     * @brief Rebuilds completely (logs opened/closed, filters changed).
     *
     * Selection and collapsed logs are kept; @p prefer is selected if it exists.
     */
    void rebuild(const lv::Workspace& ws, const std::optional<SidebarRef>& prefer = std::nullopt);
    /// @brief Updates only the label (counters); cheap enough for every batch.
    void updateDoc(const lv::LogDocument& d);
    /// @brief Selects the item of a log.
    void selectDoc(unsigned id);
    /**
     * @brief Marks the logs of a temporary combined view as selected (Ctrl+click, Shift+click).
     *
     * The TreeView knows only one selected item (the caret); the others are
     * drawn selected by setting TVIS_SELECTED on them. The caret itself is not
     * marked if it is not in the list. Kept across rebuild().
     * An empty list ends the marking.
     */
    void setMulti(std::vector<unsigned> ids);
    /// @brief Logs marked by setMulti(), in the order given there.
    const std::vector<unsigned>& multi() const { return multi_; }

    /// @brief A file of an open log: document id and index in LogDocument::files().
    using FileKey = std::pair<unsigned, std::size_t>;
    /**
     * @brief Logs and files (of merged logs) shown bold: where the rows selected in the table come from.
     *
     * Only items whose state differs are touched, so it can be called on every
     * change of the selection. Kept across rebuild().
     */
    void setBold(std::set<unsigned> docs, std::set<FileKey> files);
    /// @brief Scrolls to the first bold log, unless one is in view already.
    void showBold();

    std::optional<SidebarRef> refOf(HTREEITEM item) const;   ///< What an item stands for.
    std::optional<SidebarRef> selected() const;              ///< What the selected item stands for.
    HTREEITEM itemAt(POINT screen) const;                    ///< Item under a screen point.
    HTREEITEM itemOf(const SidebarRef& ref) const;           ///< Item of a node (SidebarRef::sameNode), or nullptr.
    /// @brief Screen rectangle of the label of @p ref (anchor for the value popup); false if not in the tree.
    bool labelRect(const SidebarRef& ref, RECT& screen) const;
    bool onStateIcon(POINT screen) const;                    ///< Is the point on a checkbox?
    /// @brief Inside rebuild()? Notifications fired by the rebuild itself must be ignored.
    bool building() const { return building_; }

    /// @name Drag and drop
    ///@{
    /// @brief Hit test for a drop at a screen point.
    DropHit dropHit(POINT screen) const;
    /**
     * @brief Shows the drop feedback: @c Into highlights @p item, @c Before / @c After draw an insert mark.
     *
     * Cheap when nothing changes, so it can be called on every DragOver.
     */
    void setDropFeedback(HTREEITEM item, Feedback f);
    /**
     * @brief Auto-scroll near the edges and auto-expand after hovering, as in Explorer.
     *
     * Called on every DragOver; @p screen is the cursor.
     */
    void dragHover(POINT screen);
    ///@}

    /// @brief TVN_ITEMEXPANDED: remembers collapsed logs (they stay collapsed on rebuild).
    void onExpanded(const NMTREEVIEWW& nm);
    /// @brief NM_CUSTOMDRAW: disabled filters grey, groups in the accent colour.
    LRESULT customDraw(NMTVCUSTOMDRAW& cd) const;

private:
    HTREEITEM insert(HTREEITEM parent, const std::wstring& text, SidebarRef ref, int checkState, bool bold);
    void insertRules(HTREEITEM parent, unsigned doc, const std::vector<lv::FilterNode>& nodes, lv::FilterPath& path);
    void insertRecentRules(HTREEITEM parent, std::size_t recent, const std::vector<lv::FilterNode>& nodes,
                           lv::FilterPath& path);
    static std::wstring entryKey(const lv::RecentFiles::Entry& e);
    /// Keeps the expanded state of logs and history entries across rebuilds.
    void rememberExpanded(HTREEITEM item, bool expanded);
    std::wstring docLabel(const lv::LogDocument& d) const;
    static std::wstring folderOf(const std::filesystem::path& file);

    void updateItemHeight();
    void applyBold();    ///< Sets TVIS_BOLD according to #boldDocs_ and #boldFiles_.
    void applyMulti();   ///< Sets TVIS_SELECTED on the logs of #multi_ (and clears it on the others).

    HWND tree_ = nullptr;
    HFONT font_ = nullptr;
    bool touch_ = false;
    HIMAGELIST touchChecks_ = nullptr;    ///< Our state images in touch mode.
    HIMAGELIST systemChecks_ = nullptr;   ///< The TreeView's own, restored when touch mode ends.
    std::vector<SidebarRef> refs_;                       ///< lParam -> node.
    std::unordered_map<unsigned, HTREEITEM> docItems_;
    std::map<FileKey, HTREEITEM> fileItems_;   ///< Files of merged logs.
    std::set<unsigned> boldDocs_;              ///< See setBold().
    std::set<FileKey> boldFiles_;              ///< See setBold().
    std::set<unsigned> collapsed_;
    std::vector<unsigned> multi_;   ///< See setMulti().
    lv::NameFilter nameFilter_;     ///< See setNameFilter().
    const lv::RecentFiles* recent_ = nullptr;
    std::vector<char> recentMissing_;
    bool recentCollapsed_ = false;
    std::set<std::wstring> expandedRecent_;   ///< History entries showing their filters (by files, see entryKey()).
    HTREEITEM dropItem_ = nullptr;            ///< Current drop feedback, see setDropFeedback().
    Feedback dropFeedback_ = Feedback::None;
    HTREEITEM hoverItem_ = nullptr;           ///< Auto-expand: item under the cursor since #hoverSince_.
    ULONGLONG hoverSince_ = 0;
    ULONGLONG lastScroll_ = 0;                ///< Auto-scroll: tick of the last step.
    std::set<std::string> dupTitles_;   ///< Titles shared by several open logs (shown with their folder).
    bool building_ = false;
};

} // namespace lvw
