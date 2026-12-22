/**
 * @file MainWindow.cpp
 * @brief Main window: documents, table, selection, sidebar, layout, painting, messages.
 */

#include "MainWindow.h"

#include "AboutDialog.h"
#include "CommandLine.h"
#include "DragDrop.h"
#include "Editor.h"
#include "FilterPopup.h"
#include "Resource.h"
#include "Shortcuts.h"
#include "SingleInstance.h"
#include "Touch.h"
#include "Updater.h"

#include <commdlg.h>
#include <shellapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <bit>
#include <cstring>
#include <ctime>
#include <iterator>
#include <thread>
#include <utility>

namespace lvw {

using lv::Column;
using lv::Field;
using lv::FilterColumn;
using lv::Level;

namespace {

constexpr const wchar_t* kClass = kMainWindowClass; // a second start finds the window by it
constexpr wchar_t kRegKey[] = L"Software\\LogViewer";
constexpr int kIdList = 1;
constexpr int kIdSidebar = 3;
constexpr int kIdToolbar = 4;
constexpr int kIdFind = 5;
constexpr int kIdLogFilter = 6;
constexpr std::size_t kAskFiles = 200;   // more logs from folders than this: ask before opening them
// Actions from TreeView notifications: run them afterwards via a posted message, because they rebuild the tree
constexpr UINT kMsgSidebarToggle = WM_APP + 2;   // checkbox toggled
constexpr UINT kMsgSidebarDelete = WM_APP + 3;   // Del
constexpr UINT kMsgSidebarOpenRecent = WM_APP + 4; // click/Enter on an entry of the history
constexpr UINT kMsgSidebarDrop = WM_APP + 5;     // drop: carried out after DoDragDrop has returned
constexpr UINT kMsgOpenRequests = WM_APP + 6;   // files from a second start: opened after WM_COPYDATA has returned
constexpr UINT kMsgSidebarEdit = WM_APP + 7;    // double-click/Enter on a filter: edit it
constexpr UINT kMsgSidebarRename = WM_APP + 8;  // in-place edit of a text rule finished
constexpr UINT kMsgToolbarActions = WM_APP + 9; // "Open"/"Close" stand for another command: after the toolbar's own message

// Commands of the dropdown menus that become the default of "Open" and "Close".
// The registry stores the index: only append.
constexpr WORD kOpenActions[] = {IDM_OPEN, IDM_OPEN_LOG_FOLDER, IDM_OPEN_EDITOR, IDM_OPEN_FOLDER};
constexpr WORD kCloseActions[] = {IDM_CLOSE, IDM_CLOSE_ALL};

/// Sidebar node of a filter (quick filter or rule)?
bool isFilterNode(const SidebarRef& r) {
    return r.kind == SidebarRef::Kind::Quick || r.kind == SidebarRef::Kind::Rule;
}
/// Sidebar node belonging to an open log (the log itself, one of its files or filters)?
bool isLogNode(const SidebarRef& r) {
    return r.kind == SidebarRef::Kind::Doc || r.kind == SidebarRef::Kind::File || isFilterNode(r);
}
constexpr UINT_PTR kTimerFind = 2;        // search field typed: search after a short pause
constexpr UINT_PTR kTimerFindCount = 3;   // view changed: count the matches again
constexpr UINT_PTR kTimerZoomMenu = 4;    // click on the zoom field: its menu, unless a double click follows
constexpr UINT_PTR kTimerDragScroll = 0x5E1;   // on the ListView: auto-scroll while dragging a selection
constexpr UINT_PTR kTimerDocMarks = 5;    // logs marked with Shift+arrow keys: show them after a short pause
constexpr UINT_PTR kTimerDocHold = 0x5E2;     // on the TreeView: button held on a log long enough to select
constexpr UINT_PTR kTimerDocScroll = 0x5E3;   // on the TreeView: auto-scroll while selecting logs
constexpr UINT kHoldMs = 300;             // as TouchGestures: rest this long, then drag = select
constexpr UINT_PTR kListSubclass = 1;
constexpr UINT_PTR kHeaderSubclass = 2;   // on the column header (touch mode)

// System menu entries: < 0xF000 and the low 4 bits free (WM_SYSCOMMAND masks them)
constexpr UINT kSysAbout = 0x0010;
constexpr UINT kSysUpdates = 0x0020;
constexpr UINT kSysThemeSystem = 0x0030;   // theme submenu: System, Light, Dark in this order
constexpr UINT kSysThemeLight = 0x0040;
constexpr UINT kSysThemeDark = 0x0050;
constexpr UINT kSysSettings = 0x0060;

/// System menu command of a theme choice, and back.
constexpr UINT sysCommandOf(theme::Mode m) {
    return m == theme::Mode::Light ? kSysThemeLight : m == theme::Mode::Dark ? kSysThemeDark : kSysThemeSystem;
}
std::optional<theme::Mode> themeOfSysCommand(UINT cmd) {
    switch (cmd) {
    case kSysThemeSystem: return theme::Mode::System;
    case kSysThemeLight: return theme::Mode::Light;
    case kSysThemeDark: return theme::Mode::Dark;
    default: return std::nullopt;
    }
}

/// Appends the three theme choices as radio items with the commands @p first, @p first + @p step, ...
void appendThemeItems(HMENU m, UINT first, UINT step) {
    const theme::Mode modes[] = {theme::Mode::System, theme::Mode::Light, theme::Mode::Dark};
    const wchar_t* names[] = {L"Use &Windows setting", L"&Light", L"&Dark"};
    for (int i = 0; i < 3; ++i) {
        const UINT id = first + static_cast<UINT>(i) * step;
        AppendMenuW(m, MF_STRING, id, names[i]);
        if (modes[i] == theme::mode()) CheckMenuRadioItem(m, id, id, id, MF_BYCOMMAND);
    }
}

/// Default column widths at 96 DPI, indexed by lv::Column.
constexpr int kDefaultWidth[lv::kColumnCount] = {55, 105, 72, 155, 155, 68, 190, 380, 300, 260, 110, 110, 64};

/// Order of the level badges in the header band: the most severe first, where the eye lands.
constexpr Level kBadgeOrder[] = {Level::Fatal, Level::Error, Level::Warning, Level::Info, Level::Debug, Level::Trace};

/// Puts Unicode text on the clipboard.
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

/// Puts file paths on the clipboard, one per line.
void copyPaths(HWND owner, const std::vector<std::filesystem::path>& files) {
    std::wstring text;
    for (const auto& f : files) {
        if (!text.empty()) text += L"\r\n";
        text += f.wstring();
    }
    if (!text.empty()) setClipboard(owner, text);
}

/// Chip for the source chips that do not fit in the header band.
std::wstring moreSources(int n) { return L"+" + std::to_wstring(n); }

/// 12345678 -> "12,345,678"
std::wstring grouped(std::size_t n) {
    std::wstring t = std::to_wstring(n);
    for (int i = static_cast<int>(t.size()) - 3; i > 0; i -= 3) t.insert(static_cast<std::size_t>(i), L",");
    return t;
}

std::wstring plural(std::size_t n, const wchar_t* one, const wchar_t* many) {
    return grouped(n) + L" " + (n == 1 ? one : many);
}

/// Number with at most 3 decimals, without trailing zeros.
std::wstring number(double v) {
    wchar_t buf[64];
    swprintf(buf, 64, L"%.3f", v);
    std::wstring t = buf;
    while (!t.empty() && t.back() == L'0') t.pop_back();
    if (!t.empty() && t.back() == L'.') t.pop_back();
    return t;
}

/// Time span in ms: "850 ms", "12.5 s", "1:02:03.456".
std::wstring timeSpan(std::int64_t ms) {
    if (ms < 1000) return std::to_wstring(ms) + L" ms";
    if (ms < 60000) return number(static_cast<double>(ms) / 1000.0) + L" s";
    wchar_t buf[64];
    const auto h = ms / 3600000, m = ms / 60000 % 60, sec = ms / 1000 % 60, f = ms % 1000;
    if (h) swprintf(buf, 64, L"%lld:%02lld:%02lld.%03lld", static_cast<long long>(h), static_cast<long long>(m),
                    static_cast<long long>(sec), static_cast<long long>(f));
    else swprintf(buf, 64, L"%lld:%02lld.%03lld", static_cast<long long>(m), static_cast<long long>(sec),
                  static_cast<long long>(f));
    return buf;
}

bool isEdit(HWND h) {
    wchar_t cls[32] = {};
    if (h) GetClassNameW(h, cls, 32);
    return _wcsicmp(cls, WC_EDITW) == 0;
}

} // namespace

MainWindow::MainWindow() {
    for (std::size_t i = 0; i < lv::kColumnCount; ++i)
        colWidth96_[i] = efColWidth96_[i] = brColWidth96_[i] = sqlColWidth96_[i] = txtColWidth96_[i] = kDefaultWidth[i];
    // EfConnector: time with date, operation/resource and arguments/query wider
    efColWidth96_[static_cast<std::size_t>(Column::Time)] = 165;
    efColWidth96_[static_cast<std::size_t>(Column::Function)] = 260;
    efColWidth96_[static_cast<std::size_t>(Column::Message)] = 520;
    // BrServer: time with date; category and client are short, the message carries the information
    brColWidth96_[static_cast<std::size_t>(Column::Time)] = 165;
    brColWidth96_[static_cast<std::size_t>(Column::Process)] = 60;
    brColWidth96_[static_cast<std::size_t>(Column::Thread)] = 70;
    brColWidth96_[static_cast<std::size_t>(Column::Function)] = 130;
    brColWidth96_[static_cast<std::size_t>(Column::Message)] = 520;
    brColWidth96_[static_cast<std::size_t>(Column::Detail)] = 190;
    brColWidth96_[static_cast<std::size_t>(Column::LogSource)] = 130;
    // SQLite: time with date; process and thread are numbers, the operation is short
    // ("Command(Dbx.SQL)"), the statement gets the rest
    sqlColWidth96_[static_cast<std::size_t>(Column::Time)] = 165;
    sqlColWidth96_[static_cast<std::size_t>(Column::Process)] = 60;
    sqlColWidth96_[static_cast<std::size_t>(Column::Thread)] = 70;
    sqlColWidth96_[static_cast<std::size_t>(Column::Duration)] = 90;
    sqlColWidth96_[static_cast<std::size_t>(Column::Function)] = 140;
    sqlColWidth96_[static_cast<std::size_t>(Column::Message)] = 640;
    // Text log: time with date, then only level and message
    txtColWidth96_[static_cast<std::size_t>(Column::Time)] = 150;
    txtColWidth96_[static_cast<std::size_t>(Column::Message)] = 900;
}

const std::string MainWindow::kNoError;

MainWindow::~MainWindow() {
    temp_.reset();
    for (std::size_t i = 0; i < ws_.size(); ++i) static_cast<Doc&>(ws_.at(i)).watcher.reset();
    if (taskbar_) taskbar_->Release();
    if (accel_) DestroyAcceleratorTable(accel_);
}

bool MainWindow::create(std::vector<std::vector<std::filesystem::path>> logs, std::optional<lv::Encoding> forced,
                        int nCmdShow) {
    forced_ = forced;
    registerClass(kClass, CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS, nullptr);

    accel_ = createAcceleratorTable(); // Shortcuts.cpp; also the source of the list in the About dialog, so both cannot drift apart
    msgTaskbarCreated_ = RegisterWindowMessageW(L"TaskbarButtonCreated");

    CreateWindowExW(WS_EX_ACCEPTFILES, kClass, L"LogViewer", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT,
                    CW_USEDEFAULT, 1600, 900, nullptr, nullptr, GetModuleHandleW(nullptr), this);
    if (!hwnd_) return false;
    // Files from a second start even if this instance runs elevated (UIPI would drop WM_COPYDATA)
    ChangeWindowMessageFilterEx(hwnd_, WM_COPYDATA, MSGFLT_ALLOW, nullptr);

    // Window position from the registry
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
    for (auto& group : logs) {
        const Open mode = group.size() > 1 ? Open::Merge : Open::Separate;
        openFiles(std::move(group), mode);
    }
    SetFocus(list_);

    // Looks for newer builds in the update source of this machine, see Updater.h
    updater::Host host;
    host.window = hwnd_;
    host.changed = [this] { onUpdaterChanged(); };
    host.restartArguments = [this] { return restartArguments(); };
    updater::start(std::move(host));
    return true;
}

bool MainWindow::preTranslate(MSG& m) {
    if (popup_ && IsWindow(popup_) && (m.hwnd == popup_ || IsChild(popup_, m.hwnd)))
        return IsDialogMessageW(popup_, &m) != 0;
    // In-place edit of a text rule: Enter/Esc/Ctrl+C/Ctrl+V/Ctrl+A belong to the edit control
    if (HWND edit = sidebar_.hwnd() ? TreeView_GetEditControl(sidebar_.hwnd()) : nullptr; edit && m.hwnd == edit)
        return false;
    // The undocked details use the shortcuts of the main window too (Ctrl+C, Ctrl+A, Esc, Ctrl+D, ...)
    HWND frame = detailFrame_.hwnd();
    if (hwnd_ && (m.hwnd == hwnd_ || IsChild(hwnd_, m.hwnd) || (frame && (m.hwnd == frame || IsChild(frame, m.hwnd)))))
        return TranslateAcceleratorW(hwnd_, accel_, &m) != 0;
    return false;
}

// ============================================================== Data ==

MainWindow::Doc* MainWindow::docByGeneration(unsigned gen) {
    if (temp_ && temp_->generation == gen) return temp_.get();
    for (std::size_t i = 0; i < ws_.size(); ++i) {
        auto& d = static_cast<Doc&>(ws_.at(i));
        if (d.generation == gen) return &d;
    }
    return nullptr;
}

std::vector<std::filesystem::path> MainWindow::expandFolders(std::vector<std::filesystem::path> files) {
    std::vector<std::filesystem::path> out;
    std::wstring none;
    std::size_t found = 0;
    for (auto& f : files) {
        std::error_code ec;
        if (!std::filesystem::is_directory(f, ec)) {
            out.push_back(std::move(f));
            continue;
        }
        auto logs = lv::logFilesIn(f);
        if (logs.empty()) none += L"\n" + f.wstring();
        found += logs.size();
        std::move(logs.begin(), logs.end(), std::back_inserter(out));
    }
    if (!none.empty())
        MessageBoxW(hwnd_, (L"No log files (*.log, *.txt, *.csv, *.tsv) in this folder:" + none).c_str(), L"LogViewer",
                    MB_ICONINFORMATION);
    // Every log is read completely and has its own reader thread
    if (found > kAskFiles &&
        MessageBoxW(hwnd_, (L"Open " + grouped(found) + L" log files?").c_str(), L"LogViewer",
                    MB_ICONQUESTION | MB_YESNO) != IDYES)
        out.clear();
    return out;
}

void MainWindow::openFiles(std::vector<std::filesystem::path> files, Open mode) {
    files = expandFolders(std::move(files));
    if (files.empty()) return;
    endTempView();   // the opened log (or the one files are added to) is shown
    if (mode == Open::AddToActive && !doc()) mode = Open::Merge;

    if (mode == Open::AddToActive) {
        Doc& d = *doc();
        if (d.addFiles(files)) reloadDoc(d);
        // The merged file set is a new history entry; it keeps the filter of the log
        recent_.touch(d.files(), lv::serializeFilterState(d.view().filter()));
        recentChanged();
        return;
    }

    if (doc()) doc()->anchor = snapshot();
    std::vector<unsigned> opened;
    auto openOne = [&](std::vector<std::filesystem::path> group) {
        recent_.touch(group);
        // Already open (exactly this file or these files)? Then just switch there.
        for (std::size_t i = 0; i < ws_.size(); ++i)
            if (lv::sameEntry(ws_.at(i).files(), group)) {
                opened.push_back(ws_.at(i).id());
                return;
            }
        // Filters the log had when it was last open (see RecentFiles)
        lv::FilterState filter;
        if (const std::string* text = recent_.filterOf(group))
            if (auto f = lv::parseFilterState(*text)) filter = std::move(*f);
        auto d = std::make_unique<Doc>(std::move(group), forced_, std::move(filter));
        Doc& ref = static_cast<Doc&>(ws_.add(std::move(d), false));
        startWatcher(ref);
        opened.push_back(ref.id());
    };
    if (mode == Open::Merge) openOne(std::move(files));
    else
        for (auto& f : files) openOne({std::move(f)});

    // The last one becomes active, if the filter of the sidebar shows it. If it shows none of them,
    // the filter ends: what was just opened must be visible.
    auto shown = std::find_if(opened.rbegin(), opened.rend(), [&](unsigned id) { return sidebar_.shows(*ws_.find(id)); });
    if (shown == opened.rend()) {
        shown = opened.rbegin();
        SetWindowTextW(logFilterEdit_, L"");
    }
    const unsigned last = *shown;
    ws_.activate(last);
    bindActive();
    // Saves the history and rebuilds the sidebar with the opened log selected. Without the explicit
    // selection the tree kept its old one (e.g. the previously active log): the new log was active but
    // not selected, and a click on the still selected old log changed nothing (no TVN_SELCHANGED).
    // A selection inside the opened log (one of its filters) stays.
    std::optional<SidebarRef> select = sidebar_.selected();
    if (!select || !isLogNode(*select) || select->doc != last) select = SidebarRef{SidebarRef::Kind::Doc, last};
    recentChanged(select);
    showActiveDoc();
}

// ============================================================ History ==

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
    // Filters of the entries: a value of their own, see RecentFiles
    bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"RecentFilters", RRF_RT_REG_SZ, nullptr, nullptr, &bytes) ==
            ERROR_SUCCESS &&
        bytes >= sizeof(wchar_t)) {
        std::wstring fw(bytes / sizeof(wchar_t), L'\0');
        if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"RecentFilters", RRF_RT_REG_SZ, nullptr, fw.data(), &bytes) ==
            ERROR_SUCCESS) {
            fw.resize(wcsnlen(fw.c_str(), fw.size()));
            recent_.deserializeFilters(narrow(fw));
        }
    }
    refreshRecent();
}

void MainWindow::saveRecent() {
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    std::wstring w = widen(recent_.serialize());
    RegSetValueExW(key, L"RecentFiles", 0, REG_SZ, reinterpret_cast<const BYTE*>(w.c_str()),
                   static_cast<DWORD>((w.size() + 1) * sizeof(wchar_t)));
    std::wstring fw = widen(recent_.serializeFilters());
    RegSetValueExW(key, L"RecentFilters", 0, REG_SZ, reinterpret_cast<const BYTE*>(fw.c_str()),
                   static_cast<DWORD>((fw.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
}

void MainWindow::refreshRecent() {
    // An entry counts as missing if none of its files exists any more (grey in the sidebar)
    recentMissing_.assign(recent_.size(), 0);
    for (std::size_t i = 0; i < recent_.size(); ++i) {
        bool any = false;
        for (const auto& f : recent_[i]) any = any || GetFileAttributesW(f.c_str()) != INVALID_FILE_ATTRIBUTES;
        recentMissing_[i] = any ? 0 : 1;
    }
    sidebar_.setRecent(&recent_, recentMissing_);
}

void MainWindow::recentChanged(std::optional<SidebarRef> select) {
    saveRecent();
    refreshRecent();
    rebuildSidebar(select);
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
    // Click on "Open…": dialog and the recently opened logs
    enum { MRemoveMissing = 1, MClear, MChooseEditor, MFirst = 100 };   // besides the IDM_ commands of kOpenActions
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, IDM_OPEN, L"Open log files\u2026\tCtrl+O");
    AppendMenuW(m, MF_STRING, IDM_OPEN_LOG_FOLDER, L"Open all logs of a folder\u2026\tCtrl+Shift+O");
    const UINT hasLog = doc() && !doc()->files().empty() ? MF_STRING : MF_STRING | MF_GRAYED;
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, hasLog, IDM_OPEN_EDITOR, L"Open log in editor\tCtrl+E");
    AppendMenuW(m, hasLog, IDM_OPEN_FOLDER, L"Show log in folder\tCtrl+Shift+E");
    AppendMenuW(m, MF_STRING, MChooseEditor, L"Editor for logs\u2026");
    if (!recent_.empty()) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        for (std::size_t i = 0; i < recent_.size(); ++i) {
            std::wstring t = (i < 9 ? L"&" + std::to_wstring(i + 1) + L"  " : L"    ") +
                             widen(lv::RecentFiles::label(recent_[i]));
            // folder behind it, so logs with the same name can be told apart
            t += L"\t" + recent_[i].front().parent_path().wstring();
            UINT flags = MF_STRING | (i < recentMissing_.size() && recentMissing_[i] ? MF_GRAYED : 0);
            AppendMenuW(m, flags, MFirst + static_cast<UINT>(i), t.c_str());
        }
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, MRemoveMissing, L"Remove missing files from history");
        AppendMenuW(m, MF_STRING, MClear, L"Clear history");
    }
    SetMenuDefaultItem(m, openAction(), FALSE);   // bold: what the button does
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, screenPt.x, screenPt.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    if (const auto it = std::find(std::begin(kOpenActions), std::end(kOpenActions), cmd); it != std::end(kOpenActions)) {
        openAction_ = *it;   // from now on the button does the same
        PostMessageW(hwnd_, kMsgToolbarActions, 0, 0);
        SendMessageW(hwnd_, WM_COMMAND, *it, 0);
    } else if (cmd == MChooseEditor) chooseEditor(true);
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
    d.loadMs.reset();
    if (d.files().empty()) return;
    // onBatch recognises late messages of the old Watcher by the generation
    d.generation = ++generation_;
    d.watcher = std::make_unique<Watcher>(hwnd_, d.model(), d.generation);
}

void MainWindow::reloadDoc(Doc& d) {
    const bool active = &d == doc();
    d.watcher.reset();
    if (active && detailOpen_) detail_.clear();
    d.reset();
    d.selection.clear();
    startWatcher(d);
    if (active) {
        bindActive();
        showActiveDoc();
    }
    sidebar_.updateDoc(d);
}

void MainWindow::closeDoc(unsigned id) {
    // Closing the temporary view (Ctrl+W while it is shown) only ends it
    if (temp_ && temp_->id() == id) endTempView();
    else closeDocs({id});
}

void MainWindow::closeDocs(const std::vector<unsigned>& ids) {
    // Closing one of the logs of the temporary view ends it
    bool show = temp_ != nullptr;
    endTempView(false);
    for (unsigned id : ids) {
        auto* d = static_cast<Doc*>(ws_.find(id));
        if (!d) continue;
        if (d == doc()) {
            if (detailOpen_) detail_.clear();
            show = true;
        }
        d->watcher.reset();
        ws_.close(id);
    }
    if (const auto* active = ws_.active(); active && !sidebar_.shows(*active)) {
        const auto shown = shownDocs();
        if (shown.empty()) {
            SetWindowTextW(logFilterEdit_, L"");   // everything the filter showed is closed: show the rest
        } else if (show) {
            // The neighbour that became active is hidden by the filter: the nearest shown log instead
            const std::size_t at = *ws_.indexOf(active->id());
            auto next = std::find_if(shown.begin(), shown.end(), [&](unsigned id) { return *ws_.indexOf(id) > at; });
            ws_.activate(next != shown.end() ? *next : shown.back());
        }
    } else if (!active) {
        SetWindowTextW(logFilterEdit_, L"");
    }
    bindActive();
    if (show) {
        showActiveDoc();
        syncToolbar();
    }
    rebuildSidebar();
}

void MainWindow::closeAllDocs() {
    std::vector<unsigned> all;
    for (std::size_t i = 0; i < ws_.size(); ++i) all.push_back(ws_.at(i).id());
    closeDocs(all);
}

void MainWindow::activateDoc(unsigned id) {
    if (temp_ && temp_->id() == id) return;
    // Leaving the temporary view: the active log's position was saved when the view began
    const bool fromTemp = temp_ != nullptr;
    endTempView(false);
    if (!fromTemp && doc() && doc()->id() == id) return;
    if (!ws_.find(id)) {
        if (fromTemp) showActiveDoc();
        return;
    }
    if (doc() && !fromTemp) doc()->anchor = snapshot();
    ws_.activate(id);
    bindActive();
    showActiveDoc();
    sidebar_.updateDoc(*doc());   // showing it may have flushed pending entries
    sidebar_.selectDoc(id);
}

std::vector<unsigned> MainWindow::selectedDocs() const {
    if (docMarks_) return *docMarks_;
    if (temp_) return tempDocs_;
    return ws_.active() ? std::vector<unsigned>{ws_.active()->id()} : std::vector<unsigned>{};
}

void MainWindow::startDocRange(unsigned id, bool shift, bool ctrl) {
    auto selected = selectedDocs();
    if (shift) {
        // From the anchor; with a single log shown that is the anchor
        const auto* a = (temp_ || docMarks_) && docRange_.anchor ? ws_.find(*docRange_.anchor) : nullptr;
        if (!a || !sidebar_.shows(*a)) a = ws_.active();
        docRange_.anchor = a && sidebar_.shows(*a) ? a->id() : id;
        docRange_.base = ctrl ? std::move(selected) : std::vector<unsigned>{};
        docRange_.remove = false;
    } else {
        docRange_.remove = ctrl && std::find(selected.begin(), selected.end(), id) != selected.end();
        docRange_.anchor = id;
        docRange_.base = ctrl ? std::move(selected) : std::vector<unsigned>{};
    }
    markDocRange(id);
}

void MainWindow::markDocRange(unsigned id) {
    const auto a = docRange_.anchor ? ws_.indexOf(*docRange_.anchor) : std::nullopt;
    const auto b = ws_.indexOf(id);
    if (!a || !b) return;
    docRange_.end = id;
    std::vector<unsigned> marks = docRange_.base;
    for (std::size_t i = std::min(*a, *b); i <= std::max(*a, *b); ++i) {
        if (!sidebar_.shows(ws_.at(i))) continue;
        const unsigned d = ws_.at(i).id();
        const auto it = std::find(marks.begin(), marks.end(), d);
        if (docRange_.remove && it != marks.end()) marks.erase(it);
        else if (!docRange_.remove && it == marks.end()) marks.push_back(d);
    }
    if (marks.empty()) marks.push_back(id);   // a log is always shown, so the last one cannot be deselected
    sidebar_.setMulti(marks);
    docMarks_ = std::move(marks);
}

void MainWindow::commitDocMarks() {
    KillTimer(hwnd_, kTimerDocMarks);
    auto marks = std::exchange(docMarks_, std::nullopt);
    if (marks) selectDocs(std::move(*marks));
}

void MainWindow::dropDocMarks() {
    KillTimer(hwnd_, kTimerDocMarks);
    if (!docMarks_) return;
    docMarks_.reset();
    sidebar_.setMulti(tempDocs_);
}

void MainWindow::selectDocs(std::vector<unsigned> sel) {
    if (sel.empty()) return;
    if (sel.size() == 1) {
        // One log left: shown on its own, as a normal selection
        endTempView();
        activateDoc(sel.front());
        return;
    }
    // Sidebar order, so the files keep the order (and colours) they have there
    std::sort(sel.begin(), sel.end(), [&](unsigned x, unsigned y) { return *ws_.indexOf(x) < *ws_.indexOf(y); });
    const lv::LogDocument* active = ws_.active();
    if (active && std::find(sel.begin(), sel.end(), active->id()) == sel.end()) {
        // The log with the caret was deselected: the caret moves to a selected one
        if (temp_) {
            ws_.activate(sel.front());
            sidebar_.selectDoc(sel.front());
        } else {
            activateDoc(sel.front());   // the table shows the active log: a real switch, which keeps its position
        }
    }
    tempDocs_ = std::move(sel);
    updateTempView();
}

std::vector<unsigned> MainWindow::shownDocs() const {
    std::vector<unsigned> ids;
    for (std::size_t i = 0; i < ws_.size(); ++i)
        if (sidebar_.shows(ws_.at(i))) ids.push_back(ws_.at(i).id());
    return ids;
}

void MainWindow::selectAllDocs() {
    docRange_ = {};
    auto ids = shownDocs();
    if (ids.empty()) MessageBeep(MB_OK);
    else selectDocs(std::move(ids));
}

void MainWindow::invertDocs() {
    auto ids = shownDocs();
    const auto selected = selectedDocs();
    std::erase_if(ids, [&](unsigned id) { return std::find(selected.begin(), selected.end(), id) != selected.end(); });
    docRange_ = {};
    // Everything was selected: there is always a log shown, so nothing to select instead
    if (ids.empty()) MessageBeep(MB_OK);
    else selectDocs(std::move(ids));
}

