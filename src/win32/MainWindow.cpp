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
#include <utility>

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
constexpr int kIdSidebar = 3;
// Aktionen aus Benachrichtigungen des TreeViews: erst danach ausfuehren, weil sie den Baum neu aufbauen
constexpr UINT kMsgSidebarToggle = WM_APP + 2;   // Checkbox umgeschaltet
constexpr UINT kMsgSidebarDelete = WM_APP + 3;   // Entf
constexpr UINT kMsgSidebarOpenRecent = WM_APP + 4; // Klick/Enter auf einen Eintrag im Verlauf

bool isFilterNode(const SidebarRef& r) {
    return r.kind == SidebarRef::Kind::Quick || r.kind == SidebarRef::Kind::Rule;
}
bool isLogNode(const SidebarRef& r) { return r.kind == SidebarRef::Kind::Doc || isFilterNode(r); }
constexpr UINT_PTR kTimerSearch = 1;

enum Cmd : WORD {
    IDM_FIND = 40001, IDM_OPEN, IDM_RELOAD, IDM_COPY, IDM_ESCAPE, IDM_REGEX, IDM_PAUSE, IDM_DETAIL, IDM_ABOUT,
    IDM_PASTE, IDM_SIDEBAR, IDM_CLOSE, IDM_NEXT, IDM_PREV,
};

// Eintrag im Systemmenue: < 0xF000 und die unteren 4 Bit frei (WM_SYSCOMMAND maskiert sie)
constexpr UINT kSysAbout = 0x0010;

constexpr int kDefaultWidth[lv::kColumnCount] = {55, 105, 72, 155, 155, 68, 190, 380, 300, 260, 110, 110, 64};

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
    for (std::size_t i = 0; i < lv::kColumnCount; ++i) colWidth96_[i] = efColWidth96_[i] = kDefaultWidth[i];
    // EfConnector: Zeit mit Datum, Operation/Ressource und Argumente/Query breiter
    efColWidth96_[static_cast<std::size_t>(Column::Time)] = 165;
    efColWidth96_[static_cast<std::size_t>(Column::Function)] = 260;
    efColWidth96_[static_cast<std::size_t>(Column::Message)] = 520;
}

const std::string MainWindow::kNoError;

MainWindow::~MainWindow() {
    for (std::size_t i = 0; i < ws_.size(); ++i) static_cast<Doc&>(ws_.at(i)).watcher.reset();
    if (taskbar_) taskbar_->Release();
    if (accel_) DestroyAcceleratorTable(accel_);
}

bool MainWindow::create(std::vector<std::filesystem::path> files, std::optional<lv::Encoding> forced, bool merge,
                        int nCmdShow) {
    forced_ = forced;
    registerClass(kClass, CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS, nullptr);

    ACCEL acc[] = {
        {FVIRTKEY | FCONTROL, 'F', IDM_FIND},     {FVIRTKEY | FCONTROL, 'O', IDM_OPEN},
        {FVIRTKEY, VK_F5, IDM_RELOAD},            {FVIRTKEY | FCONTROL, 'C', IDM_COPY},
        {FVIRTKEY, VK_ESCAPE, IDM_ESCAPE},        {FVIRTKEY | FCONTROL, 'R', IDM_REGEX},
        {FVIRTKEY, VK_PAUSE, IDM_PAUSE},          {FVIRTKEY | FCONTROL, 'P', IDM_PAUSE},
        {FVIRTKEY | FCONTROL, 'D', IDM_DETAIL},   {FVIRTKEY, VK_F1, IDM_ABOUT},
        {FVIRTKEY | FCONTROL, 'V', IDM_PASTE},    {FVIRTKEY | FCONTROL, 'B', IDM_SIDEBAR},
        {FVIRTKEY | FCONTROL, 'W', IDM_CLOSE},    {FVIRTKEY | FCONTROL, VK_F4, IDM_CLOSE},
        {FVIRTKEY | FCONTROL, VK_TAB, IDM_NEXT},  {FVIRTKEY | FCONTROL | FSHIFT, VK_TAB, IDM_PREV},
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
    if (!files.empty()) openFiles(std::move(files), merge ? Open::Merge : Open::Separate);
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

MainWindow::Doc* MainWindow::docByGeneration(unsigned gen) {
    for (std::size_t i = 0; i < ws_.size(); ++i) {
        auto& d = static_cast<Doc&>(ws_.at(i));
        if (d.generation == gen) return &d;
    }
    return nullptr;
}

void MainWindow::openFiles(std::vector<std::filesystem::path> files, Open mode) {
    if (files.empty()) return;
    if (mode == Open::AddToActive && !doc()) mode = Open::Merge;

    if (mode == Open::AddToActive) {
        Doc& d = *doc();
        if (d.addFiles(files)) reloadDoc(d);
        recent_.touch(d.files());
        recentChanged();
        return;
    }

    if (doc()) doc()->anchor = snapshot();
    unsigned last = 0;
    auto openOne = [&](std::vector<std::filesystem::path> group) {
        recent_.touch(group);
        // Schon offen (genau diese Datei bzw. Dateien)? Dann nur dorthin wechseln.
        for (std::size_t i = 0; i < ws_.size(); ++i)
            if (lv::sameEntry(ws_.at(i).files(), group)) {
                last = ws_.at(i).id();
                return;
            }
        auto d = std::make_unique<Doc>(std::move(group), forced_);
        Doc& ref = static_cast<Doc&>(ws_.add(std::move(d), false));
        startWatcher(ref);
        last = ref.id();
    };
    if (mode == Open::Merge) openOne(std::move(files));
    else
        for (auto& f : files) openOne({std::move(f)});

    ws_.activate(last);
    bindActive();
    recentChanged();   // speichert den Verlauf und baut die Seitenleiste neu auf
    showActiveDoc();
}

// ============================================================ Verlauf ==

void MainWindow::loadRecent() {
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"RecentFiles", RRF_RT_REG_SZ, nullptr, nullptr, &bytes) !=
            ERROR_SUCCESS ||
        bytes < sizeof(wchar_t))
        return;
    std::wstring w(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"RecentFiles", RRF_RT_REG_SZ, nullptr, w.data(), &bytes) !=
        ERROR_SUCCESS)
        return;
    w.resize(wcsnlen(w.c_str(), w.size()));
    recent_.deserialize(narrow(w));
    refreshRecent();
}

