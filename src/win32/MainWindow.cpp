#include "MainWindow.h"

#include "FilterPopup.h"
#include "Version.h" // generiert: tools/GenerateVersion.ps1 bzw. cmake/GenerateVersion.cmake

#include <commdlg.h>
#include <shellapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <thread>

namespace lvw {

using lv::Column;
using lv::Field;
using lv::FilterColumn;
using lv::Level;

namespace {

constexpr wchar_t kClass[] = L"LvMainWindow";
constexpr wchar_t kRegKey[] = L"Software\\LogViewer";
constexpr int kIdList = 1;
constexpr int kIdSearch = 2;
constexpr UINT_PTR kTimerSearch = 1;

enum Cmd : WORD {
    IDM_FIND = 40001, IDM_OPEN, IDM_RELOAD, IDM_COPY, IDM_ESCAPE, IDM_REGEX, IDM_PAUSE, IDM_DETAIL, IDM_ABOUT,
};

// Eintrag im Systemmenue: < 0xF000 und die unteren 4 Bit frei (WM_SYSCOMMAND maskiert sie)
constexpr UINT kSysAbout = 0x0010;

constexpr int kDefaultWidth[lv::kColumnCount] = {55, 105, 72, 155, 155, 68, 190, 380, 300, 260, 110};

constexpr Level kBadgeOrder[] = {Level::Fatal, Level::Error, Level::Warning, Level::Info, Level::Debug, Level::Trace};

std::size_t fc(FilterColumn c) { return static_cast<std::size_t>(c); }

bool setClipboard(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (mem) {
        memcpy(GlobalLock(mem), text.c_str(), bytes);
        GlobalUnlock(mem);
        if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
    }
    CloseClipboard();
    return mem != nullptr;
}

} // namespace

MainWindow::MainWindow() {
    for (std::size_t i = 0; i < lv::kColumnCount; ++i) colWidth96_[i] = kDefaultWidth[i];
}

MainWindow::~MainWindow() {
    watcher_.reset();
    if (taskbar_) taskbar_->Release();
    if (accel_) DestroyAcceleratorTable(accel_);
}

bool MainWindow::create(std::vector<std::filesystem::path> files, std::optional<lv::Encoding> forced, int nCmdShow) {
    forced_ = forced;
    registerClass(kClass, CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS, nullptr);

    ACCEL acc[] = {
        {FVIRTKEY | FCONTROL, 'F', IDM_FIND},     {FVIRTKEY | FCONTROL, 'O', IDM_OPEN},
        {FVIRTKEY, VK_F5, IDM_RELOAD},            {FVIRTKEY | FCONTROL, 'C', IDM_COPY},
        {FVIRTKEY, VK_ESCAPE, IDM_ESCAPE},        {FVIRTKEY | FCONTROL, 'R', IDM_REGEX},
        {FVIRTKEY, VK_PAUSE, IDM_PAUSE},          {FVIRTKEY | FCONTROL, 'P', IDM_PAUSE},
        {FVIRTKEY | FCONTROL, 'D', IDM_DETAIL},   {FVIRTKEY, VK_F1, IDM_ABOUT},
    };
    accel_ = CreateAcceleratorTableW(acc, static_cast<int>(std::size(acc)));
    msgTaskbarCreated_ = RegisterWindowMessageW(L"TaskbarButtonCreated");

    CreateWindowExW(WS_EX_ACCEPTFILES, kClass, L"LogViewer", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT,
                    CW_USEDEFAULT, 1600, 900, nullptr, nullptr, GetModuleHandleW(nullptr), this);
    if (!hwnd_) return false;

    // Fensterposition aus der Registry
    WINDOWPLACEMENT wp{sizeof(wp)};
    DWORD sz = sizeof(wp);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"Placement", RRF_RT_REG_BINARY, nullptr, &wp, &sz) == ERROR_SUCCESS &&
        sz == sizeof(wp)) {
        if (nCmdShow == SW_SHOWNORMAL && wp.showCmd == SW_SHOWMAXIMIZED) nCmdShow = SW_SHOWMAXIMIZED;
        wp.showCmd = SW_HIDE;
        SetWindowPlacement(hwnd_, &wp);
    }
    ShowWindow(hwnd_, nCmdShow);
    UpdateWindow(hwnd_);
    if (!files.empty()) loadFiles(std::move(files), false);
    SetFocus(list_);
    return true;
}

bool MainWindow::preTranslate(MSG& m) {
    if (popup_ && IsWindow(popup_) && (m.hwnd == popup_ || IsChild(popup_, m.hwnd)))
        return IsDialogMessageW(popup_, &m) != 0;
    if (hwnd_ && (m.hwnd == hwnd_ || IsChild(hwnd_, m.hwnd)))
        return TranslateAcceleratorW(hwnd_, accel_, &m) != 0;
    return false;
}

// ============================================================== Daten ==

void MainWindow::loadFiles(std::vector<std::filesystem::path> files, bool append) {
    watcher_.reset();
    drainBatches(hwnd_);
    if (!append) files_.clear();
    for (auto& f : files) {
        std::error_code ec;
        auto abs = std::filesystem::absolute(f, ec);
        if (ec) abs = f;
        bool dup = std::any_of(files_.begin(), files_.end(), [&](auto& x) {
            std::error_code e2;
            return std::filesystem::equivalent(x, abs, e2);
        });
        if (!dup) files_.push_back(abs);
    }

    lv::FilterState filter = view_ ? view_->filter() : lv::FilterState::defaults();
    lv::SortState sort = view_ ? view_->sort() : lv::SortState{};

    closeDetail();
    view_.reset();
    model_ = std::make_unique<lv::LogModel>();
    for (auto& f : files_) model_->addFile(f, forced_);
    view_ = std::make_unique<lv::LogView>(*model_);
    view_->setFilter(filter);
    view_->setSort(sort);
    sourceSeen_.assign(files_.size(), 0);
    sourcesSeen_ = 0;
    pendingFirst_.reset();
    lastFlush_ = 0;
    loadStart_ = GetTickCount64();
    regexError_.clear();

    ListView_SetItemCountEx(list_, 0, 0);
    setupColumns();
    updateTitle();
    layout();
    InvalidateRect(hwnd_, nullptr, FALSE);

    if (!files_.empty()) {
        ++generation_;
        watcher_ = std::make_unique<Watcher>(hwnd_, *model_, generation_);
    }
}

void MainWindow::onBatch(BatchMsg* raw) {
    std::unique_ptr<BatchMsg> msg(raw);
    if (!model_ || msg->generation != generation_ || msg->source >= model_->sourceCount()) return;
    if (watcher_) watcher_->batchConsumed();

    if (!sourceSeen_[msg->source]) {
        sourceSeen_[msg->source] = 1;
        ++sourcesSeen_;
    }
    Snapshot snap = snapshot();
    auto r = model_->apply(msg->source, std::move(msg->batch));

    if (r.invalidated) {
        // Eintraege wurden entfernt -> Indizes der View ungueltig, auch im Pause-Modus neu aufbauen.
        // Die gemerkten Eintragsindizes zeigen jetzt ins Leere.
        snap.selected.reset();
        snap.top.reset();
        if (detailOpen_) detail_.clear();
        view_->rebuild();
        pendingFirst_.reset();
        restore(snap, Keep::Anchor);
    } else if (r.added) {
        if (!pendingFirst_) pendingFirst_ = r.firstNew;
    }
    // Beim Laden grosser Dateien die Tabelle hoechstens jede Sekunde nachziehen
    // (appendFrom ist O(n) fuer den Merge); der letzte Block wird sofort uebernommen.
    const bool throttled = loading() && GetTickCount64() - lastFlush_ < 1000;
    if (pendingFirst_ && !paused_ && !throttled) flushView(snap);
    InvalidateRect(hwnd_, &headerRc_, FALSE);
    InvalidateRect(hwnd_, &toolbarRc_, FALSE);
    updateTaskbarProgress();
}