void MainWindow::updateTempView() {
    dropDocMarks();
    std::vector<std::filesystem::path> files;
    for (unsigned id : tempDocs_)
        if (const auto* d = ws_.find(id))
            for (const auto& f : d->files())
                if (std::none_of(files.begin(), files.end(), [&](const auto& g) { return lv::sameFile(f, g); }))
                    files.push_back(f);
    sidebar_.setMulti(tempDocs_);
    if (temp_ && temp_->files() == files) return;
    if (files.empty()) {
        endTempView();
        return;
    }
    // Filter and sort order of the view shown so far (the active log, or the previous combination)
    lv::FilterState filter;
    std::optional<lv::SortState> sort;
    if (Doc* cur = doc()) {
        filter = cur->view().filter();
        if (temp_) sort = cur->view().sort();
        else cur->anchor = snapshot();   // leaving the active log: keep its position for later
    }
    if (detailOpen_) detail_.clear();
    temp_.reset();
    temp_ = std::make_unique<Doc>(std::move(files), forced_, std::move(filter), sort);
    temp_->anchor = {};
    startWatcher(*temp_);
    bindActive();
    showActiveDoc();
    syncToolbar();
    refreshChips();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::endTempView(bool show) {
    dropDocMarks();
    tempDocs_.clear();
    sidebar_.setMulti({});
    if (!temp_) return;
    if (detailOpen_) detail_.clear();
    temp_.reset();
    bindActive();
    if (show) {
        showActiveDoc();
        syncToolbar();
        refreshChips();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void MainWindow::keepTempView() {
    if (!temp_) return;
    // Behind the last selected log
    std::size_t pos = ws_.size();
    for (unsigned id : tempDocs_)
        if (auto i = ws_.indexOf(id)) pos = pos == ws_.size() ? *i + 1 : std::max(pos, *i + 1);
    temp_->anchor = snapshot();
    std::unique_ptr<lv::LogDocument> d = std::move(temp_);
    tempDocs_.clear();
    sidebar_.setMulti({});
    auto& kept = ws_.add(std::move(d), true);
    ws_.move(kept.id(), pos);
    // From now on a merged log like any other: in the history, with its filter
    recent_.touch(kept.files(), lv::serializeFilterState(kept.view().filter()));
    bindActive();
    recentChanged(SidebarRef{SidebarRef::Kind::Doc, kept.id()});
    updateTitle();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::bindActive() {
    model_ = doc() ? &doc()->model() : nullptr;
    view_ = doc() ? &doc()->view() : nullptr;
}

void MainWindow::showActiveDoc() {
    if (popup_) DestroyWindow(popup_);
    setupColumns();            // file column only for merged logs
    if (findTarget_ && (!doc() || doc()->id() != findTarget_->doc)) {
        // The edited rule belongs to another log: editing ends there, the rule filters again
        auto t = std::exchange(findTarget_, std::nullopt);
        if (auto* d = static_cast<Doc*>(ws_.find(t->doc))) applySuspension(*d);
    }
    if (Doc* d = doc()) {
        // A log opened while "only matches" is on gets it too
        d->setRowSearch(findVisible_ && findOnly_ ? find_ : nullptr);
        if (!d->paused && d->hasPending()) d->flush();
        // Empty the table first: restore() scrolls relative to the current position
        ListView_SetItemCountEx(list_, 0, 0);
        restore(d->anchor, Keep::Anchor);
        if (detailOpen_) {
            if (auto e = selectedEntry()) detail_.show(*model_, *e);
            else detail_.clear();
        }
    } else {
        if (detailOpen_) detail_.clear();
        ListView_SetItemCountEx(list_, 0, 0);
    }
    updateHeaderMarkers();
    updateTitle();
    updateTaskbarProgress();
    layout();
    InvalidateRect(list_, nullptr, FALSE);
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
    // Format known only after the first bytes (TSV vs. EfConnector SOAP/REST): adapt the columns
    if (active && model_->format() != listFormat_) setupColumns();
    // A provisional EfConnector entry got its response: refresh open details
    if (active && r.updated && detailOpen_) detail_.refresh(*model_);

    if (r.invalidated) {
        // Entries were removed -> the remembered entry indices point nowhere
        snap.selected.reset();
        snap.top.reset();
        d->selection.clear();
        if (active) {
            if (detailOpen_) detail_.clear();
            restore(snap, Keep::Anchor);
        } else {
            d->anchor = snap;
        }
    }
    // While loading large files update the table at most once per second
    // (appendFrom is O(n) for the merge); the last block is taken over immediately.
    const bool throttled = loading(*d) && GetTickCount64() - d->lastFlush < 1000;
    if (d->hasPending() && !d->paused && !throttled) {
        if (active) {
            flushView(snap);
        } else {
            d->flush();
            d->lastFlush = GetTickCount64();
        }
        sidebar_.updateDoc(*d);
    } else if (!loading(*d) && r.added == 0) {
        sidebar_.updateDoc(*d);
    }
    // Initial load finished: remember how long it took (reload and added files start again)
    if (!d->loadMs && !loading(*d)) d->loadMs = GetTickCount64() - d->loadStart;
    if (active) {
        refreshChips();
        InvalidateRect(hwnd_, &headerRc_, FALSE);
        InvalidateRect(hwnd_, &headerRc_, FALSE);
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
    d->setSuspended(suspensionFor(*d, f));   // a rule being edited in the search bar does not filter yet
    d->setFilter(std::move(f));
    d->selection.retainVisible(d->view());   // what is filtered out is no longer selected
    restore(snap, Keep::Selection);
    updateHeaderMarkers();
    rememberFilter(*d);
    rebuildSidebar(select);
    syncToolbar();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::applySort(lv::SortState st) {
    if (!view_) return;
    Snapshot snap = snapshot();
    view_->setSort(st);
    doc()->selection.commit();   // rows of the running range are no longer valid
    restore(snap, Keep::Selection);
    updateHeaderMarkers();
}

void MainWindow::setPaused(bool p) {
    Doc* d = doc();
    if (!d) return;
    d->paused = p;
    if (!p && d->hasPending()) flushView(snapshot());
    sidebar_.updateDoc(*d);
    syncToolbar();
    refreshChips();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void MainWindow::setViewCleared(bool clear) {
    Doc* d = doc();
    if (!d) return;
    if (!clear && !d->cleared()) return;
    Snapshot snap = snapshot();
    if (clear) {
        if (detailOpen_) detail_.clear();   // its entry is hidden now
        d->clearView();
        // Nothing left to anchor to: stick to the edge where new entries arrive
        snap = {};
        snap.atTop = view_->sort().descending;
        snap.atBottom = !snap.atTop;
    } else {
        d->showAll();
    }
    d->selection.retainVisible(d->view());
    restore(snap, clear ? Keep::Anchor : Keep::Selection);
    sidebar_.updateDoc(*d);
    syncToolbar();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

bool MainWindow::levelExcluded(Level l) const {
    if (!model_ || !view_) return false;
    const auto& pool = model_->pool(FilterColumn::Level);
    const auto& f = view_->filter();
    bool any = false;
    for (std::uint32_t i = 0; i < pool.size(); ++i) {
        if (lv::parseLevel(pool.value(i)) != l) continue;
        any = true;
        if (!f.hidden(FilterColumn::Level, pool.value(i))) return false;
    }
    return any || f.hidden(FilterColumn::Level, std::string(lv::levelName(l)));
}

void MainWindow::toggleLevel(Level l) {
    auto f = view_->filter();
    const auto& pool = model_->pool(FilterColumn::Level);
    bool exclude = !levelExcluded(l);
    for (std::uint32_t i = 0; i < pool.size(); ++i)
        if (lv::parseLevel(pool.value(i)) == l) f.setHidden(FilterColumn::Level, pool.value(i), exclude);
    f.setHidden(FilterColumn::Level, std::string(lv::levelName(l)), exclude);
    applyFilter(std::move(f));
}

// ======================================================== Search bar ==

namespace {

/// UTF-16 index of byte @p pos of the UTF-8 text @p s (positions of the matches -> wide text of the cell).
std::size_t utf16Index(std::string_view s, std::size_t pos) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < pos && i < s.size(); ++i) {
        const auto b = static_cast<unsigned char>(s[i]);
        if ((b & 0xC0) != 0x80) n += b >= 0xF0 ? 2 : 1;   // outside the BMP: a surrogate pair
    }
    return n;
}

} // namespace

void MainWindow::showFind() {
    if (!findVisible_) {
        findVisible_ = true;
        ShowWindow(findEdit_, SW_SHOWNA);
        // A selected word becomes the search text? The table selects rows, not words:
        // the field keeps the last search, as in ClipWatch after closing.
        updateFind(false);
        layout();
        syncToolbar();
    }
    SetFocus(findEdit_);
    SendMessageW(findEdit_, EM_SETSEL, 0, -1);
}

void MainWindow::hideFind() {
    if (!findVisible_) return;
    findVisible_ = false;
    if (auto t = std::exchange(findTarget_, std::nullopt))   // closing ends the editing; the rule filters again
        if (auto* d = static_cast<Doc*>(ws_.find(t->doc))) applySuspension(*d);
    KillTimer(hwnd_, kTimerFind);
    ShowWindow(findEdit_, SW_HIDE);
    applyRowSearch();   // "only matches" ends with the bar
    findRows_.clear();
    findDirty_ = true;
    if (GetFocus() == findEdit_ || !GetFocus()) SetFocus(list_);
    layout();
    syncToolbar();
    InvalidateRect(list_, nullptr, FALSE);
}

void MainWindow::toggleFind() {
    if (findVisible_) hideFind();
    else showFind();
}

void MainWindow::setFindOption(ChipKind k) {
    switch (k) {
    case ChipKind::FindCase: findOpts_.matchCase = !findOpts_.matchCase; break;
    case ChipKind::FindWord: findOpts_.wholeWord = !findOpts_.wholeWord; break;
    case ChipKind::FindRegex: findOpts_.regex = !findOpts_.regex; break;
    case ChipKind::FindOnly: findOnly_ = !findOnly_; break;
    default: return;
    }
    KillTimer(hwnd_, kTimerFind);
    updateFind(true);
    if (findVisible_) SetFocus(findEdit_);
}

void MainWindow::updateFind(bool jump) {
    int n = GetWindowTextLengthW(findEdit_);
    std::wstring t(static_cast<std::size_t>(n) + 1, L'\0');
    GetWindowTextW(findEdit_, t.data(), n + 1);
    t.resize(static_cast<std::size_t>(n));
    find_ = lv::TextSearch::make(narrow(t), findOpts_, findError_);
    applyRowSearch();
    countFind();
    if (jump && !findRows_.empty()) {
        // The first match from the caret on (in table order), so typing more
        // characters keeps the current match where it is
        const int caret = caretRow();
        auto it = std::lower_bound(findRows_.begin(), findRows_.end(), static_cast<std::uint32_t>(std::max(0, caret)));
        const std::uint32_t row = it != findRows_.end() ? *it : findRows_.front();
        selectAt(static_cast<int>(row), caretCol_, false, false);
        ListView_EnsureVisible(list_, static_cast<int>(row), FALSE);
    }
    InvalidateRect(findEdit_, nullptr, TRUE);
    InvalidateRect(hwnd_, &findRc_, FALSE);
    InvalidateRect(list_, nullptr, FALSE);
}

void MainWindow::applyRowSearch() {
    const auto want = findVisible_ && findOnly_ ? find_ : nullptr;
    for (std::size_t i = 0; i < ws_.size() + (temp_ ? 1 : 0); ++i) {
        auto& d = i < ws_.size() ? static_cast<Doc&>(ws_.at(i)) : *temp_;
        if (d.view().rowSearch() == want) continue;
        const bool active = &d == doc();
        Snapshot snap = active ? snapshot() : d.anchor;
        d.setRowSearch(want);
        d.selection.retainVisible(d.view());   // hidden rows are no longer selected
        if (active) restore(snap, Keep::Selection);
        sidebar_.updateDoc(d);
    }
    markFindDirty();
}

void MainWindow::markFindDirty() {
    findDirty_ = true;
    if (!findVisible_ || findCountPending_) return;
    // Not on every batch while tailing: at most every 150 ms
    findCountPending_ = true;
    SetTimer(hwnd_, kTimerFindCount, 150, nullptr);
}

void MainWindow::countFind() {
    findDirty_ = false;
    findRows_.clear();
    const lv::TextSearch* s = activeFind();
    if (s && view_) {
        const bool all = view_->rowSearch().get() == s;   // "only matches": every row is one
        const std::size_t n = view_->size();
        for (std::size_t r = 0; r < n; ++r)
            if (all || s->matches((*view_)[r], *model_)) findRows_.push_back(static_cast<std::uint32_t>(r));
    }
    InvalidateRect(hwnd_, &findRc_, FALSE);
}

void MainWindow::findNext(bool forward) {
    if (!findVisible_ || GetWindowTextLengthW(findEdit_) == 0) {
        showFind();
        return;
    }
    if (findDirty_) countFind();
    if (findRows_.empty()) {
        MessageBeep(MB_OK);
        return;
    }
    const int caret = caretRow();
    std::uint32_t row;
    if (forward) {
        auto it = caret < 0 ? findRows_.begin()
                            : std::upper_bound(findRows_.begin(), findRows_.end(), static_cast<std::uint32_t>(caret));
        row = it != findRows_.end() ? *it : findRows_.front();   // wraps around
    } else {
        auto it = std::lower_bound(findRows_.begin(), findRows_.end(), static_cast<std::uint32_t>(std::max(0, caret)));
        row = caret >= 0 && it != findRows_.begin() ? *std::prev(it) : findRows_.back();
    }
    selectAt(static_cast<int>(row), caretCol_, false, false);
    ListView_EnsureVisible(list_, static_cast<int>(row), FALSE);
    InvalidateRect(hwnd_, &findRc_, FALSE);
}

void MainWindow::saveFindAsFilter(bool asNew) {
    Doc* d = doc();
    if (!findVisible_ || !find_ || !d) {
        MessageBeep(MB_OK);   // nothing to keep: bar closed, field empty or invalid regex
        return;
    }
    // The search as a text rule with the same options (see FilterNode::matchCase / wholeWord)
    lv::FilterNode rule = lv::FilterNode::text(find_->text(), findOpts_.regex);
    rule.matchCase = findOpts_.matchCase;
    rule.wholeWord = findOpts_.wholeWord;
    lv::FilterState f = d->view().filter();
    lv::FilterPath path;
    FindTarget* t = findTarget_ && findTarget_->doc == d->id() && !asNew ? &*findTarget_ : nullptr;
    lv::FilterNode* old = nullptr;
    if (t && !t->quick) {
        // The rule loaded into the bar; drag and drop may have moved it, then look for it at the top level
        old = lv::nodeAt(f.rules, t->path);
        if (!old || *old != t->original) {
            old = nullptr;
            for (std::size_t i = 0; i < f.rules.size() && !old; ++i)
                if (f.rules[i] == t->original) {
                    old = &f.rules[i];
                    t->path = {i};
                }
        }
    }
    if (old) {
        // Write back: NOT and on/off stay as they were in the tree
        rule.negate = old->negate;
        rule.enabled = old->enabled;
        *old = rule;
        path = t->path;
    } else {
        if (t && t->quick && f.search == t->original.pattern) f.search.clear();   // the quick text becomes the rule
        auto it = std::find(f.rules.begin(), f.rules.end(), rule);
        if (it == f.rules.end()) it = f.rules.insert(f.rules.end(), rule);
        path = {static_cast<std::size_t>(it - f.rules.begin())};
    }
    // From now on the bar edits the saved rule (also after cloning)
    findTarget_ = FindTarget{d->id(), false, path, *lv::nodeAt(f.rules, path)};
    SidebarRef ref;
    ref.kind = SidebarRef::Kind::Rule;
    ref.doc = d->id();
    ref.path = path;
    if (!sidebarVisible_) setSidebarVisible(true);   // show where it went
    // Now the filter does what ≡ did: switch it off, the bar keeps marking
    if (findOnly_) {
        findOnly_ = false;
        applyRowSearch();
    }
    applyFilter(std::move(f), ref);
    layout();   // the clone button appears
    if (findVisible_) SetFocus(findEdit_);
}

std::optional<lv::LogView::Suspended> MainWindow::suspensionFor(const Doc& d, const lv::FilterState& f) {
    if (!findTarget_ || findTarget_->doc != d.id()) return std::nullopt;
    if (findTarget_->quick) {
        if (f.search.empty()) return std::nullopt;
        return lv::LogView::Suspended{true, {}};
    }
    const auto* n = lv::nodeAt(f.rules, findTarget_->path);
    if (!n || *n != findTarget_->original) {
        // Moved (drag and drop, a rule before it removed): look for it at the top level
        n = nullptr;
        for (std::size_t i = 0; i < f.rules.size() && !n; ++i)
            if (f.rules[i] == findTarget_->original) {
                n = &f.rules[i];
                findTarget_->path = {i};
            }
    }
    if (!n) return std::nullopt;
    return lv::LogView::Suspended{false, findTarget_->path};
}

void MainWindow::applySuspension(Doc& d) {
    auto want = suspensionFor(d, d.view().filter());
    if (d.view().suspended() == want) return;
    const bool active = &d == doc();
    Snapshot snap = active ? snapshot() : d.anchor;
    d.setSuspended(std::move(want));
    d.selection.retainVisible(d.view());
    if (active) restore(snap, Keep::Selection);
    sidebar_.updateDoc(d);
}

void MainWindow::editInFind(const SidebarRef& ref) {
    activateDoc(ref.doc);
    Doc* d = doc();
    if (!d || d->id() != ref.doc) return;
    const auto& f = d->view().filter();
    FindTarget t;
    t.doc = d->id();
    if (ref.kind == SidebarRef::Kind::Quick && ref.quick.search) {
        t.quick = true;
        t.original = lv::FilterNode::text(f.search, f.regex);
    } else if (const auto* n = ref.kind == SidebarRef::Kind::Rule ? lv::nodeAt(f.rules, ref.path) : nullptr;
               n && n->kind == lv::FilterNode::Kind::Text) {
        t.path = ref.path;
        t.original = *n;
    } else {
        return;
    }
    findOpts_ = {t.original.matchCase, t.original.wholeWord, t.original.regex};
    findOnly_ = false;
    findTarget_ = t;
    applySuspension(*d);   // the search sees all rows the other filters let through
    showFind();
    SetWindowTextW(findEdit_, widen(t.original.pattern).c_str());   // searches via EN_CHANGE
    KillTimer(hwnd_, kTimerFind);
    updateFind(true);
    SendMessageW(findEdit_, EM_SETSEL, 0, -1);
    layout();
}

std::wstring MainWindow::findStatus() const {
    std::wstring st = findStatusOfMatches();
    if (!findTarget_) return st;
    return st.empty() ? L"Editing filter" : L"Editing filter \u00B7 " + st;
}

std::wstring MainWindow::findStatusOfMatches() const {
    if (!findError_.empty()) return widen(findError_);
    if (GetWindowTextLengthW(findEdit_) == 0) return {};
    if (findRows_.empty()) return L"No results";
    const std::wstring total = std::to_wstring(findRows_.size());
    const int caret = caretRow();
    if (caret >= 0) {
        auto it = std::lower_bound(findRows_.begin(), findRows_.end(), static_cast<std::uint32_t>(caret));
        if (it != findRows_.end() && *it == static_cast<std::uint32_t>(caret))
            return std::to_wstring(it - findRows_.begin() + 1) + L" of " + total;
    }
    return total + (findRows_.size() == 1 ? L" result" : L" results");
}

void MainWindow::layoutFind(int width) {
    if (!findVisible_) {
        findStatusRc_ = {};
        if (findTips_) {
            // No tooltips over the table where the chips were
            for (auto k = static_cast<int>(ChipKind::FindCase); k <= static_cast<int>(ChipKind::FindClose); ++k) {
                TTTOOLINFOW ti{};
                ti.cbSize = sizeof(ti);
                ti.hwnd = hwnd_;
                ti.uId = static_cast<UINT_PTR>(k);
                SendMessageW(findTips_, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&ti));
            }
        }
        return;
    }
    // Touch mode: bigger text in the field, so it fills the taller field
    HFONT font = touchMode_ ? fonts_.uiLarge.get() : fonts_.ui.get();
    if (reinterpret_cast<HFONT>(SendMessageW(findEdit_, WM_GETFONT, 0, 0)) != font)
        SendMessageW(findEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    // One row as in ClipWatch: field, Aa W .* ≡, ▲ ▼, counter, ×; bigger in touch mode
    const int h = findRc_.bottom - findRc_.top;
    const int eh = touchMode_ ? s(38) : s(28);
    const int y = findRc_.top + (h - eh) / 2;
    const int gap = touchMode_ ? s(6) : s(4);
    int x = s(14);
    const int ew = std::clamp(width / 3, touchMode_ ? s(220) : s(180), s(420));
    MoveWindow(findEdit_, x, y, ew, eh, TRUE);
    x += ew + gap * 2;
    const ChipKind kinds[] = {ChipKind::FindCase, ChipKind::FindWord, ChipKind::FindRegex, ChipKind::FindOnly,
                              ChipKind::FindSave, ChipKind::FindPrev, ChipKind::FindNext};
    for (ChipKind k : kinds) {
        chips_.push_back({{x, y, x + eh, y + eh}, k, 0});
        x += eh + gap;
        if (k == ChipKind::FindSave && findTarget_) {
            // Editing a rule: the clone button saves as a new rule instead
            chips_.push_back({{x, y, x + eh, y + eh}, ChipKind::FindClone, 0});
            x += eh + gap;
        }
        if (k == ChipKind::FindSave) x += gap * 2;   // the options apart from the arrows
    }
    const int closeX = std::max(x, width - s(14) - eh);
    findStatusRc_ = {x + gap, findRc_.top, std::max<LONG>(x + gap, closeX - gap), findRc_.bottom};
    chips_.push_back({{closeX, y, closeX + eh, y + eh}, ChipKind::FindClose, 0});

    // Tooltips follow the chips
    if (findTips_) {
        for (const Chip& c : chips_) {
            if (c.kind < ChipKind::FindCase) continue;
            TTTOOLINFOW ti{};
            ti.cbSize = sizeof(ti);
            ti.hwnd = hwnd_;
            ti.uId = static_cast<UINT_PTR>(c.kind);
            ti.rect = c.rc;
            SendMessageW(findTips_, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&ti));
        }
    }
}

void MainWindow::markMatches(HDC dc, const RECT& tr, const std::wstring& text, std::string_view utf8, UINT fmt,
                             bool current) const {
    const lv::TextSearch* s = activeFind();
    if (!s || text.empty()) return;
    const auto hits = s->find(utf8, 64);
    if (hits.empty()) return;
    auto width = [&](std::size_t from, std::size_t to) {
        SIZE sz{};
        GetTextExtentPoint32W(dc, text.c_str() + from, static_cast<int>(to - from), &sz);
        return static_cast<int>(sz.cx);
    };
    const int full = width(0, text.size());
    const int avail = tr.right - tr.left;
    if (full > avail && (fmt & DT_PATH_ELLIPSIS)) return;   // shortened in the middle: positions unknown
    // Right-aligned only if it fits; a shortened text starts at the left
    const int x0 = (fmt & DT_RIGHT) && full <= avail ? tr.right - full : tr.left;
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    const int top = (tr.top + tr.bottom - tm.tmHeight) / 2;
    const COLORREF bg = current ? theme::pal().findCurrent : theme::pal().findHit;
    for (const auto& [b, e] : hits) {
        const std::size_t wb = std::min(utf16Index(utf8, b), text.size());
        const std::size_t we = std::min(utf16Index(utf8, e), text.size());
        if (we <= wb) continue;
        RECT r{x0 + width(0, wb), top, x0 + width(0, we), top + tm.tmHeight};
        r.left = std::max(r.left, tr.left);
        r.right = std::min(r.right, tr.right);
        if (r.right <= r.left) break;
        theme::fillRect(dc, r, bg);
    }
}

LRESULT CALLBACK MainWindow::findEditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR ref) {
    auto* self = reinterpret_cast<MainWindow*>(ref);
    switch (m) {
    case WM_KEYDOWN:
        if (w == VK_RETURN) {
            self->findNext(GetKeyState(VK_SHIFT) >= 0);
            return 0;
        }
        if (w == VK_DOWN || w == VK_UP) {   // as the arrows next to the field
            self->findNext(w == VK_DOWN);
            return 0;
        }
        break;
    case WM_CHAR:
        if (w == L'\r' || w == 0x1B) return 0;   // Enter and Escape are handled; the edit control would beep
        break;
    case WM_SYSKEYDOWN:
        switch (w) {
        case 'C': self->setFindOption(ChipKind::FindCase); return 0;
        case 'W': self->setFindOption(ChipKind::FindWord); return 0;
        case 'R': self->setFindOption(ChipKind::FindRegex); return 0;
        case 'L': self->setFindOption(ChipKind::FindOnly); return 0;
        default: break;
        }
        break;
    case WM_SYSCHAR:
        if (w == L'c' || w == L'w' || w == L'r' || w == L'l' || w == L'C' || w == L'W' || w == L'R' || w == L'L')
            return 0;   // no menu beep for the option keys
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(h, findEditProc, 0);
        break;
    default:
        break;
    }
    return DefSubclassProc(h, m, w, l);
}

// ============================================================ Table ==

void MainWindow::createList() {
    list_ = CreateWindowExW(0, WC_LISTVIEWW, L"",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_OWNERDATA | LVS_OWNERDRAWFIXED |
                                LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                            0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdList)), GetModuleHandleW(nullptr), nullptr);
    SetWindowTheme(list_, L"Explorer", nullptr);
    ListView_SetExtendedListViewStyle(list_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_HEADERDRAGDROP);
    SendMessageW(list_, WM_SETFONT, reinterpret_cast<WPARAM>(zoomFonts_.ui.get()), FALSE);
    // Handle mouse and keyboard for the multi-selection ourselves (drag, Shift, Ctrl, cells)
    SetWindowSubclass(list_, &MainWindow::listProc, kListSubclass, reinterpret_cast<DWORD_PTR>(this));
    setupColumns();
}

void MainWindow::setupColumns() {
    if (!list_) return;
    // Save the widths of the current columns
    for (std::size_t i = 0; i < listColumns_.size(); ++i)
        widths96()[static_cast<std::size_t>(listColumns_[i])] = unzs(ListView_GetColumnWidth(list_, static_cast<int>(i)));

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
        col.cx = zs(widths96()[i]);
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
        // Active column filter: marker in the title (like .cf-btn.active)
        std::wstring title = widen(lv::columnTitle(c, listFormat_));
        if (auto f = lv::filterColumnOf(c); f && view_->filter().columnFiltered(*f)) title += L" \u25CF";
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
    const bool follow = lv::sortFollowsNewEntries(st);
    if (keep == Keep::Anchor) {
        if (follow && st.descending && sn.atTop) {
            if (n) ListView_EnsureVisible(list_, 0, FALSE);           // newest on top: stay at the top
        } else if (follow && !st.descending && sn.atBottom) {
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
    updateSidebarBold();   // another log, or selected rows filtered out
    refreshChips();
    InvalidateRect(hwnd_, &headerRc_, FALSE);
    InvalidateRect(hwnd_, &statusRc_, FALSE);
    markFindDirty();
}

void MainWindow::drawRow(const DRAWITEMSTRUCT& d) {
    if (!view_ || d.itemID >= view_->size()) return;
    const std::size_t row = d.itemID;
    const lv::LogEntry& e = (*view_)[row];
    HDC dc = d.hDC;
    RECT rc = d.rcItem;
    // Selection from doc()->selection, not ODS_SELECTED (that is only the caret)
    const lv::ColumnMask selMask = doc() ? doc()->selection.mask(view_->entryAt(row)) : 0;
    const bool sel = !cellMode_ && selMask != 0;
    const bool caret = (d.itemState & ODS_FOCUS) && GetFocus() == list_;
    const bool currentHit = activeFind() && static_cast<int>(row) == caretRow();   // the selected match
    RECT caretCell{};

    theme::fillRect(dc, rc, sel ? theme::pal().rowSel : (row % 2 == 0 ? theme::pal().rowEven : theme::pal().rowOdd));
    RECT line{rc.left, rc.bottom - 1, rc.right, rc.bottom};
    theme::fillRect(dc, line, theme::pal().rowLine);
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
        const Column c = listColumns_[static_cast<std::size_t>(idx)];
        if (cellMode_ && (selMask & lv::columnBit(c))) theme::fillRect(dc, cell, theme::pal().rowSel);
        if (cellMode_ && caret && c == caretCol_) caretCell = cell;
        drawCell(dc, cell, c, e, currentHit);
    }

    // ERROR/WARNING: coloured left border (like .vr.le / .vr.lw)
    if (e.level == Level::Error || e.level == Level::Fatal || e.level == Level::Warning) {
        RECT bar{rc.left, rc.top, rc.left + zs(3), rc.bottom};
        theme::fillRect(dc, bar, theme::levelColors(e.level).fg);
    }
    // Caret: row or cell
    if (caret && !cellMode_) DrawFocusRect(dc, &rc);
    else if (caret && caretCell.right > caretCell.left) DrawFocusRect(dc, &caretCell);
}

void MainWindow::drawCell(HDC dc, RECT cell, Column col, const lv::LogEntry& e, bool current) const {
    const int pad = zs(6);
    RECT tr{cell.left + pad, cell.top, cell.right - pad, cell.bottom};
    if (tr.right <= tr.left) return;
    UINT fmt = DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX;

    auto badge = [&](const std::wstring& text, theme::Pair colors, int minW) {
        SelectObject(dc, zoomFonts_.uiSmallBold);
        SIZE sz{};
        GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &sz);
        int w = std::min<int>(std::max<int>(sz.cx + zs(12), zs(minW)), tr.right - tr.left);
        int h = zs(16);
        int top = (cell.top + cell.bottom - h) / 2;
        RECT b{tr.left, top, tr.left + w, top + h};
        theme::fillRound(dc, b, colors.bg, colors.bg, zs(6));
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
    case Column::Status: {   // HTTP status green, errors red, missing response orange
        auto txt = widenCell(e.field(Field::Status));
        if (txt.empty()) return;
        theme::Pair colors = e.level == Level::Error   ? theme::levelColors(Level::Error)
                             : e.level == Level::Warning ? theme::levelColors(Level::Warning)
                                                         : theme::Pair{theme::pal().green, theme::pal().greenLight};
        badge(txt, colors, 48);
        return;
    }
    case Column::Method: {
        auto txt = widenCell(e.field(Field::Method));
        if (!txt.empty()) badge(txt, theme::levelColors(Level::Debug), 40);
        return;
    }
    case Column::Line:
        SelectObject(dc, zoomFonts_.mono);
        SetTextColor(dc, theme::pal().text2);
        break;
    case Column::Time:
        SelectObject(dc, zoomFonts_.mono);
        SetTextColor(dc, theme::pal().text1);
        break;
    case Column::Duration:
        SelectObject(dc, zoomFonts_.mono);
        SetTextColor(dc, theme::pal().text1);
        fmt |= DT_RIGHT;
        break;
    case Column::LogSource:
        SelectObject(dc, zoomFonts_.uiSmall);
        SetTextColor(dc, theme::pal().text2);
        fmt = (fmt & ~DT_END_ELLIPSIS) | DT_PATH_ELLIPSIS;
        break;
    default:
        SelectObject(dc, zoomFonts_.ui);
        SetTextColor(dc, theme::pal().text1);
        break;
    }

    const std::string utf8 = view_->cellText(e, col);
    std::wstring text = widenCell(utf8);
    markMatches(dc, tr, text, utf8, fmt, current);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &tr, fmt);
}

void MainWindow::onListNotify(NMHDR* hdr, LRESULT& /*result*/) {
    switch (hdr->code) {
    case LVN_GETDISPINFOW: { // for tooltips/accessibility; painting happens in drawRow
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
        else st = {c, lv::sortFollowsNewEntries({c, true})};   // time and line: newest first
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
        // Changed by the ListView itself (e.g. typing an initial letter): only this row
        if (!ownCaret_ && (nm->uNewState & LVIS_SELECTED) && nm->iItem >= 0 && view_ &&
            static_cast<std::size_t>(nm->iItem) < view_->size()) {
            if (auto* sel = selection()) {
                sel->beginRange(*view_, static_cast<std::size_t>(nm->iItem), caretCol_, false);
                sel->setRange(*view_, static_cast<std::size_t>(nm->iItem), rangeMask(caretCol_, caretCol_));
            }
            selectionChanged();
        }
        auto e = selectedEntry();
        if (detailOpen_ && e) detail_.show(*model_, *e);
        InvalidateRect(hwnd_, &statusRc_, FALSE);
        break;
    }
    // Click, double-click and right-click no longer arrive as NM_*: see onListMessage
    case NM_RETURN:
        detailOpen_ ? closeDetail() : openDetail();
        break;
    }
}

// ========================================================== Selection ==

LRESULT CALLBACK MainWindow::listProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref) {
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, &MainWindow::listProc, id);
    bool handled = false;
    LRESULT r = reinterpret_cast<MainWindow*>(ref)->onListMessage(m, w, l, handled);
    return handled ? r : DefSubclassProc(h, m, w, l);
}