void MainWindow::saveRecent() {
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    std::wstring w = widen(recent_.serialize());
    RegSetValueExW(key, L"RecentFiles", 0, REG_SZ, reinterpret_cast<const BYTE*>(w.c_str()),
                   static_cast<DWORD>((w.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
}

void MainWindow::refreshRecent() {
    // Eintrag gilt als fehlend, wenn keine seiner Dateien mehr da ist (grau in der Seitenleiste)
    recentMissing_.assign(recent_.size(), 0);
    for (std::size_t i = 0; i < recent_.size(); ++i) {
        bool any = false;
        for (const auto& f : recent_[i]) any = any || GetFileAttributesW(f.c_str()) != INVALID_FILE_ATTRIBUTES;
        recentMissing_[i] = any ? 0 : 1;
    }
    sidebar_.setRecent(&recent_, recentMissing_);
}

void MainWindow::recentChanged() {
    saveRecent();
    refreshRecent();
    sidebar_.rebuild(ws_);
    InvalidateRect(hwnd_, &sideCapRc_, FALSE);
}

void MainWindow::openRecent(std::size_t index, Open mode) {
    if (index >= recent_.size()) return;
    std::vector<std::filesystem::path> files;
    std::wstring missing;
    for (const auto& f : recent_[index]) {
        if (GetFileAttributesW(f.c_str()) != INVALID_FILE_ATTRIBUTES) files.push_back(f);
        else missing += L"\n" + f.wstring();
    }
    if (files.empty()) {
        MessageBoxW(hwnd_, (L"File not found, removed from the history:" + missing).c_str(), L"LogViewer",
                    MB_ICONINFORMATION);
        recent_.remove(index);
        recentChanged();
        return;
    }
    if (!missing.empty())
        MessageBoxW(hwnd_, (L"Some files of this log were not found and are skipped:" + missing).c_str(), L"LogViewer",
                    MB_ICONINFORMATION);
    openFiles(std::move(files), mode == Open::AddToActive ? Open::AddToActive : Open::Merge);
}

void MainWindow::removeMissingRecent() {
    if (recent_.prune([](const std::filesystem::path& p) {
            return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
        }))
        recentChanged();
}

void MainWindow::clearRecent() {
    if (recent_.empty()) return;
    if (MessageBoxW(hwnd_, L"Clear the list of recently opened logs?", L"LogViewer", MB_ICONQUESTION | MB_YESNO) !=
        IDYES)
        return;
    recent_.clear();
    recentChanged();
}

void MainWindow::openMenu(POINT screenPt) {
    // Klick auf "Open…": Dialog und die zuletzt geoeffneten Logs
    enum { MDialog = 1, MRemoveMissing, MClear, MFirst = 100 };
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, MDialog, L"Open log files\u2026\tCtrl+O");
    if (!recent_.empty()) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        for (std::size_t i = 0; i < recent_.size(); ++i) {
            std::wstring t = (i < 9 ? L"&" + std::to_wstring(i + 1) + L"  " : L"    ") +
                             widen(lv::RecentFiles::label(recent_[i]));
            // Ordner dahinter, damit gleichnamige Logs unterscheidbar sind
            t += L"\t" + recent_[i].front().parent_path().wstring();
            UINT flags = MF_STRING | (i < recentMissing_.size() && recentMissing_[i] ? MF_GRAYED : 0);
            AppendMenuW(m, flags, MFirst + static_cast<UINT>(i), t.c_str());
        }
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, MRemoveMissing, L"Remove missing files from history");
        AppendMenuW(m, MF_STRING, MClear, L"Clear history");
    }
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, screenPt.x, screenPt.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    if (cmd == MDialog) openFileDialog();
    else if (cmd == MRemoveMissing) removeMissingRecent();
    else if (cmd == MClear) clearRecent();
    else if (cmd >= MFirst) openRecent(static_cast<std::size_t>(cmd - MFirst), Open::Merge);
}

void MainWindow::startWatcher(Doc& d) {
    d.watcher.reset();
    d.sourceSeen.assign(d.files().size(), 0);
    d.sourcesSeen = 0;
    d.lastFlush = 0;
    d.loadStart = GetTickCount64();
    if (d.files().empty()) return;
    // Nachzuegler des alten Watchers erkennt onBatch an der Generation
    d.generation = ++generation_;
    d.watcher = std::make_unique<Watcher>(hwnd_, d.model(), d.generation);
}

void MainWindow::reloadDoc(Doc& d) {
    const bool active = &d == doc();
    d.watcher.reset();
    if (active) closeDetail();
    d.reset();
    startWatcher(d);
    if (active) {
        bindActive();
        showActiveDoc();
    }
    sidebar_.updateDoc(d, active);
}

void MainWindow::closeDoc(unsigned id) {
    const bool wasActive = doc() && doc()->id() == id;
    if (wasActive) closeDetail();
    if (Doc* d = static_cast<Doc*>(ws_.find(id))) d->watcher.reset();
    ws_.close(id);
    if (wasActive) {
        bindActive();
        showActiveDoc();
    }
    sidebar_.rebuild(ws_);
}

void MainWindow::activateDoc(unsigned id) {
    if (doc() && doc()->id() == id) return;
    if (!ws_.find(id)) return;
    if (doc()) {
        doc()->anchor = snapshot();
        sidebar_.updateDoc(*doc(), false);
    }
    ws_.activate(id);
    bindActive();
    showActiveDoc();
    sidebar_.updateDoc(*doc(), true);
    sidebar_.selectDoc(id);
}

void MainWindow::bindActive() {
    model_ = doc() ? &doc()->model() : nullptr;
    view_ = doc() ? &doc()->view() : nullptr;
}

void MainWindow::showActiveDoc() {
    if (popup_) DestroyWindow(popup_);
    clickToggle_.reset();
    setupColumns();            // Datei-Spalte nur bei zusammengefuehrten Logs
    if (Doc* d = doc()) {
        if (!d->paused && d->hasPending()) d->flush();
        // Tabelle erst leeren: restore() scrollt relativ zur aktuellen Position
        ListView_SetItemCountEx(list_, 0, 0);
        restore(d->anchor, Keep::Anchor);
        if (detailOpen_) {
            if (auto e = selectedEntry()) detail_.show(*model_, *e);
            else closeDetail();
        }
    } else {
        closeDetail();
        ListView_SetItemCountEx(list_, 0, 0);
    }
    syncSearchBox();
    updateHeaderMarkers();
    updateTitle();
    updateTaskbarProgress();
    layout();
    InvalidateRect(list_, nullptr, FALSE);
}

void MainWindow::syncSearchBox() {
    std::wstring want = view_ ? widen(view_->filter().search) : std::wstring{};
    int n = GetWindowTextLengthW(search_);
    std::wstring cur(static_cast<std::size_t>(n) + 1, L'\0');
    GetWindowTextW(search_, cur.data(), n + 1);
    cur.resize(static_cast<std::size_t>(n));
    if (cur == want) return;
    KillTimer(hwnd_, kTimerSearch);
    suppressSearch_ = true;
    SetWindowTextW(search_, want.c_str());
    suppressSearch_ = false;
    InvalidateRect(search_, nullptr, TRUE);
}

