/**
 * @file Sidebar.cpp
 * @brief Sidebar tree: building, labels, selection, custom draw.
 */

#include "Sidebar.h"

#include <uxtheme.h>

#include <algorithm>
#include <utility>

namespace lvw {

namespace {

/// State image indices of TVS_CHECKBOXES: 0 = none (logs, history), 1 = unchecked, 2 = checked.
constexpr int kNoCheck = 0, kUnchecked = 1, kChecked = 2;

} // namespace

HWND Sidebar::create(HWND parent, int id, HFONT font) {
    tree_ = CreateWindowExW(0, WC_TREEVIEWW, L"",
                            WS_CHILD | WS_TABSTOP | TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT |
                                TVS_SHOWSELALWAYS | TVS_FULLROWSELECT | TVS_INFOTIP | TVS_EDITLABELS,
                            0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                            GetModuleHandleW(nullptr), nullptr);
    if (!tree_) return nullptr;
    // TVS_EDITLABELS: only for text rules, started explicitly (MainWindow refuses every other TVN_BEGINLABELEDIT)
    // Set TVS_CHECKBOXES only after creation (otherwise the state image list is missing)
    SetWindowLongPtrW(tree_, GWL_STYLE, GetWindowLongPtrW(tree_, GWL_STYLE) | TVS_CHECKBOXES);
    // Explorer style: no lines, with arrows
    SetWindowLongPtrW(tree_, GWL_STYLE, GetWindowLongPtrW(tree_, GWL_STYLE) & ~TVS_HASLINES);
    SetWindowTheme(tree_, L"Explorer", nullptr);
    TreeView_SetExtendedStyle(tree_, TVS_EX_DOUBLEBUFFER, TVS_EX_DOUBLEBUFFER);
    setFont(font);
    return tree_;
}

void Sidebar::setFont(HFONT font) {
    font_ = font;
    SendMessageW(tree_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    updateItemHeight();
}

void Sidebar::updateItemHeight() {
    // Row height a bit airier than the default; in touch mode room for the big check boxes
    HDC dc = GetDC(tree_);
    auto old = SelectObject(dc, font_);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(tree_, dc);
    int h = tm.tmHeight + tm.tmHeight / 2;
    if (touch_) {
        int cx = 0, cy = 0;
        if (touchChecks_) ImageList_GetIconSize(touchChecks_, &cx, &cy);
        h = std::max(h, cy + MulDiv(10, static_cast<int>(dpiOf(tree_)), 96));
    }
    TreeView_SetItemHeight(tree_, h);
}

void Sidebar::setTouch(bool on) {
    if (!tree_) return;
    // Only our own list is ever destroyed here: the TreeView may replace its check boxes on a theme
    // change (applyTheme calls setTouch(true) again then), and the one it hands back is kept for later.
    HIMAGELIST prev = nullptr;
    if (on) {
        HIMAGELIST mine = theme::checkboxImages(MulDiv(26, static_cast<int>(dpiOf(tree_)), 96), true);
        prev = TreeView_SetImageList(tree_, mine, TVSIL_STATE);
        if (prev != touchChecks_) {
            systemChecks_ = prev;   // the TreeView's own (it may have dropped ours: not destroyed again)
            prev = nullptr;
        }
        touchChecks_ = mine;
    } else if (touch_) {
        prev = TreeView_SetImageList(tree_, systemChecks_, TVSIL_STATE);
        if (prev != touchChecks_) prev = nullptr;
        touchChecks_ = nullptr;
    }
    if (prev) ImageList_Destroy(prev);
    touch_ = on;
    updateItemHeight();
    InvalidateRect(tree_, nullptr, TRUE);
}

void Sidebar::applyTheme() { theme::applyTreeView(tree_); }

void Sidebar::setRecent(const lv::RecentFiles* recent, std::vector<char> missing) {
    recent_ = recent;
    recentMissing_ = std::move(missing);
}

std::wstring Sidebar::folderOf(const std::filesystem::path& file) {
    auto dir = file.parent_path().filename().wstring();
    return dir.empty() ? file.parent_path().wstring() : dir;
}

std::wstring Sidebar::docLabel(const lv::LogDocument& d) const {
    std::wstring t = widen(d.title());
    // Make logs with the same name from different folders distinguishable
    if (dupTitles_.count(d.title()) && !d.files().empty()) t += L"  \u2013 " + folderOf(d.files().front());
    if (t.empty()) t = L"(no file)";
    const auto shown = d.view().size(), total = d.model().size();
    t += L"   " + (shown == total ? std::to_wstring(total) : std::to_wstring(shown) + L" / " + std::to_wstring(total));
    if (d.paused) t += L"  ⏸";
    return t;
}

HTREEITEM Sidebar::insert(HTREEITEM parent, const std::wstring& text, SidebarRef ref, int checkState, bool bold) {
    TVINSERTSTRUCTW is{};
    is.hParent = parent;
    is.hInsertAfter = TVI_LAST;
    is.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_STATE;
    is.item.pszText = const_cast<wchar_t*>(text.c_str());
    is.item.lParam = static_cast<LPARAM>(refs_.size());
    is.item.stateMask = TVIS_STATEIMAGEMASK | TVIS_BOLD;
    is.item.state = INDEXTOSTATEIMAGEMASK(checkState) | (bold ? TVIS_BOLD : 0);
    refs_.push_back(std::move(ref));
    HTREEITEM h = TreeView_InsertItem(tree_, &is);
    // Some versions do not take over the state image on insert
    TreeView_SetItemState(tree_, h, INDEXTOSTATEIMAGEMASK(checkState), TVIS_STATEIMAGEMASK);
    return h;
}

void Sidebar::insertRules(HTREEITEM parent, unsigned doc, const std::vector<lv::FilterNode>& nodes,
                          lv::FilterPath& path) {
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto& n = nodes[i];
        path.push_back(i);
        SidebarRef ref;
        ref.kind = SidebarRef::Kind::Rule;
        ref.doc = doc;
        ref.path = path;
        ref.enabled = n.enabled;
        ref.group = n.isGroup();
        HTREEITEM h = insert(parent, widen(lv::describe(n)), ref, n.enabled ? kChecked : kUnchecked, n.isGroup());
        if (n.isGroup()) {
            insertRules(h, doc, n.children, path);
            TreeView_Expand(tree_, h, TVE_EXPAND);
        }
        path.pop_back();
    }
}

void Sidebar::insertRecentRules(HTREEITEM parent, std::size_t recent, const std::vector<lv::FilterNode>& nodes,
                                lv::FilterPath& path) {
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto& n = nodes[i];
        path.push_back(i);
        SidebarRef ref;
        ref.kind = SidebarRef::Kind::RecentFilter;
        ref.recent = recent;
        ref.path = path;
        ref.enabled = n.enabled;
        ref.group = n.isGroup();
        HTREEITEM h = insert(parent, widen(lv::describe(n)), ref, kNoCheck, false);
        if (n.isGroup()) {
            insertRecentRules(h, recent, n.children, path);
            TreeView_Expand(tree_, h, TVE_EXPAND);
        }
        path.pop_back();
    }
}