LRESULT MainWindow::onListMessage(UINT m, WPARAM w, LPARAM l, bool& handled) {
    switch (m) {
    case WM_MOUSEWHEEL:
        // Ctrl+mouse wheel: zoom instead of scrolling
        if (!(GET_KEYSTATE_WPARAM(w) & MK_CONTROL)) return 0;
        handled = true;
        return SendMessageW(hwnd_, m, w, l);
    case WM_LBUTTONDOWN: {
        handled = true;
        SetFocus(list_);
        auto hit = cellAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)}, false);
        const bool shift = (w & MK_SHIFT) != 0, ctrl = (w & MK_CONTROL) != 0;
        if (!hit) {
            // Click below the last row: clear the selection
            auto* sel = selection();
            if (sel && !shift && !ctrl && !sel->empty()) {
                sel->clear();
                selectionChanged();
            }
            return 0;
        }
        // Decide before selectAt() changes the selection, see #clickOnSole_
        clickOnSole_ = !shift && !ctrl && isSoleSelection(hit->row, hit->column);
        selectAt(hit->row, hit->column, shift, ctrl);
        selDragging_ = true;
        dragMoved_ = false;
        dragPlain_ = !shift && !ctrl;
        dragLast_ = *hit;
        SetCapture(list_);
        SetTimer(list_, kTimerDragScroll, 50, nullptr);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (!selDragging_) break;
        handled = true;
        if (auto hit = cellAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)}, true);
            hit && (hit->row != dragLast_.row || hit->column != dragLast_.column)) {
            dragMoved_ = true;
            dragLast_ = *hit;
            dragTo(hit->row, hit->column);
        }
        return 0;
    case WM_TIMER:
        if (w != kTimerDragScroll) break;
        handled = true;
        dragScroll();
        return 0;
    case WM_LBUTTONUP:
        if (!selDragging_) break;
        handled = true;
        {
            const bool click = !dragMoved_ && dragPlain_;
            ReleaseCapture(); // -> WM_CAPTURECHANGED ends the drag
            if (click) {
                // A click opens the details; another click on the row (cell) that already was
                // the only selection closes them again.
                if (!autoDetail_) {}   // switched off in the toolbar: open details follow the row anyway
                else if (detailOpen_ && clickOnSole_) closeDetail();
                else openDetail();
            }
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (selDragging_) {
            selDragging_ = false;
            KillTimer(list_, kTimerDragScroll);
        }
        break;
    case WM_LBUTTONDBLCLK: {
        handled = true;
        auto hit = cellAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)}, false);
        if (hit && view_) openSourceOf(view_->entryAt(static_cast<std::size_t>(hit->row)));
        return 0;
    }
    case WM_RBUTTONDOWN: {
        handled = true;
        SetFocus(list_);
        auto hit = cellAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)}, false);
        auto* sel = selection();
        if (!hit || !sel) return 0;
        // Right-click into the selection keeps it, otherwise only the clicked row (cell)
        const auto e = view_->entryAt(static_cast<std::size_t>(hit->row));
        if (cellMode_ ? sel->contains(e, hit->column) : sel->contains(e)) {
            caretCol_ = hit->column;
            setCaret(hit->row);
            selectionChanged();
        } else {
            selectAt(hit->row, hit->column, false, false);
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        handled = true;
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (!cellAt(p, false)) return 0;
        ClientToScreen(list_, &p);
        contextMenu(p);
        return 0;
    }
    case WM_CONTEXTMENU: {
        if (HWND header = ListView_GetHeader(list_); reinterpret_cast<HWND>(w) == header && l != -1) {
            // Right-click (touch: hold) on a column header: its value filter, a bigger target than the
            // small dropdown arrow
            HDHITTESTINFO hi{};
            hi.pt = {GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(header, &hi.pt);
            const int col = static_cast<int>(SendMessageW(header, HDM_HITTEST, 0, reinterpret_cast<LPARAM>(&hi)));
            if (col >= 0 && static_cast<std::size_t>(col) < listColumns_.size() &&
                lv::filterColumnOf(listColumns_[static_cast<std::size_t>(col)])) {
                handled = true;
                openFilterPopup(col);
                return 0;
            }
            break;
        }
        if (reinterpret_cast<HWND>(w) != list_) break;   // e.g. from the column header
        handled = true;
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (l == -1) {
            // Shift+F10 / menu key: at the caret
            const int row = caretRow();
            if (row < 0) return 0;
            RECT r{};
            ListView_GetItemRect(list_, row, &r, LVIR_BOUNDS);
            p = {std::max<LONG>(r.left, 0) + s(40), (r.top + r.bottom) / 2};
            ClientToScreen(list_, &p);
        }
        contextMenu(p);
        return 0;
    }
    case WM_KEYDOWN:
        onListKey(w, handled);
        return 0;
    case WM_CHAR:
        // do not pass Ctrl+Space to the type-ahead search of the ListView
        if (w == L' ' && GetKeyState(VK_CONTROL) < 0) handled = true;
        return 0;
    }
    return 0;
}

std::vector<Column> MainWindow::displayColumns() const {
    const int n = static_cast<int>(listColumns_.size());
    std::vector<int> order(static_cast<std::size_t>(n));
    if (n) ListView_GetColumnOrderArray(list_, n, order.data());
    std::vector<Column> cols;
    for (int idx : order)
        if (idx >= 0 && idx < n) cols.push_back(listColumns_[static_cast<std::size_t>(idx)]);
    return cols;
}

std::optional<MainWindow::CellHit> MainWindow::cellAt(POINT p, bool clamp) const {
    if (!view_ || view_->size() == 0 || listColumns_.empty()) return std::nullopt;
    const int n = static_cast<int>(view_->size());
    const int top = std::max(0, ListView_GetTopIndex(list_));
    RECT r{};
    if (!ListView_GetItemRect(list_, top, &r, LVIR_BOUNDS)) return std::nullopt;
    const int rowH = std::max<int>(1, r.bottom - r.top);
    const int dy = p.y - r.top;
    const int rel = dy >= 0 ? dy / rowH : -((-dy + rowH - 1) / rowH);
    int row = top + rel;
    if (!clamp && (dy < 0 || row >= n)) return std::nullopt;
    row = std::clamp(row, 0, n - 1);

    // Column in display order; left/right outside: first/last
    const auto cols = displayColumns();
    if (cols.empty()) return std::nullopt;
    Column col = cols.back();
    int x = r.left;
    if (p.x < x) {
        col = cols.front();
    } else {
        const int nc = static_cast<int>(listColumns_.size());
        std::vector<int> order(static_cast<std::size_t>(nc));
        ListView_GetColumnOrderArray(list_, nc, order.data());
        for (int idx : order) {
            x += ListView_GetColumnWidth(list_, idx);
            if (p.x < x) {
                col = listColumns_[static_cast<std::size_t>(idx)];
                break;
            }
        }
    }
    return CellHit{row, col};
}

lv::ColumnMask MainWindow::rangeMask(Column a, Column b) const {
    if (!cellMode_) return lv::kAllColumns;
    const auto cols = displayColumns();
    auto pa = std::find(cols.begin(), cols.end(), a), pb = std::find(cols.begin(), cols.end(), b);
    if (pa == cols.end()) pa = pb;
    if (pb == cols.end()) pb = pa;
    if (pa == cols.end()) return 0;
    if (pa > pb) std::swap(pa, pb);
    return lv::columnMask(std::span<const Column>(&*pa, static_cast<std::size_t>(pb - pa) + 1));
}

int MainWindow::caretRow() const { return list_ ? ListView_GetNextItem(list_, -1, LVNI_FOCUSED) : -1; }

void MainWindow::selectAt(int row, Column col, bool shift, bool ctrl) {
    auto* sel = selection();
    if (!sel || !view_ || row < 0 || static_cast<std::size_t>(row) >= view_->size()) return;
    const auto r = static_cast<std::size_t>(row);
    std::optional<std::size_t> anchorRow = sel->anchor() ? view_->rowOf(*sel->anchor()) : std::nullopt;
    if (shift && anchorRow) {
        // Shift: range from the anchor; with Ctrl the rest of the selection is kept
        if (!ctrl) sel->beginRange(*view_, *anchorRow, sel->anchorColumn(), false);
        sel->setRange(*view_, r, rangeMask(sel->anchorColumn(), col));
    } else {
        // Click sets the anchor; Ctrl+click toggles the row (cell) and keeps the rest
        const auto e = view_->entryAt(r);
        const bool remove = ctrl && (cellMode_ ? sel->contains(e, col) : sel->contains(e));
        sel->beginRange(*view_, r, col, ctrl, remove);
        sel->setRange(*view_, r, rangeMask(col, col));
    }
    caretCol_ = col;
    setCaret(row);
    selectionChanged();
}

bool MainWindow::isSoleSelection(int row, Column col) const {
    const auto* sel = selection();
    if (!sel || !view_ || row < 0 || static_cast<std::size_t>(row) >= view_->size()) return false;
    if (sel->entryCount() != 1) return false;
    const auto e = view_->entryAt(static_cast<std::size_t>(row));
    return cellMode_ ? sel->mask(e) == lv::columnBit(col) : sel->contains(e);
}

void MainWindow::dragTo(int row, Column col) {
    auto* sel = selection();
    if (!sel || !sel->anchor()) return;
    sel->setRange(*view_, static_cast<std::size_t>(row), rangeMask(sel->anchorColumn(), col));
    caretCol_ = col;
    setCaret(row);
    selectionChanged();
}

void MainWindow::setCaret(int row) {
    ownCaret_ = true;
    ListView_SetItemState(list_, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemState(list_, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetSelectionMark(list_, row);
    ownCaret_ = false;
    ListView_EnsureVisible(list_, row, FALSE);
    if (cellMode_) ensureColumnVisible(row, caretCol_);
}

void MainWindow::ensureColumnVisible(int row, Column col) {
    RECT r{}, client{};
    if (!ListView_GetItemRect(list_, row, &r, LVIR_BOUNDS)) return;
    GetClientRect(list_, &client);
    const int n = static_cast<int>(listColumns_.size());
    std::vector<int> order(static_cast<std::size_t>(n));
    if (n) ListView_GetColumnOrderArray(list_, n, order.data());
    int x = r.left;
    for (int idx : order) {
        const int w = ListView_GetColumnWidth(list_, idx);
        if (listColumns_[static_cast<std::size_t>(idx)] == col) {
            if (x < 0) ListView_Scroll(list_, x, 0);
            else if (x + w > client.right) ListView_Scroll(list_, std::min(x, x + w - static_cast<int>(client.right)), 0);
            return;
        }
        x += w;
    }
}

void MainWindow::dragScroll() {
    // Mouse above/below (left/right of) the table: scroll in that direction and extend the selection
    if (!selDragging_ || !view_) return;
    POINT p;
    GetCursorPos(&p);
    ScreenToClient(list_, &p);
    RECT client{}, hr{};
    GetClientRect(list_, &client);
    GetWindowRect(ListView_GetHeader(list_), &hr);
    const int top = hr.bottom - hr.top;
    RECT ir{};
    ListView_GetItemRect(list_, std::max(0, ListView_GetTopIndex(list_)), &ir, LVIR_BOUNDS);
    const int rowH = std::max<int>(1, ir.bottom - ir.top);
    int dy = 0, dx = 0;
    if (p.y < top) dy = -((top - p.y) / rowH + 1);
    else if (p.y > client.bottom) dy = (p.y - client.bottom) / rowH + 1;
    if (cellMode_) {
        if (p.x < 0) dx = -s(20);
        else if (p.x > client.right) dx = s(20);
    }
    if (!dy && !dx) return;
    ListView_Scroll(list_, dx, dy * rowH);
    if (auto hit = cellAt(p, true)) {
        dragMoved_ = true;
        dragLast_ = *hit;
        dragTo(hit->row, hit->column);
    }
}

void MainWindow::onListKey(WPARAM key, bool& handled) {
    if (!view_ || view_->size() == 0) return;
    const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    const int n = static_cast<int>(view_->size());
    const int cur = std::max(0, caretRow());
    const int page = std::max(1, ListView_GetCountPerPage(list_));
    int row = cur;
    Column col = caretCol_;
    switch (key) {
    case VK_UP: row = cur - 1; break;
    case VK_DOWN: row = cur + 1; break;
    case VK_PRIOR: row = cur - page; break;
    case VK_NEXT: row = cur + page; break;
    case VK_HOME: row = 0; break;
    case VK_END: row = n - 1; break;
    case VK_LEFT:
    case VK_RIGHT: {
        if (!cellMode_) return;   // rows: scroll horizontally as before
        const auto cols = displayColumns();
        auto it = std::find(cols.begin(), cols.end(), caretCol_);
        if (it == cols.end()) it = cols.begin();
        else if (key == VK_LEFT && it != cols.begin()) --it;
        else if (key == VK_RIGHT && it + 1 != cols.end()) ++it;
        if (it == cols.end()) return;
        col = *it;
        break;
    }
    case VK_SPACE:
        if (!ctrl) return;
        handled = true;
        selectAt(cur, caretCol_, false, true);   // Ctrl+Space: toggle row (cell)
        return;
    default:
        return;
    }
    handled = true;
    row = std::clamp(row, 0, n - 1);
    if (ctrl && !shift) {
        // Ctrl+arrow: move only the caret
        caretCol_ = col;
        setCaret(row);
        selectionChanged();
        return;
    }
    selectAt(row, col, shift, ctrl && shift);
}

void MainWindow::selectAll() {
    auto* sel = selection();
    if (!sel || !view_ || view_->size() == 0) return;
    const auto cols = displayColumns();
    if (cols.empty()) return;
    sel->beginRange(*view_, 0, cols.front(), false);
    sel->setRange(*view_, view_->size() - 1, cellMode_ ? lv::columnMask(cols) : lv::kAllColumns);
    if (caretRow() < 0) setCaret(0);
    selectionChanged();
}

void MainWindow::setCellMode(bool on) {
    // The selection stays: whole rows become all their cells and vice versa
    cellMode_ = on;
    if (on) {
        const auto cols = displayColumns();
        if (!cols.empty() && std::find(cols.begin(), cols.end(), caretCol_) == cols.end()) caretCol_ = cols.front();
    }
    syncToolbar();
    selectionChanged();
}

void MainWindow::setCopyHeader(bool on) {
    copyHeader_ = on;
    syncToolbar();
}

void MainWindow::syncToolbar() {
    if (!toolbar_.hwnd()) return;
    toolbar_.setChecked(IDM_SIDEBAR, sidebarVisible_);
    toolbar_.setChecked(IDM_DETAIL, detailOpen_);
    toolbar_.setChecked(IDM_PAUSE, paused());
    toolbar_.setChecked(IDM_FIND, findVisible_);
    toolbar_.setChecked(IDM_COPY_HEADER, copyHeader_);
    toolbar_.setChecked(IDM_CELLS, cellMode_);
    toolbar_.setChecked(IDM_AUTO_DETAIL, autoDetail_);
    const bool has = doc() != nullptr;
    for (WORD cmd : {IDM_RELOAD, IDM_CLOSE, IDM_PAUSE, IDM_CLEAR_VIEW, IDM_RESET_FILTERS, IDM_COPY, IDM_SELECT_ALL})
        toolbar_.setEnabled(cmd, has);
    toolbar_.setEnabled(IDM_SHOW_ALL, cleared());
    // Changing them recreates the buttons: not now, the toolbar may be sending the message being handled
    if (toolbar_.action(IDM_OPEN) != openAction() || toolbar_.action(IDM_CLOSE) != closeAction_)
        PostMessageW(hwnd_, kMsgToolbarActions, 0, 0);
    settings::refresh(settingsPage_);
}

WORD MainWindow::openAction() const {
    const bool needsLog = openAction_ == IDM_OPEN_EDITOR || openAction_ == IDM_OPEN_FOLDER;
    return needsLog && (!doc() || doc()->files().empty()) ? static_cast<WORD>(IDM_OPEN) : openAction_;
}

void MainWindow::toolbarMenu(POINT pt) {
    enum { Labels = 1, ThemeSystem, ThemeLight, ThemeDark, TouchAuto, TouchOn, TouchOff };
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | (toolbarLabels_ ? MF_CHECKED : 0), Labels, L"Show labels");
    HMENU touch = CreatePopupMenu();
    AppendMenuW(touch, MF_STRING, TouchAuto, systemTouchMode() ? L"Like Windows (on)" : L"Like Windows (off)");
    AppendMenuW(touch, MF_STRING, TouchOn, L"On");
    AppendMenuW(touch, MF_STRING, TouchOff, L"Off");
    CheckMenuRadioItem(touch, TouchAuto, TouchOff, TouchAuto + static_cast<int>(touchSetting_), MF_BYCOMMAND);
    AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(touch), L"Touch mode");
    HMENU themes = CreatePopupMenu();
    appendThemeItems(themes, ThemeSystem, 1);
    AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(themes), L"Theme");
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(m);   // destroys the submenu too
    if (cmd == Labels) {
        toolbarLabels_ = !toolbarLabels_;
        toolbar_.setLabels(toolbarLabels_);
        layout();
    } else if (cmd == ThemeSystem) {
        setTheme(theme::Mode::System);
    } else if (cmd == ThemeLight) {
        setTheme(theme::Mode::Light);
    } else if (cmd == ThemeDark) {
        setTheme(theme::Mode::Dark);    } else if (cmd >= TouchAuto && cmd <= TouchOff) {
        setTouchSetting(static_cast<TouchSetting>(cmd - TouchAuto));
    }
}

void MainWindow::updateSidebarBold() {
    std::set<unsigned> docs;
    std::set<Sidebar::FileKey> files;
    if (const Doc* d = doc()) {
        const auto sources = d->selection.sources(d->model());
        if (temp_) {
            // The files of the combined view were copied from the selected logs, so equal paths are enough
            std::set<std::filesystem::path> from;
            for (auto s : sources)
                if (s < d->files().size()) from.insert(d->files()[s]);
            for (unsigned id : tempDocs_) {
                const auto* o = ws_.find(id);
                if (!o) continue;
                for (std::size_t k = 0; k < o->files().size(); ++k)
                    if (from.count(o->files()[k])) {
                        docs.insert(id);
                        files.insert({id, k});
                    }
            }
        } else {
            docs.insert(d->id());   // every row comes from this log, selected or not
            for (auto s : sources) files.insert({d->id(), s});
        }
    }
    sidebar_.setBold(std::move(docs), std::move(files));
}

void MainWindow::selectionChanged() {
    updateSidebarBold();
    if (temp_) sidebar_.showBold();   // with many logs the one in question is often scrolled out of view
    updateDetailSelection();
    InvalidateRect(list_, nullptr, FALSE);
    InvalidateRect(hwnd_, &statusRc_, FALSE);
    InvalidateRect(hwnd_, &findRc_, FALSE);   // "3 of 12" follows the caret
}

MainWindow::SelectionSummary MainWindow::selectionSummary() const {
    SelectionSummary r;
    if (!view_ || !doc()) return r;
    const std::size_t n = view_->size();
    const int caret = caretRow();
    if (caret >= 0 && static_cast<std::size_t>(caret) < n) r.position = L"Row " + grouped(static_cast<std::size_t>(caret) + 1) + L" of " + grouped(n);
    else r.position = plural(n, L"row", L"rows");

    const auto cols = displayColumns();
    const auto st = doc()->selection.stats(*view_, cols, cellMode_);
    r.rows = st.rows;
    if (st.rows == 0) return r;
    if (cellMode_)
        r.selected = plural(st.cells, L"cell", L"cells") + L" selected (" + plural(st.rows, L"row", L"rows") + L" × " +
                     plural(static_cast<std::size_t>(std::popcount(st.columns)), L"column", L"columns") + L")";
    else
        r.selected = plural(st.rows, L"row", L"rows") + L" selected";
    if (st.blocks > 1) r.selected += L" in " + grouped(st.blocks) + L" blocks";
    else if (st.rows > 1) r.selected += L", rows " + grouped(st.firstRow + 1) + L"–" + grouped(st.lastRow + 1);

    if (st.rows > 1 && st.earliest && st.latest) {
        const auto& a = model_->entry(*st.earliest);
        const auto& b = model_->entry(*st.latest);
        r.span = widenCell(a.field(Field::Time)) + L" – " + widenCell(b.field(Field::Time)) + L"  (" + timeSpan(st.span) + L")";
    }
    if (st.durations) {
        const wchar_t* unit = lv::isEfConnector(model_->format()) ? L" s" : L" ms";
        if (st.durations == 1) r.duration = number(st.durationSum) + unit;
        else
            r.duration = L"Σ " + number(st.durationSum) + unit + L", Ø " +
                         number(st.durationSum / static_cast<double>(st.durations)) + unit + L", max " +
                         number(st.durationMax) + unit;
    }
    if (st.errors) r.issues = plural(st.errors, L"error", L"errors");
    if (st.errors && st.warnings) r.issues += L", ";
    if (st.warnings) r.issues += plural(st.warnings, L"warning", L"warnings");
    return r;
}

std::wstring MainWindow::statusText() const {
    if (!view_ || !doc()) return L"No log open";
    const auto r = selectionSummary();
    const std::wstring sep = L"     ";
    std::wstring t = r.position;
    if (r.rows == 0) return t + sep + L"No selection";
    t += sep + r.selected;
    if (!r.span.empty()) t += sep + r.span;
    if (!r.duration.empty()) t += sep + L"Duration: " + r.duration;
    if (!r.issues.empty()) t += sep + r.issues;
    return t;
}

void MainWindow::updateDetailSelection() {
    if (!detailOpen_) return;
    std::vector<DetailPane::InfoRow> rows;
    const auto r = selectionSummary();
    if (r.rows > 1) {
        rows.emplace_back(L"SELECTION", r.selected);
        if (!r.span.empty()) rows.emplace_back(L"TIME SPAN", r.span);
        if (!r.duration.empty()) rows.emplace_back(L"DURATION", r.duration);
        if (!r.issues.empty()) rows.emplace_back(L"ISSUES", r.issues);
    }
    detail_.setSelectionInfo(std::move(rows));
}

void MainWindow::paintStatus(HDC target) {
    if (statusRc_.bottom <= statusRc_.top) return;
    const int w = statusRc_.right - statusRc_.left, h = statusRc_.bottom - statusRc_.top;
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, std::max(1, w), std::max(1, h));
    auto ob = SelectObject(dc, bmp);
    SetViewportOrgEx(dc, -statusRc_.left, -statusRc_.top, nullptr);

    theme::fillRect(dc, statusRc_, theme::pal().bg);
    RECT line{statusRc_.left, statusRc_.top, statusRc_.right, statusRc_.top + 1};
    theme::fillRect(dc, line, theme::pal().border);
    SetBkMode(dc, TRANSPARENT);

    // Right: the zoom field (click: menu, double click: 100 %). In touch mode in the
    // larger font, as the search bar; its target spans the whole height and the padding.
    const int pad = s(touchMode_ ? 16 : 12);
    SelectObject(dc, touchMode_ ? fonts_.uiLarge : fonts_.uiSmall);
    const std::wstring zoomText = L"Zoom " + std::to_wstring(zoom_) + L"%";
    SIZE zsz{};
    GetTextExtentPoint32W(dc, zoomText.c_str(), static_cast<int>(zoomText.size()), &zsz);
    zoomRc_ = {statusRc_.right - 2 * pad - zsz.cx, statusRc_.top + 1, statusRc_.right, statusRc_.bottom};
    if (hotZoom_) theme::fillRect(dc, zoomRc_, theme::pal().hoverStrong);
    RECT zt{zoomRc_.left + pad, zoomRc_.top, zoomRc_.right - pad, zoomRc_.bottom};
    // Dimmed at 100 %: nothing to reset
    SetTextColor(dc, zoom_ == 100 ? theme::pal().text2 : theme::pal().text1);
    DrawTextW(dc, zoomText.c_str(), -1, &zt, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    const int inset = s(touchMode_ ? 8 : 5);
    RECT sepRc{zoomRc_.left, statusRc_.top + inset, zoomRc_.left + 1, statusRc_.bottom - inset};
    theme::fillRect(dc, sepRc, theme::pal().border);

    const int textRight = zoomRc_.left - pad;
    SelectObject(dc, touchMode_ ? fonts_.ui : fonts_.uiSmall);
    SetTextColor(dc, theme::pal().text2);
    RECT tr{statusRc_.left + s(12), statusRc_.top + 1, textRight, statusRc_.bottom};
    const std::wstring text = statusText();
    DrawTextW(dc, text.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

    SetViewportOrgEx(dc, 0, 0, nullptr);
    BitBlt(target, statusRc_.left, statusRc_.top, w, h, dc, 0, 0, SRCCOPY);
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
}

void MainWindow::contextMenu(POINT pt) {
    if (!view_) return;
    LVHITTESTINFO hit{};
    hit.pt = pt;
    ScreenToClient(list_, &hit.pt);
    ListView_SubItemHitTest(list_, &hit);
    if (hit.iItem < 0 || static_cast<std::size_t>(hit.iItem) >= view_->size()) {
        // via keyboard below the rows: caret
        hit.iItem = caretRow();
        hit.iSubItem = 0;
        for (std::size_t i = 0; i < listColumns_.size(); ++i)
            if (listColumns_[i] == caretCol_) hit.iSubItem = static_cast<int>(i);
        if (hit.iItem < 0 || static_cast<std::size_t>(hit.iItem) >= view_->size()) return;
    }
    const std::uint32_t entry = view_->entryAt(static_cast<std::size_t>(hit.iItem));
    const lv::LogEntry& e = model_->entry(entry);
    Column col = listColumns_.at(static_cast<std::size_t>(std::max(0, hit.iSubItem)));
    auto fcol = lv::filterColumnOf(col);
    std::string value = fcol ? std::string(model_->filterValue(e, *fcol)) : std::string{};
    std::wstring shown = value.empty() ? L"(empty)" : widenCell(value);
    if (shown.size() > 40) shown = shown.substr(0, 39) + L"\u2026";

    enum { CopyRow = 1, CopyAlt, CopyCell, OnlyThis, HideThis, ResetFilters, ClearView, ShowAll, SelectAll, OptHeader, OptCells, OpenSource, OpenLog, ShowFolder };
    const auto st = doc()->selection.stats(*view_, displayColumns(), cellMode_);
    std::wstring copyText = cellMode_ ? (st.cells == 1 ? std::wstring(L"Copy cell") : L"Copy " + plural(st.cells, L"cell", L"cells"))
                                      : (st.rows == 1 ? std::wstring(L"Copy row") : L"Copy " + plural(st.rows, L"row", L"rows"));
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING | (st.rows ? 0 : MF_GRAYED), CopyRow, (copyText + L"\tCtrl+C").c_str());
    AppendMenuW(m, MF_STRING | (st.rows ? 0 : MF_GRAYED), CopyAlt,
                copyHeader_ ? L"Copy without header\tCtrl+Shift+C" : L"Copy with header\tCtrl+Shift+C");
    if (cellMode_ ? st.cells != 1 : true) AppendMenuW(m, MF_STRING, CopyCell, L"Copy this cell only");
    if (fcol) {
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, OnlyThis, (L"Show only \u201C" + shown + L"\u201D").c_str());
        AppendMenuW(m, MF_STRING, HideThis, (L"Hide \u201C" + shown + L"\u201D").c_str());
    }
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ResetFilters, L"Reset all filters");
    AppendMenuW(m, MF_STRING, ClearView, L"Clear view\tCtrl+L");
    if (cleared()) AppendMenuW(m, MF_STRING, ShowAll, L"Show all\tCtrl+Shift+L");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, SelectAll, L"Select all\tCtrl+A");
    AppendMenuW(m, MF_STRING | (copyHeader_ ? MF_CHECKED : 0), OptHeader, L"Include column headers when copying");
    AppendMenuW(m, MF_STRING | (cellMode_ ? MF_CHECKED : 0), OptCells, L"Select cells instead of rows");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, OpenSource, L"Open source in editor\tDouble-click");
    AppendMenuW(m, MF_STRING, OpenLog, (L"Open log in editor at line " + std::to_wstring(std::max<std::uint32_t>(1, e.line))).c_str());
    AppendMenuW(m, MF_STRING, ShowFolder, L"Show log in folder\tCtrl+Shift+E");
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(m);

    switch (cmd) {
    case CopyRow: copySelection(); break;
    case CopyAlt: copySelection(true); break;
    case CopyCell: setClipboard(hwnd_, widen(view_->cellText(static_cast<std::size_t>(hit.iItem), col))); break;
    case SelectAll: selectAll(); break;
    case OptHeader: setCopyHeader(!copyHeader_); break;
    case OptCells: setCellMode(!cellMode_); break;
    case OnlyThis: {
        auto f = view_->filter();
        std::set<std::string> others;
        for (auto& v : view_->distinctValues(*fcol))
            if (v.value != value) others.insert(v.value);
        f.setVisibleValues(*fcol, {value}, std::move(others));
        applyFilter(std::move(f));
        break;
    }
    case HideThis: {
        auto f = view_->filter();
        f.setHidden(*fcol, value, true);
        applyFilter(std::move(f));
        break;
    }
    case ResetFilters: SendMessageW(hwnd_, WM_COMMAND, IDM_RESET_FILTERS, 0); break;
    case ClearView: setViewCleared(true); break;
    case ShowAll: setViewCleared(false); break;
    case OpenSource: openSourceOf(entry); break;
    case OpenLog: openLogInEditor(model_->source(e.source).path, static_cast<int>(e.line)); break;
    case ShowFolder:
        if (doc()) {
            // The file of this row
            const auto& files = doc()->files();
            auto it = std::find(files.begin(), files.end(), model_->source(e.source).path);
            showLogInFolder(doc()->id(), it != files.end() ? std::optional<std::size_t>(it - files.begin()) : std::nullopt);
        }
        break;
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
    showValuePopup(r, f, view_->distinctValues(f), [this, f](std::set<std::string> shown, std::set<std::string> hidden) {
        auto st = view_->filter();
        st.setVisibleValues(f, std::move(shown), std::move(hidden));
        applyFilter(std::move(st));
    });
}

