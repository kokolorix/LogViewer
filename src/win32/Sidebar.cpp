/**
 * @file Sidebar.cpp
 * @brief Sidebar tree: building, labels, selection, custom draw.
 */

#include "Sidebar.h"

#include <uxtheme.h>

namespace lvw {

namespace {

/// State image indices of TVS_CHECKBOXES: 0 = none (logs, history), 1 = unchecked, 2 = checked.
constexpr int kNoCheck = 0, kUnchecked = 1, kChecked = 2;

} // namespace

HWND Sidebar::create(HWND parent, int id, HFONT font) {
    tree_ = CreateWindowExW(0, WC_TREEVIEWW, L"",
                            WS_CHILD | WS_TABSTOP | TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT |
                                TVS_SHOWSELALWAYS | TVS_FULLROWSELECT | TVS_INFOTIP,
                            0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                            GetModuleHandleW(nullptr), nullptr);
    if (!tree_) return nullptr;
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
    SendMessageW(tree_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    // Row height a bit airier than the default
    HDC dc = GetDC(tree_);
    auto old = SelectObject(dc, font);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(tree_, dc);
    TreeView_SetItemHeight(tree_, tm.tmHeight + tm.tmHeight / 2);
}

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

void Sidebar::rebuild(const lv::Workspace& ws, const std::optional<SidebarRef>& prefer) {
    std::optional<SidebarRef> keep = prefer ? prefer : selected();
    building_ = true;
    SendMessageW(tree_, WM_SETREDRAW, FALSE, 0);
    TreeView_DeleteAllItems(tree_);
    refs_.clear();
    docItems_.clear();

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
        SidebarRef dref;
        dref.doc = d.id();
        HTREEITEM hd = insert(TVI_ROOT, docLabel(d), dref, kNoCheck, &d == active);
        docItems_[d.id()] = hd;
        if (&d == active) activeItem = hd;
        if (keep && keep->sameNode(dref)) select = hd;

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
    SendMessageW(tree_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(tree_, nullptr, TRUE);
    building_ = false;
}

void Sidebar::updateDoc(const lv::LogDocument& d, bool active) {
    auto it = docItems_.find(d.id());
    if (it == docItems_.end()) return;
    std::wstring text = docLabel(d);
    TVITEMW item{};
    item.mask = TVIF_TEXT | TVIF_STATE;
    item.hItem = it->second;
    item.pszText = text.data();
    item.stateMask = TVIS_BOLD;
    item.state = active ? TVIS_BOLD : 0;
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

bool Sidebar::onStateIcon(POINT screen) const {
    TVHITTESTINFO hit{};
    hit.pt = screen;
    ScreenToClient(tree_, &hit.pt);
    TreeView_HitTest(tree_, &hit);
    return (hit.flags & TVHT_ONITEMSTATEICON) != 0;
}

void Sidebar::onExpanded(const NMTREEVIEWW& nm) {
    if (building_) return;
    auto r = refOf(nm.itemNew.hItem);
    if (r && r->kind == SidebarRef::Kind::RecentHeader) {
        recentCollapsed_ = (nm.action & TVE_COLLAPSE) != 0;
        return;
    }
    if (!r || r->kind != SidebarRef::Kind::Doc) return;
    if (nm.action & TVE_COLLAPSE) collapsed_.insert(r->doc);
    else collapsed_.erase(r->doc);
}

LRESULT Sidebar::customDraw(NMTVCUSTOMDRAW& cd) const {
    switch (cd.nmcd.dwDrawStage) {
    case CDDS_PREPAINT:
        return CDRF_NOTIFYITEMDRAW;
    case CDDS_ITEMPREPAINT: {
        auto i = static_cast<std::size_t>(cd.nmcd.lItemlParam);
        if (i >= refs_.size()) break;
        const auto& r = refs_[i];
        if (r.kind == SidebarRef::Kind::Doc) cd.clrText = theme::kText1;
        else if (r.kind == SidebarRef::Kind::RecentHeader) cd.clrText = r.enabled ? theme::kText2 : hex(0x9aa5b1);
        else if (r.kind == SidebarRef::Kind::Recent) cd.clrText = r.enabled ? theme::kText1 : hex(0x9aa5b1);
        else if (!r.enabled) cd.clrText = hex(0x9aa5b1);
        else if (r.group) cd.clrText = theme::kAccent;
        else cd.clrText = theme::kText2;
        break;
    }
    }
    return CDRF_DODEFAULT;
}

} // namespace lvw