void MainWindow::onBatch(BatchMsg* raw) {
    std::unique_ptr<BatchMsg> msg(raw);
    Doc* d = docByGeneration(msg->generation);
    if (!d || msg->source >= d->model().sourceCount()) return;
    if (d->watcher) d->watcher->batchConsumed();
    const bool active = d == doc();

    if (!d->sourceSeen[msg->source]) {
        d->sourceSeen[msg->source] = 1;
        ++d->sourcesSeen;
    }
    Snapshot snap = active ? snapshot() : d->anchor;
    auto r = d->apply(msg->source, std::move(msg->batch));
    // Format erst nach den ersten Bytes bekannt (TSV vs. EfConnector SOAP/REST): Spalten anpassen
    if (active && model_->format() != listFormat_) setupColumns();
    // Vorlaeufiger EfConnector-Eintrag hat seine Antwort bekommen: offene Details auffrischen
    if (active && r.updated && detailOpen_) detail_.refresh(*model_);

    if (r.invalidated) {
        // Eintraege wurden entfernt -> die gemerkten Eintragsindizes zeigen ins Leere
        snap.selected.reset();
        snap.top.reset();
        if (active) {
            if (detailOpen_) detail_.clear();
            restore(snap, Keep::Anchor);
        } else {
            d->anchor = snap;
        }
    }
    // Beim Laden grosser Dateien die Tabelle hoechstens jede Sekunde nachziehen
    // (appendFrom ist O(n) fuer den Merge); der letzte Block wird sofort uebernommen.
    const bool throttled = loading(*d) && GetTickCount64() - d->lastFlush < 1000;
    if (d->hasPending() && !d->paused && !throttled) {
        if (active) {
            flushView(snap);
        } else {
            d->flush();
            d->lastFlush = GetTickCount64();
        }
        sidebar_.updateDoc(*d, active);
    } else if (!loading(*d) && r.added == 0) {
        sidebar_.updateDoc(*d, active);
    }
    if (active) {
        InvalidateRect(hwnd_, &headerRc_, FALSE);
        InvalidateRect(hwnd_, &toolbarRc_, FALSE);
        updateTaskbarProgress();
    }
}

void MainWindow::flushView(const Snapshot& snap) {
    Doc* d = doc();
    if (!d) return;
    d->flush();
    d->lastFlush = GetTickCount64();
    restore(snap, Keep::Anchor);
}

bool MainWindow::loading(const Doc& d) {
    return d.sourcesSeen < d.model().sourceCount() || d.model().progress().loading();
}

bool MainWindow::loading() const { return doc() && loading(*doc()); }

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

void MainWindow::applyFilter(lv::FilterState f, std::optional<SidebarRef> select) {
    Doc* d = doc();
    if (!d) return;
    Snapshot snap = snapshot();
    d->setFilter(std::move(f));
    restore(snap, Keep::Selection);
    updateHeaderMarkers();
    syncSearchBox();
    sidebar_.rebuild(ws_, select);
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
    Doc* d = doc();
    if (!d) return;
    d->paused = p;
    if (!p && d->hasPending()) flushView(snapshot());
    sidebar_.updateDoc(*d, true);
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
        widths96()[static_cast<std::size_t>(listColumns_[i])] =
            MulDiv(ListView_GetColumnWidth(list_, static_cast<int>(i)), 96, static_cast<int>(dpi_));

    SendMessageW(list_, WM_SETREDRAW, FALSE, 0);
    while (ListView_DeleteColumn(list_, 0)) {}
    listColumns_.clear();
    bool multi = model_ && model_->multiFile();
    listFormat_ = model_ ? model_->format() : lv::LogFormat::Tsv;
    for (Column c : lv::columnsFor(listFormat_, multi)) {
        const auto i = static_cast<std::size_t>(c);
        std::wstring title = widen(lv::columnTitle(c, listFormat_));
        LVCOLUMNW col{};
        col.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        col.fmt = (c == Column::Duration ? LVCFMT_RIGHT : LVCFMT_LEFT) |
                  (lv::filterColumnOf(c) ? LVCFMT_SPLITBUTTON : 0);
        col.cx = s(widths96()[i]);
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
        std::wstring title = widen(lv::columnTitle(c, listFormat_));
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
    case Column::Status: {   // HTTP-Status gruen, Fehler rot, fehlende Antwort orange
        auto txt = widenCell(e.field(Field::Status));
        if (txt.empty()) return;
        theme::Pair colors = e.level == Level::Error   ? theme::levelColors(Level::Error)
                             : e.level == Level::Warning ? theme::levelColors(Level::Warning)
                                                         : theme::Pair{theme::kGreen, hex(0xe8f5e9)};
        badge(txt, colors, 48);
        return;
    }
    case Column::Method: {
        auto txt = widenCell(e.field(Field::Method));
        if (!txt.empty()) badge(txt, theme::levelColors(Level::Debug), 40);
        return;
    }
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

    std::wstring text = widenCell(view_->cellText(e, col));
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
        hwnd_, r, widen(lv::columnTitle(col, listFormat_)), view_->distinctValues(f), fonts_.ui,
        [this, f](std::set<std::string> excluded) {
            auto st = view_->filter();
            st.excluded[fc(f)] = std::move(excluded);
            applyFilter(std::move(st));
        },
        [this] { popup_ = nullptr; });
}

// ======================================================== Seitenleiste ==

template <class F>
void MainWindow::editFilter(const SidebarRef& ref, F edit, std::optional<SidebarRef> select) {
    activateDoc(ref.doc);
    Doc* d = doc();
    if (!d || d->id() != ref.doc) return;
    lv::FilterState f = d->view().filter();
    if (!edit(f)) {
        MessageBeep(MB_OK);
        return;
    }
    applyFilter(std::move(f), select ? select : std::optional<SidebarRef>(ref));
}