void MainWindow::showValuePopup(const RECT& anchor, FilterColumn f, std::vector<lv::LogView::ValueCount> values,
                                FilterPopup::OnOk onOk) {
    if (popup_) DestroyWindow(popup_);
    // Title as in the header of the table (it depends on the log format)
    std::wstring title = widen(lv::filterColumnKey(f));
    for (std::size_t c = 0; c < lv::kColumnCount; ++c)
        if (lv::filterColumnOf(static_cast<Column>(c)) == f) {
            title = widen(lv::columnTitle(static_cast<Column>(c), listFormat_));
            break;
        }
    popup_ = FilterPopup::show(hwnd_, anchor, std::move(title), std::move(values), fonts_.ui, std::move(onOk),
                               [this] { popup_ = nullptr; });
}

// ======================================================== Sidebar ==

template <class F>
void MainWindow::editFilter(const SidebarRef& ref, F edit, std::optional<SidebarRef> select) {
    activateDoc(ref.doc);   // nothing for the temporary view (Ctrl+V in the table while it is shown)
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
    case TVN_SELCHANGINGW: {
        if (sidebar_.building()) break;
        auto* nm = reinterpret_cast<NMTREEVIEWW*>(hdr);
        if (nm->action == TVC_UNKNOWN && !nm->itemOld.hItem && !ownSelect_ && ws_.active() &&
            !sidebar_.shows(*ws_.active())) {
            // The filter hides the active log, so no item has the caret: the TreeView would give it to the
            // first one as soon as it gets the focus, and that would switch the log
            result = TRUE;
            break;
        }
        break;
    }
    case TVN_SELCHANGEDW: {
        if (sidebar_.building()) break;
        auto* nm = reinterpret_cast<NMTREEVIEWW*>(hdr);
        if (auto r = sidebar_.refOf(nm->itemNew.hItem); r && isLogNode(*r)) activateDoc(r->doc);
        else endTempView();   // another item selected: the temporary view ends
        break;
    }
    case TVN_ITEMEXPANDEDW:
        sidebar_.onExpanded(*reinterpret_cast<NMTREEVIEWW*>(hdr));
        break;
    case TVN_BEGINDRAGW:
        beginSidebarDrag(reinterpret_cast<NMTREEVIEWW*>(hdr)->itemNew.hItem);
        break;
    case TVN_ITEMCHANGINGW: {
        // Only filters have checkboxes; the space key would otherwise show one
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
        // Do not rebuild the tree inside its own notification
        pendingToggle_ = r;
        PostMessageW(hwnd_, kMsgSidebarToggle, 0, 0);
        break;
    }
    case NM_CUSTOMDRAW:
        result = sidebar_.customDraw(*reinterpret_cast<NMTVCUSTOMDRAW*>(hdr));
        break;
    case TVN_GETINFOTIPW: {
        // Tooltip: complete filter as text (as it is copied) or the file paths
        auto* tip = reinterpret_cast<NMTVGETINFOTIPW*>(hdr);
        auto r = sidebar_.refOf(tip->hItem);
        if (!r || tip->cchTextMax <= 0) break;
        if (r->kind == SidebarRef::Kind::Recent && r->recent < recent_.size()) {
            std::wstring text;
            for (const auto& p : recent_[r->recent]) text += (text.empty() ? L"" : L"\n") + p.wstring();
            if (auto n = filterNodeOf(*r); n && !n->children.empty())
                text += L"\n\nFilter (restored when opened):\n" + widen(lv::serialize(*n));
            wcsncpy_s(tip->pszText, static_cast<std::size_t>(tip->cchTextMax), text.c_str(), _TRUNCATE);
            break;
        }
        if (r->kind == SidebarRef::Kind::RecentFilter) {
            std::wstring text;
            if (auto n = filterNodeOf(*r)) text = widen(lv::serialize(*n));
            wcsncpy_s(tip->pszText, static_cast<std::size_t>(tip->cchTextMax), text.c_str(), _TRUNCATE);
            break;
        }
        auto* d = isLogNode(*r) ? ws_.find(r->doc) : nullptr;
        if (!d) break;
        std::wstring text;
        const auto& f = d->view().filter();
        if (r->kind == SidebarRef::Kind::Doc) {
            for (const auto& p : d->files()) text += (text.empty() ? L"" : L"\n") + p.wstring();
        } else if (r->kind == SidebarRef::Kind::File) {
            if (r->file < d->files().size()) text = d->files()[r->file].wstring();
        } else if (r->kind == SidebarRef::Kind::Quick) {
            text = widen(lv::serialize(lv::quickPartNode(f, r->quick)));
        } else if (auto* n = lv::nodeAt(f.rules, r->path)) {
            text = widen(lv::serialize(*n));
        }
        wcsncpy_s(tip->pszText, static_cast<std::size_t>(tip->cchTextMax), text.c_str(), _TRUNCATE);
        break;
    }
    // Right-click/context menu key: the TreeView sends WM_CONTEXTMENU afterwards (see handle)
    case TVN_KEYDOWN: {
        auto* kd = reinterpret_cast<NMTVKEYDOWN*>(hdr);
        if (kd->wVKey == VK_DELETE) {
            auto r = sidebar_.selected();
            // The filter may hide the log with the caret while others are selected
            if (!r && temp_ && !tempDocs_.empty()) r = SidebarRef{SidebarRef::Kind::Doc, tempDocs_.front()};
            if (r) {
                pendingDelete_ = r;
                PostMessageW(hwnd_, kMsgSidebarDelete, 0, 0);
            }
            result = 1;
        } else if (kd->wVKey == VK_RETURN || kd->wVKey == VK_F2) {
            auto r = sidebar_.selected();
            if (r && canEditSidebarNode(*r)) {
                pendingEdit_ = r;
                PostMessageW(hwnd_, kMsgSidebarEdit, 0, 0);
            } else if (kd->wVKey == VK_F2) {
                break;
            } else if (r && r->kind == SidebarRef::Kind::Recent) {
                pendingRecent_ = r->recent;
                PostMessageW(hwnd_, kMsgSidebarOpenRecent, 0, 0);
            } else {
                SetFocus(list_);
            }
            result = 1;
        }
        break;
    }
    case NM_DBLCLK: {
        // Double-click on a filter edits it; on anything else the tree expands/collapses as usual
        POINT p;
        GetCursorPos(&p);
        TVHITTESTINFO hit{};
        hit.pt = p;
        ScreenToClient(sidebar_.hwnd(), &hit.pt);
        HTREEITEM item = TreeView_HitTest(sidebar_.hwnd(), &hit);
        if (!item || !(hit.flags & (TVHT_ONITEMICON | TVHT_ONITEMLABEL | TVHT_ONITEMRIGHT))) break;
        if (auto r = sidebar_.refOf(item); r && canEditSidebarNode(*r)) {
            pendingEdit_ = r;
            PostMessageW(hwnd_, kMsgSidebarEdit, 0, 0);
            result = TRUE;
        }
        break;
    }
    case TVN_BEGINLABELEDITW: {
        // Only text rules, and only when started by editSidebarNode (not by a slow second click)
        auto* nm = reinterpret_cast<NMTVDISPINFOW*>(hdr);
        auto r = sidebar_.refOf(nm->item.hItem);
        const lv::FilterNode* n = nullptr;
        if (labelEdit_ && r && r->sameNode(*labelEdit_))
            if (auto* d = ws_.find(r->doc)) n = lv::nodeAt(d->view().filter().rules, r->path);
        if (!n || n->kind != lv::FilterNode::Kind::Text) {
            labelEdit_.reset();
            result = TRUE;
            break;
        }
        if (HWND edit = TreeView_GetEditControl(sidebar_.hwnd())) {
            theme::applyEdit(edit);
            SetWindowTextW(edit, widen(n->pattern).c_str());
            SendMessageW(edit, EM_SETSEL, 0, -1);
        }
        result = FALSE;
        break;
    }
    case TVN_ENDLABELEDITW: {
        auto* nm = reinterpret_cast<NMTVDISPINFOW*>(hdr);
        auto r = std::exchange(labelEdit_, std::nullopt);
        // pszText nullptr: cancelled (Esc). Never let the tree take the text: the label is the description.
        if (r && nm->item.pszText) {
            pendingRename_.emplace(*r, nm->item.pszText);
            PostMessageW(hwnd_, kMsgSidebarRename, 0, 0);
        }
        result = FALSE;
        break;
    }
    case NM_CLICK: {
        // A click on an entry of the history opens it (not when expanding/collapsing)
        POINT p;
        GetCursorPos(&p);
        TVHITTESTINFO hit{};
        hit.pt = p;
        ScreenToClient(sidebar_.hwnd(), &hit.pt);
        HTREEITEM item = TreeView_HitTest(sidebar_.hwnd(), &hit);
        if (!item || !(hit.flags & (TVHT_ONITEM | TVHT_ONITEMRIGHT))) break;
        auto r = sidebar_.refOf(item);
        if (!r) break;
        if (r->kind == SidebarRef::Kind::Recent) {
            pendingRecent_ = r->recent;
            PostMessageW(hwnd_, kMsgSidebarOpenRecent, 0, 0);
        } else if (temp_ && isLogNode(*r)) {
            // A plain click on the item that already has the caret (no TVN_SELCHANGED): back to that log alone
            activateDoc(r->doc);
        }
        break;
    }
    }
}

bool MainWindow::canEditSidebarNode(const SidebarRef& ref) {
    // The quick search text has no field any more (filter bar removed): remove it, or save the search as a rule
    if (ref.kind == SidebarRef::Kind::Quick) return !ref.quick.search;
    if (ref.kind != SidebarRef::Kind::Rule) return false;
    const auto* d = ws_.find(ref.doc);
    const auto* n = d ? lv::nodeAt(d->view().filter().rules, ref.path) : nullptr;
    return n && !n->isGroup();   // groups: double-click expands/collapses as usual
}

void MainWindow::editSidebarNode(const SidebarRef& ref) {
    if (!canEditSidebarNode(ref)) return;
    activateDoc(ref.doc);
    if (!doc() || doc()->id() != ref.doc || !view_) return;
    const auto& f = view_->filter();

    RECT anchor{};
    if (!sidebar_.labelRect(ref, anchor)) return;

    if (ref.kind == SidebarRef::Kind::Quick) {
        // Column quick filter: the same popup as the ▼ in the header
        const FilterColumn c = ref.quick.column;
        showValuePopup(anchor, c, view_->distinctValues(c), [this, ref, c](std::set<std::string> shown,
                                                                         std::set<std::string> hidden) {
            editFilter(ref, [&](lv::FilterState& st) {
                st.setVisibleValues(c, std::move(shown), std::move(hidden));
                return true;
            });
        });
        return;
    }

    const lv::FilterNode* n = lv::nodeAt(f.rules, ref.path);
    if (!n) return;
    if (n->kind == lv::FilterNode::Kind::Text) {
        // In place, the tree shows the pattern instead of the description while editing
        HWND tree = sidebar_.hwnd();
        HTREEITEM item = sidebar_.itemOf(ref);
        if (!item) return;
        SetFocus(tree);
        TreeView_SelectItem(tree, item);
        labelEdit_ = ref;
        if (!TreeView_EditLabel(tree, item)) labelEdit_.reset();
        return;
    }

    // Values rule: tick what the rule lets through ("in" list ticked, "not in" list unticked)
    const FilterColumn c = n->column;
    const bool negate = n->negate;
    auto values = view_->distinctValues(c);
    for (auto& v : values) v.excluded = (n->values.count(v.value) != 0) == negate;
    std::set<std::string> listed;
    for (const auto& v : values) listed.insert(v.value);
    showValuePopup(anchor, c, std::move(values), [this, ref, c, negate, listed = std::move(listed)](
                                                     std::set<std::string> shown, std::set<std::string> hidden) {
        editFilter(ref, [&](lv::FilterState& st) {
            auto* node = lv::nodeAt(st.rules, ref.path);
            if (!node || node->kind != lv::FilterNode::Kind::Values || node->column != c || node->negate != negate)
                return false;
            // Values this log does not have (pasted filter, other log) were not in the list: keep them
            std::set<std::string> next;
            for (const auto& v : node->values)
                if (!listed.count(v)) next.insert(v);
            next.merge(negate ? hidden : shown);
            node->values = std::move(next);
            return true;
        });
    });
}

void MainWindow::renameTextRule(const SidebarRef& ref, std::wstring text) {
    std::string pattern = narrow(text);
    if (pattern.empty()) {
        // An empty text rule would match everything; removing is Del
        MessageBeep(MB_OK);
        rebuildSidebar(ref);
        return;
    }
    editFilter(ref, [&](lv::FilterState& st) {
        auto* n = lv::nodeAt(st.rules, ref.path);
        if (!n || n->kind != lv::FilterNode::Kind::Text) return false;
        n->pattern = std::move(pattern);
        return true;
    });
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
        // Quick filters have no off state: take them over as a disabled rule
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
        if (temp_ && std::find(tempDocs_.begin(), tempDocs_.end(), ref.doc) != tempDocs_.end()) {
            // Del on one of several selected logs closes all of them, as in Explorer
            const auto hidden = std::count_if(tempDocs_.begin(), tempDocs_.end(), [&](unsigned id) {
                const auto* d = ws_.find(id);
                return d && !sidebar_.shows(*d);
            });
            if (hidden) {
                const std::wstring ask = L"The filter hides " + std::to_wstring(hidden) + L" of the " +
                                         std::to_wstring(tempDocs_.size()) + L" selected logs. Close all of them?";
                if (MessageBoxW(hwnd_, ask.c_str(), L"LogViewer", MB_ICONQUESTION | MB_YESNO) != IDYES) break;
            }
            closeDocs(std::vector<unsigned>(tempDocs_));
        } else {
            closeDoc(ref.doc);
        }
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
    case SidebarRef::Kind::File:
        removeFileFromDoc(ref.doc, ref.file);
        break;
    case SidebarRef::Kind::RecentFilter:
        MessageBeep(MB_OK);   // read only: the filter of a closed log
        break;
    }
}

std::optional<lv::FilterNode> MainWindow::filterNodeOf(const SidebarRef& ref) {
    if (ref.kind == SidebarRef::Kind::Recent || ref.kind == SidebarRef::Kind::RecentFilter) {
        if (ref.recent >= recent_.size()) return std::nullopt;
        auto st = lv::parseFilterState(recent_.filter(ref.recent));
        if (!st) return std::nullopt;
        if (ref.kind == SidebarRef::Kind::Recent) return lv::combinedFilter(*st);
        if (ref.path.empty()) return lv::quickPartNode(*st, ref.quick);
        if (auto* n = lv::nodeAt(st->rules, ref.path)) return *n;
        return std::nullopt;
    }
    auto* d = ws_.find(ref.doc);
    if (!d) return std::nullopt;
    const auto& f = d->view().filter();
    switch (ref.kind) {
    case SidebarRef::Kind::Doc: return lv::combinedFilter(f);
    case SidebarRef::Kind::Quick: return lv::quickPartNode(f, ref.quick);
    case SidebarRef::Kind::Rule:
        if (auto* p = lv::nodeAt(f.rules, ref.path)) return *p;
        return std::nullopt;
    default: return std::nullopt;
    }
}

void MainWindow::copyFilter(const SidebarRef& ref) {
    auto n = filterNodeOf(ref);
    if (n && !(n->isGroup() && n->children.empty())) setClipboard(hwnd_, widen(lv::serialize(*n)));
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

// ------------------------------------------------- Merging and splitting --

void MainWindow::changeFilter(Doc& d, lv::FilterState f) {
    if (&d == doc()) {
        applyFilter(std::move(f));
        return;
    }
    d.setFilter(std::move(f));
    d.selection.retainVisible(d.view());
    rememberFilter(d);
    sidebar_.updateDoc(d);   // counters; the caller rebuilds the tree
}

void MainWindow::rememberFilter(const Doc& d) {
    if (&d == temp_.get()) return;   // the temporary view is not a log of the history
    // Only for logs in the history: an entry removed by the user stays removed
    if (recent_.setFilter(d.files(), lv::serializeFilterState(d.view().filter()))) saveRecent();
}

void MainWindow::mergeDocs(unsigned from, unsigned into, bool keepSource) {
    auto* s = static_cast<Doc*>(ws_.find(from));
    auto* t = static_cast<Doc*>(ws_.find(into));
    if (!s || !t || s == t) return;
    if (t->addFiles(s->files())) reloadDoc(*t);
    // The merged file set is a new history entry with the filter of the target
    recent_.touch(t->files(), lv::serializeFilterState(t->view().filter()));
    if (!keepSource) closeDoc(from);
    activateDoc(into);
    recentChanged(SidebarRef{SidebarRef::Kind::Doc, into});
}

void MainWindow::moveFile(unsigned from, std::size_t file, std::optional<unsigned> into,
                          std::optional<std::size_t> position, bool keepInSource) {
    auto* s = static_cast<Doc*>(ws_.find(from));
    if (!s || file >= s->files().size()) return;
    const std::filesystem::path path = s->files()[file];
    unsigned target = 0;
    if (into) {
        auto* t = static_cast<Doc*>(ws_.find(*into));
        if (!t || t == s) return;
        if (t->addFiles({path})) reloadDoc(*t);
        recent_.touch(t->files(), lv::serializeFilterState(t->view().filter()));
        target = t->id();
    } else {
        // Already open as a log of its own? Then that one is the target.
        if (auto* existing = ws_.findSingleFile(path)) {
            target = existing->id();
        } else {
            // The split-off file keeps the filter it was viewed with in the merged log
            auto d = std::make_unique<Doc>(std::vector<std::filesystem::path>{path}, forced_, s->view().filter());
            Doc& ref = static_cast<Doc&>(ws_.add(std::move(d), false));
            startWatcher(ref);
            target = ref.id();
            recent_.touch(ref.files(), lv::serializeFilterState(ref.view().filter()));
        }
        if (position) ws_.move(target, *position);
    }
    if (!keepInSource && s->removeFile(path)) {
        reloadDoc(*s);
        recent_.touch(s->files(), lv::serializeFilterState(s->view().filter()));
    }
    activateDoc(target);
    recentChanged(SidebarRef{SidebarRef::Kind::Doc, target});
}

void MainWindow::removeFileFromDoc(unsigned id, std::size_t file) {
    auto* d = static_cast<Doc*>(ws_.find(id));
    if (!d || file >= d->files().size()) return;
    if (d->files().size() < 2) {
        MessageBeep(MB_OK);   // the last file: close the log instead
        return;
    }
    if (!d->removeFile(d->files()[file])) return;
    reloadDoc(*d);
    recent_.touch(d->files(), lv::serializeFilterState(d->view().filter()));
    recentChanged(SidebarRef{SidebarRef::Kind::Doc, id});
}

void MainWindow::splitDoc(unsigned id) {
    // Last file first, each right behind the merged log: keeps the order of the files
    for (auto* d = ws_.find(id); d && d->files().size() > 1; d = ws_.find(id)) {
        auto i = ws_.indexOf(id);
        moveFile(id, d->files().size() - 1, std::nullopt, *i + 1, false);
    }
    activateDoc(id);
    rebuildSidebar(SidebarRef{SidebarRef::Kind::Doc, id});
}

// ----------------------------------------------------- Drag and drop --

void MainWindow::beginSidebarDrag(HTREEITEM item) {
    auto r = sidebar_.refOf(item);
    if (!r) return;
    DragItem it;
    it.ref = r;
    std::wstring text;
    DWORD allowed = DROPEFFECT_MOVE | DROPEFFECT_COPY;
    auto pathsText = [](const std::vector<std::filesystem::path>& files) {
        std::wstring t;
        for (const auto& f : files) t += (t.empty() ? L"" : L"\r\n") + f.wstring();
        return t;
    };
    switch (r->kind) {
    case SidebarRef::Kind::Quick:
    case SidebarRef::Kind::Rule:
    case SidebarRef::Kind::RecentFilter:
        it.kind = DragItem::Kind::Filter;
        it.node = filterNodeOf(*r);
        if (!it.node) return;
        text = widen(lv::serialize(*it.node));   // as text: droppable into an editor or another LogViewer
        if (r->kind == SidebarRef::Kind::RecentFilter) {
            it.copyOnly = true;
            allowed = DROPEFFECT_COPY;
        }
        break;
    case SidebarRef::Kind::Doc: {
        auto* d = ws_.find(r->doc);
        if (!d) return;
        it.kind = DragItem::Kind::Doc;
        text = pathsText(d->files());
        break;
    }
    case SidebarRef::Kind::File: {
        auto* d = ws_.find(r->doc);
        if (!d || r->file >= d->files().size() || d->files().size() < 2) return;
        it.kind = DragItem::Kind::File;
        text = d->files()[r->file].wstring();
        break;
    }
    case SidebarRef::Kind::Recent:
        if (r->recent >= recent_.size()) return;
        it.kind = DragItem::Kind::Recent;
        it.files = recent_[r->recent];
        it.copyOnly = true;
        allowed = DROPEFFECT_COPY;
        text = pathsText(it.files);
        break;
    case SidebarRef::Kind::RecentHeader:
        return;
    }
    dragOut_ = std::move(it);
    dnd::doDrag(sidebar_.hwnd(), text, allowed);   // modal; the drop itself is carried out afterwards
    dragOut_.reset();
}

std::optional<MainWindow::DropPlan> MainWindow::planDrop(const DragItem& item, POINT screen, bool copy) {
    using K = SidebarRef::Kind;
    using F = Sidebar::Feedback;
    const auto hit = sidebar_.dropHit(screen);
    const auto ref = sidebar_.refOf(hit.item);
    DropPlan plan;
    plan.copy = copy || item.copyOnly;
    plan.item = hit.item;

    // The open log the spot belongs to (the log, one of its files or filters)
    std::optional<unsigned> owner;
    if (ref && (ref->kind == K::Doc || ref->kind == K::File || ref->kind == K::Quick || ref->kind == K::Rule))
        owner = ref->doc;
    auto docItemOf = [&](unsigned id) {
        HTREEITEM h = hit.item;
        while (h) {
            auto r = sidebar_.refOf(h);
            if (r && r->kind == K::Doc && r->doc == id) return h;
            h = TreeView_GetParent(sidebar_.hwnd(), h);
        }
        return HTREEITEM{nullptr};
    };

    if (item.kind == DragItem::Kind::Filter) {
        if (!owner || !item.node) return std::nullopt;
        auto* t = ws_.find(*owner);
        if (!t) return std::nullopt;
        auto rules = t->view().filter().rules;   // dry run on a copy decides whether the spot is valid
        plan.action = DropPlan::Action::InsertFilter;
        plan.doc = *owner;
        const bool sameDoc = item.ref && item.ref->doc == *owner;
        const bool move = !plan.copy && sameDoc;
        // Onto a single filter (its middle) or a quick filter: combine both, AND or OR is asked on drop
        const lv::FilterNode* onto = ref->kind == K::Rule ? lv::nodeAt(rules, ref->path) : nullptr;
        if (ref->kind == K::Quick || (onto && !onto->isGroup() && hit.frac >= 0.25 && hit.frac < 0.75)) {
            if (sameDoc && item.ref->sameNode(*ref)) return std::nullopt;   // onto itself
            if (move && item.ref->kind == K::Rule && ref->kind == K::Rule &&
                !lv::combineMove(rules, item.ref->path, ref->path, lv::Combine::And))
                return std::nullopt;   // e.g. onto a filter inside the dragged group
            plan.action = DropPlan::Action::CombineFilter;
            plan.target = *ref;
            plan.feedback = F::Into;
            return plan;
        }
        if (ref->kind == K::Rule) {
            const lv::FilterNode* n = onto;
            if (!n) return std::nullopt;
            lv::FilterPath parent(ref->path.begin(), ref->path.end() - 1);
            if (n->isGroup() && hit.frac >= 0.25) {
                // On a group: into it (Explorer: onto a folder)
                plan.parent = ref->path;
                plan.index = n->children.size();
                plan.feedback = F::Into;
            } else {
                const bool after = !n->isGroup() && hit.frac >= 0.75;
                plan.parent = parent;
                plan.index = ref->path.back() + (after ? 1 : 0);
                plan.feedback = after ? F::After : F::Before;
            }
        } else {
            // On the log or one of its files: append as a rule
            plan.parent = {};
            plan.index = rules.size();
            plan.item = docItemOf(*owner);
            plan.feedback = F::Into;
        }
        if (move && item.ref->kind == K::Rule) {
            if (!lv::moveNode(rules, item.ref->path, plan.parent, plan.index)) return std::nullopt;
        } else if (!lv::insertAt(rules, plan.parent, plan.index, *item.node)) {
            return std::nullopt;
        }
        return plan;
    }

    // Logs, files and history entries: onto a log = merge into it, between logs = a log of its own there
    std::optional<std::size_t> source;   // sidebar position of a dragged log
    if (item.kind == DragItem::Kind::Doc && item.ref) source = ws_.indexOf(item.ref->doc);

    std::optional<std::size_t> position;   // between logs
    if (!ref) {
        position = ws_.size();   // empty area below everything
        plan.item = nullptr;
    } else if (ref->kind == K::RecentHeader) {
        if (hit.frac >= 0.5) return std::nullopt;
        position = ws_.size();
        plan.feedback = F::Before;
    } else if (ref->kind == K::Recent || ref->kind == K::RecentFilter) {
        return std::nullopt;
    } else if (ref->kind == K::Doc && hit.frac < 0.25) {
        position = ws_.indexOf(ref->doc);
        plan.feedback = F::Before;
    } else if (ref->kind == K::Doc && hit.frac > 0.75 && !hit.hasChildren) {
        position = *ws_.indexOf(ref->doc) + 1;
        plan.feedback = F::After;
    }
    if (!position && !owner) return std::nullopt;

    if (position) {
        plan.position = *position;
        switch (item.kind) {
        case DragItem::Kind::Doc:
            if (!source || *position == *source || *position == *source + 1) return std::nullopt;   // same place
            plan.action = DropPlan::Action::Reorder;
            plan.copy = false;
            break;
        case DragItem::Kind::File: plan.action = DropPlan::Action::SplitOff; break;
        default: plan.action = DropPlan::Action::Open; break;
        }
        return plan;
    }
    // Onto a log (or something inside it): merge
    const bool fromLog = item.kind == DragItem::Kind::Doc || item.kind == DragItem::Kind::File;
    if (fromLog && item.ref && item.ref->doc == *owner) return std::nullopt;   // onto itself
    plan.action = DropPlan::Action::Merge;
    plan.doc = *owner;
    plan.item = docItemOf(*owner);
    plan.feedback = F::Into;
    return plan;
}

void MainWindow::dropCombine(const DragItem& item, const DropPlan& plan) {
    using K = SidebarRef::Kind;
    auto* t = static_cast<Doc*>(ws_.find(plan.doc));
    if (!t || !item.node || !plan.target) return;

    // Ask how to combine, at the drop spot
    enum { CAnd = 1, COr };
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, CAnd, L"Combine with AND");
    AppendMenuW(m, MF_STRING, COr, L"Combine with OR");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);   // dropped from another window: the menu must close when clicking elsewhere
    const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    if (cmd != CAnd && cmd != COr) {
        rebuildSidebar();   // cancelled: clear the drop highlight
        return;
    }
    const lv::Combine op = cmd == CAnd ? lv::Combine::And : lv::Combine::Or;

    const SidebarRef& target = *plan.target;
    const bool movable = !plan.copy && item.ref && (item.ref->kind == K::Rule || item.ref->kind == K::Quick);
    const bool sameDoc = movable && item.ref->doc == plan.doc;
    // Moving from another log: take it out there first
    if (movable && !sameDoc) {
        if (auto* s = static_cast<Doc*>(ws_.find(item.ref->doc))) {
            lv::FilterState f = s->view().filter();
            if (item.ref->kind == K::Rule) lv::removeAt(f.rules, item.ref->path);
            else lv::clearQuickPart(f, item.ref->quick);
            changeFilter(*s, std::move(f));
        }
    }
    activateDoc(plan.doc);
    lv::FilterState f = t->view().filter();
    lv::FilterPath to = target.path;
    std::optional<lv::FilterPath> from;   // the dragged rule, if it moves within this log
    if (sameDoc && item.ref->kind == K::Rule) from = item.ref->path;
    if (target.kind == K::Quick) {
        // A quick filter becomes the first rule; the rules behind it shift by one
        to = {lv::pinQuickPart(f, target.quick)};
        if (from) ++(*from)[0];
    }
    std::optional<lv::FilterPath> at;
    if (from) {
        at = lv::combineMove(f.rules, *from, to, op);
    } else {
        if (sameDoc) lv::clearQuickPart(f, item.ref->quick);   // quick filter -> part of the combination
        at = lv::combineAt(f.rules, to, *item.node, op);
    }
    if (!at) {
        MessageBeep(MB_OK);
        rebuildSidebar();
        return;
    }
    applyFilter(std::move(f), SidebarRef{K::Rule, plan.doc, {}, *at});
}