void MainWindow::flushView(const Snapshot& snap) {
    view_->appendFrom(*pendingFirst_);
    pendingFirst_.reset();
    lastFlush_ = GetTickCount64();
    restore(snap, Keep::Anchor);
}

bool MainWindow::loading() const {
    return model_ && (sourcesSeen_ < model_->sourceCount() || model_->progress().loading());
}

void MainWindow::updateTaskbarProgress() {
    if (!taskbar_) return;
    if (!loading()) {
        taskbar_->SetProgressState(hwnd_, TBPF_NOPROGRESS);
        return;
    }
    auto p = model_->progress();
    if (p.total == 0) {
        taskbar_->SetProgressState(hwnd_, TBPF_INDETERMINATE);
    } else {
        taskbar_->SetProgressState(hwnd_, TBPF_NORMAL);
        taskbar_->SetProgressValue(hwnd_, p.done, p.total);
    }
}

void MainWindow::applyFilter(lv::FilterState f) {
    if (!view_) return;
    Snapshot snap = snapshot();
    regexError_.clear();
    std::string err;
    if (!view_->setFilter(std::move(f), &err)) regexError_ = err.empty() ? "Invalid regex" : err;
    pendingFirst_.reset(); // setFilter baut aus allen Eintraegen neu auf
    restore(snap, Keep::Selection);
    updateHeaderMarkers();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::applySort(lv::SortState st) {
    if (!view_) return;
    Snapshot snap = snapshot();
    view_->setSort(st);
    restore(snap, Keep::Selection);
    updateHeaderMarkers();
}

void MainWindow::setPaused(bool p) {
    paused_ = p;
    if (!paused_ && pendingFirst_ && view_) flushView(snapshot());
    InvalidateRect(hwnd_, nullptr, FALSE);
}

bool MainWindow::levelExcluded(Level l) const {
    if (!model_ || !view_) return false;
    const auto& pool = model_->pool(FilterColumn::Level);
    const auto& ex = view_->filter().excluded[fc(FilterColumn::Level)];
    bool any = false;
    for (std::uint32_t i = 0; i < pool.size(); ++i) {
        if (lv::parseLevel(pool.value(i)) != l) continue;
        any = true;
        if (!ex.count(pool.value(i))) return false;
    }
    return any || ex.count(std::string(lv::levelName(l)));
}

void MainWindow::toggleLevel(Level l) {
    auto f = view_->filter();
    auto& ex = f.excluded[fc(FilterColumn::Level)];
    const auto& pool = model_->pool(FilterColumn::Level);
    bool exclude = !levelExcluded(l);
    for (std::uint32_t i = 0; i < pool.size(); ++i)
        if (lv::parseLevel(pool.value(i)) == l) {
            if (exclude) ex.insert(pool.value(i));
            else ex.erase(pool.value(i));
        }
    if (exclude) ex.insert(std::string(lv::levelName(l)));
    else ex.erase(std::string(lv::levelName(l)));
    applyFilter(std::move(f));
}

// ============================================================ Tabelle ==

void MainWindow::createList() {
    list_ = CreateWindowExW(0, WC_LISTVIEWW, L"",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_OWNERDRAWFIXED |
                                LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                            0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdList)), GetModuleHandleW(nullptr), nullptr);
    SetWindowTheme(list_, L"Explorer", nullptr);
    ListView_SetExtendedListViewStyle(list_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP);
    SendMessageW(list_, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_.ui.get()), FALSE);
    setupColumns();
}

void MainWindow::setupColumns() {
    if (!list_) return;
    // Breiten der aktuellen Spalten sichern
    for (std::size_t i = 0; i < listColumns_.size(); ++i)
        colWidth96_[static_cast<std::size_t>(listColumns_[i])] =
            MulDiv(ListView_GetColumnWidth(list_, static_cast<int>(i)), 96, static_cast<int>(dpi_));

    SendMessageW(list_, WM_SETREDRAW, FALSE, 0);
    while (ListView_DeleteColumn(list_, 0)) {}
    listColumns_.clear();
    bool multi = model_ && model_->multiFile();
    for (std::size_t i = 0; i < lv::kColumnCount; ++i) {
        auto c = static_cast<Column>(i);
        if (c == Column::File && !multi) continue;
        std::wstring title = widen(lv::columnTitle(c));
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        col.fmt = (c == Column::Duration ? LVCFMT_RIGHT : LVCFMT_LEFT) |
                  (lv::filterColumnOf(c) ? LVCFMT_SPLITBUTTON : 0);
        col.cx = s(colWidth96_[i]);
        col.pszText = title.data();
        ListView_InsertColumn(list_, static_cast<int>(listColumns_.size()), &col);
        listColumns_.push_back(c);
    }
    SendMessageW(list_, WM_SETREDRAW, TRUE, 0);
    updateHeaderMarkers();
}

void MainWindow::updateHeaderMarkers() {
    if (!list_ || !view_) return;
    HWND header = ListView_GetHeader(list_);
    for (std::size_t i = 0; i < listColumns_.size(); ++i) {
        Column c = listColumns_[i];
        HDITEMW hd{};
        hd.mask = HDI_FORMAT;
        Header_GetItem(header, static_cast<int>(i), &hd);
        hd.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
        if (view_->sort().column == c) hd.fmt |= view_->sort().descending ? HDF_SORTDOWN : HDF_SORTUP;
        // Aktiver Spaltenfilter: Markierung im Titel (wie .cf-btn.active)
        std::wstring title = widen(lv::columnTitle(c));
        if (auto f = lv::filterColumnOf(c); f && !view_->filter().excluded[fc(*f)].empty()) title += L" \u25CF";
        hd.mask = HDI_FORMAT | HDI_TEXT;
        hd.pszText = title.data();
        Header_SetItem(header, static_cast<int>(i), &hd);
    }
}

std::optional<std::uint32_t> MainWindow::selectedEntry() const {
    if (!view_) return std::nullopt;
    int row = ListView_GetNextItem(list_, -1, LVNI_SELECTED);
    if (row < 0 || static_cast<std::size_t>(row) >= view_->size()) return std::nullopt;
    return view_->entryAt(static_cast<std::size_t>(row));
}

MainWindow::Snapshot MainWindow::snapshot() const {
    Snapshot sn;
    if (!view_) return sn;
    sn.selected = selectedEntry();
    std::size_t count = static_cast<std::size_t>(ListView_GetItemCount(list_));
    std::size_t top = static_cast<std::size_t>(std::max(0, ListView_GetTopIndex(list_)));
    std::size_t page = static_cast<std::size_t>(std::max(1, ListView_GetCountPerPage(list_)));
    sn.atTop = top == 0;
    sn.atBottom = top + page >= count;
    if (top < count && top < view_->size()) sn.top = view_->entryAt(top);
    return sn;
}