void MainWindow::onSidebarNotify(NMHDR* hdr, LRESULT& result) {
    switch (hdr->code) {
    case TVN_SELCHANGEDW: {
        if (sidebar_.building()) break;
        auto* nm = reinterpret_cast<NMTREEVIEWW*>(hdr);
        if (auto r = sidebar_.refOf(nm->itemNew.hItem); r && isLogNode(*r)) activateDoc(r->doc);
        break;
    }
    case TVN_ITEMEXPANDEDW:
        sidebar_.onExpanded(*reinterpret_cast<NMTREEVIEWW*>(hdr));
        break;
    case TVN_ITEMCHANGINGW: {
        // Nur Filter haben Checkboxen; die Leertaste wuerde sonst eine einblenden
        auto* nm = reinterpret_cast<NMTVITEMCHANGE*>(hdr);
        if (sidebar_.building() || !((nm->uStateOld ^ nm->uStateNew) & TVIS_STATEIMAGEMASK)) break;
        auto r = sidebar_.refOf(nm->hItem);
        if (r && !isFilterNode(*r)) result = TRUE;
        break;
    }
    case TVN_ITEMCHANGEDW: {
        auto* nm = reinterpret_cast<NMTVITEMCHANGE*>(hdr);
        if (sidebar_.building() || !((nm->uStateOld ^ nm->uStateNew) & TVIS_STATEIMAGEMASK)) break;
        auto r = sidebar_.refOf(nm->hItem);
        if (!r || !isFilterNode(*r)) break;
        // Baum nicht innerhalb seiner eigenen Benachrichtigung neu aufbauen
        pendingToggle_ = r;
        PostMessageW(hwnd_, kMsgSidebarToggle, 0, 0);
        break;
    }
    case NM_CUSTOMDRAW:
        result = sidebar_.customDraw(*reinterpret_cast<NMTVCUSTOMDRAW*>(hdr));
        break;
    case TVN_GETINFOTIPW: {
        // Tooltip: kompletter Filter als Text (so, wie er kopiert wird) bzw. die Dateipfade
        auto* tip = reinterpret_cast<NMTVGETINFOTIPW*>(hdr);
        auto r = sidebar_.refOf(tip->hItem);
        if (!r || tip->cchTextMax <= 0) break;
        if (r->kind == SidebarRef::Kind::Recent && r->recent < recent_.size()) {
            std::wstring text;
            for (const auto& p : recent_[r->recent]) text += (text.empty() ? L"" : L"\n") + p.wstring();
            wcsncpy_s(tip->pszText, static_cast<std::size_t>(tip->cchTextMax), text.c_str(), _TRUNCATE);
            break;
        }
        auto* d = isLogNode(*r) ? ws_.find(r->doc) : nullptr;
        if (!d) break;
        std::wstring text;
        const auto& f = d->view().filter();
        if (r->kind == SidebarRef::Kind::Doc) {
            for (const auto& p : d->files()) text += (text.empty() ? L"" : L"\n") + p.wstring();
        } else if (r->kind == SidebarRef::Kind::Quick) {
            text = widen(lv::serialize(lv::quickPartNode(f, r->quick)));
        } else if (auto* n = lv::nodeAt(f.rules, r->path)) {
            text = widen(lv::serialize(*n));
        }
        wcsncpy_s(tip->pszText, static_cast<std::size_t>(tip->cchTextMax), text.c_str(), _TRUNCATE);
        break;
    }
    // Rechtsklick/Kontextmenue-Taste: der TreeView schickt danach WM_CONTEXTMENU (siehe handle)
    case TVN_KEYDOWN: {
        auto* kd = reinterpret_cast<NMTVKEYDOWN*>(hdr);
        if (kd->wVKey == VK_DELETE) {
            if (auto r = sidebar_.selected()) {
                pendingDelete_ = r;
                PostMessageW(hwnd_, kMsgSidebarDelete, 0, 0);
            }
            result = 1;
        } else if (kd->wVKey == VK_RETURN) {
            auto r = sidebar_.selected();
            if (r && r->kind == SidebarRef::Kind::Recent) {
                pendingRecent_ = r->recent;
                PostMessageW(hwnd_, kMsgSidebarOpenRecent, 0, 0);
            } else {
                SetFocus(list_);
            }
            result = 1;
        }
        break;
    }
    case NM_CLICK: {
        // Ein Klick auf einen Eintrag im Verlauf oeffnet ihn (nicht beim Auf-/Zuklappen)
        POINT p;
        GetCursorPos(&p);
        TVHITTESTINFO hit{};
        hit.pt = p;
        ScreenToClient(sidebar_.hwnd(), &hit.pt);
        HTREEITEM item = TreeView_HitTest(sidebar_.hwnd(), &hit);
        if (!item || !(hit.flags & (TVHT_ONITEM | TVHT_ONITEMRIGHT))) break;
        if (auto r = sidebar_.refOf(item); r && r->kind == SidebarRef::Kind::Recent) {
            pendingRecent_ = r->recent;
            PostMessageW(hwnd_, kMsgSidebarOpenRecent, 0, 0);
        }
        break;
    }
    }
}

void MainWindow::onSidebarToggle(const SidebarRef& ref) {
    if (ref.kind == SidebarRef::Kind::Rule) {
        editFilter(ref, [&](lv::FilterState& f) {
            auto* n = lv::nodeAt(f.rules, ref.path);
            if (!n) return false;
            n->enabled = !n->enabled;
            return true;
        });
    } else if (ref.kind == SidebarRef::Kind::Quick) {
        // Schnellfilter haben keinen Aus-Zustand: als deaktivierte Regel uebernehmen
        SidebarRef sel{SidebarRef::Kind::Rule, ref.doc, {}, {0}};
        editFilter(ref, [&](lv::FilterState& f) {
            auto i = lv::pinQuickPart(f, ref.quick);
            f.rules[i].enabled = false;
            return true;
        }, sel);
    }
}

void MainWindow::deleteSidebarNode(const SidebarRef& ref) {
    switch (ref.kind) {
    case SidebarRef::Kind::Doc:
        closeDoc(ref.doc);
        break;
    case SidebarRef::Kind::Quick:
        editFilter(ref, [&](lv::FilterState& f) {
            lv::clearQuickPart(f, ref.quick);
            return true;
        });
        break;
    case SidebarRef::Kind::Rule:
        editFilter(ref, [&](lv::FilterState& f) { return lv::removeAt(f.rules, ref.path); });
        break;
    case SidebarRef::Kind::Recent:
        if (recent_.remove(ref.recent)) recentChanged();
        break;
    case SidebarRef::Kind::RecentHeader:
        clearRecent();
        break;
    }
}

void MainWindow::copyFilter(const SidebarRef& ref) {
    auto* d = ws_.find(ref.doc);
    if (!d) return;
    const auto& f = d->view().filter();
    std::optional<lv::FilterNode> n;
    switch (ref.kind) {
    case SidebarRef::Kind::Doc: n = lv::combinedFilter(f); break;
    case SidebarRef::Kind::Quick: n = lv::quickPartNode(f, ref.quick); break;
    case SidebarRef::Kind::Rule:
        if (auto* p = lv::nodeAt(f.rules, ref.path)) n = *p;
        break;
    case SidebarRef::Kind::RecentHeader:
    case SidebarRef::Kind::Recent:
        break;
    }
    if (n) setClipboard(hwnd_, widen(lv::serialize(*n)));
}

std::optional<lv::FilterNode> MainWindow::clipboardFilter(bool explain) {
    std::string text;
    if (IsClipboardFormatAvailable(CF_UNICODETEXT) && OpenClipboard(hwnd_)) {
        if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
            if (auto* p = static_cast<const wchar_t*>(GlobalLock(h))) {
                text = narrow(p);
                GlobalUnlock(h);
            }
        }
        CloseClipboard();
    }
    std::string err;
    auto n = lv::parseFilter(text, &err);
    if (!n && explain) {
        std::wstring msg = L"The clipboard does not contain a LogViewer filter.\n\n" + widen(err) +
                           L"\n\nCopy a filter from the sidebar (Ctrl+C), or paste text like:\n"
                           L"and(level not in [\"TRACE\"], or(text \"hotkey\", regex \"clip(board)?\"))";
        MessageBoxW(hwnd_, msg.c_str(), L"Paste filter", MB_ICONINFORMATION);
    }
    return n;
}