std::wstring Sidebar::entryKey(const lv::RecentFiles::Entry& e) {
    std::wstring k;
    for (const auto& f : e) k += f.wstring() + L'|';
    return k;
}

void Sidebar::rebuild(const lv::Workspace& ws, const std::optional<SidebarRef>& prefer) {
    std::optional<SidebarRef> keep = prefer ? prefer : selected();
    building_ = true;
    SendMessageW(tree_, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(tree_);
    refs_.clear();
    docItems_.clear();
    fileItems_.clear();

    const lv::LogDocument* active = ws.active();
    {
        std::set<std::string> seen;
        dupTitles_.clear();
        for (std::size_t i = 0; i < ws.size(); ++i)
            if (!seen.insert(ws.at(i).title()).second) dupTitles_.insert(ws.at(i).title());
    }
    HTREEITEM select = nullptr;
    HTREEITEM activeItem = nullptr;
    for (std::size_t i = 0; i < ws.size(); ++i) {
        const auto& d = ws.at(i);
        if (!shows(d)) continue;
        SidebarRef dref;
        dref.doc = d.id();
        HTREEITEM hd = insert(TVI_ROOT, docLabel(d), dref, kNoCheck, boldDocs_.count(d.id()) != 0);
        docItems_[d.id()] = hd;
        if (&d == active) activeItem = hd;
        if (keep && keep->sameNode(dref)) select = hd;

        // Files of a merged log: one node each, so they can be dragged out or into another log
        if (d.files().size() > 1) {
            for (std::size_t k = 0; k < d.files().size(); ++k) {
                SidebarRef fr;
                fr.kind = SidebarRef::Kind::File;
                fr.doc = d.id();
                fr.file = k;
                if (k < d.model().sourceCount()) fr.color = d.model().source(static_cast<std::uint16_t>(k)).colorIndex;
                std::wstring label = d.files()[k].filename().wstring();
                for (std::size_t o = 0; o < d.files().size(); ++o)
                    if (o != k && d.files()[o].filename() == d.files()[k].filename()) {
                        label += L"  \u2013 " + folderOf(d.files()[k]);
                        break;
                    }
                const FileKey key{d.id(), k};
                HTREEITEM h = insert(hd, label, fr, kNoCheck, boldFiles_.count(key) != 0);
                fileItems_[key] = h;
                if (keep && keep->sameNode(fr)) select = h;
            }
        }

        const auto& f = d.view().filter();
        for (auto part : lv::quickParts(f)) {
            SidebarRef q;
            q.kind = SidebarRef::Kind::Quick;
            q.doc = d.id();
            q.quick = part;
            std::wstring label = widen(lv::describe(lv::quickPartNode(f, part)));
            HTREEITEM h = insert(hd, label, q, kChecked, false);
            if (keep && keep->sameNode(q)) select = h;
        }
        lv::FilterPath path;
        insertRules(hd, d.id(), f.rules, path);
        if (!collapsed_.count(d.id())) TreeView_Expand(tree_, hd, TVE_EXPAND);
    }
    // Recently opened: always visible, open logs marked (click switches there)
    if (recent_) {
        SidebarRef h;
        h.kind = SidebarRef::Kind::RecentHeader;
        HTREEITEM header = insert(TVI_ROOT, L"Recent", h, kNoCheck, true);
        if (keep && keep->sameNode(h)) select = header;
        // distinguish entries with the same name by their folder
        std::set<std::string> seen, dup;
        for (const auto& e : recent_->entries())
            if (!seen.insert(lv::RecentFiles::label(e)).second) dup.insert(lv::RecentFiles::label(e));
        for (std::size_t i = 0; i < recent_->size(); ++i) {
            const auto& e = (*recent_)[i];
            bool open = false;
            for (std::size_t k = 0; k < ws.size() && !open; ++k) open = lv::sameEntry(ws.at(k).files(), e);
            SidebarRef r;
            r.kind = SidebarRef::Kind::Recent;
            r.recent = i;
            r.enabled = !(i < recentMissing_.size() && recentMissing_[i]);
            std::string name = lv::RecentFiles::label(e);
            std::wstring label = widen(name);
            if (dup.count(name)) label += L"  \u2013 " + folderOf(e.front());
            if (open) label += L"  (open)";
            else if (!r.enabled) label += L"  (not found)";
            HTREEITEM hi = insert(header, label, r, kNoCheck, false);
            if (keep && keep->sameNode(r)) select = hi;
            // The filters the log had when it was last open (collapsed unless the user expanded them).
            // Not for open logs: their live filters are shown above.
            if (auto st = open ? std::nullopt : lv::parseFilterState(recent_->filter(i)); st && !st->empty()) {
                for (auto part : lv::quickParts(*st)) {
                    SidebarRef q;
                    q.kind = SidebarRef::Kind::RecentFilter;
                    q.recent = i;
                    q.quick = part;
                    insert(hi, widen(lv::describe(lv::quickPartNode(*st, part))), q, kNoCheck, false);
                }
                lv::FilterPath path;
                insertRecentRules(hi, i, st->rules, path);
                if (expandedRecent_.count(entryKey(e))) TreeView_Expand(tree_, hi, TVE_EXPAND);
            }
        }
        if (recent_->empty()) {
            SidebarRef none;
            none.kind = SidebarRef::Kind::RecentHeader;
            none.enabled = false;
            insert(header, L"No recently opened logs yet", none, kNoCheck, false);
        }
        if (!recentCollapsed_) TreeView_Expand(tree_, header, TVE_EXPAND);
    }
    // find the remembered rule selection again (paths may have changed through the action)
    if (keep && !select && keep->kind == SidebarRef::Kind::Rule) {
        for (HTREEITEM h = TreeView_GetRoot(tree_); h; h = TreeView_GetNextSibling(tree_, h)) {
            auto hr = refOf(h);
            if (!hr || hr->kind != SidebarRef::Kind::Doc || hr->doc != keep->doc) continue;
            // select the deepest existing ancestor of the path
            select = h;
            HTREEITEM cur = TreeView_GetChild(tree_, h);
            for (std::size_t idx : keep->path) {
                // go to child idx (only rules count)
                std::size_t n = 0;
                HTREEITEM found = nullptr;
                for (HTREEITEM c = cur; c; c = TreeView_GetNextSibling(tree_, c)) {
                    auto r = refOf(c);
                    if (!r || r->kind != SidebarRef::Kind::Rule) continue;
                    if (n++ == idx) { found = c; break; }
                }
                if (!found) break;
                select = found;
                cur = TreeView_GetChild(tree_, found);
            }
            break;
        }
    }
    if (!select) select = activeItem;
    if (select) TreeView_SelectItem(tree_, select);
    applyMulti();
    // The items are new: old drop feedback handles are gone
    dropItem_ = hoverItem_ = nullptr;
    dropFeedback_ = Feedback::None;
    SendMessageW(tree_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(tree_, nullptr, TRUE);
    building_ = false;
}

void Sidebar::updateDoc(const lv::LogDocument& d) {
    auto it = docItems_.find(d.id());
    if (it == docItems_.end()) return;
    std::wstring text = docLabel(d);
    TVITEMW item{};
    item.mask = TVIF_TEXT;
    item.hItem = it->second;
    item.pszText = text.data();
    TreeView_SetItem(tree_, &item);
}

void Sidebar::selectDoc(unsigned id) {
    auto it = docItems_.find(id);
    if (it == docItems_.end()) return;
    // If the selection already is in this log, change nothing
    if (auto s = selected(); s && s->doc == id) return;
    building_ = true;
    TreeView_SelectItem(tree_, it->second);
    building_ = false;
}

void Sidebar::setBold(std::set<unsigned> docs, std::set<FileKey> files) {
    if (docs == boldDocs_ && files == boldFiles_) return;
    boldDocs_ = std::move(docs);
    boldFiles_ = std::move(files);
    applyBold();
}

void Sidebar::applyBold() {
    const bool wasBuilding = std::exchange(building_, true);
    const auto set = [&](HTREEITEM item, bool on) {
        if (((TreeView_GetItemState(tree_, item, TVIS_BOLD) & TVIS_BOLD) != 0) != on)
            TreeView_SetItemState(tree_, item, on ? TVIS_BOLD : 0, TVIS_BOLD);
    };
    for (const auto& [id, item] : docItems_) set(item, boldDocs_.count(id) != 0);
    for (const auto& [key, item] : fileItems_) set(item, boldFiles_.count(key) != 0);
    building_ = wasBuilding;
}

void Sidebar::showBold() {
    RECT client{};
    GetClientRect(tree_, &client);
    HTREEITEM first = nullptr;
    int firstTop = 0;
    for (unsigned id : boldDocs_) {
        const auto it = docItems_.find(id);
        RECT rc{};
        // Logs are root items: they have a rectangle even when scrolled out of view
        if (it == docItems_.end() || !TreeView_GetItemRect(tree_, it->second, &rc, FALSE)) continue;
        if (rc.top >= client.top && rc.bottom <= client.bottom) return;
        if (!first || rc.top < firstTop) {
            first = it->second;
            firstTop = rc.top;
        }
    }
    if (!first) return;
    TreeView_EnsureVisible(tree_, first);
    // The marks of setMulti() are not repainted when the focus leaves the tree: scrolling would mix both colours
    InvalidateRect(tree_, nullptr, FALSE);
}

void Sidebar::setMulti(std::vector<unsigned> ids) {
    if (ids == multi_) return;
    multi_ = std::move(ids);
    applyMulti();
}

void Sidebar::applyMulti() {
    HTREEITEM caret = TreeView_GetSelection(tree_);
    const bool wasBuilding = std::exchange(building_, true);
    for (const auto& [id, item] : docItems_) {
        const bool on = multi_.empty() ? item == caret : std::find(multi_.begin(), multi_.end(), id) != multi_.end();
        if (((TreeView_GetItemState(tree_, item, TVIS_SELECTED) & TVIS_SELECTED) != 0) != on)
            TreeView_SetItemState(tree_, item, on ? TVIS_SELECTED : 0, TVIS_SELECTED);
    }
    building_ = wasBuilding;
}

std::optional<SidebarRef> Sidebar::refOf(HTREEITEM item) const {
    if (!item) return std::nullopt;
    TVITEMW it{};
    it.mask = TVIF_PARAM;
    it.hItem = item;
    if (!TreeView_GetItem(tree_, &it)) return std::nullopt;
    auto i = static_cast<std::size_t>(it.lParam);
    if (i >= refs_.size()) return std::nullopt;
    return refs_[i];
}

std::optional<SidebarRef> Sidebar::selected() const { return refOf(TreeView_GetSelection(tree_)); }

HTREEITEM Sidebar::itemAt(POINT screen) const {
    TVHITTESTINFO hit{};
    hit.pt = screen;
    ScreenToClient(tree_, &hit.pt);
    return TreeView_HitTest(tree_, &hit);
}

HTREEITEM Sidebar::itemOf(const SidebarRef& ref) const {
    // Depth first over all items; the tree has a few dozen items, not thousands
    HTREEITEM h = TreeView_GetRoot(tree_);
    while (h) {
        if (auto r = refOf(h); r && r->sameNode(ref)) return h;
        HTREEITEM next = TreeView_GetChild(tree_, h);
        while (!next && h) {
            next = TreeView_GetNextSibling(tree_, h);
            if (!next) h = TreeView_GetParent(tree_, h);
        }
        h = next;
    }
    return nullptr;
}

bool Sidebar::labelRect(const SidebarRef& ref, RECT& screen) const {
    HTREEITEM h = itemOf(ref);
    if (!h) return false;
    TreeView_EnsureVisible(tree_, h);
    if (!TreeView_GetItemRect(tree_, h, &screen, TRUE)) return false;
    MapWindowPoints(tree_, nullptr, reinterpret_cast<POINT*>(&screen), 2);
    return true;
}

bool Sidebar::onStateIcon(POINT screen) const {
    TVHITTESTINFO hit{};
    hit.pt = screen;
    ScreenToClient(tree_, &hit.pt);
    TreeView_HitTest(tree_, &hit);
    return (hit.flags & TVHT_ONITEMSTATEICON) != 0;
}

void Sidebar::onExpanded(const NMTREEVIEWW& nm) {
    if (building_) return;
    rememberExpanded(nm.itemNew.hItem, (nm.action & TVE_COLLAPSE) == 0);
}

void Sidebar::rememberExpanded(HTREEITEM item, bool expanded) {
    auto r = refOf(item);
    if (!r) return;
    if (r->kind == SidebarRef::Kind::RecentHeader) {
        recentCollapsed_ = !expanded;
    } else if (r->kind == SidebarRef::Kind::Recent && recent_ && r->recent < recent_->size()) {
        auto key = entryKey((*recent_)[r->recent]);
        if (expanded) expandedRecent_.insert(key);
        else expandedRecent_.erase(key);
    } else if (r->kind == SidebarRef::Kind::Doc) {
        if (expanded) collapsed_.erase(r->doc);
        else collapsed_.insert(r->doc);
    }
}

Sidebar::DropHit Sidebar::dropHit(POINT screen) const {
    DropHit h;
    TVHITTESTINFO hit{};
    hit.pt = screen;
    ScreenToClient(tree_, &hit.pt);
    h.item = TreeView_HitTest(tree_, &hit);
    if (!h.item) return h;
    RECT rc{};
    TreeView_GetItemRect(tree_, h.item, &rc, FALSE);
    const int height = std::max(1, static_cast<int>(rc.bottom - rc.top));
    h.frac = static_cast<double>(hit.pt.y - rc.top) / height;
    h.hasChildren = TreeView_GetChild(tree_, h.item) &&
                    (TreeView_GetItemState(tree_, h.item, TVIS_EXPANDED) & TVIS_EXPANDED);
    return h;
}

void Sidebar::setDropFeedback(HTREEITEM item, Feedback f) {
    if (!item) f = Feedback::None;
    if (item == dropItem_ && f == dropFeedback_) return;
    if (f == Feedback::Into) {
        TreeView_SetInsertMark(tree_, nullptr, FALSE);
        TreeView_SelectDropTarget(tree_, item);
    } else {
        TreeView_SelectDropTarget(tree_, nullptr);
        if (f == Feedback::None) TreeView_SetInsertMark(tree_, nullptr, FALSE);
        else {
            TreeView_SetInsertMarkColor(tree_, theme::pal().accent);
            TreeView_SetInsertMark(tree_, item, f == Feedback::After);
        }
    }
    dropItem_ = f == Feedback::None ? nullptr : item;
    dropFeedback_ = f;
}

void Sidebar::dragHover(POINT screen) {
    POINT p = screen;
    ScreenToClient(tree_, &p);
    RECT rc{};
    GetClientRect(tree_, &rc);
    const int edge = std::max(8, static_cast<int>(TreeView_GetItemHeight(tree_)));
    const ULONGLONG now = GetTickCount64();
    // Auto-scroll near the top and bottom edge, a line every 80 ms
    if ((p.y < rc.top + edge || p.y > rc.bottom - edge) && now - lastScroll_ > 80) {
        lastScroll_ = now;
        setDropFeedback(nullptr, Feedback::None);   // the insert mark would smear while scrolling
        SendMessageW(tree_, WM_VSCROLL, p.y < rc.top + edge ? SB_LINEUP : SB_LINEDOWN, 0);
    }
    // Auto-expand a collapsed item after hovering over it for a moment
    TVHITTESTINFO hit{};
    hit.pt = p;
    HTREEITEM item = TreeView_HitTest(tree_, &hit);
    if (item != hoverItem_) {
        hoverItem_ = item;
        hoverSince_ = now;
    } else if (item && now - hoverSince_ > 700 && TreeView_GetChild(tree_, item) &&
               !(TreeView_GetItemState(tree_, item, TVIS_EXPANDED) & TVIS_EXPANDED)) {
        setDropFeedback(nullptr, Feedback::None);
        TreeView_Expand(tree_, item, TVE_EXPAND);   // TVM_EXPAND sends no TVN_ITEMEXPANDED
        rememberExpanded(item, true);
        hoverSince_ = now;
    }
}

LRESULT Sidebar::customDraw(NMTVCUSTOMDRAW& cd) const {
    switch (cd.nmcd.dwDrawStage) {
    case CDDS_PREPAINT:
        return CDRF_NOTIFYITEMDRAW;
    case CDDS_ITEMPREPAINT: {
        auto i = static_cast<std::size_t>(cd.nmcd.lItemlParam);
        if (i >= refs_.size()) break;
        const auto& r = refs_[i];
        if (r.kind == SidebarRef::Kind::Doc) cd.clrText = theme::pal().text1;
        else if (r.kind == SidebarRef::Kind::RecentHeader) cd.clrText = r.enabled ? theme::pal().text2 : theme::pal().muted;
        else if (r.kind == SidebarRef::Kind::Recent) cd.clrText = r.enabled ? theme::pal().text1 : theme::pal().muted;
        else if (r.kind == SidebarRef::Kind::File) cd.clrText = r.color >= 0 ? theme::sourceColors(r.color).fg : theme::pal().text2;
        else if (r.kind == SidebarRef::Kind::RecentFilter) cd.clrText = theme::pal().muted;   // read only: remembered, not active
        else if (!r.enabled) cd.clrText = theme::pal().muted;
        else if (r.group) cd.clrText = theme::pal().accent;
        else cd.clrText = theme::pal().text2;
        break;
    }
    }
    return CDRF_DODEFAULT;
}

} // namespace lvw