void MainWindow::restore(const Snapshot& sn, Keep keep) {
    const int n = static_cast<int>(view_->size());
    ListView_SetItemCountEx(list_, n, LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);

    std::optional<std::size_t> selRow;
    if (sn.selected) selRow = view_->rowOf(*sn.selected);
    suppressSel_ = true;
    ListView_SetItemState(list_, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    if (selRow) ListView_SetItemState(list_, static_cast<int>(*selRow), LVIS_SELECTED | LVIS_FOCUSED,
                                      LVIS_SELECTED | LVIS_FOCUSED);
    suppressSel_ = false;

    const auto& st = view_->sort();
    const bool byTime = st.column == Column::Time;
    if (keep == Keep::Anchor) {
        if (byTime && st.descending && sn.atTop) {
            if (n) ListView_EnsureVisible(list_, 0, FALSE);           // neueste oben: oben bleiben
        } else if (byTime && !st.descending && sn.atBottom) {
            if (n) ListView_EnsureVisible(list_, n - 1, FALSE);       // tail -f
        } else if (sn.top) {
            if (auto row = view_->rowOf(*sn.top)) {
                RECT r{};
                ListView_GetItemRect(list_, 0, &r, LVIR_BOUNDS);
                int rowH = std::max<int>(1, r.bottom - r.top);
                int delta = static_cast<int>(*row) - ListView_GetTopIndex(list_);
                if (delta) ListView_Scroll(list_, 0, delta * rowH);
            }
        }
    } else {
        if (selRow) ListView_EnsureVisible(list_, static_cast<int>(*selRow), FALSE);
        else if (n) ListView_EnsureVisible(list_, 0, FALSE);
    }
    InvalidateRect(list_, nullptr, FALSE);
    InvalidateRect(hwnd_, &toolbarRc_, FALSE);
}

void MainWindow::selectRow(int row) {
    ListView_SetItemState(list_, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemState(list_, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_EnsureVisible(list_, row, FALSE);
}

void MainWindow::drawRow(const DRAWITEMSTRUCT& d) {
    if (!view_ || d.itemID >= view_->size()) return;
    const std::size_t row = d.itemID;
    const lv::LogEntry& e = (*view_)[row];
    HDC dc = d.hDC;
    RECT rc = d.rcItem;
    const bool sel = (d.itemState & ODS_SELECTED) != 0;

    theme::fillRect(dc, rc, sel ? theme::kRowSel : (row % 2 == 0 ? theme::kRowEven : theme::kRowOdd));
    RECT line{rc.left, rc.bottom - 1, rc.right, rc.bottom};
    theme::fillRect(dc, line, theme::kRowLine);
    SetBkMode(dc, TRANSPARENT);

    const int n = static_cast<int>(listColumns_.size());
    std::vector<int> order(static_cast<std::size_t>(n));
    ListView_GetColumnOrderArray(list_, n, order.data());
    int x = rc.left;
    for (int idx : order) {
        int w = ListView_GetColumnWidth(list_, idx);
        RECT cell{x, rc.top, x + w, rc.bottom - 1};
        x += w;
        if (cell.right < d.rcItem.left || w <= 0) continue;
        drawCell(dc, cell, listColumns_[static_cast<std::size_t>(idx)], e);
    }

    // ERROR/WARNING: farbiger linker Rand (wie .vr.le / .vr.lw)
    if (e.level == Level::Error || e.level == Level::Fatal || e.level == Level::Warning) {
        RECT bar{rc.left, rc.top, rc.left + s(3), rc.bottom};
        theme::fillRect(dc, bar, theme::levelColors(e.level).fg);
    }
    if ((d.itemState & ODS_FOCUS) && GetFocus() == list_ && !sel) DrawFocusRect(dc, &rc);
}

void MainWindow::drawCell(HDC dc, RECT cell, Column col, const lv::LogEntry& e) const {
    const int pad = s(6);
    RECT tr{cell.left + pad, cell.top, cell.right - pad, cell.bottom};
    if (tr.right <= tr.left) return;
    UINT fmt = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX;

    auto badge = [&](const std::wstring& text, theme::Pair colors, int minW) {
        SelectObject(dc, fonts_.uiSmallBold);
        SIZE sz{};
        GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &sz);
        int w = std::min<int>(std::max<int>(sz.cx + s(12), s(minW)), tr.right - tr.left);
        int h = s(16);
        int top = (cell.top + cell.bottom - h) / 2;
        RECT b{tr.left, top, tr.left + w, top + h};
        theme::fillRound(dc, b, colors.bg, colors.bg, s(6));
        SetTextColor(dc, colors.fg);
        DrawTextW(dc, text.c_str(), -1, &b, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    };

    switch (col) {
    case Column::Level: {
        auto txt = widenCell(e.field(Field::Level));
        if (!txt.empty()) badge(txt, theme::levelColors(e.level), 48);
        return;
    }
    case Column::File:
        badge(widen(model_->source(e.source).tag), theme::sourceColors(model_->source(e.source).colorIndex), 0);
        return;
    case Column::Line:
        SelectObject(dc, fonts_.mono);
        SetTextColor(dc, theme::kText2);
        break;
    case Column::Time:
        SelectObject(dc, fonts_.mono);
        SetTextColor(dc, theme::kText1);
        break;
    case Column::Duration:
        SelectObject(dc, fonts_.mono);
        SetTextColor(dc, theme::kText1);
        fmt |= DT_RIGHT;
        break;
    case Column::LogSource:
        SelectObject(dc, fonts_.uiSmall);
        SetTextColor(dc, theme::kText2);
        fmt = (fmt & ~DT_END_ELLIPSIS) | DT_PATH_ELLIPSIS;
        break;
    default:
        SelectObject(dc, fonts_.ui);
        SetTextColor(dc, theme::kText1);
        break;
    }

    std::wstring text;
    switch (col) {
    case Column::Line:      text = std::to_wstring(e.line); break;
    case Column::Time:      text = widenCell(e.field(Field::Time)); break;
    case Column::Process:   text = widenCell(e.field(Field::Process)); break;
    case Column::Thread:    text = widenCell(e.field(Field::Thread)); break;
    case Column::Duration:  text = widenCell(e.field(Field::Duration)); break;
    case Column::Function:  text = widenCell(e.field(Field::Function)); break;
    case Column::Message:   text = widenCell(e.field(Field::Message)); break;
    case Column::Detail:    text = widenCell(e.field(Field::Detail)); break;
    case Column::LogSource: text = widenCell(e.field(Field::LogSource)); break;
    default: break;
    }
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &tr, fmt);
}

void MainWindow::onListNotify(NMHDR* hdr, LRESULT& result) {
    switch (hdr->code) {
    case LVN_GETDISPINFOW: { // fuer Tooltips/Barrierefreiheit; gezeichnet wird in drawRow
        auto* di = reinterpret_cast<NMLVDISPINFOW*>(hdr);
        if (!(di->item.mask & LVIF_TEXT) || !view_ || static_cast<std::size_t>(di->item.iItem) >= view_->size()) break;
        static std::wstring buf;
        auto col = listColumns_.at(static_cast<std::size_t>(di->item.iSubItem));
        buf = widenCell(view_->cellText(static_cast<std::size_t>(di->item.iItem), col));
        if (buf.size() >= static_cast<std::size_t>(di->item.cchTextMax)) buf.resize(di->item.cchTextMax - 1);
        di->item.pszText = buf.data();
        break;
    }
    case LVN_COLUMNCLICK: {
        auto* nm = reinterpret_cast<NMLISTVIEW*>(hdr);
        Column c = listColumns_.at(static_cast<std::size_t>(nm->iSubItem));
        lv::SortState st = view_->sort();
        if (st.column == c) st.descending = !st.descending;
        else st = {c, c == Column::Time};
        applySort(st);
        break;
    }
    case LVN_COLUMNDROPDOWN:
        openFilterPopup(reinterpret_cast<NMLISTVIEW*>(hdr)->iSubItem);
        break;
    case LVN_ITEMCHANGED: {
        auto* nm = reinterpret_cast<NMLISTVIEW*>(hdr);
        if (suppressSel_ || !(nm->uChanged & LVIF_STATE)) break;
        if (((nm->uOldState ^ nm->uNewState) & LVIS_SELECTED) == 0) break;
        auto e = selectedEntry();
        if (e != clickToggle_) clickToggle_.reset(); // andere Zeile (Maus oder Tastatur)
        if (detailOpen_ && e) detail_.show(*model_, *e);
        break;
    }
    case NM_CLICK: {
        // Erster Klick oeffnet die Details, ein weiterer Klick auf dieselbe Zeile schliesst sie.
        if (reinterpret_cast<NMITEMACTIVATE*>(hdr)->iItem < 0) break;
        auto e = selectedEntry();
        if (detailOpen_ && e && e == clickToggle_) {
            closeDetail();
        } else {
            openDetail();
            clickToggle_ = e;
        }
        break;
    }
    case NM_DBLCLK:
        if (auto e = selectedEntry()) openSourceOf(*e);
        break;
    case NM_RETURN:
        detailOpen_ ? closeDetail() : openDetail();
        break;
    case NM_RCLICK: {
        POINT p;
        GetCursorPos(&p);
        contextMenu(p);
        result = 1;
        break;
    }
    }
}

void MainWindow::contextMenu(POINT pt) {
    if (!view_) return;
    LVHITTESTINFO hit{};
    hit.pt = pt;
    ScreenToClient(list_, &hit.pt);
    ListView_SubItemHitTest(list_, &hit);
    if (hit.iItem < 0 || static_cast<std::size_t>(hit.iItem) >= view_->size()) return;
    selectRow(hit.iItem);
    const std::uint32_t entry = view_->entryAt(static_cast<std::size_t>(hit.iItem));
    const lv::LogEntry& e = model_->entry(entry);
    Column col = listColumns_.at(static_cast<std::size_t>(std::max(0, hit.iSubItem)));
    auto fcol = lv::filterColumnOf(col);
    std::string value = fcol ? std::string(model_->filterValue(e, *fcol)) : std::string{};
    std::wstring shown = value.empty() ? L"(empty)" : widenCell(value);
    if (shown.size() > 40) shown = shown.substr(0, 39) + L"\u2026";

    enum { CopyRow = 1, CopyCell, OnlyThis, HideThis, ResetFilters, OpenSource };
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, CopyRow, L"Copy row\tCtrl+C");
    AppendMenuW(m, MF_STRING, CopyCell, L"Copy cell");
    if (fcol) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, OnlyThis, (L"Show only \u201C" + shown + L"\u201D").c_str());
        AppendMenuW(m, MF_STRING, HideThis, (L"Hide \u201C" + shown + L"\u201D").c_str());
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ResetFilters, L"Reset all filters");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, OpenSource, L"Open source in editor\tDouble-click");
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(m);

    switch (cmd) {
    case CopyRow: copySelection(); break;
    case CopyCell: setClipboard(hwnd_, widen(view_->cellText(static_cast<std::size_t>(hit.iItem), col))); break;
    case OnlyThis: {
        auto f = view_->filter();
        auto& ex = f.excluded[fc(*fcol)];
        ex.clear();
        for (auto& v : view_->distinctValues(*fcol))
            if (v.value != value) ex.insert(v.value);
        applyFilter(std::move(f));
        break;
    }
    case HideThis: {
        auto f = view_->filter();
        f.excluded[fc(*fcol)].insert(value);
        applyFilter(std::move(f));
        break;
    }
    case ResetFilters: {
        lv::FilterState f;
        f.search = view_->filter().search;
        f.regex = view_->filter().regex;
        applyFilter(std::move(f));
        break;
    }
    case OpenSource: openSourceOf(entry); break;
    }
}