void MainWindow::pasteFilter(std::optional<SidebarRef> ref, std::optional<lv::Combine> op) {
    if (!ref) {
        if (!doc()) return;
        ref = SidebarRef{SidebarRef::Kind::Doc, doc()->id()};
    }
    auto node = clipboardFilter(true);
    if (!node) return;
    const SidebarRef target = *ref;
    if (!op || target.kind == SidebarRef::Kind::Doc) {
        editFilter(target, [&](lv::FilterState& f) {
            lv::appendRule(f.rules, std::move(*node));
            return true;
        }, SidebarRef{SidebarRef::Kind::Doc, target.doc});
        return;
    }
    if (target.kind == SidebarRef::Kind::Rule) {
        editFilter(target, [&](lv::FilterState& f) {
            return lv::combineAt(f.rules, target.path, std::move(*node), *op).has_value();
        });
    } else {
        editFilter(target, [&](lv::FilterState& f) {
            auto i = lv::pinQuickPart(f, target.quick);
            return lv::combineAt(f.rules, {i}, std::move(*node), *op).has_value();
        }, SidebarRef{SidebarRef::Kind::Rule, target.doc, {}, {0}});
    }
}

void MainWindow::sidebarMenu(POINT pt, bool fromKeyboard) {
    HWND tree = sidebar_.hwnd();
    HTREEITEM item = fromKeyboard ? TreeView_GetSelection(tree) : sidebar_.itemAt(pt);
    if (fromKeyboard) {
        RECT r{};
        if (item && TreeView_GetItemRect(tree, item, &r, TRUE)) pt = {r.left, r.bottom};
        ClientToScreen(tree, &pt);
    }
    auto ref = sidebar_.refOf(item);

    enum {
        MOpen = 1, MToggle, MNegate, MCopy, MPasteAdd, MPasteAnd, MPasteOr, MNextAnd, MNextOr, MSwitchOp, MUngroup,
        MRemove, MCopyAll, MClearAll, MAddFiles, MReload, MPause, MClose,
    };
    HMENU m = CreatePopupMenu();
    if (!ref) {
        AppendMenuW(m, MF_STRING, MOpen, L"Open log files…\tCtrl+O");
        int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
        DestroyMenu(m);
        if (cmd == MOpen) openFileDialog();
        return;
    }
    TreeView_SelectItem(tree, item); // aktiviert das Log
    if (!isLogNode(*ref)) {
        enum { ROpen = 1, RAdd, RRemove, RRemoveMissing, RClear };
        if (ref->kind == SidebarRef::Kind::Recent) {
            const bool missing = ref->recent < recentMissing_.size() && recentMissing_[ref->recent];
            AppendMenuW(m, MF_STRING | (missing ? MF_GRAYED : 0), ROpen, L"Open\tEnter");
            AppendMenuW(m, MF_STRING | (missing || !doc() ? MF_GRAYED : 0), RAdd, L"Add to the current log");
            AppendMenuW(m, MF_STRING, RRemove, L"Remove from history\tDel");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        }
        AppendMenuW(m, MF_STRING, RRemoveMissing, L"Remove missing files from history");
        AppendMenuW(m, MF_STRING, RClear, L"Clear history");
        int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
        DestroyMenu(m);
        switch (cmd) {
        case ROpen: openRecent(ref->recent, Open::Merge); break;
        case RAdd: openRecent(ref->recent, Open::AddToActive); break;
        case RRemove: deleteSidebarNode(*ref); break;
        case RRemoveMissing: removeMissingRecent(); break;
        case RClear: clearRecent(); break;
        }
        return;
    }
    if (!ws_.find(ref->doc)) {
        DestroyMenu(m);
        return;
    }
    const auto& f = ws_.find(ref->doc)->view().filter();
    const UINT paste = clipboardFilter(false) ? MF_STRING : MF_STRING | MF_GRAYED;

    if (ref->kind == SidebarRef::Kind::Doc) {
        AppendMenuW(m, paste, MPasteAdd, L"Paste filter\tCtrl+V");
        AppendMenuW(m, MF_STRING, MCopyAll, L"Copy all filters\tCtrl+C");
        AppendMenuW(m, MF_STRING, MClearAll, L"Clear all filters");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, MAddFiles, L"Add files to this log…");
        AppendMenuW(m, MF_STRING, MReload, L"Reload\tF5");
        AppendMenuW(m, MF_STRING, MPause, paused() ? L"Resume" : L"Pause");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, MClose, L"Close log\tCtrl+W");
    } else {
        const lv::FilterNode* node = ref->kind == SidebarRef::Kind::Rule ? lv::nodeAt(f.rules, ref->path) : nullptr;
        const bool enabled = node ? node->enabled : true;
        // Spalten-Schnellfilter sind Ausschlusslisten, also negiert
        const bool negated = node ? node->negate : !ref->quick.search;
        AppendMenuW(m, MF_STRING | (enabled ? MF_CHECKED : 0), MToggle, L"Enabled\tSpace");
        AppendMenuW(m, MF_STRING | (negated ? MF_CHECKED : 0), MNegate, L"Negate (NOT)");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, MCopy, L"Copy filter\tCtrl+C");
        AppendMenuW(m, paste, MPasteAnd, L"Paste and combine with AND");
        AppendMenuW(m, paste, MPasteOr, L"Paste and combine with OR");
        AppendMenuW(m, paste, MPasteAdd, L"Paste as separate filter\tCtrl+V");
        if (node) {
            lv::FilterPath next = ref->path;
            ++next.back();
            const UINT hasNext = lv::nodeAt(f.rules, next) ? MF_STRING : MF_STRING | MF_GRAYED;
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(m, hasNext, MNextAnd, L"Combine with next filter (AND)");
            AppendMenuW(m, hasNext, MNextOr, L"Combine with next filter (OR)");
            if (node->isGroup()) {
                auto copy = f.rules;
                const UINT canUngroup = lv::ungroupAt(copy, ref->path) ? MF_STRING : MF_STRING | MF_GRAYED;
                AppendMenuW(m, MF_STRING, MSwitchOp, node->op == lv::Combine::And ? L"Switch to OR" : L"Switch to AND");
                AppendMenuW(m, canUngroup, MUngroup, L"Ungroup");
            }
        }
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, MRemove, L"Remove filter\tDel");
    }
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(m);

    const SidebarRef r = *ref;
    // Schnellfilter vor strukturellen Aenderungen als erste Regel uebernehmen
    auto onNode = [&](auto fn) {
        if (r.kind == SidebarRef::Kind::Rule) {
            editFilter(r, [&](lv::FilterState& st) {
                auto* n = lv::nodeAt(st.rules, r.path);
                return n && fn(*n);
            });
        } else {
            editFilter(r, [&](lv::FilterState& st) {
                auto i = lv::pinQuickPart(st, r.quick);
                return fn(st.rules[i]);
            }, SidebarRef{SidebarRef::Kind::Rule, r.doc, {}, {0}});
        }
    };
    switch (cmd) {
    case MToggle: onSidebarToggle(r); break;
    case MNegate: onNode([](lv::FilterNode& n) { n.negate = !n.negate; return true; }); break;
    case MCopy:
    case MCopyAll: copyFilter(r); break;
    case MPasteAdd: pasteFilter(r, std::nullopt); break;
    case MPasteAnd: pasteFilter(r, lv::Combine::And); break;
    case MPasteOr: pasteFilter(r, lv::Combine::Or); break;
    case MNextAnd:
    case MNextOr: {
        auto op = cmd == MNextAnd ? lv::Combine::And : lv::Combine::Or;
        editFilter(r, [&](lv::FilterState& st) { return lv::combineWithNext(st.rules, r.path, op).has_value(); });
        break;
    }
    case MSwitchOp:
        onNode([](lv::FilterNode& n) {
            n.op = n.op == lv::Combine::And ? lv::Combine::Or : lv::Combine::And;
            return true;
        });
        break;
    case MUngroup: editFilter(r, [&](lv::FilterState& st) { return lv::ungroupAt(st.rules, r.path); }); break;
    case MRemove: deleteSidebarNode(r); break;
    case MClearAll: editFilter(r, [](lv::FilterState& st) { st = lv::FilterState{}; return true; }); break;
    case MAddFiles: openFileDialog(Open::AddToActive); break;
    case MReload:
        if (doc()) reloadDoc(*doc());
        break;
    case MPause: setPaused(!paused()); break;
    case MClose: closeDoc(r.doc); break;
    }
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

    // Suchfeld fuellt den Platz zwischen Seitenleisten-Knopf und den Chips
    int chipsLeft = rc.right - s(12);
    int searchLeft = s(14);
    for (auto& c : chips_) {
        if (c.kind == ChipKind::Sidebar && c.rc.top >= toolbarRc_.top && c.rc.bottom <= toolbarRc_.bottom)
            searchLeft = c.rc.right + s(8);
        else if (c.kind != ChipKind::Level && c.kind != ChipKind::Sidebar)
            chipsLeft = std::min<int>(chipsLeft, c.rc.left);
    }
    chipsLeft = std::min<int>(chipsLeft, countRc_.left);
    int eh = s(28);
    MoveWindow(search_, searchLeft, toolbarRc_.top + (s(44) - eh) / 2, std::max(s(120), chipsLeft - s(10) - searchLeft),
               eh, TRUE);

    int h = std::max<int>(0, rc.bottom - top);
    // Seitenleiste links
    int x0 = 0;
    if (sidebarVisible_) {
        int sw = std::clamp(s(sidebarWidth96_), s(140), std::max(s(140), static_cast<int>(rc.right) - s(400)));
        int cap = s(30);
        sideCapRc_ = {0, top, sw, top + cap};
        MoveWindow(sidebar_.hwnd(), 0, top + cap, sw, std::max(0, h - cap), TRUE);
        if (!IsWindowVisible(sidebar_.hwnd())) ShowWindow(sidebar_.hwnd(), SW_SHOWNA);
        sideSplitRc_ = {sw, top, sw + s(5), rc.bottom};
        x0 = sideSplitRc_.right;
        // Zuklapp-Knopf in der Titelzeile der Seitenleiste
        int bw = s(26);
        chips_.push_back({{sw - bw - s(6), top + (cap - s(22)) / 2, sw - s(6), top + (cap - s(22)) / 2 + s(22)},
                          ChipKind::Sidebar, 1});
    } else {
        sideCapRc_ = {};
        sideSplitRc_ = {};
        if (IsWindowVisible(sidebar_.hwnd())) ShowWindow(sidebar_.hwnd(), SW_HIDE);
    }
    const int width = std::max(0, static_cast<int>(rc.right) - x0);

    if (detailOpen_ && detailMax_) {
        MoveWindow(list_, x0, top, 0, h, TRUE);
        splitRc_ = {};
        MoveWindow(detail_.hwnd(), x0, top, width, h, TRUE);
    } else if (detailOpen_) {
        int pw = std::clamp(s(detailWidth96_), s(280), std::max(s(280), width - s(300)));
        int split = s(5);
        int lw = std::max(0, width - pw - split);
        MoveWindow(list_, x0, top, lw, h, TRUE);
        splitRc_ = {x0 + lw, top, x0 + lw + split, rc.bottom};
        MoveWindow(detail_.hwnd(), x0 + lw + split, top, pw, h, TRUE);
    } else {
        MoveWindow(list_, x0, top, width, h, TRUE);
        splitRc_ = {};
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::setSidebarVisible(bool v) {
    sidebarVisible_ = v;
    layout();
    if (v) SetFocus(sidebar_.hwnd());
    else if (GetFocus() == sidebar_.hwnd()) SetFocus(list_);
}

void MainWindow::paintSidebarCaption(HDC dc) {
    if (!sidebarVisible_) return;
    theme::fillRect(dc, sideCapRc_, theme::kBg);
    RECT line{sideCapRc_.left, sideCapRc_.bottom - 1, sideCapRc_.right, sideCapRc_.bottom};
    theme::fillRect(dc, line, theme::kBorder);
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, fonts_.uiSmallBold);
    SetTextColor(dc, theme::kText2);
    RECT t{sideCapRc_.left + s(12), sideCapRc_.top, sideCapRc_.right - s(36), sideCapRc_.bottom};
    std::wstring cap = L"OPEN LOGS";
    if (ws_.size() > 1) cap += L" (" + std::to_wstring(ws_.size()) + L")";
    DrawTextW(dc, cap.c_str(), -1, &t, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    for (std::size_t i = 0; i < chips_.size(); ++i) {
        const Chip& c = chips_[i];
        if (c.kind != ChipKind::Sidebar || c.index != 1) continue;
        const bool hot = static_cast<int>(i) == hotChip_;
        theme::fillRound(dc, c.rc, hot ? hex(0xdde3ea) : theme::kBg, hot ? theme::kBorder : theme::kBg, s(6));
        SelectObject(dc, fonts_.uiBold);
        SetTextColor(dc, theme::kText2);
        RECT r = c.rc;
        DrawTextW(dc, L"\u00AB", -1, &r, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
    }
    theme::fillRect(dc, sideSplitRc_, theme::kBorder);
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
    // links: Seitenleiste ein-/ausblenden
    chips_.push_back({{s(14), ty, s(14) + s(34), ty + th}, ChipKind::Sidebar, 0});
    x = rc.right - s(14);
    auto add = [&](ChipKind k, int idx, const std::wstring& t, HFONT f) {
        int w = textW(f, t) + s(24);
        chips_.push_back({{x - w, ty, x, ty + th}, k, idx});
        x -= w + s(8);
    };
    add(ChipKind::Open, 0, L"Open\u2026", fonts_.uiBold);
    std::wstring pauseText = paused() ? L"\u25B6 Resume" : L"\u23F8 Live";
    add(ChipKind::Pause, 0, pauseText, fonts_.uiBold);

    std::wstring cnt = view_ ? std::to_wstring(view_->size()) + L" / " + std::to_wstring(model_->size()) : L"";
    if (!regexError().empty()) cnt = widen(regexError());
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
    if (!doc()) {
        title = L"\U0001F50D LogViewer";
        sub = L"Open a file (Ctrl+O) or drop log files here. Hold Ctrl while dropping to merge them into the current log.";
    } else {
        title = L"\U0001F50D " + widen(doc()->title());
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
            double secs = static_cast<double>(GetTickCount64() - doc()->loadStart) / 1000.0;
            if (p.total)
                swprintf(buf, 160, L"  |  loading %.0f %%  (%.0f / %.0f MB, %.0f MB/s)", p.fraction() * 100.0,
                         static_cast<double>(p.done) / mb, static_cast<double>(p.total) / mb,
                         secs > 0.2 ? static_cast<double>(p.done) / mb / secs : 0.0);
            else
                swprintf(buf, 160, L"  |  loading\u2026");
            sub += buf;
        }
        else if (paused()) sub += L"  |  paused";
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
        std::wstring cnt = regexError().empty()
                               ? std::to_wstring(view_->size()) + L" / " + std::to_wstring(model_->size())
                               : widen(regexError());
        SetTextColor(dc, regexError().empty() ? theme::kText2 : theme::kErrorBad);
        SelectObject(dc, fonts_.uiSmall);
        DrawTextW(dc, cnt.c_str(), -1, &countRc_, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_END_ELLIPSIS);
    }

    for (std::size_t i = 0; i < chips_.size(); ++i) {
        const Chip& c = chips_[i];
        if (c.kind == ChipKind::Sidebar && c.index == 1) continue; // in paintSidebarCaption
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
            text = paused() ? L"\u25B6 Resume" : L"\u23F8 Live";
            if (paused()) { fg = hex(0xe67c00); bg = hex(0xfff3e0); br = fg; }
            else { fg = theme::kGreen; br = theme::kGreen; }
            if (paused() && doc()->hasPending()) text += L" (+" + std::to_wstring(doc()->pendingCount()) + L")";
            break;
        case ChipKind::Sidebar:
            text = L"\u2630";
            font = fonts_.uiBold;
            if (sidebarVisible_) { fg = theme::kAccent; bg = theme::kAccentL; br = theme::kAccent; }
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
    if (!view_ && c.kind != ChipKind::Open && c.kind != ChipKind::Sidebar) return;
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
    case ChipKind::Pause: setPaused(!paused()); break;
    case ChipKind::Open: {
        POINT p{c.rc.left, c.rc.bottom};
        ClientToScreen(hwnd_, &p);
        openMenu(p);
        break;
    }
    case ChipKind::Sidebar: setSidebarVisible(!sidebarVisible_); break;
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
    if (doc()) t += L" \u2013 " + widen(doc()->title());
    SetWindowTextW(hwnd_, t.c_str());
}

void MainWindow::onDpiChanged(UINT dpi, const RECT* suggested) {
    // Spaltenbreiten in 96-DPI-Einheiten sichern, bevor dpi_ wechselt
    for (std::size_t i = 0; i < listColumns_.size(); ++i)
        widths96()[static_cast<std::size_t>(listColumns_[i])] =
            MulDiv(ListView_GetColumnWidth(list_, static_cast<int>(i)), 96, static_cast<int>(dpi_));
    dpi_ = dpi;
    fonts_.create(dpi_);
    SendMessageW(list_, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_.ui.get()), TRUE);
    SendMessageW(search_, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_.ui.get()), TRUE);
    detail_.applyFonts();
    sidebar_.setFont(fonts_.ui);
    for (std::size_t i = 0; i < listColumns_.size(); ++i)
        ListView_SetColumnWidth(list_, static_cast<int>(i), s(widths96()[static_cast<std::size_t>(listColumns_[i])]));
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
    if (focus && focus == sidebar_.hwnd()) {
        if (auto r = sidebar_.selected()) copyFilter(*r);
        return;
    }
    auto e = selectedEntry();
    if (!e) return;
    const auto& en = model_->entry(*e);
    std::string line;
    if (lv::isEfConnector(model_->format())) {
        // sichtbare Spalten, wie in der Tabelle
        for (Column c : listColumns_) {
            if (!line.empty()) line += '\t';
            line += view_->cellText(en, c);
        }
    } else {
        for (Field f : {Field::Time, Field::Process, Field::Thread, Field::Level, Field::Duration, Field::Message,
                        Field::Function, Field::LogSource, Field::Detail}) {
            if (!line.empty()) line += '\t';
            line += en.field(f);
        }
    }
    setClipboard(hwnd_, widenCell(line));
}

