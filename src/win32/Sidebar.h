/**
 * @file Sidebar.h
 * @brief Sidebar on the left: tree of the open logs, their filters and the history.
 *
 * Below each log its active filters (quick filters from search field and
 * column popups, and the filter rules, AND/OR groups nested). Checkboxes
 * switch filters on and off. At the end the section "Recent" with the
 * recently opened logs (open ones are marked).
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
#include "core/RecentFiles.h"

#include <optional>
#include <set>
#include <unordered_map>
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
    enum class Kind { Doc, Quick, Rule, RecentHeader, Recent };
    Kind kind = Kind::Doc;
    unsigned doc = 0;               ///< Document id (Doc, Quick, Rule).
    lv::QuickPart quick{};          ///< Kind::Quick.
    lv::FilterPath path;            ///< Kind::Rule.
    std::size_t recent = 0;         ///< Kind::Recent: index in RecentFiles.
    bool enabled = true;            ///< For painting (disabled filters grey).
    bool group = false;             ///< For painting (groups in the accent colour).

    /// @brief Same node, ignoring the painting state?
    bool sameNode(const SidebarRef& o) const {
        return kind == o.kind && doc == o.doc && (kind != Kind::Quick || quick == o.quick) &&
               (kind != Kind::Rule || path == o.path) && (kind != Kind::Recent || recent == o.recent);
    }
};

/// @brief The sidebar tree, see the file description.
class Sidebar {
public:
    /// @brief Creates the TreeView.
    HWND create(HWND parent, int id, HFONT font);
    /// @brief The TreeView window.
    HWND hwnd() const { return tree_; }
    /// @brief Sets the font (DPI change).
    void setFont(HFONT font);
    /// @brief History for the section "Recent"; @p missing[i]: file(s) of entry i not found (grey).
    void setRecent(const lv::RecentFiles* recent, std::vector<char> missing);

    /**
     * @brief Rebuilds completely (logs opened/closed, filters changed).
     *
     * Selection and collapsed logs are kept; @p prefer is selected if it exists.
     */
    void rebuild(const lv::Workspace& ws, const std::optional<SidebarRef>& prefer = std::nullopt);
    /// @brief Updates only the label (counters) and the highlight of the active log; cheap enough for every batch.
    void updateDoc(const lv::LogDocument& d, bool active);
    /// @brief Selects the item of a log.
    void selectDoc(unsigned id);

    std::optional<SidebarRef> refOf(HTREEITEM item) const;   ///< What an item stands for.
    std::optional<SidebarRef> selected() const;              ///< What the selected item stands for.
    HTREEITEM itemAt(POINT screen) const;                    ///< Item under a screen point.
    bool onStateIcon(POINT screen) const;                    ///< Is the point on a checkbox?
    /// @brief Inside rebuild()? Notifications fired by the rebuild itself must be ignored.
    bool building() const { return building_; }

    /// @brief TVN_ITEMEXPANDED: remembers collapsed logs (they stay collapsed on rebuild).
    void onExpanded(const NMTREEVIEWW& nm);
    /// @brief NM_CUSTOMDRAW: disabled filters grey, groups in the accent colour.
    LRESULT customDraw(NMTVCUSTOMDRAW& cd) const;

private:
    HTREEITEM insert(HTREEITEM parent, const std::wstring& text, SidebarRef ref, int checkState, bool bold);
    void insertRules(HTREEITEM parent, unsigned doc, const std::vector<lv::FilterNode>& nodes, lv::FilterPath& path);
    std::wstring docLabel(const lv::LogDocument& d) const;
    static std::wstring folderOf(const std::filesystem::path& file);

    HWND tree_ = nullptr;
    std::vector<SidebarRef> refs_;                       ///< lParam -> node.
    std::unordered_map<unsigned, HTREEITEM> docItems_;
    std::set<unsigned> collapsed_;
    const lv::RecentFiles* recent_ = nullptr;
    std::vector<char> recentMissing_;
    bool recentCollapsed_ = false;
    std::set<std::string> dupTitles_;   ///< Titles shared by several open logs (shown with their folder).
    bool building_ = false;
};

} // namespace lvw