void MainWindow::openFilterPopup(int listColumn) {
    if (!view_ || listColumn < 0 || static_cast<std::size_t>(listColumn) >= listColumns_.size()) return;
    Column col = listColumns_[static_cast<std::size_t>(listColumn)];
    auto fcol = lv::filterColumnOf(col);
    if (!fcol) return;
    if (popup_) DestroyWindow(popup_);

    HWND header = ListView_GetHeader(list_);
    RECT r{};
    Header_GetItemRect(header, listColumn, &r);
    MapWindowPoints(header, nullptr, reinterpret_cast<POINT*>(&r), 2);

    FilterColumn f = *fcol;
    popup_ = FilterPopup::show(
        hwnd_, r, widen(lv::columnTitle(col)), view_->distinctValues(f), fonts_.ui,
        [this, f](std::set<std::string> excluded) {
            auto st = view_->filter();
            st.excluded[fc(f)] = std::move(excluded);
            applyFilter(std::move(st));
        },
        [this] { popup_ = nullptr; });
}

// ============================================================= Detail ==

void MainWindow::openDetail() {
    auto e = selectedEntry();
    if (!e) return;
    detail_.show(*model_, *e);
    if (!detailOpen_) {
        detailOpen_ = true;
        ShowWindow(detail_.hwnd(), SW_SHOW);
        layout();
        int row = ListView_GetNextItem(list_, -1, LVNI_SELECTED);
        if (row >= 0) ListView_EnsureVisible(list_, row, FALSE);
    }
}

void MainWindow::closeDetail() {
    clickToggle_.reset();
    if (!detailOpen_) return;
    detailOpen_ = false;
    detailMax_ = false;
    detail_.setMaximized(false);
    ShowWindow(detail_.hwnd(), SW_HIDE);
    detail_.clear();
    layout();
    SetFocus(list_);
}

// ============================================================= Layout ==