void MainWindow::openFileDialog(Open mode) {
    std::wstring buf(65536, L'\0');
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = hwnd_;
    ofn.lpstrFilter = L"Log files (*.log;*.txt;*.csv;*.tsv)\0*.log;*.txt;*.csv;*.tsv\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.lpstrTitle = mode == Open::AddToActive ? L"Add log files to the current log (merged by time)"
                                               : L"Open log files (each opens as its own log)";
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
    openFiles(std::move(files), mode);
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
    // Aeltere Versionen hatten weniger Spalten: gespeicherten Anfang uebernehmen
    auto loadWidths = [](const wchar_t* name, std::array<int, lv::kColumnCount>& out) {
        std::array<int, lv::kColumnCount> w{};
        DWORD sz = sizeof(w);
        if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, name, RRF_RT_REG_BINARY, nullptr, w.data(), &sz) != ERROR_SUCCESS ||
            sz % sizeof(int) != 0)
            return;
        for (std::size_t i = 0; i < sz / sizeof(int) && i < w.size(); ++i)
            if (w[i] > 10 && w[i] < 4000) out[i] = w[i];
    };
    loadWidths(L"ColumnWidths", colWidth96_);
    loadWidths(L"EfColumnWidths", efColWidth96_);
    DWORD sz = 0;
    DWORD dw = 0;
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"DetailWidth", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS &&
        dw > 200 && dw < 5000)
        detailWidth96_ = static_cast<int>(dw);
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"SidebarWidth", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS &&
        dw >= 100 && dw < 3000)
        sidebarWidth96_ = static_cast<int>(dw);
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"SidebarVisible", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS)
        sidebarVisible_ = dw != 0;
}