DWORD MainWindow::sidebarDragOver(POINT screen, DWORD keys, DWORD allowed, bool drop) {
    if (!dragIn_) return DROPEFFECT_NONE;
    if (!drop) sidebar_.dragHover(screen);
    const bool copy = dnd::chooseEffect(keys, allowed, dragIn_->copyOnly) == DROPEFFECT_COPY;
    auto plan = planDrop(*dragIn_, screen, copy);
    if (!plan) {
        sidebar_.setDropFeedback(nullptr, Sidebar::Feedback::None);
        return DROPEFFECT_NONE;
    }
    // Files from Explorer are never "moved": the source must not delete them
    const DWORD effect = plan->copy ? DROPEFFECT_COPY : DROPEFFECT_MOVE;
    if (!(effect & allowed)) return DROPEFFECT_NONE;
    if (drop) {
        sidebar_.setDropFeedback(nullptr, Sidebar::Feedback::None);
        // Carried out after DoDragDrop has returned: it rebuilds the tree the drag started in
        pendingDrop_.emplace(*dragIn_, *plan);
        PostMessageW(hwnd_, kMsgSidebarDrop, 0, 0);
    } else {
        sidebar_.setDropFeedback(plan->item, plan->feedback);
    }
    return effect;
}

void MainWindow::executeDrop(const DragItem& item, const DropPlan& plan) {
    using K = SidebarRef::Kind;
    switch (plan.action) {
    case DropPlan::Action::InsertFilter: {
        auto* t = static_cast<Doc*>(ws_.find(plan.doc));
        if (!t || !item.node) return;
        const bool movable = !plan.copy && item.ref && (item.ref->kind == K::Rule || item.ref->kind == K::Quick);
        const bool sameDoc = movable && item.ref->doc == plan.doc;
        // Moving from another log: take it out there first
        if (movable && !sameDoc) {
            if (auto* s = static_cast<Doc*>(ws_.find(item.ref->doc))) {
                lv::FilterState f = s->view().filter();
                if (item.ref->kind == K::Rule) lv::removeAt(f.rules, item.ref->path);
                else lv::clearQuickPart(f, item.ref->quick);
                changeFilter(*s, std::move(f));
            }
        }
        activateDoc(plan.doc);
        lv::FilterState f = t->view().filter();
        std::optional<lv::FilterPath> at;
        if (sameDoc && item.ref->kind == K::Rule) {
            at = lv::moveNode(f.rules, item.ref->path, plan.parent, plan.index);
        } else {
            if (sameDoc) lv::clearQuickPart(f, item.ref->quick);   // quick filter -> rule at the spot
            at = lv::insertAt(f.rules, plan.parent, plan.index, *item.node);
        }
        if (!at) {
            MessageBeep(MB_OK);
            rebuildSidebar();
            return;
        }
        applyFilter(std::move(f), SidebarRef{K::Rule, plan.doc, {}, *at});
        break;
    }
    case DropPlan::Action::CombineFilter:
        dropCombine(item, plan);
        break;
    case DropPlan::Action::Merge:
        if (item.kind == DragItem::Kind::Doc && item.ref) {
            mergeDocs(item.ref->doc, plan.doc, plan.copy);
        } else if (item.kind == DragItem::Kind::File && item.ref) {
            moveFile(item.ref->doc, item.ref->file, plan.doc, std::nullopt, plan.copy);
        } else if (auto* t = static_cast<Doc*>(ws_.find(plan.doc))) {
            if (t->addFiles(expandFolders(item.files))) reloadDoc(*t);
            recent_.touch(t->files(), lv::serializeFilterState(t->view().filter()));
            activateDoc(plan.doc);
            recentChanged(SidebarRef{K::Doc, plan.doc});
        }
        break;
    case DropPlan::Action::Reorder:
        // Moved by hand: from now on the order is the user's
        logSort_ = LogSort::Own;
        if (item.ref && ws_.move(item.ref->doc, plan.position)) rebuildSidebar(SidebarRef{K::Doc, item.ref->doc});
        break;
    case DropPlan::Action::SplitOff:
        if (item.ref) moveFile(item.ref->doc, item.ref->file, std::nullopt, plan.position, plan.copy);
        break;
    case DropPlan::Action::Open: {
        // History entries open as they were (merged), files from Explorer one log each
        std::vector<unsigned> before;
        for (std::size_t i = 0; i < ws_.size(); ++i) before.push_back(ws_.at(i).id());
        openFiles(item.files, item.kind == DragItem::Kind::Recent ? Open::Merge : Open::Separate);
        std::size_t pos = plan.position;
        std::vector<unsigned> added;
        for (std::size_t i = 0; i < ws_.size(); ++i)
            if (std::find(before.begin(), before.end(), ws_.at(i).id()) == before.end()) added.push_back(ws_.at(i).id());
        for (unsigned id : added) ws_.move(id, pos++);
        if (!added.empty()) rebuildSidebar(SidebarRef{K::Doc, doc() ? doc()->id() : added.back()});
        break;
    }
    }
}

void MainWindow::logsMenu(POINT pt) {
    HMENU m = CreatePopupMenu();
    const UINT any = ws_.empty() ? MF_GRAYED : 0;
    const UINT several = shownDocs().size() > 1 ? 0 : MF_GRAYED;
    AppendMenuW(m, MF_STRING, IDM_OPEN, L"Open log files…\tCtrl+O");
    AppendMenuW(m, MF_STRING, IDM_OPEN_LOG_FOLDER, L"Open all logs of a folder…\tCtrl+Shift+O");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | any, IDM_FILTER_LOGS, L"Filter logs\tCtrl+Shift+F");
    AppendMenuW(m, MF_STRING | several, IDM_SELECT_ALL, sidebar_.filtered() ? L"Select all shown logs\tCtrl+A" : L"Select all logs\tCtrl+A");
    AppendMenuW(m, MF_STRING | several, IDM_INVERT_LOGS, L"Invert selection\tCtrl+I");
    constexpr UINT kSort = 1;   // + LogSort; far below the IDM_ commands
    AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(logSortMenu(kSort)), L"Sort logs");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | any, IDM_CLOSE_ALL, L"Close all logs\tCtrl+Shift+W");
    const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
    if (cmd >= 1 && cmd <= 3) setLogSort(static_cast<LogSort>(cmd - 1));
    else if (cmd == IDM_SELECT_ALL) selectAllDocs();   // whatever has the focus
    else if (cmd) SendMessageW(hwnd_, WM_COMMAND, static_cast<WPARAM>(cmd), 0);
}

void MainWindow::sidebarMenu(POINT pt, bool fromKeyboard) {
    commitDocMarks();
    HWND tree = sidebar_.hwnd();
    HTREEITEM item = fromKeyboard ? TreeView_GetSelection(tree) : sidebar_.itemAt(pt);
    if (fromKeyboard) {
        RECT r{};
        if (item && TreeView_GetItemRect(tree, item, &r, TRUE)) pt = {r.left, r.bottom};
        ClientToScreen(tree, &pt);
    }
    auto ref = sidebar_.refOf(item);

    enum {
        MToggle = 1, MNegate, MCopy, MPasteAdd, MPasteAnd, MPasteOr, MNextAnd, MNextOr, MSwitchOp, MUngroup,
        MRemove, MCopyAll, MClearAll, MAddFiles, MReload, MPause, MClearView, MShowAll, MClose, MSplit,
        MFileSplitOff, MFileRemove, MEditFind, MEditor, MFolder, MCopyPath, MCloseAll,
        MLogFolder, MSelectAll, MInvert, MSort, MSortLast = MSort + 2,
    };
    if (!ref) {
        logsMenu(pt);
        return;
    }
    HMENU m = CreatePopupMenu();
    if (temp_ && ref->kind == SidebarRef::Kind::Doc &&
        std::find(tempDocs_.begin(), tempDocs_.end(), ref->doc) != tempDocs_.end()) {
        // One of several selected logs: the menu is about the combination, the selection stays
        enum { TKeep = 1, TEnd, TSelectAll, TInvert, TCloseSel, TCloseAll };
        const std::wstring n = std::to_wstring(tempDocs_.size());
        AppendMenuW(m, MF_STRING, TKeep, L"Keep as merged log");
        AppendMenuW(m, MF_STRING, TEnd, L"End combined view\tCtrl+W");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, TSelectAll, sidebar_.filtered() ? L"Select all shown logs\tCtrl+A" : L"Select all logs\tCtrl+A");
        AppendMenuW(m, MF_STRING, TInvert, L"Invert selection\tCtrl+I");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, TCloseSel, (L"Close the " + n + L" selected logs\tDel").c_str());
        AppendMenuW(m, MF_STRING, TCloseAll, L"Close all logs\tCtrl+Shift+W");
        int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
        DestroyMenu(m);
        switch (cmd) {
        case TKeep: keepTempView(); break;
        case TEnd: endTempView(); break;
        case TSelectAll: selectAllDocs(); break;
        case TInvert: invertDocs(); break;
        case TCloseSel: deleteSidebarNode(*ref); break;
        case TCloseAll: closeAllDocs(); break;
        }
        return;
    }
    ownSelect_ = true;
    TreeView_SelectItem(tree, item); // activates the log
    ownSelect_ = false;
    if (!isLogNode(*ref)) {
        enum { ROpen = 1, RAdd, RRemove, RRemoveMissing, RClear, RCopyFilter, RAddFilter, RCopyPath };
        if (ref->kind == SidebarRef::Kind::Recent) {
            const bool missing = ref->recent < recentMissing_.size() && recentMissing_[ref->recent];
            AppendMenuW(m, MF_STRING | (missing ? MF_GRAYED : 0), ROpen, L"Open\tEnter");
            AppendMenuW(m, MF_STRING | (missing || !doc() ? MF_GRAYED : 0), RAdd, L"Add to the current log");
            AppendMenuW(m, MF_STRING, RCopyPath, ref->recent < recent_.size() && recent_[ref->recent].size() > 1
                                                     ? L"Copy file paths" : L"Copy file path");
            AppendMenuW(m, MF_STRING, RRemove, L"Remove from history\tDel");
            if (!recent_.filter(ref->recent).empty())
                AppendMenuW(m, MF_STRING, RCopyFilter, L"Copy remembered filters\tCtrl+C");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        } else if (ref->kind == SidebarRef::Kind::RecentFilter) {
            AppendMenuW(m, MF_STRING, RCopyFilter, L"Copy filter\tCtrl+C");
            AppendMenuW(m, MF_STRING | (doc() ? 0 : MF_GRAYED), RAddFilter, L"Add to the current log");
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
        case RCopyFilter: copyFilter(*ref); break;
        case RCopyPath:
            if (ref->recent < recent_.size()) copyPaths(hwnd_, recent_[ref->recent]);
            break;
        case RAddFilter:
            if (auto n = filterNodeOf(*ref); n && doc()) {
                editFilter(SidebarRef{SidebarRef::Kind::Doc, doc()->id()}, [&](lv::FilterState& f) {
                    f.rules.push_back(std::move(*n));
                    return true;
                });
            }
            break;
        }
        return;
    }
    if (!ws_.find(ref->doc)) {
        DestroyMenu(m);
        return;
    }
    const auto& f = ws_.find(ref->doc)->view().filter();
    const UINT paste = clipboardFilter(false) ? MF_STRING : MF_STRING | MF_GRAYED;
    const bool merged = ws_.find(ref->doc)->files().size() > 1;

    if (ref->kind == SidebarRef::Kind::File) {
        // A file of a merged log; the same as dragging it out of the log
        AppendMenuW(m, MF_STRING, MEditor, L"Open in editor");
        AppendMenuW(m, MF_STRING, MFolder, L"Show in folder");
        AppendMenuW(m, MF_STRING, MCopyPath, L"Copy file path");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, MFileSplitOff, L"Open as a separate log");
        AppendMenuW(m, MF_STRING, MFileRemove, L"Remove from this log\tDel");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, MSplit, L"Split into separate logs");
    } else if (ref->kind == SidebarRef::Kind::Doc) {
        AppendMenuW(m, paste, MPasteAdd, L"Paste filter\tCtrl+V");
        AppendMenuW(m, MF_STRING, MCopyAll, L"Copy all filters\tCtrl+C");
        AppendMenuW(m, MF_STRING, MClearAll, L"Clear all filters");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, MAddFiles, L"Add files to this log…");
        AppendMenuW(m, MF_STRING, MLogFolder, L"Open all logs of this folder");
        AppendMenuW(m, MF_STRING, MEditor, merged ? L"Open in editor (current row's file)\tCtrl+E" : L"Open in editor\tCtrl+E");
        AppendMenuW(m, MF_STRING, MFolder, merged ? L"Show files in folder\tCtrl+Shift+E" : L"Show in folder\tCtrl+Shift+E");
        AppendMenuW(m, MF_STRING, MCopyPath, merged ? L"Copy file paths" : L"Copy file path");
        if (merged) AppendMenuW(m, MF_STRING, MSplit, L"Split into separate logs");
        AppendMenuW(m, MF_STRING, MReload, L"Reload\tF5");
        AppendMenuW(m, MF_STRING, MPause, paused() ? L"Resume" : L"Pause");
        AppendMenuW(m, MF_STRING, MClearView, L"Clear view\tCtrl+L");
        if (cleared()) AppendMenuW(m, MF_STRING, MShowAll, L"Show all\tCtrl+Shift+L");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        if (ws_.size() > 1) {
            AppendMenuW(m, MF_STRING, MSelectAll, sidebar_.filtered() ? L"Select all shown logs\tCtrl+A" : L"Select all logs\tCtrl+A");
            AppendMenuW(m, MF_STRING, MInvert, L"Invert selection\tCtrl+I");
            AppendMenuW(m, MF_POPUP, reinterpret_cast<UINT_PTR>(logSortMenu(MSort)), L"Sort logs");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        }
        AppendMenuW(m, MF_STRING, MClose, L"Close log\tCtrl+W");
        AppendMenuW(m, MF_STRING, MCloseAll, L"Close all logs\tCtrl+Shift+W");
    } else {
        const lv::FilterNode* node = ref->kind == SidebarRef::Kind::Rule ? lv::nodeAt(f.rules, ref->path) : nullptr;
        const bool enabled = node ? node->enabled : true;
        // Column quick filters are exclusion lists, hence negated
        const bool negated = node ? node->negate : !ref->quick.search;
        if ((node && node->kind == lv::FilterNode::Kind::Text) || (!node && ref->quick.search)) {
            AppendMenuW(m, MF_STRING, MEditFind, L"Edit in search bar");
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        }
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

    if (cmd >= MSort && cmd <= MSortLast) {
        setLogSort(static_cast<LogSort>(cmd - MSort));
        return;
    }
    const SidebarRef r = *ref;
    // Take quick filters over as first rule before structural changes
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
    case MEditFind: editInFind(r); break;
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
    case MLogFolder:
        if (const auto* d = ws_.find(r.doc); d && !d->files().empty()) {
            openFiles({d->files().front().parent_path()}, Open::Separate);
            activateDoc(r.doc);   // its neighbours are added, the log itself stays shown
        }
        break;
    case MSelectAll: selectAllDocs(); break;
    case MInvert: invertDocs(); break;
    case MReload:
        if (doc()) reloadDoc(*doc());
        break;
    case MPause: setPaused(!paused()); break;
    case MClearView: setViewCleared(true); break;
    case MShowAll: setViewCleared(false); break;
    case MClose: closeDoc(r.doc); break;
    case MCloseAll: closeAllDocs(); break;
    case MSplit: splitDoc(r.doc); break;
    case MFileSplitOff:
        if (auto i = ws_.indexOf(r.doc)) moveFile(r.doc, r.file, std::nullopt, *i + 1, false);
        break;
    case MFileRemove: removeFileFromDoc(r.doc, r.file); break;
    case MEditor:
        if (r.kind == SidebarRef::Kind::File) {
            if (const auto* d = ws_.find(r.doc); d && r.file < d->files().size()) openLogInEditor(d->files()[r.file], 0);
        } else if (auto loc = currentLogLocation()) {
            openLogInEditor(loc->first, loc->second);   // the log was activated above
        }
        break;
    case MFolder:
        showLogInFolder(r.doc, r.kind == SidebarRef::Kind::File ? std::optional<std::size_t>(r.file) : std::nullopt);
        break;
    case MCopyPath:
        if (const auto* d = ws_.find(r.doc)) {
            if (r.kind != SidebarRef::Kind::File) copyPaths(hwnd_, d->files());
            else if (r.file < d->files().size()) copyPaths(hwnd_, {d->files()[r.file]});
        }
        break;
    }
}

// ============================================================= Detail ==

void MainWindow::openDetail() {
    // Without a selected row the pane opens empty: the details stay available (e.g. undocked on a second screen)
    updateDetailSelection();
    if (auto e = selectedEntry(); e && model_) detail_.show(*model_, *e);
    else detail_.clear();
    if (!detailOpen_) {
        detailOpen_ = true;
        showDetailWindow(true);
        layout();
        int row = ListView_GetNextItem(list_, -1, LVNI_SELECTED);
        if (row >= 0) ListView_EnsureVisible(list_, row, FALSE);
    }
}

void MainWindow::closeDetail() {
    if (!detailOpen_) return;
    detailOpen_ = false;
    detailMax_ = false;
    detail_.setMaximized(false);
    showDetailWindow(false);
    detail_.clear();
    layout();
    SetFocus(list_);
}

void MainWindow::showDetailWindow(bool show) {
    if (detailFloat_) {
        ShowWindow(detail_.hwnd(), SW_SHOW);   // always visible inside the frame
        if (show) {
            detailFrame_.show(detailPlacement_ ? &*detailPlacement_ : nullptr);
            detailPlacement_.reset();   // applied; from now on the frame keeps its own position
        } else {
            detailFrame_.hide();
        }
    } else {
        ShowWindow(detail_.hwnd(), show ? SW_SHOW : SW_HIDE);
    }
}

void MainWindow::setDetailFloating(bool f) {
    if (f == detailFloat_ || !detail_.hwnd()) return;
    HWND pane = detail_.hwnd();
    if (f) {
        if (!detailFrame_.hwnd()) {
            if (!detailFrame_.create([this] { closeDetail(); })) return;
            theme::applyTitleBar(detailFrame_.hwnd());
        }
        // No saved position: where the docked pane is (or would be), so it comes out in place
        if (!detailPlacement_ && !detailFrame_.placement()) {
            RECT r;
            if (detailDocked() && !detailMax_) {
                GetWindowRect(pane, &r);
            } else {
                GetWindowRect(hwnd_, &r);
                r.left = std::max(r.left, r.right - s(detailWidth96_));
            }
            const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(detailFrame_.hwnd(), GWL_STYLE));
            RECT fr = r;
            AdjustWindowRectExForDpi(&fr, style, FALSE, 0, dpi_);
            // Client area where the pane was; title bar and border around it
            SetWindowPos(detailFrame_.hwnd(), nullptr, fr.left, fr.top, fr.right - fr.left, fr.bottom - fr.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        const bool open = detailOpen_;
        detailMax_ = false;
        detail_.setMaximized(false);
        ShowWindow(pane, SW_HIDE);
        SetParent(pane, detailFrame_.hwnd());
        detail_.setFloating(true);
        detailFrame_.setContent(pane, detail_.body());
        detailFloat_ = true;
        // Undocked (e.g. on the second screen) the window stays open: a click on a row should not close it
        autoDetailDocked_ = autoDetail_;
        autoDetail_ = false;
        showDetailWindow(open);
    } else {
        detailFrame_.hide();
        ShowWindow(pane, SW_HIDE);
        detailFrame_.setContent(nullptr, nullptr);
        SetParent(pane, hwnd_);
        detail_.setFloating(false);
        detailFloat_ = false;
        autoDetail_ = autoDetailDocked_;
        showDetailWindow(detailOpen_);
        if (GetActiveWindow() != hwnd_) SetActiveWindow(hwnd_);
    }
    layout();
}

// ============================================================= Layout ==

void MainWindow::layout() {
    if (!list_) return;
    RECT rc;
    GetClientRect(hwnd_, &rc);
    // Toolbar at the very top, below it header band and search bar
    toolbar_.layout(rc.right);
    syncToolbar();
    const int tbH = toolbar_.height();
    headerRc_ = {0, tbH, rc.right, tbH + s(54)};
    // Search bar below the filter bar while open; bigger in touch mode
    const int findH = touchMode_ ? s(54) : s(40);
    findRc_ = findVisible_ ? RECT{0, headerRc_.bottom, rc.right, headerRc_.bottom + findH} : RECT{};
    const int top = findVisible_ ? findRc_.bottom + 1 : headerRc_.bottom;
    // Status bar at the bottom over the full width
    statusRc_ = {0, std::max<LONG>(top, rc.bottom - s(touchMode_ ? 40 : 26)), rc.right, rc.bottom};
    rc.bottom = statusRc_.top;

    HDC dc = GetDC(hwnd_);
    layoutChips(dc);
    ReleaseDC(hwnd_, dc);

    layoutFind(rc.right);

    int h = std::max<int>(0, rc.bottom - top);
    // Sidebar on the left
    int x0 = 0;
    if (sidebarVisible_) {
        int sw = std::clamp(s(sidebarWidth96_), s(140), std::max(s(140), static_cast<int>(rc.right) - s(400)));
        int cap = s(touchMode_ ? 42 : 30);
        sideCapRc_ = {0, top, sw, top + cap};
        MoveWindow(sidebar_.hwnd(), 0, top + cap, sw, std::max(0, h - cap), TRUE);
        if (!IsWindowVisible(sidebar_.hwnd())) ShowWindow(sidebar_.hwnd(), SW_SHOWNA);
        sideSplitRc_ = {sw, top, sw + s(5), rc.bottom};
        x0 = sideSplitRc_.right;
        // Collapse button in the caption of the sidebar
        int bw = s(26);
        chips_.push_back({{sw - bw - s(6), top + (cap - s(22)) / 2, sw - s(6), top + (cap - s(22)) / 2 + s(22)},
                          ChipKind::Sidebar, 1});
    } else {
        sideCapRc_ = {};
        sideSplitRc_ = {};
        if (IsWindowVisible(sidebar_.hwnd())) ShowWindow(sidebar_.hwnd(), SW_HIDE);
    }
    layoutSidebarCaption();
    const int width = std::max(0, static_cast<int>(rc.right) - x0);

    if (detailDocked() && detailMax_) {
        MoveWindow(list_, x0, top, 0, h, TRUE);
        splitRc_ = {};
        MoveWindow(detail_.hwnd(), x0, top, width, h, TRUE);
    } else if (detailDocked()) {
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

void MainWindow::rebuildSidebar(const std::optional<SidebarRef>& prefer) {
    // Here, because every way to open, close, merge or split logs ends here
    if (logSort_ != LogSort::Own) ws_.sortByTitle(logSort_ == LogSort::NameDescending);
    updateSidebarBold();   // before: the items are inserted with their state
    sidebar_.rebuild(ws_, prefer);
    layoutSidebarCaption();
}

void MainWindow::setLogSort(LogSort s) {
    logSort_ = s;
    rebuildSidebar();
}

HMENU MainWindow::logSortMenu(UINT first) const {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, first + static_cast<UINT>(LogSort::Name), L"By name");
    AppendMenuW(m, MF_STRING, first + static_cast<UINT>(LogSort::NameDescending), L"By name, descending");
    AppendMenuW(m, MF_STRING, first + static_cast<UINT>(LogSort::Own), L"Own order (drag and drop)");
    const UINT cur = first + static_cast<UINT>(logSort_);
    CheckMenuRadioItem(m, cur, cur, cur, MF_BYCOMMAND);
    return m;
}

LRESULT CALLBACK MainWindow::sidebarProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref) {
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, sidebarProc, id);
    else if (reinterpret_cast<MainWindow*>(ref)->onSidebarMessage(m, w, l)) return 0;
    return DefSubclassProc(h, m, w, l);
}

bool MainWindow::onSidebarMessage(UINT m, WPARAM w, LPARAM l) {
    HWND tree = sidebar_.hwnd();
    const POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};   // mouse messages only
    switch (m) {
    case WM_LBUTTONDOWN: {
        TVHITTESTINFO hit{};
        hit.pt = p;
        HTREEITEM item = TreeView_HitTest(tree, &hit);
        auto r = item && !(hit.flags & TVHT_ONITEMBUTTON) ? sidebar_.refOf(item) : std::nullopt;
        if (!r || r->kind != SidebarRef::Kind::Doc) return false;
        SetFocus(tree);
        docPress_ = DocPress{r->doc, p, p, (w & MK_SHIFT) != 0, (w & MK_CONTROL) != 0};
        SetCapture(tree);
        SetTimer(tree, kTimerDocHold, kHoldMs, nullptr);
        return true;
    }
    case WM_MOUSEMOVE:
        if (!docPress_) return false;
        docPress_->last = p;
        if (docPress_->selecting) {
            dragDocsTo(p);
        } else if (std::abs(p.x - docPress_->start.x) > GetSystemMetrics(SM_CXDRAG) ||
                   std::abs(p.y - docPress_->start.y) > GetSystemMetrics(SM_CYDRAG)) {
            // Moved at once: drag and drop
            const unsigned id = docPress_->doc;
            endDocDrag();
            beginSidebarDrag(sidebar_.itemOf(SidebarRef{SidebarRef::Kind::Doc, id}));
        }
        return true;
    case WM_LBUTTONUP: {
        if (!docPress_) return false;
        const DocPress press = *docPress_;
        endDocDrag();
        if (press.selecting) {
            commitDocMarks();
        } else if (press.shift || press.ctrl) {
            startDocRange(press.doc, press.shift, press.ctrl);
            commitDocMarks();
        } else if (HTREEITEM item = sidebar_.itemOf(SidebarRef{SidebarRef::Kind::Doc, press.doc})) {
            ownSelect_ = true;
            TreeView_SelectItem(tree, item);
            ownSelect_ = false;
            activateDoc(press.doc);   // the item had the caret already (no TVN_SELCHANGED): back to that log alone
        }
        return true;
    }
    case WM_CAPTURECHANGED:
        if (docPress_) {   // taken away, e.g. by a message box
            endDocDrag();
            dropDocMarks();
        }
        return false;
    case WM_TIMER:
        if (w == kTimerDocHold) {
            KillTimer(tree, kTimerDocHold);
            if (docPress_ && !docPress_->selecting) beginDocDrag();
            return true;
        }
        if (w == kTimerDocScroll) {
            if (docPress_) dragDocsTo(docPress_->last);
            return true;
        }
        return false;
    case WM_KEYDOWN: {
        // Shift+arrow keys extend the selection of logs
        if (GetKeyState(VK_SHIFT) >= 0) return false;
        const auto sel = sidebar_.selected();
        if (!temp_ && !docMarks_ && !(sel && sel->kind == SidebarRef::Kind::Doc)) return false;
        const auto shown = shownDocs();
        if (shown.empty()) return false;
        const bool ranging = (temp_ || docMarks_) && docRange_.end;
        const unsigned from = ranging ? *docRange_.end : ws_.active()->id();
        const auto it = std::find(shown.begin(), shown.end(), from);
        const auto last = static_cast<std::ptrdiff_t>(shown.size()) - 1;
        std::ptrdiff_t i = it != shown.end() ? it - shown.begin() : 0;
        const auto page = std::max<std::ptrdiff_t>(1, static_cast<std::ptrdiff_t>(TreeView_GetVisibleCount(tree)) - 1);
        switch (w) {
        case VK_UP: --i; break;
        case VK_DOWN: ++i; break;
        case VK_PRIOR: i -= page; break;
        case VK_NEXT: i += page; break;
        case VK_HOME: i = 0; break;
        case VK_END: i = last; break;
        default: return false;
        }
        const unsigned to = shown[static_cast<std::size_t>(std::clamp<std::ptrdiff_t>(i, 0, last))];
        startDocRange(to, true, false);
        if (HTREEITEM item = sidebar_.itemOf(SidebarRef{SidebarRef::Kind::Doc, to})) TreeView_EnsureVisible(tree, item);
        SetTimer(hwnd_, kTimerDocMarks, 300, nullptr);
        return true;
    }
    default:
        return false;
    }
}