void MainWindow::layout() {
    if (!list_) return;
    RECT rc;
    GetClientRect(hwnd_, &rc);
    headerRc_ = {0, 0, rc.right, s(54)};
    toolbarRc_ = {0, headerRc_.bottom, rc.right, headerRc_.bottom + s(44)};
    const int top = toolbarRc_.bottom + 1;

    HDC dc = GetDC(hwnd_);
    layoutChips(dc);
    ReleaseDC(hwnd_, dc);

    // Suchfeld fuellt den Platz links der Chips
    int chipsLeft = rc.right - s(12);
    for (auto& c : chips_)
        if (c.kind != ChipKind::Level) chipsLeft = std::min<int>(chipsLeft, c.rc.left);
    chipsLeft = std::min<int>(chipsLeft, countRc_.left);
    int eh = s(28);
    MoveWindow(search_, s(14), toolbarRc_.top + (s(44) - eh) / 2, std::max(s(120), chipsLeft - s(24)), eh, TRUE);

    int h = std::max<int>(0, rc.bottom - top);
    if (detailOpen_ && detailMax_) {
        MoveWindow(list_, 0, top, 0, h, TRUE);
        splitRc_ = {};
        MoveWindow(detail_.hwnd(), 0, top, rc.right, h, TRUE);
    } else if (detailOpen_) {
        int pw = std::clamp(s(detailWidth96_), s(280), std::max(s(280), static_cast<int>(rc.right) - s(300)));
        int split = s(5);
        int lw = std::max(0, static_cast<int>(rc.right) - pw - split);
        MoveWindow(list_, 0, top, lw, h, TRUE);
        splitRc_ = {lw, top, lw + split, rc.bottom};
        MoveWindow(detail_.hwnd(), lw + split, top, pw, h, TRUE);
    } else {
        MoveWindow(list_, 0, top, rc.right, h, TRUE);
        splitRc_ = {};
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::layoutChips(HDC dc) {
    chips_.clear();
    RECT rc;
    GetClientRect(hwnd_, &rc);
    auto textW = [&](HFONT f, const std::wstring& t) {
        auto of = SelectObject(dc, f);
        SIZE sz{};
        GetTextExtentPoint32W(dc, t.c_str(), static_cast<int>(t.size()), &sz);
        SelectObject(dc, of);
        return static_cast<int>(sz.cx);
    };

    // --- Header: Level-Badges rechts, davor "N Eintr."
    int x = rc.right - s(16);
    const int bh = s(20), by = (headerRc_.top + headerRc_.bottom - bh) / 2;
    if (model_) {
        for (auto it = std::rbegin(kBadgeOrder); it != std::rend(kBadgeOrder); ++it) {
            std::size_t n = model_->levelCounts()[*it];
            if (!n) continue;
            std::wstring t = widen(lv::levelName(*it)) + L": " + std::to_wstring(n);
            int w = textW(fonts_.uiSmallBold, t) + s(18);
            chips_.push_back({{x - w, by, x, by + bh}, ChipKind::Level, static_cast<int>(*it)});
            x -= w + s(6);
        }
        std::wstring tot = std::to_wstring(model_->size()) + L" entries";
        int w = textW(fonts_.uiSmall, tot);
        totalRc_ = {x - w, headerRc_.top, x, headerRc_.bottom};
    } else {
        totalRc_ = {};
    }

    // --- Toolbar von rechts: Oeffnen, Live/Pause, Zaehler, Quell-Chips, Regex
    const int th = s(28), ty = toolbarRc_.top + (s(44) - th) / 2;
    x = rc.right - s(14);
    auto add = [&](ChipKind k, int idx, const std::wstring& t, HFONT f) {
        int w = textW(f, t) + s(24);
        chips_.push_back({{x - w, ty, x, ty + th}, k, idx});
        x -= w + s(8);
    };
    add(ChipKind::Open, 0, L"Open\u2026", fonts_.uiBold);
    std::wstring pauseText = paused_ ? L"\u25B6 Resume" : L"\u23F8 Live";
    add(ChipKind::Pause, 0, pauseText, fonts_.uiBold);

    std::wstring cnt = view_ ? std::to_wstring(view_->size()) + L" / " + std::to_wstring(model_->size()) : L"";
    if (!regexError_.empty()) cnt = widen(regexError_);
    int cw = std::min<int>(textW(fonts_.uiSmall, cnt) + s(8), s(320));
    countRc_ = {x - cw, toolbarRc_.top, x, toolbarRc_.bottom};
    x -= cw + s(8);

    if (model_ && model_->multiFile()) {
        for (int i = static_cast<int>(model_->sourceCount()) - 1; i >= 0; --i)
            add(ChipKind::Source, i, widen(model_->source(static_cast<std::uint16_t>(i)).tag), fonts_.uiSmallBold);
    }
    add(ChipKind::Regex, 0, L".*", fonts_.mono);
}

void MainWindow::paintTop(HDC dc, const RECT& client) {
    SetBkMode(dc, TRANSPARENT);
    // Header-Band
    theme::fillRect(dc, headerRc_, theme::kHeader);
    SetTextColor(dc, theme::kHeaderTx);
    std::wstring title, sub;
    if (files_.empty()) {
        title = L"\U0001F50D LogViewer";
        sub = L"Open a file (Ctrl+O) or drop log files here. Hold Ctrl while dropping to add files.";
    } else {
        title = L"\U0001F50D ";
        for (std::size_t i = 0; i < files_.size(); ++i) {
            if (i) title += L" + ";
            title += files_[i].filename().wstring();
        }
        const auto& procs = model_->pool(FilterColumn::Process);
        if (procs.size() == 1) sub = widen(procs.value(0));
        else if (procs.size() > 1) sub = std::to_wstring(procs.size()) + L" processes";
        if (!model_->firstTimeText().empty())
            sub += L"  |  " + widen(model_->firstTimeText()) + L" \u2013 " + widen(model_->lastTimeText());
        sub += L"  |  " + std::to_wstring(model_->pool(FilterColumn::Thread).size()) + L" threads";
        std::wstring enc;
        for (std::uint16_t i = 0; i < model_->sourceCount(); ++i) {
            auto& src = model_->source(i);
            if (!enc.empty()) enc += L", ";
            enc += src.encoding ? widen(lv::encodingName(*src.encoding)) : L"?";
            if (!src.error.empty()) enc += L" (" + widen(src.tag) + L": " + widen(src.error) + L")";
        }
        sub += L"  |  " + enc;
        if (loading()) {
            auto p = model_->progress();
            const double mb = 1024.0 * 1024.0;
            wchar_t buf[160];
            double secs = static_cast<double>(GetTickCount64() - loadStart_) / 1000.0;
            if (p.total)
                swprintf(buf, 160, L"  |  loading %.0f %%  (%.0f / %.0f MB, %.0f MB/s)", p.fraction() * 100.0,
                         static_cast<double>(p.done) / mb, static_cast<double>(p.total) / mb,
                         secs > 0.2 ? static_cast<double>(p.done) / mb / secs : 0.0);
            else
                swprintf(buf, 160, L"  |  loading\u2026");
            sub += buf;
        }
        else if (paused_) sub += L"  |  paused";
        else sub += L"  |  live";
    }
    int left = s(20);
    int limit = (totalRc_.left ? totalRc_.left : headerRc_.right) - s(12);
    RECT t1{left, headerRc_.top + s(6), limit, headerRc_.top + s(30)};
    SelectObject(dc, fonts_.title);
    DrawTextW(dc, title.c_str(), -1, &t1, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    RECT t2{left, t1.bottom, limit, headerRc_.bottom - s(4)};
    SelectObject(dc, fonts_.uiSmall);
    SetTextColor(dc, hex(0xc9d3e0));
    DrawTextW(dc, sub.c_str(), -1, &t2, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (model_) {
        std::wstring tot = std::to_wstring(model_->size()) + L" entries";
        DrawTextW(dc, tot.c_str(), -1, &totalRc_, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_NOPREFIX);
    }
    // Fortschrittsbalken am unteren Rand des Kopfbands
    if (loading()) {
        auto p = model_->progress();
        RECT track{headerRc_.left, headerRc_.bottom - s(3), headerRc_.right, headerRc_.bottom};
        theme::fillRect(dc, track, hex(0x2c4f7c));
        RECT bar = track;
        bar.right = bar.left + static_cast<LONG>((track.right - track.left) * p.fraction());
        theme::fillRect(dc, bar, hex(0x5aa0ff));
    }

    // Toolbar
    theme::fillRect(dc, toolbarRc_, theme::kCard);
    RECT border{0, toolbarRc_.bottom, client.right, toolbarRc_.bottom + 1};
    theme::fillRect(dc, border, theme::kBorder);

    if (view_) {
        std::wstring cnt = regexError_.empty()
                               ? std::to_wstring(view_->size()) + L" / " + std::to_wstring(model_->size())
                               : widen(regexError_);
        SetTextColor(dc, regexError_.empty() ? theme::kText2 : theme::kErrorBad);
        SelectObject(dc, fonts_.uiSmall);
        DrawTextW(dc, cnt.c_str(), -1, &countRc_, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_END_ELLIPSIS);
    }

    for (std::size_t i = 0; i < chips_.size(); ++i) {
        const Chip& c = chips_[i];
        const bool hot = static_cast<int>(i) == hotChip_;
        std::wstring text;
        COLORREF fg = theme::kText2, bg = theme::kCard, br = theme::kBorder;
        HFONT font = fonts_.uiBold;
        switch (c.kind) {
        case ChipKind::Level: {
            auto l = static_cast<Level>(c.index);
            text = widen(lv::levelName(l)) + L": " + std::to_wstring(model_->levelCounts()[l]);
            auto col = theme::levelColors(l);
            font = fonts_.uiSmallBold;
            if (levelExcluded(l)) { fg = hex(0x9fb0c4); bg = theme::kHeader; br = hex(0x5a7494); }
            else { fg = hex(0xffffff); bg = col.fg; br = col.fg; }
            break;
        }
        case ChipKind::Regex: {
            text = L".*";
            font = fonts_.mono;
            bool on = view_ && view_->filter().regex;
            if (on) { fg = theme::kAccent; bg = theme::kAccentL; br = theme::kAccent; }
            break;
        }
        case ChipKind::Source: {
            auto& src = model_->source(static_cast<std::uint16_t>(c.index));
            text = widen(src.tag);
            font = fonts_.uiSmallBold;
            bool off = view_->filter().excluded[fc(FilterColumn::Source)].count(src.tag) > 0;
            auto col = theme::sourceColors(src.colorIndex);
            if (!off) { fg = col.fg; bg = col.bg; br = col.fg; }
            break;
        }
        case ChipKind::Pause:
            text = paused_ ? L"\u25B6 Resume" : L"\u23F8 Live";
            if (paused_) { fg = hex(0xe67c00); bg = hex(0xfff3e0); br = fg; }
            else { fg = theme::kGreen; br = theme::kGreen; }
            if (paused_ && pendingFirst_ && model_) text += L" (+" + std::to_wstring(model_->size() - *pendingFirst_) + L")";
            break;
        case ChipKind::Open:
            text = L"Open\u2026";
            fg = theme::kAccent;
            br = theme::kAccent;
            break;
        }
        if (hot && c.kind != ChipKind::Level && bg == theme::kCard) bg = hex(0xf0f4f8);
        theme::fillRound(dc, c.rc, bg, br, s(c.kind == ChipKind::Level ? 18 : 6));
        SelectObject(dc, font);
        SetTextColor(dc, fg);
        RECT r = c.rc;
        DrawTextW(dc, text.c_str(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    // Splitter
    if (detailOpen_) theme::fillRect(dc, splitRc_, theme::kBorder);
}

int MainWindow::chipAt(POINT p) const {
    for (std::size_t i = 0; i < chips_.size(); ++i)
        if (PtInRect(&chips_[i].rc, p)) return static_cast<int>(i);
    return -1;
}

void MainWindow::onChip(const Chip& c) {
    if (!view_ && c.kind != ChipKind::Open) return;
    switch (c.kind) {
    case ChipKind::Level: toggleLevel(static_cast<Level>(c.index)); break;
    case ChipKind::Regex: {
        auto f = view_->filter();
        f.regex = !f.regex;
        applyFilter(std::move(f));
        break;
    }
    case ChipKind::Source: {
        auto f = view_->filter();
        auto& ex = f.excluded[fc(FilterColumn::Source)];
        const auto& tag = model_->source(static_cast<std::uint16_t>(c.index)).tag;
        if (!ex.erase(tag)) ex.insert(tag);
        applyFilter(std::move(f));
        break;
    }
    case ChipKind::Pause: setPaused(!paused_); break;
    case ChipKind::Open: openFileDialog(); break;
    }
}

namespace {

// TimeDateStamp des eigenen PE-Headers: der Link-Zeitpunkt, wie ihn auch
// tools/WriteBuildInfo.ps1 in LogViewer.version.json schreibt.
std::uint32_t ownLinkTime() {
    auto* base = reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    return nt->FileHeader.TimeDateStamp;
}

// Link-Zeitpunkt in Ortszeit, z.B. "02.12.2026 23:40"; leer, wenn unbekannt.
std::wstring builtText() {
    std::uint32_t lt = ownLinkTime();
    if (!lt) return {};
    std::time_t tt = lt;
    std::tm local{};
    if (localtime_s(&local, &tt) != 0) return {};
    wchar_t buf[64];
    std::wcsftime(buf, std::size(buf), L"%d.%m.%Y %H:%M", &local);
    return buf;
}

std::wstring versionText() {
    std::wstring t = L"LogViewer " VER_WIDEN(VER_VERSION_STR) L"\r\n"
                     L"Branch: " VER_WIDEN(VER_BRANCH) L"\r\n"
                     L"Commit: " VER_WIDEN(VER_COMMIT_FULL) VER_WIDEN(VER_DIRTY_SUFFIX) L"\r\n";
    if (auto b = builtText(); !b.empty()) t += L"Built: " + b + L"\r\n";
    return t;
}

} // namespace

void MainWindow::showAbout() {
    constexpr int kCopy = 100;
    const TASKDIALOG_BUTTON buttons[] = {{kCopy, L"&Copy version info"}};
    std::wstring content = L"Branch: " VER_WIDEN(VER_BRANCH) L"\nCommit: " VER_WIDEN(VER_COMMIT_SHORT);
    if (auto b = builtText(); !b.empty()) content += L"\nBuilt: " + b;
#if VER_DIRTY
    content += L"\n\nBuilt from a working tree with uncommitted changes.";
#endif

    TASKDIALOGCONFIG tdc{sizeof(tdc)};
    tdc.hwndParent = hwnd_;
    tdc.hInstance = GetModuleHandleW(nullptr);
    tdc.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    tdc.dwCommonButtons = TDCBF_OK_BUTTON;
    tdc.pszWindowTitle = L"About LogViewer";
    tdc.pszMainIcon = MAKEINTRESOURCEW(1); // Anwendungs-Icon
    tdc.pszMainInstruction = L"LogViewer " VER_WIDEN(VER_VERSION_STR);
    tdc.pszContent = content.c_str();
    tdc.pszExpandedInformation = L"Commit " VER_WIDEN(VER_COMMIT_FULL);
    tdc.cButtons = static_cast<UINT>(std::size(buttons));
    tdc.pButtons = buttons;
    tdc.nDefaultButton = IDOK;
    int pressed = 0;
    if (SUCCEEDED(TaskDialogIndirect(&tdc, &pressed, nullptr, nullptr)) && pressed == kCopy)
        setClipboard(hwnd_, versionText());
}

void MainWindow::updateTitle() {
    std::wstring t = L"LogViewer";
    if (!files_.empty()) {
        t += L" \u2013 ";
        for (std::size_t i = 0; i < files_.size(); ++i) {
            if (i) t += L" + ";
            t += files_[i].filename().wstring();
        }
    }
    SetWindowTextW(hwnd_, t.c_str());
}

void MainWindow::onDpiChanged(UINT dpi, const RECT* suggested) {
    // Spaltenbreiten in 96-DPI-Einheiten sichern, bevor dpi_ wechselt
    for (std::size_t i = 0; i < listColumns_.size(); ++i)
        colWidth96_[static_cast<std::size_t>(listColumns_[i])] =
            MulDiv(ListView_GetColumnWidth(list_, static_cast<int>(i)), 96, static_cast<int>(dpi_));
    dpi_ = dpi;
    fonts_.create(dpi_);
    SendMessageW(list_, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_.ui.get()), TRUE);
    SendMessageW(search_, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_.ui.get()), TRUE);
    detail_.applyFonts();
    for (std::size_t i = 0; i < listColumns_.size(); ++i)
        ListView_SetColumnWidth(list_, static_cast<int>(i), s(colWidth96_[static_cast<std::size_t>(listColumns_[i])]));
    if (suggested)
        SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
    // Owner-Draw-ListView fragt WM_MEASUREITEM nur bei Groessenaenderung neu ab
    RECT r;
    GetWindowRect(list_, &r);
    SetWindowPos(list_, nullptr, 0, 0, r.right - r.left, r.bottom - r.top + 1, SWP_NOMOVE | SWP_NOZORDER);
    layout();
}

// ============================================================ Aktionen ==

void MainWindow::copySelection() {
    HWND focus = GetFocus();
    wchar_t cls[32] = {};
    if (focus) GetClassNameW(focus, cls, 32);
    if (_wcsicmp(cls, WC_EDITW) == 0) {
        SendMessageW(focus, WM_COPY, 0, 0);
        return;
    }
    auto e = selectedEntry();
    if (!e) return;
    const auto& en = model_->entry(*e);
    std::string line;
    for (Field f : {Field::Time, Field::Process, Field::Thread, Field::Level, Field::Duration, Field::Message,
                    Field::Function, Field::LogSource, Field::Detail}) {
        if (!line.empty()) line += '\t';
        line += en.field(f);
    }
    setClipboard(hwnd_, widenCell(line));
}

void MainWindow::openFileDialog() {
    std::wstring buf(65536, L'\0');
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"Log files (*.log;*.txt;*.csv;*.tsv)\0*.log;*.txt;*.csv;*.tsv\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.lpstrTitle = L"Open log files (select several to merge them)";
    ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    if (!GetOpenFileNameW(&ofn)) return;

    std::vector<std::filesystem::path> files;
    const wchar_t* p = buf.c_str();
    std::wstring first = p;
    p += first.size() + 1;
    if (!*p) {
        files.emplace_back(first);
    } else {
        for (; *p; p += wcslen(p) + 1) files.emplace_back(std::filesystem::path(first) / p);
    }
    loadFiles(std::move(files), false);
}

void MainWindow::openLocation(const std::string& file, int line) {
    std::wstring wf = widen(file);
    if (GetFileAttributesW(wf.c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(hwnd_, (L"File not found:\n" + wf).c_str(), L"LogViewer", MB_ICONINFORMATION);
        return;
    }
    // Editor konfigurierbar: LOGVIEWER_EDITOR, z.B.
    //   code -g "{file}:{line}"      oder   "C:\...\devenv.exe" /Edit "{file}"
    wchar_t env[1024];
    std::wstring tmpl = GetEnvironmentVariableW(L"LOGVIEWER_EDITOR", env, 1024) ? env : L"code -g \"{file}:{line}\"";
    auto repl = [](std::wstring s, const std::wstring& k, const std::wstring& v) {
        for (std::size_t p = s.find(k); p != std::wstring::npos; p = s.find(k, p + v.size())) s.replace(p, k.size(), v);
        return s;
    };
    std::wstring cmd = L"cmd.exe /c \"" + repl(repl(tmpl, L"{file}", wf), L"{line}", std::to_wstring(line)) + L"\"";
    std::thread([cmd, wf]() mutable {
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        DWORD code = 1;
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                           &pi)) {
            WaitForSingleObject(pi.hProcess, 10000);
            GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
        if (code != 0) ShellExecuteW(nullptr, L"open", wf.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }).detach();
}

void MainWindow::openSourceOf(std::uint32_t entry) {
    std::string file;
    int line = 0;
    if (lv::splitLocation(model_->entry(entry).field(Field::LogSource), file, line)) openLocation(file, line);
    else MessageBeep(MB_ICONASTERISK);
}

void MainWindow::loadSettings() {
    DWORD sz = sizeof(colWidth96_);
    std::array<int, lv::kColumnCount> w{};
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"ColumnWidths", RRF_RT_REG_BINARY, nullptr, w.data(), &sz) ==
            ERROR_SUCCESS &&
        sz == sizeof(w))
        for (std::size_t i = 0; i < w.size(); ++i)
            if (w[i] > 10 && w[i] < 4000) colWidth96_[i] = w[i];
    DWORD dw = 0;
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"DetailWidth", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS &&
        dw > 200 && dw < 5000)
        detailWidth96_ = static_cast<int>(dw);
}

void MainWindow::saveSettings() {
    for (std::size_t i = 0; i < listColumns_.size(); ++i)
        colWidth96_[static_cast<std::size_t>(listColumns_[i])] =
            MulDiv(ListView_GetColumnWidth(list_, static_cast<int>(i)), 96, static_cast<int>(dpi_));
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    RegSetValueExW(key, L"ColumnWidths", 0, REG_BINARY, reinterpret_cast<const BYTE*>(colWidth96_.data()),
                   sizeof(colWidth96_));
    DWORD dw = static_cast<DWORD>(detailWidth96_);
    RegSetValueExW(key, L"DetailWidth", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    WINDOWPLACEMENT wp{sizeof(wp)};
    if (GetWindowPlacement(hwnd_, &wp))
        RegSetValueExW(key, L"Placement", 0, REG_BINARY, reinterpret_cast<const BYTE*>(&wp), sizeof(wp));
    RegCloseKey(key);
}

// ======================================================= Nachrichten ==

LRESULT MainWindow::handle(UINT m, WPARAM w, LPARAM l) {
    if (msgTaskbarCreated_ && m == msgTaskbarCreated_) {
        // Taskleisten-Button existiert erst jetzt: Fortschritt im Taskleisten-Icon
        if (!taskbar_ && SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER,
                                                    IID_PPV_ARGS(&taskbar_))))
            taskbar_->HrInit();
        updateTaskbarProgress();
        return 0;
    }
    switch (m) {
    case WM_CREATE: {
        dpi_ = dpiOf(hwnd_);
        fonts_.create(dpi_);
        loadSettings();
        search_ = CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL,
                                  0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdSearch)), GetModuleHandleW(nullptr),
                                  nullptr);
        SendMessageW(search_, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_.ui.get()), FALSE);
        SendMessageW(search_, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(L"Search log\u2026 (Ctrl+F, Ctrl+R = regex)"));
        createList();
        if (HMENU sys = GetSystemMenu(hwnd_, FALSE)) {
            AppendMenuW(sys, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(sys, MF_STRING, kSysAbout, L"&About LogViewer\tF1");
        }
        detail_.create(
            hwnd_, &fonts_, [this](const std::string& f, int ln) { openLocation(f, ln); }, [this] { closeDetail(); },
            [this] {
                detailMax_ = !detailMax_;
                detail_.setMaximized(detailMax_);
                layout();
            });
        layout();
        return 0;
    }
    case WM_SIZE:
        layout();
        return 0;
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(l)->ptMinTrackSize = {s(700), s(400)};
        return 0;
    case WM_DPICHANGED:
        onDpiChanged(HIWORD(w), reinterpret_cast<RECT*>(l));
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd_, &ps);
        RECT rc;
        GetClientRect(hwnd_, &rc);
        // Doppelt gepuffert: nur der obere Bereich + Splitter wird selbst gezeichnet
        int h = toolbarRc_.bottom + 1;
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, std::max<LONG>(1, rc.right), std::max(1, h));
        auto ob = SelectObject(mem, bmp);
        paintTop(mem, rc);
        BitBlt(dc, 0, 0, rc.right, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(bmp);
        DeleteDC(mem);
        if (detailOpen_) theme::fillRect(dc, splitRc_, theme::kBorder);
        if (!list_ || !IsWindowVisible(list_)) {
            RECT rest{0, h, rc.right, rc.bottom};
            theme::fillRect(dc, rest, theme::kCard);
        }
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_MEASUREITEM: {
        auto* mi = reinterpret_cast<MEASUREITEMSTRUCT*>(l);
        if (mi->CtlType == ODT_LISTVIEW) {
            mi->itemHeight = static_cast<UINT>(s(26));
            return TRUE;
        }
        break;
    }
    case WM_DRAWITEM: {
        auto* di = reinterpret_cast<DRAWITEMSTRUCT*>(l);
        if (di->CtlType == ODT_LISTVIEW && di->hwndItem == list_) {
            drawRow(*di);
            return TRUE;
        }
        break;
    }
    case WM_NOTIFY: {
        auto* hdr = reinterpret_cast<NMHDR*>(l);
        if (hdr->hwndFrom == list_) {
            LRESULT r = 0;
            onListNotify(hdr, r);
            return r;
        }
        if (list_ && hdr->hwndFrom == ListView_GetHeader(list_) && hdr->code == HDN_ENDTRACKW)
            InvalidateRect(list_, nullptr, FALSE);
        break;
    }
    case WM_CTLCOLOREDIT:
        if (reinterpret_cast<HWND>(l) == search_ && !regexError_.empty()) {
            SetBkColor(reinterpret_cast<HDC>(w), hex(0xfff5f5));
            SetDCBrushColor(reinterpret_cast<HDC>(w), hex(0xfff5f5));
            return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
        }
        break;
    case WM_SYSCOMMAND:
        if ((w & 0xFFF0) == kSysAbout) {
            showAbout();
            return 0;
        }
        break;
    case WM_COMMAND:
        if (LOWORD(w) == kIdSearch && HIWORD(w) == EN_CHANGE) {
            SetTimer(hwnd_, kTimerSearch, 200, nullptr); // Debounce wie im HTML-Viewer
            return 0;
        }
        switch (LOWORD(w)) {
        case IDM_FIND:
            SetFocus(search_);
            SendMessageW(search_, EM_SETSEL, 0, -1);
            return 0;
        case IDM_OPEN: openFileDialog(); return 0;
        case IDM_RELOAD: loadFiles(files_, false); return 0;
        case IDM_COPY: copySelection(); return 0;
        case IDM_REGEX:
            if (view_) {
                auto f = view_->filter();
                f.regex = !f.regex;
                applyFilter(std::move(f));
            }
            return 0;
        case IDM_PAUSE: setPaused(!paused_); return 0;
        case IDM_DETAIL: detailOpen_ ? closeDetail() : openDetail(); return 0;
        case IDM_ABOUT: showAbout(); return 0;
        case IDM_ESCAPE:
            if (detailOpen_) closeDetail();
            else if (GetFocus() == search_ && GetWindowTextLengthW(search_) > 0) SetWindowTextW(search_, L"");
            else SetFocus(list_);
            return 0;
        }
        break;
    case WM_TIMER:
        if (w == kTimerSearch) {
            KillTimer(hwnd_, kTimerSearch);
            if (view_) {
                int n = GetWindowTextLengthW(search_);
                std::wstring t(static_cast<std::size_t>(n) + 1, L'\0');
                GetWindowTextW(search_, t.data(), n + 1);
                t.resize(static_cast<std::size_t>(n));
                auto f = view_->filter();
                f.search = narrow(t);
                applyFilter(std::move(f));
                InvalidateRect(search_, nullptr, TRUE);
            }
            return 0;
        }
        break;
    case WM_APP_BATCH:
        onBatch(reinterpret_cast<BatchMsg*>(l));
        return 0;
    case WM_SETCURSOR:
        if (reinterpret_cast<HWND>(w) == hwnd_ && LOWORD(l) == HTCLIENT) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(hwnd_, &p);
            if (detailOpen_ && PtInRect(&splitRc_, p)) { SetCursor(LoadCursorW(nullptr, IDC_SIZEWE)); return TRUE; }
            if (chipAt(p) >= 0) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
        }
        break;
    case WM_MOUSEMOVE: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (dragSplit_) {
            RECT rc;
            GetClientRect(hwnd_, &rc);
            int pw = rc.right - (p.x - dragOffset_) - s(5);
            detailWidth96_ = MulDiv(std::max(s(280), pw), 96, static_cast<int>(dpi_));
            layout();
            return 0;
        }
        int hot = chipAt(p);
        if (hot != hotChip_) {
            hotChip_ = hot;
            InvalidateRect(hwnd_, &toolbarRc_, FALSE);
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (hotChip_ >= 0) {
            hotChip_ = -1;
            InvalidateRect(hwnd_, &toolbarRc_, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (detailOpen_ && PtInRect(&splitRc_, p)) {
            dragSplit_ = true;
            dragOffset_ = p.x - splitRc_.left;
            SetCapture(hwnd_);
            return 0;
        }
        if (int i = chipAt(p); i >= 0) {
            Chip c = chips_[static_cast<std::size_t>(i)];
            onChip(c);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (dragSplit_) {
            dragSplit_ = false;
            ReleaseCapture();
        }
        return 0;
    case WM_DROPFILES: {
        HDROP drop = reinterpret_cast<HDROP>(w);
        UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        std::vector<std::filesystem::path> files;
        for (UINT i = 0; i < n; ++i) {
            UINT len = DragQueryFileW(drop, i, nullptr, 0);
            std::wstring f(len + 1, L'\0');
            DragQueryFileW(drop, i, f.data(), len + 1);
            f.resize(len);
            files.emplace_back(f);
        }
        DragFinish(drop);
        bool append = GetKeyState(VK_CONTROL) < 0;
        if (!files.empty()) loadFiles(std::move(files), append);
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE) {
            HWND f = GetFocus();
            if (f && IsChild(hwnd_, f)) lastFocus_ = f;
        }
        break;
    case WM_SETFOCUS:
        SetFocus(lastFocus_ && IsWindow(lastFocus_) && IsChild(hwnd_, lastFocus_) ? lastFocus_ : list_);
        return 0;
    case WM_DESTROY:
        saveSettings();
        watcher_.reset();
        drainBatches(hwnd_);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

} // namespace lvw