void MainWindow::saveSettings() {
    for (std::size_t i = 0; i < listColumns_.size(); ++i)
        widths96()[static_cast<std::size_t>(listColumns_[i])] =
            MulDiv(ListView_GetColumnWidth(list_, static_cast<int>(i)), 96, static_cast<int>(dpi_));
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    RegSetValueExW(key, L"ColumnWidths", 0, REG_BINARY, reinterpret_cast<const BYTE*>(colWidth96_.data()),
                   sizeof(colWidth96_));
    RegSetValueExW(key, L"EfColumnWidths", 0, REG_BINARY, reinterpret_cast<const BYTE*>(efColWidth96_.data()),
                   sizeof(efColWidth96_));
    DWORD dw = static_cast<DWORD>(detailWidth96_);
    RegSetValueExW(key, L"DetailWidth", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = static_cast<DWORD>(sidebarWidth96_);
    RegSetValueExW(key, L"SidebarWidth", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = sidebarVisible_ ? 1 : 0;
    RegSetValueExW(key, L"SidebarVisible", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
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
        sidebar_.create(hwnd_, kIdSidebar, fonts_.ui);
        loadRecent();
        sidebar_.rebuild(ws_); // Verlauf schon vor dem ersten Laden zeigen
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
        paintSidebarCaption(dc);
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
        if (hdr->hwndFrom == sidebar_.hwnd()) {
            LRESULT r = 0;
            onSidebarNotify(hdr, r);
            return r;
        }
        if (list_ && hdr->hwndFrom == ListView_GetHeader(list_) && hdr->code == HDN_ENDTRACKW)
            InvalidateRect(list_, nullptr, FALSE);
        break;
    }
    case WM_CTLCOLOREDIT:
        if (reinterpret_cast<HWND>(l) == search_ && !regexError().empty()) {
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
            if (suppressSearch_) return 0;
            SetTimer(hwnd_, kTimerSearch, 200, nullptr); // Debounce wie im HTML-Viewer
            return 0;
        }
        switch (LOWORD(w)) {
        case IDM_FIND:
            SetFocus(search_);
            SendMessageW(search_, EM_SETSEL, 0, -1);
            return 0;
        case IDM_OPEN: openFileDialog(); return 0;
        case IDM_RELOAD:
            if (doc()) reloadDoc(*doc());
            return 0;
        case IDM_COPY: copySelection(); return 0;
        case IDM_REGEX:
            if (view_) {
                auto f = view_->filter();
                f.regex = !f.regex;
                applyFilter(std::move(f));
            }
            return 0;
        case IDM_PAUSE: setPaused(!paused()); return 0;
        case IDM_DETAIL: detailOpen_ ? closeDetail() : openDetail(); return 0;
        case IDM_ABOUT: showAbout(); return 0;
        case IDM_PASTE: {
            HWND focus = GetFocus();
            wchar_t cls[32] = {};
            if (focus) GetClassNameW(focus, cls, 32);
            if (_wcsicmp(cls, WC_EDITW) == 0) SendMessageW(focus, WM_PASTE, 0, 0);
            else pasteFilter(focus == sidebar_.hwnd() ? sidebar_.selected() : std::nullopt, std::nullopt);
            return 0;
        }
        case IDM_SIDEBAR: setSidebarVisible(!sidebarVisible_); return 0;
        case IDM_CLOSE:
            if (doc()) closeDoc(doc()->id());
            return 0;
        case IDM_NEXT:
        case IDM_PREV:
            if (ws_.size() > 1) {
                std::size_t i = *ws_.indexOf(doc()->id());
                std::size_t n = ws_.size();
                activateDoc(ws_.at(LOWORD(w) == IDM_NEXT ? (i + 1) % n : (i + n - 1) % n).id());
            }
            return 0;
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
                std::string text = narrow(t);
                if (text == f.search) return 0;
                f.search = std::move(text);
                applyFilter(std::move(f));
                InvalidateRect(search_, nullptr, TRUE);
            }
            return 0;
        }
        break;
    case WM_APP_BATCH:
        onBatch(reinterpret_cast<BatchMsg*>(l));
        return 0;
    case kMsgSidebarToggle:
        if (auto r = std::exchange(pendingToggle_, std::nullopt)) onSidebarToggle(*r);
        return 0;
    case kMsgSidebarOpenRecent:
        if (auto i = std::exchange(pendingRecent_, std::nullopt)) openRecent(*i, Open::Merge);
        return 0;
    case kMsgSidebarDelete:
        if (auto r = std::exchange(pendingDelete_, std::nullopt)) deleteSidebarNode(*r);
        return 0;
    case WM_CONTEXTMENU:
        if (reinterpret_cast<HWND>(w) == sidebar_.hwnd()) {
            // lParam == -1: per Tastatur (Umschalt+F10, Menuetaste)
            sidebarMenu({GET_X_LPARAM(l), GET_Y_LPARAM(l)}, l == -1);
            return 0;
        }
        break;
    case WM_SETCURSOR:
        if (reinterpret_cast<HWND>(w) == hwnd_ && LOWORD(l) == HTCLIENT) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(hwnd_, &p);
            if ((detailOpen_ && PtInRect(&splitRc_, p)) || (sidebarVisible_ && PtInRect(&sideSplitRc_, p))) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
            if (chipAt(p) >= 0) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
        }
        break;
    case WM_MOUSEMOVE: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (drag_ == Drag::Detail) {
            RECT rc;
            GetClientRect(hwnd_, &rc);
            int pw = rc.right - (p.x - dragOffset_) - s(5);
            detailWidth96_ = MulDiv(std::max(s(280), pw), 96, static_cast<int>(dpi_));
            layout();
            return 0;
        }
        if (drag_ == Drag::Sidebar) {
            sidebarWidth96_ = MulDiv(std::max(s(140), static_cast<int>(p.x - dragOffset_)), 96, static_cast<int>(dpi_));
            layout();
            return 0;
        }
        int hot = chipAt(p);
        if (hot != hotChip_) {
            hotChip_ = hot;
            InvalidateRect(hwnd_, &toolbarRc_, FALSE);
            InvalidateRect(hwnd_, &sideCapRc_, FALSE);
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (hotChip_ >= 0) {
            hotChip_ = -1;
            InvalidateRect(hwnd_, &toolbarRc_, FALSE);
            InvalidateRect(hwnd_, &sideCapRc_, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (detailOpen_ && PtInRect(&splitRc_, p)) {
            drag_ = Drag::Detail;
            dragOffset_ = p.x - splitRc_.left;
            SetCapture(hwnd_);
            return 0;
        }
        if (sidebarVisible_ && PtInRect(&sideSplitRc_, p)) {
            drag_ = Drag::Sidebar;
            dragOffset_ = p.x - sideSplitRc_.left;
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
        if (drag_ != Drag::None) {
            drag_ = Drag::None;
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
        // Strg: in das aktive Log einmischen, sonst je Datei ein neues Log
        bool merge = GetKeyState(VK_CONTROL) < 0;
        if (!files.empty()) openFiles(std::move(files), merge ? Open::AddToActive : Open::Separate);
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
        for (std::size_t i = 0; i < ws_.size(); ++i) static_cast<Doc&>(ws_.at(i)).watcher.reset();
        drainBatches(hwnd_);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

} // namespace lvw