void MainWindow::beginDocDrag() {
    docPress_->selecting = true;
    startDocRange(docPress_->doc, docPress_->shift, docPress_->ctrl);
    SetTimer(sidebar_.hwnd(), kTimerDocScroll, 60, nullptr);
}

void MainWindow::endDocDrag() {
    HWND tree = sidebar_.hwnd();
    docPress_.reset();   // before ReleaseCapture, which sends WM_CAPTURECHANGED
    KillTimer(tree, kTimerDocHold);
    KillTimer(tree, kTimerDocScroll);
    if (GetCapture() == tree) ReleaseCapture();
}

std::optional<unsigned> MainWindow::docAt(POINT p) const {
    RECT rc{};
    GetClientRect(sidebar_.hwnd(), &rc);
    TVHITTESTINFO hit{};
    hit.pt = {rc.right / 2, std::clamp<LONG>(p.y, 0, std::max<LONG>(0, rc.bottom - 1))};
    if (auto r = sidebar_.refOf(TreeView_HitTest(sidebar_.hwnd(), &hit)); r && isLogNode(*r)) return r->doc;
    const auto shown = shownDocs();   // in "Recent" or below it: the last log
    return shown.empty() ? std::nullopt : std::optional<unsigned>(shown.back());
}

void MainWindow::dragDocsTo(POINT p) {
    HWND tree = sidebar_.hwnd();
    RECT rc{};
    GetClientRect(tree, &rc);
    if (p.y < 0) SendMessageW(tree, WM_VSCROLL, SB_LINEUP, 0);
    else if (p.y >= rc.bottom) SendMessageW(tree, WM_VSCROLL, SB_LINEDOWN, 0);
    if (auto id = docAt(p); id && docRange_.end != id) markDocRange(*id);
}

std::wstring MainWindow::sidebarCaption() const {
    std::wstring cap = L"OPEN LOGS";
    const std::size_t shown = shownDocs().size();
    if (shown != ws_.size()) cap += L" (" + std::to_wstring(shown) + L" / " + std::to_wstring(ws_.size()) + L")";
    else if (shown > 1) cap += L" (" + std::to_wstring(shown) + L")";
    if (logSort_ != LogSort::Own) cap += logSort_ == LogSort::Name ? L" \u25B2" : L" \u25BC";
    return cap;
}

void MainWindow::layoutSidebarCaption() {
    if (!logFilterEdit_) return;
    std::erase_if(chips_, [](const Chip& c) { return c.kind == ChipKind::LogFilterClear || c.kind == ChipKind::LogSort; });
    const bool filtering = GetWindowTextLengthW(logFilterEdit_) > 0;
    // Nothing to filter with a single log; the field stays while it has the focus or a text
    const bool show = sidebarVisible_ && (ws_.size() > 1 || filtering || GetFocus() == logFilterEdit_);
    sideLabelRc_ = {sideCapRc_.left + s(12), sideCapRc_.top, sideCapRc_.right - s(36), sideCapRc_.bottom};
    if (!show) {
        if (GetFocus() == logFilterEdit_) SetFocus(list_);
        ShowWindow(logFilterEdit_, SW_HIDE);
    } else {
        HDC dc = GetDC(hwnd_);
        auto old = SelectObject(dc, fonts_.uiSmallBold);
        const std::wstring cap = sidebarCaption();
        SIZE sz{};
        GetTextExtentPoint32W(dc, cap.c_str(), static_cast<int>(cap.size()), &sz);
        SelectObject(dc, old);
        ReleaseDC(hwnd_, dc);
        const int eh = s(touchMode_ ? 32 : 22);
        const int y = sideCapRc_.top + (sideCapRc_.bottom - sideCapRc_.top - eh) / 2;
        int right = sideLabelRc_.right;
        if (filtering) {
            const int cw = s(touchMode_ ? 32 : 20);
            chips_.push_back({{right - cw, y, right, y + eh}, ChipKind::LogFilterClear, 0});
            right -= cw + s(2);
        }
        int left = sideLabelRc_.left + sz.cx + s(8);
        if (right - left < s(70)) {
            left = sideCapRc_.left + s(6);   // narrow sidebar: the field instead of the label
        } else {
            // The label works like a column header: a click sorts
            const RECT r{sideLabelRc_.left - s(6), y, left - s(2), y + eh};
            chips_.push_back({r, ChipKind::LogSort, 0});
            TTTOOLINFOW ti{};
            ti.cbSize = sizeof(ti);
            ti.hwnd = hwnd_;
            ti.uId = static_cast<UINT_PTR>(ChipKind::LogSort);
            ti.rect = r;
            SendMessageW(findTips_, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&ti));
        }
        sideLabelRc_.right = std::max<LONG>(sideLabelRc_.left, left - s(4));
        SetWindowPos(logFilterEdit_, nullptr, left, y, std::max(0, right - left), eh,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    InvalidateRect(hwnd_, &sideCapRc_, FALSE);
}

void MainWindow::focusLogFilter() {
    if (!sidebarVisible_) setSidebarVisible(true);
    if (ws_.empty()) return;
    ShowWindow(logFilterEdit_, SW_SHOWNA);
    SetFocus(logFilterEdit_);
    SendMessageW(logFilterEdit_, EM_SETSEL, 0, -1);
    layoutSidebarCaption();
}

void MainWindow::onLogFilterChanged() {
    std::wstring t(static_cast<std::size_t>(GetWindowTextLengthW(logFilterEdit_)) + 1, L'\0');
    t.resize(static_cast<std::size_t>(GetWindowTextW(logFilterEdit_, t.data(), static_cast<int>(t.size()))));
    sidebar_.setNameFilter(lv::NameFilter(narrow(t)));
    logFilterMiss_ = !ws_.empty() && shownDocs().empty();
    rebuildSidebar();
    InvalidateRect(logFilterEdit_, nullptr, TRUE);
}

LRESULT CALLBACK MainWindow::logFilterProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref) {
    auto* self = reinterpret_cast<MainWindow*>(ref);
    switch (m) {
    case WM_KEYDOWN:
        if (w == VK_RETURN || w == VK_DOWN) {
            // To the tree: the active log if the filter shows it, otherwise the first match
            const auto shown = self->shownDocs();
            if (shown.empty()) return 0;
            if (!self->temp_ && !(self->ws_.active() && self->sidebar_.shows(*self->ws_.active())))
                self->activateDoc(shown.front());
            SetFocus(self->sidebar_.hwnd());
            return 0;
        }
        break;
    case WM_CHAR:
        if (w == L'\r' || w == 0x1B) return 0;   // handled as keys; the edit control would beep
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(h, logFilterProc, id);
        break;
    default:
        break;
    }
    return DefSubclassProc(h, m, w, l);
}

void MainWindow::paintSidebarCaption(HDC dc) {
    if (!sidebarVisible_) return;
    theme::fillRect(dc, sideCapRc_, theme::pal().bg);
    RECT line{sideCapRc_.left, sideCapRc_.bottom - 1, sideCapRc_.right, sideCapRc_.bottom};
    theme::fillRect(dc, line, theme::pal().border);
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, fonts_.uiSmallBold);
    SetTextColor(dc, theme::pal().text2);
    if (hotChip_ >= 0 && static_cast<std::size_t>(hotChip_) < chips_.size() &&
        chips_[static_cast<std::size_t>(hotChip_)].kind == ChipKind::LogSort)
        theme::fillRound(dc, chips_[static_cast<std::size_t>(hotChip_)].rc, theme::pal().hoverStrong, theme::pal().border, s(6));
    RECT t = sideLabelRc_;
    DrawTextW(dc, sidebarCaption().c_str(), -1, &t, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    for (std::size_t i = 0; i < chips_.size(); ++i) {
        const Chip& c = chips_[i];
        const bool clear = c.kind == ChipKind::LogFilterClear;
        if (!clear && (c.kind != ChipKind::Sidebar || c.index != 1)) continue;
        const bool hot = static_cast<int>(i) == hotChip_;
        theme::fillRound(dc, c.rc, hot ? theme::pal().hoverStrong : theme::pal().bg, hot ? theme::pal().border : theme::pal().bg, s(6));
        SelectObject(dc, fonts_.uiBold);
        SetTextColor(dc, theme::pal().text2);
        RECT r = c.rc;
        DrawTextW(dc, clear ? L"\u00D7" : L"\u00AB", -1, &r, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
    }
    theme::fillRect(dc, sideSplitRc_, theme::pal().border);
}

/// The counters in the header band and the search bar change while loading and live.
/// Their rectangles come from layoutChips(); without re-layout the text would be clipped
/// to the old width ("9 entries" instead of "5809 entries", "580..." instead of "5809 / 5809").
/// Digits count as '0' (Segoe UI has digits of equal width), so the layout is redone only for
/// a new number of digits and not for every new row.
std::wstring MainWindow::chipSignature() const {
    std::wstring sig;
    if (model_) {
        for (Level l : kBadgeOrder) sig += std::to_wstring(model_->levelCounts()[l]) + L',';
        sig += std::to_wstring(model_->size()) + L'|';
        if (view_) sig += std::to_wstring(view_->size()) + L'|';
        if (model_->multiFile())
            for (std::uint16_t i = 0; i < model_->sourceCount(); ++i) sig += widen(model_->source(i).tag) + L'|';
    }
    sig += widen(regexError()) + L'|';
    sig += paused() ? L'P' : L'L';
    if (cleared()) sig += std::to_wstring(doc()->clearedCount()) + L'C';
    sig += updater::updateAvailable() ? L'U' : L'-';
    for (auto& c : sig)
        if (c >= L'1' && c <= L'9') c = L'0';
    return sig;
}

/// "shown / total" in the toolbar; after Clear view also how many are hidden by it, so an
/// empty table is not mistaken for a filter that matches nothing.
std::wstring MainWindow::countText() const {
    if (!view_) return {};
    if (!regexError().empty()) return widen(regexError());
    std::wstring t = std::to_wstring(view_->size()) + L" / " + std::to_wstring(model_->size());
    if (cleared()) t += L"  (" + std::to_wstring(doc()->clearedCount()) + L" cleared)";
    return t;
}

void MainWindow::refreshChips() {
    if (list_ && chipSignature() != chipsSig_) layout();
}

void MainWindow::layoutChips(HDC dc) {
    chips_.clear();
    chipsSig_ = chipSignature();
    RECT rc;
    GetClientRect(hwnd_, &rc);
    auto textW = [&](HFONT f, const std::wstring& t) {
        auto of = SelectObject(dc, f);
        SIZE sz{};
        GetTextExtentPoint32W(dc, t.c_str(), static_cast<int>(t.size()), &sz);
        SelectObject(dc, of);
        return static_cast<int>(sz.cx);
    };

    // --- Header from the right: update, live/pause, "shown / total", level badges, source chips
    int x = rc.right - s(16);
    const int th = s(26), ty = (headerRc_.top + headerRc_.bottom - th) / 2;
    auto add = [&](ChipKind k, int idx, const std::wstring& t, HFONT f) {
        int w = textW(f, t) + s(24);
        chips_.push_back({{x - w, ty, x, ty + th}, k, idx});
        x -= w + s(8);
    };
    if (updater::updateAvailable()) add(ChipKind::Update, 0, L"\u2B06 Update", fonts_.uiBold);
    if (model_) {
        add(ChipKind::Pause, 0, paused() ? L"\u25B6 Resume" : L"\u23F8 Live", fonts_.uiBold);
        std::wstring cnt = countText();
        int cw = std::min<int>(textW(fonts_.uiSmall, cnt) + s(8), s(320));
        countRc_ = {x - cw, headerRc_.top, x, headerRc_.bottom};
        x -= cw + s(12);
        const int bh = s(20), by = (headerRc_.top + headerRc_.bottom - bh) / 2;
        for (auto it = std::rbegin(kBadgeOrder); it != std::rend(kBadgeOrder); ++it) {
            std::size_t n = model_->levelCounts()[*it];
            if (!n) continue;
            std::wstring t = widen(lv::levelName(*it)) + L": " + std::to_wstring(n);
            int w = textW(fonts_.uiSmallBold, t) + s(18);
            chips_.push_back({{x - w, by, x, by + bh}, ChipKind::Level, static_cast<int>(*it)});
            x -= w + s(6);
        }
        if (model_->multiFile()) {
            x -= s(6);
            // As many as fit beside the title; the rest behind "+95", which opens the value filter of the file column
            const int count = static_cast<int>(model_->sourceCount());
            const int room = x - rc.right * 2 / 5;
            const int moreW = textW(fonts_.uiSmallBold, moreSources(count)) + s(18);
            std::vector<int> widths;
            int used = 0;
            for (int i = 0; i < count; ++i) {
                const int w = textW(fonts_.uiSmallBold, widen(model_->source(static_cast<std::uint16_t>(i)).tag)) + s(18);
                if (used + w + (i + 1 < count ? moreW + s(6) : 0) > room) break;
                widths.push_back(w);
                used += w + s(6);
            }
            if (const int rest = count - static_cast<int>(widths.size())) {
                chips_.push_back({{x - moreW, by, x, by + bh}, ChipKind::Source, -rest});
                x -= moreW + s(6);
            }
            for (int i = static_cast<int>(widths.size()) - 1; i >= 0; --i) {
                const int w = widths[static_cast<std::size_t>(i)];
                chips_.push_back({{x - w, by, x, by + bh}, ChipKind::Source, i});
                x -= w + s(6);
            }
        }
    } else {
        countRc_ = {};
    }
    totalRc_ = {x, headerRc_.top, x, headerRc_.bottom};   // the title ends before it
}

void MainWindow::paintTop(HDC dc, const RECT& client) {
    SetBkMode(dc, TRANSPARENT);
    // Header band
    theme::fillRect(dc, headerRc_, theme::pal().header);
    SetTextColor(dc, theme::pal().headerText);
    std::wstring title, sub;
    if (!doc()) {
        title = L"\U0001F50D LogViewer";
        sub = L"Open a file (Ctrl+O) or drop log files here. Hold Ctrl while dropping to merge them into the current log.";
    } else {
        title = L"\U0001F50D " + widen(doc()->title());
        if (temp_) title += L"  (temporary)";
        const auto& procs = model_->pool(FilterColumn::Process);
        if (procs.size() == 1) sub = widen(procs.value(0));
        else if (procs.size() > 1) sub = std::to_wstring(procs.size()) + L" processes";
        if (!model_->firstTimeText().empty())
            sub += L"  |  " + widen(model_->firstTimeText()) + L" \u2013 " + widen(model_->lastTimeText());
        sub += L"  |  " + std::to_wstring(model_->pool(FilterColumn::Thread).size()) + L" threads";
        std::wstring enc;
        std::vector<std::wstring> encodings;   // each once: a hundred files have the same one
        for (std::uint16_t i = 0; i < model_->sourceCount(); ++i) {
            auto& src = model_->source(i);
            std::wstring one = src.encoding ? widen(lv::encodingName(*src.encoding)) : L"?";
            if (!src.error.empty()) one += L" (" + widen(src.tag) + L": " + widen(src.error) + L")";
            if (std::find(encodings.begin(), encodings.end(), one) != encodings.end()) continue;
            enc += (enc.empty() ? L"" : L", ") + one;
            encodings.push_back(std::move(one));
        }
        sub += L"  |  " + enc;
        if (doc()->loadMs) {
            wchar_t buf[64];
            swprintf(buf, 64, L"  |  loaded in %.2f s", static_cast<double>(*doc()->loadMs) / 1000.0);
            sub += buf;
        }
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
    if (doc() && !doc()->files().empty()) {
        // Where the log is: its full path (merged logs: the folder, if they share one), after the title
        const auto& files = doc()->files();
        std::wstring where = files.front().wstring();
        if (files.size() > 1) {
            const auto folder = files.front().parent_path();
            const bool same = std::all_of(files.begin(), files.end(), [&](const auto& f) { return f.parent_path() == folder; });
            where = same ? folder.wstring() : L"several folders";
        }
        RECT tr = t1;
        DrawTextW(dc, title.c_str(), -1, &tr, DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);
        RECT pr{tr.right + s(14), t1.top, limit, t1.bottom};
        if (pr.right - pr.left > s(60)) {
            SelectObject(dc, fonts_.uiSmall);
            SetTextColor(dc, theme::pal().headerSub);
            DrawTextW(dc, where.c_str(), -1, &pr, DT_SINGLELINE | DT_VCENTER | DT_PATH_ELLIPSIS | DT_NOPREFIX);
            SetTextColor(dc, theme::pal().headerText);
        }
    }
    RECT t2{left, t1.bottom, limit, headerRc_.bottom - s(4)};
    SelectObject(dc, fonts_.uiSmall);
    SetTextColor(dc, theme::pal().headerSub);
    DrawTextW(dc, sub.c_str(), -1, &t2, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (view_) {
        // "shown / total" of the filter, where the filter bar showed it
        std::wstring cnt = countText();
        SetTextColor(dc, regexError().empty() ? theme::pal().headerSub : theme::pal().errorText);
        DrawTextW(dc, cnt.c_str(), -1, &countRc_, DT_SINGLELINE | DT_VCENTER | DT_RIGHT | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    // Progress bar at the bottom edge of the header band
    if (loading()) {
        auto p = model_->progress();
        RECT track{headerRc_.left, headerRc_.bottom - s(3), headerRc_.right, headerRc_.bottom};
        theme::fillRect(dc, track, theme::pal().headerTrack);
        RECT bar = track;
        bar.right = bar.left + static_cast<LONG>((track.right - track.left) * p.fraction());
        theme::fillRect(dc, bar, theme::pal().headerBar);
    }

    // Search bar
    if (findVisible_) {
        theme::fillRect(dc, findRc_, theme::pal().card);
        RECT line{0, findRc_.bottom, client.right, findRc_.bottom + 1};
        theme::fillRect(dc, line, theme::pal().border);
        SetTextColor(dc, findError_.empty() ? theme::pal().text2 : theme::pal().errorText);
        SelectObject(dc, touchMode_ ? fonts_.uiLarge : fonts_.ui);
        std::wstring st = findStatus();
        DrawTextW(dc, st.c_str(), -1, &findStatusRc_, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    }

    for (std::size_t i = 0; i < chips_.size(); ++i) {
        const Chip& c = chips_[i];
        if ((c.kind == ChipKind::Sidebar && c.index == 1) || c.kind == ChipKind::LogFilterClear ||
            c.kind == ChipKind::LogSort)
            continue; // in paintSidebarCaption
        const bool hot = static_cast<int>(i) == hotChip_;
        std::wstring text;
        COLORREF fg = theme::pal().text2, bg = theme::pal().card, br = theme::pal().border;
        HFONT font = fonts_.uiBold;
        switch (c.kind) {
        case ChipKind::Level: {
            auto l = static_cast<Level>(c.index);
            text = widen(lv::levelName(l)) + L": " + std::to_wstring(model_->levelCounts()[l]);
            auto col = theme::levelColors(l);
            font = fonts_.uiSmallBold;
            if (levelExcluded(l)) { fg = theme::pal().headerMuted; bg = theme::pal().header; br = theme::pal().headerMutedBorder; }
            else { fg = theme::pal().onSolid; bg = col.fg; br = col.fg; }
            break;
        }
        case ChipKind::Regex: {
            text = L".*";
            font = fonts_.mono;
            bool on = view_ && view_->filter().regex;
            if (on) { fg = theme::pal().accent; bg = theme::pal().accentLight; br = theme::pal().accent; }
            break;
        }
        case ChipKind::Source: {
            if (c.index < 0) {
                text = moreSources(-c.index);
                font = fonts_.uiSmallBold;
                break;
            }
            auto& src = model_->source(static_cast<std::uint16_t>(c.index));
            text = widen(src.tag);
            font = fonts_.uiSmallBold;
            bool off = view_->filter().hidden(FilterColumn::Source, src.tag);
            auto col = theme::sourceColors(src.colorIndex);
            if (!off) { fg = col.fg; bg = col.bg; br = col.fg; }
            break;
        }
        case ChipKind::Pause:
            text = paused() ? L"\u25B6 Resume" : L"\u23F8 Live";
            if (paused()) {
                const auto warn = theme::levelColors(Level::Warning);
                fg = warn.fg; bg = warn.bg; br = fg;
            } else {
                fg = theme::pal().green; br = theme::pal().green;
            }
            if (paused() && doc()->hasPending()) text += L" (+" + std::to_wstring(doc()->pendingCount()) + L")";
            break;
        case ChipKind::Sidebar:
            text = L"\u2630";
            font = fonts_.uiBold;
            if (sidebarVisible_) { fg = theme::pal().accent; bg = theme::pal().accentLight; br = theme::pal().accent; }
            break;
        case ChipKind::Open:
            text = L"Open\u2026";
            fg = theme::pal().accent;
            br = theme::pal().accent;
            break;
        case ChipKind::Update:
            text = L"\u2B06 Update";
            fg = theme::pal().green;
            bg = theme::pal().greenLight;
            br = theme::pal().green;
            break;
        case ChipKind::FindCase:
        case ChipKind::FindWord:
        case ChipKind::FindRegex:
        case ChipKind::FindOnly: {
            bool on = false;
            if (c.kind == ChipKind::FindCase) { text = L"Aa"; on = findOpts_.matchCase; }
            if (c.kind == ChipKind::FindWord) { text = L"W"; on = findOpts_.wholeWord; }
            if (c.kind == ChipKind::FindRegex) { text = L".*"; on = findOpts_.regex; if (!touchMode_) font = fonts_.mono; }
            if (c.kind == ChipKind::FindOnly) { text = L"\u2261"; on = findOnly_; }
            if (on) { fg = theme::pal().accent; bg = theme::pal().accentLight; br = theme::pal().accent; }
            break;
        }
        case ChipKind::LogFilterClear:
        case ChipKind::LogSort: break;
        case ChipKind::FindSave: text = L"\U0001F4BE"; break;
        case ChipKind::FindClone: text = L"\u29C9"; break;
        case ChipKind::FindPrev: text = L"\u25B2"; break;
        case ChipKind::FindNext: text = L"\u25BC"; break;
        case ChipKind::FindClose: text = L"\u00D7"; br = theme::pal().card; break;
        }
        if (c.kind >= ChipKind::FindCase && touchMode_ && font != fonts_.mono.get()) font = fonts_.uiLargeBold;
        if (hot && c.kind != ChipKind::Level && bg == theme::pal().card) bg = theme::pal().hover;
        theme::fillRound(dc, c.rc, bg, br, s(c.kind == ChipKind::Level ? 18 : 6));
        SelectObject(dc, font);
        SetTextColor(dc, fg);
        RECT r = c.rc;
        DrawTextW(dc, text.c_str(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    }

    // Splitter
    if (detailDocked()) theme::fillRect(dc, splitRc_, theme::pal().border);
}

int MainWindow::chipAt(POINT p) const {
    for (std::size_t i = 0; i < chips_.size(); ++i)
        if (PtInRect(&chips_[i].rc, p)) return static_cast<int>(i);
    return -1;
}

void MainWindow::onChip(const Chip& c) {
    if (!view_ && c.kind != ChipKind::Open && c.kind != ChipKind::Sidebar && c.kind != ChipKind::Update &&
        c.kind != ChipKind::LogFilterClear && c.kind != ChipKind::LogSort &&
        c.kind < ChipKind::FindCase)
        return;
    switch (c.kind) {
    case ChipKind::Level: toggleLevel(static_cast<Level>(c.index)); break;
    case ChipKind::Regex: {
        auto f = view_->filter();
        f.regex = !f.regex;
        applyFilter(std::move(f));
        break;
    }
    case ChipKind::Source: {
        if (c.index < 0) {
            for (std::size_t i = 0; i < listColumns_.size(); ++i)
                if (lv::filterColumnOf(listColumns_[i]) == FilterColumn::Source) {
                    openFilterPopup(static_cast<int>(i));
                    break;
                }
            break;
        }
        auto f = view_->filter();
        const auto& tag = model_->source(static_cast<std::uint16_t>(c.index)).tag;
        f.setHidden(FilterColumn::Source, tag, !f.hidden(FilterColumn::Source, tag));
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
    case ChipKind::Update: updater::showDialog(hwnd_); break;
    case ChipKind::LogSort: setLogSort(logSort_ == LogSort::Name ? LogSort::NameDescending : LogSort::Name); break;
    case ChipKind::LogFilterClear:
        SetWindowTextW(logFilterEdit_, L"");
        SetFocus(logFilterEdit_);
        break;
    case ChipKind::FindCase:
    case ChipKind::FindWord:
    case ChipKind::FindRegex:
    case ChipKind::FindOnly: setFindOption(c.kind); break;
    case ChipKind::FindPrev:
    case ChipKind::FindNext:
        findNext(c.kind == ChipKind::FindNext);
        if (findVisible_) SetFocus(findEdit_);
        break;
    case ChipKind::FindSave: saveFindAsFilter(); break;
    case ChipKind::FindClone: saveFindAsFilter(true); break;
    case ChipKind::FindClose: hideFind(); break;
    }
}

void MainWindow::setTheme(theme::Mode mode) {
    const bool changed = theme::setMode(mode);
    if (themeMenu_) {
        const UINT id = sysCommandOf(theme::mode());
        CheckMenuRadioItem(themeMenu_, kSysThemeSystem, kSysThemeDark, id, MF_BYCOMMAND);
    }
    if (changed) applyTheme();
}

void MainWindow::applyTheme() {
    theme::applyTitleBar(hwnd_);
    theme::applyEdit(findEdit_);
    theme::applyEdit(logFilterEdit_);
    theme::applyListView(list_, L"Explorer");
    sidebar_.applyTheme();
    if (touchMode_) sidebar_.setTouch(true);   // check boxes in the new colours
    toolbar_.applyTheme();
    if (model_) detail_.refresh(*model_);   // the overview keeps badge colours of the old theme
    detail_.applyTheme();
    if (detailFrame_.hwnd()) theme::applyTitleBar(detailFrame_.hwnd());
    // A popup would keep its colours; it closes on any click anyway
    if (popup_) PostMessageW(popup_, WM_CLOSE, 0, 0);
    RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
    settings::refresh(settingsPage_);
}

// ========================================================= Settings ==

namespace {
/// Cards of the settings page (ids for MainWindow::onSettingsCard).
enum SettingsCard {
    CardTheme = 1, CardTouch, CardLabels, CardZoom, CardSidebar, CardCopyHeader, CardCells, CardLogEditor, CardSourceEditor,
    CardRemoveMissing, CardClearHistory, CardAutoUpdates, CardUpdates, CardAbout,
};
constexpr int kSettingsZoom[] = {50, 75, 90, 100, 110, 125, 150, 175, 200};
} // namespace

void MainWindow::showSettings() {
    settings::Host host;
    host.model = [this] { return settingsModel(); };
    host.activate = [this](int id, int option) { onSettingsCard(id, option); };
    host.closed = [this] {
        settingsPage_ = nullptr;
        if (IsWindow(hwnd_) && GetForegroundWindow() == nullptr) SetForegroundWindow(hwnd_);
    };
    settingsPage_ = settings::show(hwnd_, settingsPage_, std::move(host));
}

std::vector<settings::Group> MainWindow::settingsModel() const {
    using settings::Card;
    using settings::Kind;
    std::vector<settings::Group> groups;

    Card themeCard{CardTheme, Kind::Choice, L'\xE790', L"Theme", L"Light, dark, or as the app mode of Windows",
                   {L"Like Windows", L"Light", L"Dark"}};
    themeCard.value = theme::mode() == theme::Mode::Light ? 1 : theme::mode() == theme::Mode::Dark ? 2 : 0;
    Card touchCard{CardTouch, Kind::Choice, L'\xE70A', L"Touch mode",
                   L"Bigger toolbar, rows and check boxes; Like Windows: while Windows is in its touch mode",
                   {systemTouchMode() ? L"Like Windows (on)" : L"Like Windows (off)", L"On", L"Off"}};
    touchCard.value = static_cast<int>(touchSetting_);
    Card labelsCard{CardLabels, Kind::Toggle, 0, L"Toolbar labels", L"Names beside the toolbar buttons"};
    labelsCard.value = toolbarLabels_;
    Card zoomCard{CardZoom, Kind::Choice, L'\xE71E', L"Zoom", L"Table and details (Ctrl+Mouse wheel, Ctrl++, Ctrl+-)"};
    zoomCard.value = -1;
    for (std::size_t i = 0; i < std::size(kSettingsZoom); ++i) {
        zoomCard.options.push_back(std::to_wstring(kSettingsZoom[i]) + L"%");
        if (kSettingsZoom[i] == zoom_) zoomCard.value = static_cast<int>(i);
    }
    if (zoomCard.value < 0) {   // a step between the choices (Ctrl+wheel): show it as an extra option
        zoomCard.options.push_back(std::to_wstring(zoom_) + L"%");
        zoomCard.value = static_cast<int>(zoomCard.options.size()) - 1;
    }
    Card sidebarCard{CardSidebar, Kind::Toggle, L'\xE8A0', L"Sidebar", L"Open logs, their filters and the history (Ctrl+B)"};
    sidebarCard.value = sidebarVisible_;
    groups.push_back({L"Appearance", {themeCard, touchCard, labelsCard, zoomCard, sidebarCard}});

    Card headerCard{CardCopyHeader, Kind::Toggle, L'\xE8C8', L"Copy with column headers",
                    L"Ctrl+C copies the header line too; Ctrl+Shift+C the other way round"};
    headerCard.value = copyHeader_;
    Card cellsCard{CardCells, Kind::Toggle, L'\xE8A9', L"Select cells", L"Select and copy cells instead of whole rows"};
    cellsCard.value = cellMode_;
    groups.push_back({L"Table", {headerCard, cellsCard}});

    auto editorCard = [](int id, editor::Target t, const wchar_t* title, const wchar_t* description) {
        Card c{id, Kind::Action, t == editor::Target::Log ? L'\xE8A5' : L'\xE943', title, description};
        const std::wstring stored = editor::storedCommand(t);
        const std::wstring effective = editor::command(t);
        c.valueText = !stored.empty() ? stored
                      : effective.empty() ? std::wstring(L"Default: associated program")
                                          : L"Default: " + effective;
        return c;
    };
    groups.push_back({L"Editors",
                      {editorCard(CardLogEditor, editor::Target::Log, L"Editor for logs",
                                  L"Open log in editor (Ctrl+E), at the row with the caret: {file}, {line}"),
                       editorCard(CardSourceEditor, editor::Target::Source, L"Editor for source files",
                                  L"Source location of an entry (double-click, call stack): {file}, {line}")}});

    Card missingCard{CardRemoveMissing, Kind::Action, 0, L"Remove missing files from history", L""};
    missingCard.enabled = !recent_.empty();
    Card clearCard{CardClearHistory, Kind::Action, L'\xE74D', L"Clear history", L"Forget the recently opened logs and their filters"};
    clearCard.enabled = !recent_.empty();
    groups.push_back({L"History", {missingCard, clearCard}});

    Card updatesCard{CardUpdates, Kind::Action, L'\xE72C',
                     updater::updateAvailable() ? L"Update to " + updater::available().version + L" available"
                                                : std::wstring(L"Check for updates"),
                     L"GitHub release or another source, check and install"};
    Card autoUpdatesCard{CardAutoUpdates, Kind::Toggle, L'\xE895', L"Check for updates automatically",
                         L"Asks GitHub for a newer release 20 s after the start and every six hours"};
    autoUpdatesCard.value = updater::automatic();
    Card aboutCard{CardAbout, Kind::Action, L'\xE946', L"About LogViewer", L"Version, commit and keyboard shortcuts"};
    groups.push_back({L"About", {updatesCard, autoUpdatesCard, aboutCard}});
    return groups;
}

void MainWindow::onSettingsCard(int id, int option) {
    switch (id) {
    case CardTheme:
        if (option >= 0) setTheme(option == 1 ? theme::Mode::Light : option == 2 ? theme::Mode::Dark : theme::Mode::System);
        break;
    case CardTouch:
        if (option >= 0) setTouchSetting(static_cast<TouchSetting>(option));
        break;
    case CardLabels:
        toolbarLabels_ = !toolbarLabels_;
        toolbar_.setLabels(toolbarLabels_);
        layout();
        break;
    case CardZoom:
        if (option >= 0 && static_cast<std::size_t>(option) < std::size(kSettingsZoom)) setZoom(kSettingsZoom[option]);
        break;
    case CardSidebar: setSidebarVisible(!sidebarVisible_); break;
    case CardCopyHeader: setCopyHeader(!copyHeader_); break;
    case CardCells: setCellMode(!cellMode_); break;
    case CardLogEditor: chooseEditor(true); break;
    case CardSourceEditor: chooseEditor(false); break;
    case CardRemoveMissing: removeMissingRecent(); break;
    case CardClearHistory: clearRecent(); break;
    case CardAutoUpdates: updater::setAutomatic(!updater::automatic()); break;
    case CardUpdates: updater::showDialog(hwnd_); break;
    case CardAbout: showAbout(); break;
    }
    syncToolbar();
}

void MainWindow::showAbout() {
    // Open the update dialog only when the About dialog is closed: a restart closes the main window
    if (showAboutDialog(hwnd_) == IDC_ABOUT_UPDATES) updater::showDialog(hwnd_);
}

void MainWindow::onUpdaterChanged() {
    // System menu: "Check for updates..." or "Update to x.y.z.n..."
    if (HMENU sys = GetSystemMenu(hwnd_, FALSE)) {
        std::wstring text = updater::updateAvailable()
                                ? L"&Update to " + updater::available().version + L" available\u2026"
                                : std::wstring(L"Check for &updates\u2026");
        ModifyMenuW(sys, kSysUpdates, MF_BYCOMMAND | MF_STRING, kSysUpdates, text.c_str());
    }
    // Show/hide the update chip in the toolbar
    layout();
}

std::vector<std::wstring> MainWindow::restartArguments() const {
    // One argument per log; merged logs as --log "a|b" (| is not allowed in file names).
    // The active log last, so it is active again after the restart.
    std::vector<std::wstring> args;
    if (forced_) {
        args.push_back(L"-e");
        args.push_back(encodingArgument(*forced_));
    }
    auto add = [&](const lv::LogDocument& d) {
        if (d.files().size() == 1) {
            args.push_back(d.files().front().wstring());
            return;
        }
        std::wstring joined;
        for (const auto& f : d.files()) joined += (joined.empty() ? L"" : L"|") + f.wstring();
        args.push_back(L"--log");
        args.push_back(joined);
    };
    for (std::size_t i = 0; i < ws_.size(); ++i)
        if (&ws_.at(i) != ws_.active()) add(ws_.at(i));
    if (ws_.active()) add(*ws_.active());
    return args;
}

void MainWindow::bringToFront() {
    if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
    // Allowed because the sender passed its foreground right on (AllowSetForegroundWindow)
    SetForegroundWindow(hwnd_);
}

void MainWindow::openRequest(const std::vector<std::wstring>& args) {
    const CommandLine cl = parseCommandLine(args);
    // -e of the second start applies to its files only, not to what this window opens later
    const auto keep = std::exchange(forced_, cl.forced ? cl.forced : forced_);
    for (const auto& group : cl.logs) openFiles(group, group.size() > 1 ? Open::Merge : Open::Separate);
    forced_ = keep;
}

void MainWindow::updateTitle() {
    std::wstring t = L"LogViewer";
    if (doc()) t += L" \u2013 " + widen(doc()->title());
    if (temp_) t += L" (temporary)";
    SetWindowTextW(hwnd_, t.c_str());
}

void MainWindow::onDpiChanged(UINT dpi, const RECT* suggested) {
    // Save column widths in 96 DPI units before dpi_ changes
    for (std::size_t i = 0; i < listColumns_.size(); ++i)
        widths96()[static_cast<std::size_t>(listColumns_[i])] = unzs(ListView_GetColumnWidth(list_, static_cast<int>(i)));
    dpi_ = dpi;
    fonts_.create(dpi_);
    zoomFonts_.create(zoomDpi());
    SendMessageW(list_, WM_SETFONT, reinterpret_cast<WPARAM>(zoomFonts_.ui.get()), TRUE);
    SendMessageW(findEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_.ui.get()), TRUE);
    SendMessageW(logFilterEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_.ui.get()), TRUE);
    detail_.applyFonts();
    sidebar_.setFont(fonts_.ui);
    if (touchMode_) sidebar_.setTouch(true);   // check boxes for the new DPI
    toolbar_.onDpiChanged(fonts_.ui);
    for (std::size_t i = 0; i < listColumns_.size(); ++i)
        ListView_SetColumnWidth(list_, static_cast<int>(i), zs(widths96()[static_cast<std::size_t>(listColumns_[i])]));
    if (suggested)
        SetWindowPos(hwnd_, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                     suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
    remeasureRows();
}

void MainWindow::remeasureRows() {
    // An owner-drawn ListView asks WM_MEASUREITEM again only on a size change
    RECT r;
    GetWindowRect(list_, &r);
    SetWindowPos(list_, nullptr, 0, 0, r.right - r.left, r.bottom - r.top + 1, SWP_NOMOVE | SWP_NOZORDER);
    layout();
}

// =============================================================== Touch ==

namespace {
LPARAM pointParam(POINT p) { return MAKELPARAM(static_cast<short>(p.x), static_cast<short>(p.y)); }

/// Clicks (and right-clicks) for controls whose mouse handling has a modal drag-detect loop (TreeView):
/// posted, so the button-up is already queued when the loop looks for it. The cursor goes to the
/// point first, as when Windows promotes touch to mouse, because notifications such as NM_CLICK
/// read the cursor position.
void postClick(HWND h, POINT client, UINT down, UINT up, WPARAM keys) {
    POINT sp = client;
    ClientToScreen(h, &sp);
    SetCursorPos(sp.x, sp.y);
    PostMessageW(h, down, keys, pointParam(client));
    PostMessageW(h, up, 0, pointParam(client));
}
} // namespace

void MainWindow::attachTouch() {
    auto grab = [this](TouchGestures::Callbacks& cb) {
        cb.zoom = [this](int steps) { zoomStep(steps); };
        cb.grab = [this](POINT sp) { return touchGrab(sp); };
        cb.grabMove = [this](POINT sp) {
            ScreenToClient(hwnd_, &sp);
            dragSplitter(sp);
        };
        cb.grabEnd = [this] { drag_ = Drag::None; };
    };

    // Table: tap, double tap and hold go through the mouse handling of listProc, so they select,
    // open details, open the source and show the context menu exactly like the mouse. Dragging scrolls.
    TouchGestures::Callbacks list;
    list.tap = [this](POINT p) {
        SendMessageW(list_, WM_LBUTTONDOWN, MK_LBUTTON, pointParam(p));
        SendMessageW(list_, WM_LBUTTONUP, 0, pointParam(p));
    };
    list.doubleTap = [this](POINT p) {
        SendMessageW(list_, WM_LBUTTONDBLCLK, MK_LBUTTON, pointParam(p));
        SendMessageW(list_, WM_LBUTTONUP, 0, pointParam(p));
    };
    list.press = [this](POINT p) {
        SendMessageW(list_, WM_RBUTTONDOWN, MK_RBUTTON, pointParam(p));
        SendMessageW(list_, WM_RBUTTONUP, 0, pointParam(p));
    };
    // Rest briefly, then drag: select a range like dragging with the mouse (auto-scroll at the edges included;
    // it reads the cursor, so the cursor follows the finger)
    auto moveCursor = [this](POINT p) {
        POINT sp = p;
        ClientToScreen(list_, &sp);
        SetCursorPos(sp.x, sp.y);
    };
    list.dragStart = [this, moveCursor](POINT p) {
        moveCursor(p);
        SendMessageW(list_, WM_LBUTTONDOWN, MK_LBUTTON, pointParam(p));
    };
    list.dragMove = [this, moveCursor](POINT p) {
        moveCursor(p);
        SendMessageW(list_, WM_MOUSEMOVE, MK_LBUTTON, pointParam(p));
    };
    list.dragEnd = [this](POINT p) { SendMessageW(list_, WM_LBUTTONUP, 0, pointParam(p)); };
    // The ListView scrolls vertically only in whole rows: collect the rest
    list.pan = [this, rest = 0](int dx, int dy) mutable {
        if (dx) ListView_Scroll(list_, -dx, 0);
        if (!dy) return;
        RECT r{};
        if (!ListView_GetItemRect(list_, ListView_GetTopIndex(list_), &r, LVIR_BOUNDS) || r.bottom <= r.top) return;
        const int rowH = r.bottom - r.top;
        rest -= dy;
        const int rows = rest / rowH;
        rest -= rows * rowH;
        if (rows) ListView_Scroll(list_, 0, rows * rowH);
    };
    grab(list);
    TouchGestures::attach(list_, std::move(list));

    // Column header: tap sorts (or opens the filter at ▼), hold opens the value filter, a finger on a
    // divider drags the column width, swiping scrolls the table sideways
    HWND header = ListView_GetHeader(list_);
    SetWindowSubclass(header, &MainWindow::headerProc, kHeaderSubclass, reinterpret_cast<DWORD_PTR>(this));
    TouchGestures::Callbacks head;
    head.tap = [header](POINT p) { postClick(header, p, WM_LBUTTONDOWN, WM_LBUTTONUP, MK_LBUTTON); };
    head.press = [header](POINT p) { postClick(header, p, WM_RBUTTONDOWN, WM_RBUTTONUP, MK_RBUTTON); };
    head.pan = [this](int dx, int) {
        if (dx) ListView_Scroll(list_, -dx, 0);
    };
    head.zoom = [this](int steps) { zoomStep(steps); };
    head.grab = [this, header](POINT sp) {
        POINT p = sp;
        ScreenToClient(header, &p);
        const int col = headerDividerAt(p.x, s(touchMode_ ? 16 : 10));
        if (col < 0) return false;
        colDrag_ = {col, sp.x, ListView_GetColumnWidth(list_, col)};
        return true;
    };
    head.grabMove = [this](POINT sp) {
        if (colDrag_.column < 0) return;
        const int w = std::max(s(24), colDrag_.startWidth + static_cast<int>(sp.x - colDrag_.startX));
        if (w == ListView_GetColumnWidth(list_, colDrag_.column)) return;
        ListView_SetColumnWidth(list_, colDrag_.column, w);
        InvalidateRect(list_, nullptr, FALSE);
    };
    head.grabEnd = [this] { colDrag_.column = -1; };
    TouchGestures::attach(header, std::move(head));

    // Sidebar: no touch drag and drop (a finger scrolls or, after a rest, selects); hold = context menu as with the right button
    HWND tree = sidebar_.hwnd();
    TouchGestures::Callbacks side;
    side.tap = [tree](POINT p) { postClick(tree, p, WM_LBUTTONDOWN, WM_LBUTTONUP, MK_LBUTTON); };
    side.doubleTap = [tree](POINT p) { postClick(tree, p, WM_LBUTTONDBLCLK, WM_LBUTTONUP, MK_LBUTTON); };
    side.press = [tree](POINT p) { postClick(tree, p, WM_RBUTTONDOWN, WM_RBUTTONUP, MK_RBUTTON); };
    side.pan = [tree, rest = 0](int, int dy) mutable {
        const int itemH = std::max(1, TreeView_GetItemHeight(tree));
        rest -= dy;
        int lines = rest / itemH;
        rest -= lines * itemH;
        for (; lines > 0; --lines) SendMessageW(tree, WM_VSCROLL, SB_LINEDOWN, 0);
        for (; lines < 0; ++lines) SendMessageW(tree, WM_VSCROLL, SB_LINEUP, 0);
    };
    // Rest, then drag on a log: extend the selection, as in the table
    side.dragStart = [this, tree](POINT p) {
        TVHITTESTINFO hit{};
        hit.pt = p;
        auto r = sidebar_.refOf(TreeView_HitTest(tree, &hit));
        if (!r || r->kind != SidebarRef::Kind::Doc) return;
        SetFocus(tree);
        docPress_ = DocPress{r->doc, p, p};
        beginDocDrag();
    };
    side.dragMove = [this](POINT p) {
        if (!docPress_) return;
        docPress_->last = p;
        dragDocsTo(p);
    };
    side.dragEnd = [this](POINT) {
        if (!docPress_) return;
        endDocDrag();
        commitDocMarks();
    };
    grab(side);
    TouchGestures::attach(tree, std::move(side));

    // Details: scroll with the finger, tap on a section header folds it, hold = context menu
    HWND body = detail_.body();
    TouchGestures::Callbacks det;
    det.tap = [body](POINT p) {
        SendMessageW(body, WM_LBUTTONDOWN, MK_LBUTTON, pointParam(p));
        SendMessageW(body, WM_LBUTTONUP, 0, pointParam(p));
    };
    det.doubleTap = [body](POINT p) {
        SendMessageW(body, WM_LBUTTONDBLCLK, MK_LBUTTON, pointParam(p));
        SendMessageW(body, WM_LBUTTONUP, 0, pointParam(p));
    };
    det.press = [body](POINT p) {
        ClientToScreen(body, &p);
        SendMessageW(body, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(body), pointParam(p));
    };
    det.pan = [this](int, int dy) { detail_.scrollBy(-dy); };
    grab(det);
    TouchGestures::attach(body, std::move(det));
}

bool MainWindow::touchGrab(POINT screen) {
    POINT p = screen;
    ScreenToClient(hwnd_, &p);
    // A finger needs more than the 5 px of the splitter: some on either side, inside the neighbours too
    const int pad = s(12);
    auto nearSplit = [&](RECT r) {
        if (IsRectEmpty(&r)) return false;
        InflateRect(&r, pad, 0);
        return PtInRect(&r, p) != FALSE;
    };
    if (detailDocked() && nearSplit(splitRc_)) {
        drag_ = Drag::Detail;
        dragOffset_ = p.x - splitRc_.left;
        return true;
    }
    if (sidebarVisible_ && nearSplit(sideSplitRc_)) {
        drag_ = Drag::Sidebar;
        dragOffset_ = p.x - sideSplitRc_.left;
        return true;
    }
    return false;
}

void MainWindow::dragSplitter(POINT p) {
    if (drag_ == Drag::Detail) {
        RECT rc;
        GetClientRect(hwnd_, &rc);
        int pw = rc.right - (p.x - dragOffset_) - s(5);
        detailWidth96_ = MulDiv(std::max(s(280), pw), 96, static_cast<int>(dpi_));
        layout();
    } else if (drag_ == Drag::Sidebar) {
        sidebarWidth96_ = MulDiv(std::max(s(140), static_cast<int>(p.x - dragOffset_)), 96, static_cast<int>(dpi_));
        layout();
    }
}

int MainWindow::headerDividerAt(int x, int pad) const {
    HWND header = ListView_GetHeader(list_);
    const int n = Header_GetItemCount(header);
    int best = -1, bestDist = pad + 1;
    for (int i = 0; i < n; ++i) {
        RECT r{};
        if (!Header_GetItemRect(header, i, &r)) continue;
        const int d = std::abs(static_cast<int>(r.right) - x);
        if (d < bestDist) {
            bestDist = d;
            best = i;
        }
    }
    return best;
}

void MainWindow::setTouchSetting(TouchSetting t) {
    touchSetting_ = t;
    updateTouchMode();
}

void MainWindow::updateTouchMode() {
    const bool on = touchSetting_ == TouchSetting::On || (touchSetting_ == TouchSetting::Auto && systemTouchMode());
    if (on == touchMode_) return;
    touchMode_ = on;
    toolbar_.setTouch(on);
    sidebar_.setTouch(on);
    FilterPopup::setTouch(on);
    if (list_) {
        // The ListView lays out its header (HDM_LAYOUT, see headerProc) on a font or size change
        SendMessageW(list_, WM_SETFONT, reinterpret_cast<WPARAM>(zoomFonts_.ui.get()), FALSE);
        RECT rc{};
        GetClientRect(list_, &rc);
        SendMessageW(list_, WM_SIZE, SIZE_RESTORED, MAKELPARAM(rc.right, rc.bottom));
        InvalidateRect(list_, nullptr, TRUE);
        InvalidateRect(ListView_GetHeader(list_), nullptr, TRUE);
    }
    layout();
}

LRESULT CALLBACK MainWindow::headerProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref) {
    auto* self = reinterpret_cast<MainWindow*>(ref);
    switch (m) {
    case WM_NCDESTROY:
        RemoveWindowSubclass(h, &MainWindow::headerProc, id);
        break;
    case HDM_LAYOUT: {
        LRESULT r = DefSubclassProc(h, m, w, l);
        if (self->touchMode_) {
            // Taller header for a finger; the text stays vertically centred
            auto* hl = reinterpret_cast<HDLAYOUT*>(l);
            const int extra = self->s(14);
            hl->pwpos->cy += extra;
            hl->prc->top += extra;
        }
        return r;
    }
    case WM_PAINT: {
        LRESULT r = DefSubclassProc(h, m, w, l);
        if (self->touchMode_) self->paintHeaderGrips(h);
        return r;
    }
    }
    return DefSubclassProc(h, m, w, l);
}

void MainWindow::paintHeaderGrips(HWND header) const {
    // A visible grip on every divider: the column width can be dragged there with a finger
    HDC dc = GetDC(header);
    RECT client{};
    GetClientRect(header, &client);
    const int gw = std::max(2, s(4)), gh = std::max(6, static_cast<int>(client.bottom - client.top) / 2);
    const int top = (client.top + client.bottom - gh) / 2;
    HBRUSH brush = CreateSolidBrush(theme::pal().text2);
    HGDIOBJ oldBrush = SelectObject(dc, brush);
    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    const int n = Header_GetItemCount(header);
    for (int i = 0; i < n; ++i) {
        RECT r{};
        if (!Header_GetItemRect(header, i, &r) || r.right <= r.left) continue;
        const int x = r.right - gw / 2 - 1;
        RoundRect(dc, x, top, x + gw + 1, top + gh + 1, gw, gw);
    }
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(brush);
    ReleaseDC(header, dc);
}

// ================================================================ Zoom ==

namespace {
// Steps as in the browser; the zoom is always one of them
constexpr int kZoomSteps[] = {50, 67, 75, 80, 90, 100, 110, 125, 150, 175, 200, 250, 300};

/// Next zoom step at or above @p percent, so a stored odd value snaps to a step.
int snapZoom(int percent) {
    for (int z : kZoomSteps)
        if (z >= percent) return z;
    return kZoomSteps[std::size(kZoomSteps) - 1];
}
} // namespace

void MainWindow::zoomStep(int steps) {
    const auto* it = std::find(std::begin(kZoomSteps), std::end(kZoomSteps), zoom_);
    const int i = static_cast<int>(it - std::begin(kZoomSteps)) + steps;
    const int last = static_cast<int>(std::size(kZoomSteps)) - 1;
    setZoom(kZoomSteps[std::clamp(i, 0, last)]);
}

void MainWindow::setZoom(int percent) {
    percent = snapZoom(percent);
    if (percent == zoom_) return;
    // Save column widths with the old zoom in 96 DPI units (at 100 %)
    for (std::size_t i = 0; i < listColumns_.size(); ++i)
        widths96()[static_cast<std::size_t>(listColumns_[i])] = unzs(ListView_GetColumnWidth(list_, static_cast<int>(i)));
    zoom_ = percent;
    zoomFonts_.create(zoomDpi());

    SendMessageW(list_, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list_, WM_SETFONT, reinterpret_cast<WPARAM>(zoomFonts_.ui.get()), FALSE);
    for (std::size_t i = 0; i < listColumns_.size(); ++i)
        ListView_SetColumnWidth(list_, static_cast<int>(i), zs(widths96()[static_cast<std::size_t>(listColumns_[i])]));
    remeasureRows();
    if (const int caret = caretRow(); caret >= 0) ListView_EnsureVisible(list_, caret, FALSE);
    SendMessageW(list_, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(list_, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);

    detail_.setZoom(zoom_);
    InvalidateRect(hwnd_, &statusRc_, FALSE);
}

void MainWindow::showZoomMenu() {
    // As in ClipWatch: zoom in/out, then fixed factors; the current one checked
    static constexpr int kPercents[] = {50, 75, 100, 150, 200};
    constexpr UINT kZoomIn = 1, kZoomOut = 2, kFactorBase = 100;   // + the percent
    HMENU m = CreatePopupMenu();
    if (!m) return;
    const int first = kZoomSteps[0], last = kZoomSteps[std::size(kZoomSteps) - 1];
    AppendMenuW(m, MF_STRING | (zoom_ < last ? MF_ENABLED : MF_GRAYED), kZoomIn, L"Zoom &in\tCtrl++");
    AppendMenuW(m, MF_STRING | (zoom_ > first ? MF_ENABLED : MF_GRAYED), kZoomOut, L"Zoom &out\tCtrl+-");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    for (int percent : kPercents) {
        std::wstring text = L"&" + std::to_wstring(percent) + L"%";
        if (percent == 100) text += L"\tCtrl+0";
        AppendMenuW(m, MF_STRING, kFactorBase + static_cast<UINT>(percent), text.c_str());
        if (percent == zoom_)
            CheckMenuRadioItem(m, kFactorBase + kPercents[0], kFactorBase + kPercents[std::size(kPercents) - 1],
                               kFactorBase + static_cast<UINT>(percent), MF_BYCOMMAND);
    }
    // Above the field, right-aligned with it (it sits at the right edge of the window)
    POINT pt{zoomRc_.right, zoomRc_.top};
    ClientToScreen(hwnd_, &pt);
    const UINT cmd = static_cast<UINT>(TrackPopupMenu(
        m, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_LEFTBUTTON, pt.x, pt.y, 0, hwnd_,
        nullptr));
    DestroyMenu(m);
    if (cmd == kZoomIn || cmd == kZoomOut) zoomStep(cmd == kZoomIn ? 1 : -1);
    else if (cmd > kFactorBase) setZoom(static_cast<int>(cmd - kFactorBase));
}

// ============================================================ Actions ==

void MainWindow::copySelection(bool invertHeader, bool table) {
    HWND focus = table ? list_ : GetFocus();
    if (isEdit(focus)) {
        SendMessageW(focus, WM_COPY, 0, 0);
        return;
    }
    if (focus && focus == sidebar_.hwnd()) {
        if (auto r = sidebar_.selected()) copyFilter(*r);
        return;
    }
    // Text selected in the details; nothing selected there: the rows of the table as before
    if (focus && focus == detail_.body() && detail_.copySelection()) return;
    auto* sel = selection();
    if (!sel || !view_) return;
    // Tab-separated in display order of the columns, e.g. for Excel or a database
    std::string text = sel->toTsv(*view_, displayColumns(), cellMode_, copyHeader_ != invertHeader, model_->format());
    if (text.empty()) {
        MessageBeep(MB_OK);
        return;
    }
    setClipboard(hwnd_, widen(text));
}

void MainWindow::openLogFolderDialog() {
    std::filesystem::path folder;
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) return;
    FILEOPENDIALOGOPTIONS opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"Open all logs of a folder (each opens as its own log)");
    if (doc() && !doc()->files().empty()) {
        // Start where the current log is
        IShellItem* start = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(doc()->files().front().parent_path().c_str(), nullptr,
                                                  IID_PPV_ARGS(&start)))) {
            dlg->SetFolder(start);
            start->Release();
        }
    }
    IShellItem* item = nullptr;
    if (SUCCEEDED(dlg->Show(hwnd_)) && SUCCEEDED(dlg->GetResult(&item))) {
        wchar_t* name = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) {
            folder = name;
            CoTaskMemFree(name);
        }
        item->Release();
    }
    dlg->Release();
    if (!folder.empty()) openFiles({folder}, Open::Separate);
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
    editor::open(hwnd_, std::filesystem::path(widen(file)), line, editor::Target::Source);
}

std::optional<std::pair<std::filesystem::path, int>> MainWindow::currentLogLocation() const {
    const Doc* d = doc();
    if (!d || d->files().empty()) return std::nullopt;
    if (auto e = selectedEntry(); e && model_) {
        const lv::LogEntry& entry = model_->entry(*e);
        return std::pair{model_->source(entry.source).path, static_cast<int>(entry.line)};
    }
    return std::pair{d->files().front(), 0};
}

void MainWindow::openLogInEditor(const std::filesystem::path& file, int line) {
    editor::open(hwnd_, file, line, editor::Target::Log);
}

void MainWindow::showLogInFolder(unsigned docId, std::optional<std::size_t> file) {
    const auto* d = findDoc(docId);
    if (!d || d->files().empty()) return;
    if (file && *file < d->files().size()) editor::showInFolder(hwnd_, {d->files()[*file]});
    else editor::showInFolder(hwnd_, d->files());
}

void MainWindow::chooseEditor(bool forLogs) {
    editor::showDialog(settingsPage_ ? settingsPage_ : hwnd_, forLogs ? editor::Target::Log : editor::Target::Source);
    settings::refresh(settingsPage_);
}

void MainWindow::openSourceOf(std::uint32_t entry) {
    const auto& e = model_->entry(entry);
    std::string file;
    int line = 0;
    if (!lv::splitLocation(e.field(Field::LogSource), file, line)) {
        MessageBeep(MB_ICONASTERISK);
        return;
    }
    // Older writers put only the file name into LogSource; the callstack of the
    // same entry usually has the full path of that file.
    if (GetFileAttributesW(widen(file).c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (std::string full = lv::findInCallstack(file, e.field(Field::Callstack)); !full.empty()) file = std::move(full);
    }
    openLocation(file, line);
}

void MainWindow::loadSettings() {
    // Older versions had fewer columns: take over the saved beginning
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
    loadWidths(L"BrColumnWidths", brColWidth96_);
    loadWidths(L"SqlColumnWidths", sqlColWidth96_);
    loadWidths(L"TxtColumnWidths", txtColWidth96_);
    DWORD sz = 0;
    DWORD dw = 0;
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"DetailWidth", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS &&
        dw > 200 && dw < 5000)
        detailWidth96_ = static_cast<int>(dw);
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"DetailWrap", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS)
        detailWrap_ = static_cast<unsigned>(dw);
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"DetailFloating", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS)
        detailFloat_ = dw != 0;
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"DetailOpen", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS)
        detailOpenSaved_ = dw != 0;
    {
        WINDOWPLACEMENT wp{};
        DWORD wsz = sizeof(wp);
        if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"DetailWindow", RRF_RT_REG_BINARY, nullptr, &wp, &wsz) ==
                ERROR_SUCCESS &&
            wsz == sizeof(wp) && wp.length == sizeof(wp))
            detailPlacement_ = wp;
    }
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"SidebarWidth", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS &&
        dw >= 100 && dw < 3000)
        sidebarWidth96_ = static_cast<int>(dw);
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"SidebarVisible", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS)
        sidebarVisible_ = dw != 0;
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"CopyHeader", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS)
        copyHeader_ = dw != 0;
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"AutoDetail", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS)
        autoDetail_ = dw != 0;
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"CellSelection", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS)
        cellMode_ = dw != 0;
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"ToolbarLabels", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS)
        toolbarLabels_ = dw != 0;
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"LogSort", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS &&
        dw <= static_cast<DWORD>(LogSort::NameDescending))
        logSort_ = static_cast<LogSort>(dw);
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"OpenAction", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS &&
        dw < std::size(kOpenActions))
        openAction_ = kOpenActions[dw];
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"CloseAction", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS &&
        dw < std::size(kCloseActions))
        closeAction_ = kCloseActions[dw];
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"TouchMode", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS &&
        dw <= 2)
        touchSetting_ = static_cast<TouchSetting>(dw);
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"Zoom", RRF_RT_REG_DWORD, nullptr, &dw, &sz) == ERROR_SUCCESS &&
        dw >= 25 && dw <= 500)
        zoom_ = snapZoom(static_cast<int>(dw));
    sz = sizeof(dw);
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"Theme", RRF_RT_REG_DWORD, nullptr, &dw, &sz) != ERROR_SUCCESS)
        dw = static_cast<DWORD>(theme::Mode::System);
    theme::setMode(static_cast<theme::Mode>(dw));   // unknown values: System
}

void MainWindow::saveSettings() {
    for (std::size_t i = 0; i < listColumns_.size(); ++i)
        widths96()[static_cast<std::size_t>(listColumns_[i])] = unzs(ListView_GetColumnWidth(list_, static_cast<int>(i)));
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    RegSetValueExW(key, L"ColumnWidths", 0, REG_BINARY, reinterpret_cast<const BYTE*>(colWidth96_.data()),
                   sizeof(colWidth96_));
    RegSetValueExW(key, L"EfColumnWidths", 0, REG_BINARY, reinterpret_cast<const BYTE*>(efColWidth96_.data()),
                   sizeof(efColWidth96_));
    RegSetValueExW(key, L"BrColumnWidths", 0, REG_BINARY, reinterpret_cast<const BYTE*>(brColWidth96_.data()),
                   sizeof(brColWidth96_));
    RegSetValueExW(key, L"SqlColumnWidths", 0, REG_BINARY, reinterpret_cast<const BYTE*>(sqlColWidth96_.data()),
                   sizeof(sqlColWidth96_));
    RegSetValueExW(key, L"TxtColumnWidths", 0, REG_BINARY, reinterpret_cast<const BYTE*>(txtColWidth96_.data()),
                   sizeof(txtColWidth96_));
    DWORD dw = static_cast<DWORD>(detailWidth96_);
    RegSetValueExW(key, L"DetailWidth", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = static_cast<DWORD>(detail_.wrapMask());
    RegSetValueExW(key, L"DetailWrap", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = detailOpen_ ? 1 : 0;
    RegSetValueExW(key, L"DetailOpen", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = detailFloat_ ? 1 : 0;
    RegSetValueExW(key, L"DetailFloating", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    // Last position of the undocked details; unchanged if they were not shown in this session
    if (const auto& wp = detailFrame_.placement(); wp || detailPlacement_) {
        const WINDOWPLACEMENT& p = wp ? *wp : *detailPlacement_;
        RegSetValueExW(key, L"DetailWindow", 0, REG_BINARY, reinterpret_cast<const BYTE*>(&p), sizeof(p));
    }
    dw = static_cast<DWORD>(sidebarWidth96_);
    RegSetValueExW(key, L"SidebarWidth", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = sidebarVisible_ ? 1 : 0;
    RegSetValueExW(key, L"SidebarVisible", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = copyHeader_ ? 1 : 0;
    RegSetValueExW(key, L"CopyHeader", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = (detailFloat_ ? autoDetailDocked_ : autoDetail_) ? 1 : 0;   // the docked setting; undocked it is off anyway
    RegSetValueExW(key, L"AutoDetail", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = cellMode_ ? 1 : 0;
    RegSetValueExW(key, L"CellSelection", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = toolbarLabels_ ? 1 : 0;
    RegSetValueExW(key, L"ToolbarLabels", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = static_cast<DWORD>(logSort_);
    RegSetValueExW(key, L"LogSort", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = static_cast<DWORD>(std::find(std::begin(kOpenActions), std::end(kOpenActions), openAction_) - std::begin(kOpenActions));
    RegSetValueExW(key, L"OpenAction", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = static_cast<DWORD>(std::find(std::begin(kCloseActions), std::end(kCloseActions), closeAction_) - std::begin(kCloseActions));
    RegSetValueExW(key, L"CloseAction", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = static_cast<DWORD>(touchSetting_);
    RegSetValueExW(key, L"TouchMode", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = static_cast<DWORD>(zoom_);
    RegSetValueExW(key, L"Zoom", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    dw = static_cast<DWORD>(theme::mode());
    RegSetValueExW(key, L"Theme", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&dw), sizeof(dw));
    WINDOWPLACEMENT wp{sizeof(wp)};
    if (GetWindowPlacement(hwnd_, &wp))
        RegSetValueExW(key, L"Placement", 0, REG_BINARY, reinterpret_cast<const BYTE*>(&wp), sizeof(wp));
    RegCloseKey(key);
}

// ======================================================= Messages ==

LRESULT MainWindow::handle(UINT m, WPARAM w, LPARAM l) {
    if (msgTaskbarCreated_ && m == msgTaskbarCreated_) {
        // The taskbar button exists only now: progress in the taskbar icon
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
        zoomFonts_.create(zoomDpi());
        // Search bar: hidden until the Find button or Ctrl+F opens it
        findEdit_ = CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, 0, 0, 0,
                                    hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdFind)),
                                    GetModuleHandleW(nullptr), nullptr);
        SendMessageW(findEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_.ui.get()), FALSE);
        SendMessageW(findEdit_, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(L"Find (Enter: next, Shift+Enter: previous)"));
        SetWindowSubclass(findEdit_, findEditProc, 0, reinterpret_cast<DWORD_PTR>(this));
        findTips_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                    CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hwnd_, nullptr,
                                    GetModuleHandleW(nullptr), nullptr);
        {
            const std::pair<ChipKind, const wchar_t*> tips[] = {
                {ChipKind::FindCase, L"Match case (Alt+C)"},
                {ChipKind::FindWord, L"Whole word (Alt+W)"},
                {ChipKind::FindRegex, L"Regular expression, ECMAScript syntax (Alt+R)"},
                {ChipKind::FindOnly, L"Show only the rows with matches (Alt+L); ends when the search bar closes"},
                {ChipKind::FindSave, L"Save: into the filter being edited, otherwise as a new filter rule of this log (Ctrl+S)"},
                {ChipKind::FindClone, L"Clone: save as a new filter rule; the edited one stays as it was"},
                {ChipKind::FindPrev, L"Previous match (Shift+Enter, Shift+F3)"},
                {ChipKind::FindNext, L"Next match (Enter, F3)"},
                {ChipKind::FindClose, L"Close (Esc, or the Find button)"},
            };
            for (const auto& [kind, text] : tips) {
                TTTOOLINFOW ti{};
                ti.cbSize = sizeof(ti);
                ti.uFlags = TTF_SUBCLASS;
                ti.hwnd = hwnd_;
                ti.uId = static_cast<UINT_PTR>(kind);
                ti.lpszText = const_cast<LPWSTR>(text);
                SendMessageW(findTips_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
            }
        }
        // Filter of the open logs, in the caption of the sidebar
        logFilterEdit_ = CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0, 0, 0, 0,
                                         hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdLogFilter)),
                                         GetModuleHandleW(nullptr), nullptr);
        SendMessageW(logFilterEdit_, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_.ui.get()), FALSE);
        SendMessageW(logFilterEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Filter logs"));
        SetWindowSubclass(logFilterEdit_, logFilterProc, 0, reinterpret_cast<DWORD_PTR>(this));
        {
            TTTOOLINFOW ti{};
            ti.cbSize = sizeof(ti);
            ti.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
            ti.hwnd = hwnd_;
            ti.uId = reinterpret_cast<UINT_PTR>(logFilterEdit_);
            ti.lpszText = const_cast<LPWSTR>(
                L"Show only the logs with this in their name, e.g. a process id (Ctrl+Shift+F). "
                L"Space: and, |: or");
            SendMessageW(findTips_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
            ti.uFlags = TTF_SUBCLASS;
            ti.uId = static_cast<UINT_PTR>(ChipKind::LogSort);
            ti.lpszText = const_cast<LPWSTR>(L"Sort the open logs by name; again: reverse");
            SendMessageW(findTips_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
        }
        toolbar_.create(hwnd_, kIdToolbar, fonts_.ui, toolbarLabels_);
        createList();
        sidebar_.create(hwnd_, kIdSidebar, fonts_.ui);
        SetWindowSubclass(sidebar_.hwnd(), sidebarProc, 0, reinterpret_cast<DWORD_PTR>(this));
        {
            // Drag and drop in the sidebar: filters, logs, files, files from Explorer
            dnd::DropCallbacks cb;
            cb.enter = [this](IDataObject* data) {
                dragIn_.reset();
                if (dragOut_) {
                    dragIn_ = dragOut_;
                    return;
                }
                DragItem it;
                it.copyOnly = true;
                if (auto files = dnd::filesOf(data); !files.empty()) {
                    it.kind = DragItem::Kind::ExternalFiles;
                    it.files = std::move(files);
                    dragIn_ = std::move(it);
                } else if (auto text = dnd::textOf(data)) {
                    // A filter as text, e.g. from another LogViewer or an editor
                    if (auto n = lv::parseFilter(narrow(*text))) {
                        it.node = std::move(*n);
                        dragIn_ = std::move(it);
                    }
                }
            };
            cb.over = [this](POINT p, DWORD keys, DWORD allowed) { return sidebarDragOver(p, keys, allowed, false); };
            cb.drop = [this](POINT p, DWORD keys, DWORD allowed) { return sidebarDragOver(p, keys, allowed, true); };
            cb.leave = [this] {
                sidebar_.setDropFeedback(nullptr, Sidebar::Feedback::None);
                dragIn_.reset();
            };
            dnd::registerTarget(sidebar_.hwnd(), std::move(cb));
        }
        loadRecent();
        rebuildSidebar(); // show the history even before the first load
        if (HMENU sys = GetSystemMenu(hwnd_, FALSE)) {
            AppendMenuW(sys, MF_SEPARATOR, 0, nullptr);
            themeMenu_ = CreatePopupMenu();
            appendThemeItems(themeMenu_, kSysThemeSystem, kSysThemeLight - kSysThemeSystem);
            AppendMenuW(sys, MF_POPUP, reinterpret_cast<UINT_PTR>(themeMenu_), L"&Theme");
            AppendMenuW(sys, MF_STRING, kSysSettings, L"&Settings\u2026\tCtrl+,");
            AppendMenuW(sys, MF_STRING, kSysUpdates, L"Check for &updates\u2026");
            AppendMenuW(sys, MF_STRING, kSysAbout, L"&About LogViewer\tF1");
        }
        detail_.create(
            hwnd_, &fonts_, &zoomFonts_, [this](const std::string& f, int ln) { openLocation(f, ln); },
            [this] { closeDetail(); },
            [this] {
                detailMax_ = !detailMax_;
                detail_.setMaximized(detailMax_);
                layout();
            },
            [this] { PostMessageW(hwnd_, WM_COMMAND, IDM_DETAIL_FLOAT, 0); });   // not while the pane handles the click
        detail_.setZoom(zoom_);
        if (detailWrap_) detail_.setWrapMask(*detailWrap_);
        if (detailFloat_) {   // saved: undocked
            detailFloat_ = false;
            setDetailFloating(true);
        }
        if (detailOpenSaved_) openDetail();   // saved: open (empty until a row is selected)
        attachTouch();
        updateTouchMode();
        applyTheme();
        layout();
        return 0;
    }
    case WM_SIZE:
        layout();
        settings::place(settingsPage_);
        return 0;
    case WM_MOVE:
        settings::place(settingsPage_);
        break;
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
        // Double buffered: only the top area + splitter are painted by ourselves
        int h = findVisible_ ? findRc_.bottom + 1 : headerRc_.bottom;
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, std::max<LONG>(1, rc.right), std::max(1, h));
        auto ob = SelectObject(mem, bmp);
        paintTop(mem, rc);
        BitBlt(dc, 0, 0, rc.right, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, ob);
        DeleteObject(bmp);
        DeleteDC(mem);
        if (detailDocked()) theme::fillRect(dc, splitRc_, theme::pal().border);
        if (!list_ || !IsWindowVisible(list_)) {
            RECT rest{0, h, rc.right, rc.bottom};
            theme::fillRect(dc, rest, theme::pal().card);
        }
        paintSidebarCaption(dc);
        paintStatus(dc);
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_MEASUREITEM: {
        auto* mi = reinterpret_cast<MEASUREITEMSTRUCT*>(l);
        if (mi->CtlType == ODT_LISTVIEW) {
            mi->itemHeight = static_cast<UINT>(zs(26));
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
        if (toolbar_.hwnd() && hdr->hwndFrom == toolbar_.hwnd()) {
            if (hdr->code == TBN_DROPDOWN) {
                const auto cmd = static_cast<WORD>(reinterpret_cast<NMTOOLBARW*>(hdr)->iItem);
                RECT r = toolbar_.buttonRect(cmd);
                if (cmd == IDM_CLOSE) {
                    // Arrow next to "Close": the log or all logs
                    HMENU m = CreatePopupMenu();
                    const UINT any = ws_.empty() ? MF_GRAYED : 0;
                    AppendMenuW(m, MF_STRING | (doc() ? 0 : MF_GRAYED), IDM_CLOSE,
                                temp_ ? L"End combined view\tCtrl+W" : L"Close log\tCtrl+W");
                    AppendMenuW(m, MF_STRING | any, IDM_CLOSE_ALL, L"Close all logs\tCtrl+Shift+W");
                    SetMenuDefaultItem(m, closeAction_, FALSE);   // bold: what the button does
                    const int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, r.left, r.bottom, 0, hwnd_, nullptr);
                    DestroyMenu(m);
                    if (c) {
                        closeAction_ = static_cast<WORD>(c);   // from now on the button does the same
                        PostMessageW(hwnd_, kMsgToolbarActions, 0, 0);
                        PostMessageW(hwnd_, WM_COMMAND, static_cast<WPARAM>(c), 0);
                    }
                    return TBDDRET_DEFAULT;
                }
                // Arrow next to "Open": other ways to open, recently opened logs
                openMenu({r.left, r.bottom});
                return TBDDRET_DEFAULT;
            }
            if (hdr->code == NM_RCLICK) {
                POINT p;
                GetCursorPos(&p);
                toolbarMenu(p);
                return TRUE;
            }
            LRESULT r = 0;
            if (toolbar_.onNotify(hdr, r)) return r;
            break;
        }
        if (list_ && hdr->hwndFrom == ListView_GetHeader(list_) && hdr->code == HDN_ENDTRACKW)
            InvalidateRect(list_, nullptr, FALSE);
        break;
    }
    case WM_CTLCOLOREDIT:
        if ((reinterpret_cast<HWND>(l) == findEdit_ && !findError_.empty()) ||
            (reinterpret_cast<HWND>(l) == logFilterEdit_ && logFilterMiss_)) {
            HDC dc = reinterpret_cast<HDC>(w);
            if (theme::isDark()) SetTextColor(dc, theme::pal().text1);
            SetBkColor(dc, theme::pal().errorBg);
            SetDCBrushColor(dc, theme::pal().errorBg);
            return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
        }
        if (HBRUSH b = theme::ctlColor(m, w, l)) return reinterpret_cast<LRESULT>(b);
        break;
    case WM_SETTINGCHANGE:
        // Tablet mode / keyboard of a convertible: "ConvertibleSlateMode", "UserInteractionMode"; cheap to check always
        updateTouchMode();
        // Windows switched between light and dark apps, or high contrast went on or off
        if ((l && wcscmp(reinterpret_cast<const wchar_t*>(l), L"ImmersiveColorSet") == 0) ||
            w == SPI_SETHIGHCONTRAST) {
            if (theme::refreshSystem()) applyTheme();
        }
        break;
    case WM_SYSCOMMAND:
        if ((w & 0xFFF0) == kSysAbout) {
            showAbout();
            return 0;
        }
        if ((w & 0xFFF0) == kSysSettings) {
            showSettings();
            return 0;
        }
        if ((w & 0xFFF0) == kSysUpdates) {
            updater::showDialog(hwnd_);
            return 0;
        }
        if (auto mode = themeOfSysCommand(static_cast<UINT>(w & 0xFFF0))) {
            setTheme(*mode);
            return 0;
        }
        break;
    case WM_COMMAND:
        if (l && toolbar_.hwnd() && reinterpret_cast<HWND>(l) == toolbar_.hwnd()) {
            // Toolbar button: like the shortcut, but copy/select all always for the table
            switch (LOWORD(w)) {
            case IDM_FIND: toggleFind(); break;   // the button closes the bar again
            case IDM_COPY: copySelection(false, true); break;
            case IDM_SELECT_ALL: selectAll(); break;
            default: handle(WM_COMMAND, MAKEWPARAM(toolbar_.action(LOWORD(w)), 0), 0); break;   // Open, Close: last used
            }
            syncToolbar();   // on/off buttons show the actual state
            return 0;
        }
        if (LOWORD(w) == kIdFind && HIWORD(w) == EN_CHANGE) {
            SetTimer(hwnd_, kTimerFind, 150, nullptr);
            return 0;
        }
        if (LOWORD(w) == kIdLogFilter && l) {
            if (HIWORD(w) == EN_CHANGE) onLogFilterChanged();
            return 0;
        }
        switch (LOWORD(w)) {
        case IDM_FIND: showFind(); return 0;
        case IDM_OPEN_LOG_FOLDER: openLogFolderDialog(); return 0;
        case IDM_FILTER_LOGS: focusLogFilter(); return 0;
        case IDM_INVERT_LOGS: invertDocs(); return 0;
        case IDM_FIND_NEXT: findNext(true); return 0;
        case IDM_FIND_PREV: findNext(false); return 0;
        case IDM_FIND_SAVE: saveFindAsFilter(); return 0;
        case IDM_OPEN: openFileDialog(); return 0;
        case IDM_RELOAD:
            if (doc()) reloadDoc(*doc());
            return 0;
        case IDM_COPY: copySelection(); return 0;
        case IDM_COPY_ALT: copySelection(true); return 0;
        case IDM_SELECT_ALL: {
            HWND focus = GetFocus();
            if (isEdit(focus)) SendMessageW(focus, EM_SETSEL, 0, -1);
            else if (focus == list_) selectAll();
            else if (focus == sidebar_.hwnd()) selectAllDocs();
            else if (focus == detail_.body()) detail_.selectAll();
            return 0;
        }
        case IDM_CELLS: setCellMode(!cellMode_); return 0;
        case IDM_AUTO_DETAIL:
            autoDetail_ = !autoDetail_;
            syncToolbar();
            return 0;
        case IDM_COPY_HEADER: setCopyHeader(!copyHeader_); return 0;
        case IDM_RESET_FILTERS:
            if (view_) {
                lv::FilterState f;
                f.search = view_->filter().search;
                f.regex = view_->filter().regex;
                applyFilter(std::move(f));
            }
            return 0;
        case IDM_REGEX:
            if (findVisible_) setFindOption(ChipKind::FindRegex);   // the regex of the search bar
            else if (view_) {
                auto f = view_->filter();
                f.regex = !f.regex;
                applyFilter(std::move(f));
            }
            return 0;
        case IDM_PAUSE: setPaused(!paused()); return 0;
        case IDM_CLEAR_VIEW: setViewCleared(true); return 0;
        case IDM_SHOW_ALL: setViewCleared(false); return 0;
        case IDM_DETAIL:
            if (detailFloat_ && detailOpen_ && detailFrame_.minimized()) detailFrame_.restore();   // minimised: bring back
            else detailOpen_ ? closeDetail() : openDetail();
            return 0;
        case IDM_DETAIL_FLOAT:
            setDetailFloating(!detailFloat_);
            if (!detailOpen_) openDetail();   // undocking or docking wants to see them
            return 0;
        case IDM_ABOUT: showAbout(); return 0;
        case IDM_SETTINGS: showSettings(); return 0;
        case IDM_OPEN_EDITOR:
            if (auto loc = currentLogLocation()) openLogInEditor(loc->first, loc->second);
            else MessageBeep(MB_ICONASTERISK);
            return 0;
        case IDM_OPEN_FOLDER:
            if (doc()) {
                // The file of the caret row in a merged log, otherwise all files
                std::optional<std::size_t> file;
                if (auto loc = currentLogLocation(); loc && doc()->files().size() > 1 && selectedEntry()) {
                    const auto& files = doc()->files();
                    if (auto it = std::find(files.begin(), files.end(), loc->first); it != files.end())
                        file = static_cast<std::size_t>(it - files.begin());
                }
                showLogInFolder(doc()->id(), file);
            } else {
                MessageBeep(MB_ICONASTERISK);
            }
            return 0;
        case IDM_ZOOM_IN: zoomStep(1); return 0;
        case IDM_ZOOM_OUT: zoomStep(-1); return 0;
        case IDM_ZOOM_RESET: setZoom(100); return 0;
        case IDM_PASTE: {
            HWND focus = GetFocus();
            if (isEdit(focus)) SendMessageW(focus, WM_PASTE, 0, 0);
            else pasteFilter(focus == sidebar_.hwnd() ? sidebar_.selected() : std::nullopt, std::nullopt);
            return 0;
        }
        case IDM_SIDEBAR: setSidebarVisible(!sidebarVisible_); return 0;
        case IDM_CLOSE:
            if (doc()) closeDoc(doc()->id());
            return 0;
        case IDM_CLOSE_ALL:
            closeAllDocs();
            return 0;
        case IDM_NEXT:
        case IDM_PREV:
            if (ws_.size() > 1 && ws_.active()) {
                // Through the logs the filter of the sidebar shows
                std::size_t i = *ws_.indexOf(ws_.active()->id());
                const std::size_t n = ws_.size();
                for (std::size_t step = 0; step < n; ++step) {
                    i = LOWORD(w) == IDM_NEXT ? (i + 1) % n : (i + n - 1) % n;
                    if (sidebar_.shows(ws_.at(i))) break;
                }
                activateDoc(ws_.at(i).id());
            }
            return 0;
        case IDM_ESCAPE:
            if (GetFocus() == detail_.body() && detail_.hasSelection()) detail_.clearSelection();
            else if (GetFocus() == logFilterEdit_ && GetWindowTextLengthW(logFilterEdit_) > 0)
                SetWindowTextW(logFilterEdit_, L"");
            else if (GetFocus() == logFilterEdit_) SetFocus(sidebar_.hwnd());
            else if (GetFocus() == findEdit_ || (findVisible_ && !detailOpen_ && GetFocus() == list_)) hideFind();
            // Undocked details (e.g. on the second screen) stay open on Esc in the table; Esc in them closes them
            else if (detailDocked() || (detailOpen_ && GetFocus() == detail_.body())) closeDetail();
            else SetFocus(list_);
            return 0;
        }
        break;
    case WM_TIMER:
        if (w == kTimerFind) {
            KillTimer(hwnd_, kTimerFind);
            updateFind(true);
            return 0;
        }
        if (w == kTimerZoomMenu) {
            KillTimer(hwnd_, kTimerZoomMenu);
            showZoomMenu();
            return 0;
        }
        if (w == kTimerDocMarks) {
            commitDocMarks();
            return 0;
        }
        if (w == kTimerFindCount) {
            KillTimer(hwnd_, kTimerFindCount);
            findCountPending_ = false;
            if (findVisible_ && findDirty_) countFind();
            return 0;
        }
        break;
    case WM_APP_BATCH:
        onBatch(reinterpret_cast<BatchMsg*>(l));
        return 0;
    case kMsgToolbarActions:
        toolbar_.setAction(IDM_OPEN, openAction());
        toolbar_.setAction(IDM_CLOSE, closeAction_);
        return 0;
    case kMsgSidebarToggle:
        if (auto r = std::exchange(pendingToggle_, std::nullopt)) onSidebarToggle(*r);
        return 0;
    case kMsgSidebarOpenRecent:
        if (auto i = std::exchange(pendingRecent_, std::nullopt)) openRecent(*i, Open::Merge);
        return 0;
    case kMsgSidebarEdit:
        if (auto r = std::exchange(pendingEdit_, std::nullopt)) editSidebarNode(*r);
        return 0;
    case kMsgSidebarRename:
        if (auto r = std::exchange(pendingRename_, std::nullopt)) renameTextRule(r->first, std::move(r->second));
        return 0;
    case kMsgSidebarDelete:
        commitDocMarks();   // Del right after Shift+arrow keys: what is marked
        if (auto r = std::exchange(pendingDelete_, std::nullopt)) deleteSidebarNode(*r);
        return 0;
    case kMsgSidebarDrop:
        if (auto d = std::exchange(pendingDrop_, std::nullopt)) executeDrop(d->first, d->second);
        return 0;
    case WM_COPYDATA:
        // A second start hands over its files (SingleInstance.h). Only queue them here: the
        // sender waits for the answer, and opening may show a message box.
        if (auto args = receiveArguments(reinterpret_cast<const COPYDATASTRUCT*>(l))) {
            openRequests_.push_back(std::move(*args));
            PostMessageW(hwnd_, kMsgOpenRequests, 0, 0);
            bringToFront();
            return TRUE;
        }
        break;
    case kMsgOpenRequests:
        for (auto& args : std::exchange(openRequests_, {})) openRequest(args);
        return 0;
    case WM_CONTEXTMENU:
        if (reinterpret_cast<HWND>(w) == sidebar_.hwnd()) {
            // lParam == -1: via keyboard (Shift+F10, menu key)
            sidebarMenu({GET_X_LPARAM(l), GET_Y_LPARAM(l)}, l == -1);
            return 0;
        }
        if (reinterpret_cast<HWND>(w) == hwnd_ && l != -1) {
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(hwnd_, &p);
            if (PtInRect(&sideCapRc_, p)) {
                logsMenu({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
                return 0;
            }
        }
        break;
    case WM_SETCURSOR:
        if (reinterpret_cast<HWND>(w) == hwnd_ && LOWORD(l) == HTCLIENT) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(hwnd_, &p);
            if ((detailDocked() && PtInRect(&splitRc_, p)) || (sidebarVisible_ && PtInRect(&sideSplitRc_, p))) {
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return TRUE;
            }
            if (chipAt(p) >= 0 || PtInRect(&zoomRc_, p)) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
        }
        break;
    case WM_MOUSEMOVE: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (drag_ != Drag::None) {
            dragSplitter(p);
            return 0;
        }
        if (const bool hz = PtInRect(&zoomRc_, p) != FALSE; hz != hotZoom_) {
            hotZoom_ = hz;
            InvalidateRect(hwnd_, &statusRc_, FALSE);
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
        }
        int hot = chipAt(p);
        if (hot != hotChip_) {
            hotChip_ = hot;
            InvalidateRect(hwnd_, &headerRc_, FALSE);
            InvalidateRect(hwnd_, &findRc_, FALSE);
            InvalidateRect(hwnd_, &sideCapRc_, FALSE);
            InvalidateRect(hwnd_, &statusRc_, FALSE);
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (hotZoom_) {
            hotZoom_ = false;
            InvalidateRect(hwnd_, &statusRc_, FALSE);
        }
        if (hotChip_ >= 0) {
            hotChip_ = -1;
            InvalidateRect(hwnd_, &headerRc_, FALSE);
            InvalidateRect(hwnd_, &findRc_, FALSE);
            InvalidateRect(hwnd_, &sideCapRc_, FALSE);
            InvalidateRect(hwnd_, &statusRc_, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (GET_KEYSTATE_WPARAM(w) & MK_CONTROL) {
            // Touchpads deliver fractions of WHEEL_DELTA: accumulate
            wheelZoom_ += GET_WHEEL_DELTA_WPARAM(w);
            const int steps = wheelZoom_ / WHEEL_DELTA;
            wheelZoom_ -= steps * WHEEL_DELTA;
            if (steps) zoomStep(steps);
            return 0;
        }
        break;
    case WM_LBUTTONDBLCLK: {
        // Double click on the zoom field: back to 100 % instead of its menu
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (PtInRect(&zoomRc_, p)) {
            KillTimer(hwnd_, kTimerZoomMenu);
            setZoom(100);
            return 0;
        }
        break;
    }
    case WM_LBUTTONDOWN: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (PtInRect(&zoomRc_, p)) {
            // The menu only once no double click follows: an open menu would swallow the second click
            SetTimer(hwnd_, kTimerZoomMenu, GetDoubleClickTime(), nullptr);
            return 0;
        }
        // The splitters are 5 px wide; a finger gets a wider target (see also touchGrab)
        POINT sp = p;
        ClientToScreen(hwnd_, &sp);
        if ((mouseFromTouch() && touchGrab(sp)) || (detailDocked() && PtInRect(&splitRc_, p))) {
            if (drag_ == Drag::None) {
                drag_ = Drag::Detail;
                dragOffset_ = p.x - splitRc_.left;
            }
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
        // Ctrl: merge into the active log, otherwise a new log per file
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
        KillTimer(hwnd_, kTimerZoomMenu);
        dnd::revokeTarget(sidebar_.hwnd());
        updater::stop();
        // Not owned, so not destroyed with us; its last position stays in detailFrame_.placement()
        if (detailFrame_.hwnd()) DestroyWindow(detailFrame_.hwnd());
        saveSettings();
        if (temp_) temp_->watcher.reset();
        for (std::size_t i = 0; i < ws_.size(); ++i) static_cast<Doc&>(ws_.at(i)).watcher.reset();
        drainBatches(hwnd_);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

} // namespace lvw
