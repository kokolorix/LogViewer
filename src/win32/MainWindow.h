/**
 * @file MainWindow.h
 * @brief Main window: header band, toolbar, sidebar, virtual table, detail pane.
 *
 * Header band (title, time span, source chips, level badges, "shown / total",
 * live/pause), search bar (toggled by the Find button: match case, whole word,
 * regex, only matches, previous/next, "n of m", save as filter rule),
 * sidebar with the open logs and their filters, virtual table, detail pane.
 *
 * Filter and search are kept apart: the filter decides which rows the table
 * shows and belongs to the log (sidebar, history, copy and paste); the search
 * marks the matches in the cells and steps through their rows, as in
 * ClipWatch. Only "show only matches" (≡) hides rows by the search, and only
 * while the search bar is open (see lv::TextSearch). The disk button turns the
 * search into a lasting filter rule of the log.
 *
 * Every open log (Doc) has its own model, view and Watcher thread and keeps
 * filter, sort order, selection and scroll position. The table always shows
 * the active log; model_/view_ point to its model and view. One table that is
 * re-bound instead of one table per log keeps the window handles, column
 * widths and fonts in one place.
 *
 * The table is a @c SysListView32 with @c LVS_OWNERDATA (virtual: only the
 * row count is set, the rows are painted on demand) and owner draw for the
 * level badges, colours and the cell selection. Mouse and keyboard selection
 * are handled by a subclass (listProc()), because the native selection knows
 * no cells and does not survive re-sorting; see lv::Selection.
 */

#pragma once

#include "DetailPane.h"
#include "FilterPopup.h"
#include "SettingsPage.h"
#include "Shortcuts.h"
#include "Sidebar.h"
#include "Theme.h"
#include "Toolbar.h"
#include "Util.h"
#include "Watcher.h"
#include "core/Document.h"
#include "core/Selection.h"
#include "core/TextSearch.h"

#include <shobjidl.h>

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

namespace lvw {

/// @brief The main window of LogViewer; one per process.
class MainWindow : public Window<MainWindow> {
public:
    MainWindow();
    ~MainWindow() override;

    /// One log per element; an element with several files is merged.
    bool create(std::vector<std::vector<std::filesystem::path>> logs, std::optional<lv::Encoding> forced, int nCmdShow);
    bool preTranslate(MSG& m);   ///< Accelerators and keyboard navigation in the filter popup; called from the message loop before dispatching.
    LRESULT handle(UINT m, WPARAM w, LPARAM l);

private:
    /// Kind of a clickable chip in the header band or search bar.
    enum class ChipKind { Level, Regex, Source, Pause, Open, Sidebar, Update,
                          LogFilterClear, LogSort,
                          FindCase, FindWord, FindRegex, FindOnly, FindPrev, FindNext, FindSave, FindClone, FindClose };
    /// A chip as laid out by layoutChips(): rectangle and what it stands for.
    struct Chip {
        RECT rc;
        ChipKind kind;
        int index;
    };
    using Snapshot = lv::ViewAnchor;
    /// What restore() keeps: only the scroll anchor, or the selection too.
    enum class Keep { Anchor, Selection };
    /// How openFiles() opens several files: one log each, one merged log, or into the active log.
    enum class Open { Separate, Merge, AddToActive };
    /// Setting: touch mode follows Windows, or is always on / off.
    enum class TouchSetting { Auto = 0, On = 1, Off = 2 };
    /// Splitter being dragged.
    enum class Drag { None, Detail, Sidebar };
    /// Order of the open logs in the sidebar; Own: as opened and moved by drag and drop.
    enum class LogSort { Own = 0, Name = 1, NameDescending = 2 };

    /**
     * An open log with its Watcher thread.
     *
     * Besides the thread: the generation stamped into its batches, which
     * sources have answered at least once (until then the log counts as
     * loading, even if a file is still empty), and lastFlush / loadStart
     * (tick counts) for throttling table updates while loading and for the
     * load time shown afterwards.
     */
    struct Doc : lv::LogDocument {
        using LogDocument::LogDocument;
        ~Doc() override { watcher.reset(); } ///< end the thread before the model it reads
        std::unique_ptr<Watcher> watcher;   ///< Reader thread of this log.
        unsigned generation = 0;            ///< See BatchMsg::generation.
        std::vector<char> sourceSeen;       ///< Per source: a batch has arrived.
        std::size_t sourcesSeen = 0;        ///< Number of set entries in #sourceSeen.
        ULONGLONG lastFlush = 0, loadStart = 0;
        std::optional<ULONGLONG> loadMs;    ///< How long the initial load took (shown in the header); empty while loading.
        lv::Selection selection;   ///< multi-selection; the caret is the ListView selection
    };
    /// Row and column under a point.
    struct CellHit {
        int row;
        lv::Column column;
    };

    // --- Data ---
    /// The log shown in the table: the temporary combined view if there is one, otherwise the active log.
    Doc* doc() { return temp_ ? temp_.get() : static_cast<Doc*>(ws_.active()); }
    const Doc* doc() const { return temp_ ? temp_.get() : static_cast<const Doc*>(ws_.active()); }
    /// An open log or the temporary view by id, or nullptr.
    Doc* findDoc(unsigned id) { return temp_ && temp_->id() == id ? temp_.get() : static_cast<Doc*>(ws_.find(id)); }
    /// The log whose Watcher has this generation, or nullptr (late message of a closed or reloaded log).
    Doc* docByGeneration(unsigned gen);
    /// Opens files; a folder among them stands for its log files (lv::logFilesIn()).
    void openFiles(std::vector<std::filesystem::path> files, Open mode);
    /// Replaces folders by their log files. Says so if a folder has none, asks if there are very many.
    std::vector<std::filesystem::path> expandFolders(std::vector<std::filesystem::path> files);
    void openLogFolderDialog();             ///< Asks for a folder and opens all its logs.
    /// Starts (or restarts) the reader thread of a log with a new generation.
    void startWatcher(Doc& d);
    void reloadDoc(Doc& d);
    void closeDoc(unsigned id);
    /// Closes several logs at once: one rebuild of the sidebar and one switch of the table.
    void closeDocs(const std::vector<unsigned>& ids);
    void closeAllDocs();                    ///< Closes every open log (and the temporary view).

    // --- Temporary combined view (several logs selected in the sidebar) ---
    /**
     * Starts selecting logs in the sidebar at log @p id, with the rules of the
     * table (selectAt()): plain sets the anchor, Ctrl adds the log or takes it
     * away, Shift selects from the anchor, Ctrl+Shift adds that range. Only
     * marks the logs; commitDocMarks() shows them. Two or more are shown as one
     * combined view (updateTempView()), one is shown alone.
     */
    void startDocRange(unsigned id, bool shift, bool ctrl);
    void markDocRange(unsigned id);         ///< Extends the range from the anchor to @p id (dragging, Shift+arrow keys).
    /// Shows the marked logs. Not while dragging: every step would read all the files again.
    void commitDocMarks();
    void dropDocMarks();                    ///< Back to the logs that are shown.
    std::vector<unsigned> selectedDocs() const;   ///< The marked logs, otherwise the shown ones.
    /// Selects exactly these logs: one is shown alone, several combined. An empty list changes nothing.
    void selectDocs(std::vector<unsigned> ids);
    void selectAllDocs();                   ///< All logs the filter of the sidebar shows.
    void invertDocs();                      ///< Of the shown logs those that are not selected; hidden ones are deselected.
    std::vector<unsigned> shownDocs() const;   ///< Logs the filter of the sidebar shows, in its order.
    /**
     * Shows the files of the selected logs (#tempDocs_) merged, in a log of its
     * own that is not in the workspace: it has no sidebar node and no history
     * entry, and is not restored after a restart. It reads the files itself,
     * the selected logs stay as they are. The filter and sort order are taken
     * over from the previous view, so selecting one more log only adds rows.
     */
    void updateTempView();
    /// Ends the temporary view; @p show: switch the table back to the active log.
    void endTempView(bool show = true);
    /// Turns the temporary view into a lasting merged log (behind the last selected log).
    void keepTempView();
    void activateDoc(unsigned id);
    void showActiveDoc();                   ///< Switches table and header to the active log.
    void bindActive();                      ///< Sets model_/view_ to those of the active log.
    /// WM_APP_BATCH: applies a batch to its log; throttles table updates while loading.
    void onBatch(BatchMsg* msg);
    void applyFilter(lv::FilterState f, std::optional<SidebarRef> select = std::nullopt);
    void applySort(lv::SortState s);
    void setPaused(bool p);
    /**
     * Clear view (@p clear) or show all again; the file is not touched, see
     * lv::LogDocument::clearView(). After clearing the table follows new
     * entries at the edge where they appear.
     */
    void setViewCleared(bool clear);
    bool cleared() const { return doc() && doc()->cleared(); }
    void flushView(const Snapshot& snap);   ///< Brings collected new entries into the table, keeping the position of @p snap.
    bool loading() const;
    static bool loading(const Doc& d);
    void updateTaskbarProgress();
    bool paused() const { return doc() && doc()->paused; }
    const std::string& regexError() const { return doc() ? doc()->regexError() : kNoError; }
    void toggleLevel(lv::Level l);

    // --- Search bar (find; the filter is the field in the filter bar) ---
    void showFind();                     ///< Opens the search bar (if closed) and focuses its field.
    void hideFind();                     ///< Closes it: marks and "only matches" end.
    void toggleFind();                   ///< Find button in the toolbar: open, or close if open.
    void setFindOption(ChipKind k);      ///< Toggles Aa, W, .* or ≡.
    /// Compiles the text of the search field; @p jump: select the first match from the caret.
    void updateFind(bool jump);
    /// Applies "only matches" to every open log (or ends it).
    void applyRowSearch();
    /// The search that marks matches: only while the bar is open.
    const lv::TextSearch* activeFind() const { return findVisible_ ? find_.get() : nullptr; }
    void markFindDirty();                ///< The view changed: count the matches again (soon).
    void countFind();                    ///< Rows of the active view with a match (#findRows_).
    void findNext(bool forward);         ///< Selects the next / previous row with a match.
    /**
     * Disk button: the search as a filter rule of the active log. While a rule
     * is edited in the search bar (#findTarget_) it replaces that rule; with
     * @p asNew (clone button) it is always added as a new one.
     */
    void saveFindAsFilter(bool asNew = false);
    /// Sidebar menu "Edit in search bar": loads a text rule (or the quick search text) into the search bar.
    void editInFind(const SidebarRef& ref);
    /**
     * The part of @p f that the search bar is editing, to be left out of the
     * view of @p d (see lv::LogView::setSuspended()); finds the rule again if
     * its path moved and updates #findTarget_.
     */
    std::optional<lv::LogView::Suspended> suspensionFor(const Doc& d, const lv::FilterState& f);
    /// Applies suspensionFor() to log @p d (keeps the position if it is the active one).
    void applySuspension(Doc& d);
    std::wstring findStatus() const;     ///< findStatusOfMatches(), with "Editing filter" while a rule is edited.
    std::wstring findStatusOfMatches() const;   ///< "3 of 12", "No results", the regex error.
    void layoutFind(int width);          ///< Places the field and the chips of the search bar.
    static LRESULT CALLBACK findEditProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref);
    bool levelExcluded(lv::Level l) const;

    // --- Table ---
    void createList();
    void setupColumns();
    void updateHeaderMarkers();
    Snapshot snapshot() const;
    void restore(const Snapshot& s, Keep keep);
    std::optional<std::uint32_t> selectedEntry() const;   ///< Row with the caret.
    void drawRow(const DRAWITEMSTRUCT& d);
    /// @p current: the row is the selected match (stronger marks).
    void drawCell(HDC dc, RECT cell, lv::Column col, const lv::LogEntry& e, bool current) const;
    /// Marks the matches of the search in @p text, drawn with @p fmt into @p tr (font selected).
    void markMatches(HDC dc, const RECT& tr, const std::wstring& text, std::string_view utf8, UINT fmt,
                     bool current) const;
    void onListNotify(NMHDR* hdr, LRESULT& result);
    void contextMenu(POINT screenPt);
    void openFilterPopup(int listColumn);
    /// Value popup of filter column @p f below @p anchor (screen); @p values carry the ticks to show.
    void showValuePopup(const RECT& anchor, lv::FilterColumn f, std::vector<lv::LogView::ValueCount> values,
                        FilterPopup::OnOk onOk);

    // --- Selection (mouse and keyboard handled by ourselves, see listProc) ---
    /// Subclass procedure of the ListView: forwards to onListMessage().
    static LRESULT CALLBACK listProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref);
    LRESULT onListMessage(UINT m, WPARAM w, LPARAM l, bool& handled);
    lv::Selection* selection() { return doc() ? &doc()->selection : nullptr; }
    const lv::Selection* selection() const { return doc() ? &doc()->selection : nullptr; }
    std::vector<lv::Column> displayColumns() const;           ///< Visible columns in display order.
    std::optional<CellHit> cellAt(POINT client, bool clamp) const;
    lv::ColumnMask rangeMask(lv::Column a, lv::Column b) const; ///< Columns between a and b (rows: all).
    int caretRow() const;
    void selectAt(int row, lv::Column col, bool shift, bool ctrl);  ///< Click or arrow key.
    /**
     * @brief Is the row (cell mode: the cell) at @p row / @p col the one and only selection?
     *
     * Used by a plain click to tell "click on what is already selected" (closes the
     * details) from "click selects something new" (opens them). Asked from the
     * current selection state rather than from ListView notifications, because
     * setCaret() deselects all items before reselecting and so passes through a
     * transient "nothing selected" state on every click.
     */
    bool isSoleSelection(int row, lv::Column col) const;
    void dragTo(int row, lv::Column col);
    void setCaret(int row);
    void ensureColumnVisible(int row, lv::Column col);
    void onListKey(WPARAM key, bool& handled);
    void dragScroll();
    void selectAll();
    void setCellMode(bool on);
    void setCopyHeader(bool on);
    void selectionChanged();
    /**
     * Bold in the sidebar: the logs (and files of merged logs) the selected rows
     * come from. A log shown on its own is always bold; the temporary combined
     * view without a selection has nothing bold.
     */
    void updateSidebarBold();
    std::wstring statusText() const;
    /// Parts of the selection summary (status bar, overview of the details); empty strings: not applicable.
    struct SelectionSummary {
        std::wstring position, selected, span, duration, issues;
        std::size_t rows = 0;
    };
    SelectionSummary selectionSummary() const;
    /// Shows the selection summary in the details if several rows are selected.
    void updateDetailSelection();
    void paintStatus(HDC dc);
    void syncToolbar();                  ///< On/off and enabled state of the toolbar buttons.
    /// What the "Open" button does now: #openAction_, or the file dialog if that needs a log and none is open.
    WORD openAction() const;
    void toolbarMenu(POINT screenPt);    ///< Right-click: labels on/off.

    // --- Sidebar ---
    void setSidebarVisible(bool v);
    void onSidebarNotify(NMHDR* hdr, LRESULT& result);
    void sidebarMenu(POINT screenPt, bool fromKeyboard);
    void logsMenu(POINT screenPt);       ///< Menu for all logs: caption and empty area of the sidebar.
    void rebuildSidebar(const std::optional<SidebarRef>& prefer = std::nullopt);   ///< Tree and caption (counter).
    void setLogSort(LogSort s);
    /// Submenu "Sort logs"; its commands are @p first + LogSort.
    HMENU logSortMenu(UINT first) const;
    /// Subclass of the TreeView: selecting logs with mouse and keyboard, see onSidebarMessage().
    static LRESULT CALLBACK sidebarProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref);
    /**
     * Mouse on a log, and Shift with the arrow keys. Moving the mouse at once drags
     * the log (drag and drop); holding the button still first (kHoldMs) and then moving extends the
     * selection, as a finger does in the table. The TreeView cannot do this: it
     * waits for the end of the click in a loop of its own.
     * @return true if the message was handled.
     */
    bool onSidebarMessage(UINT m, WPARAM w, LPARAM l);
    std::optional<unsigned> docAt(POINT client) const;   ///< Log at or nearest to this height, for dragging.
    void dragDocsTo(POINT client);       ///< Selecting: extends to this point; above/below the tree it scrolls (timer).
    void beginDocDrag();                 ///< From now on moving the mouse (finger) extends the selection.
    void endDocDrag();                   ///< Releases mouse and timers.
    std::wstring sidebarCaption() const; ///< "OPEN LOGS (12 / 98)".
    void layoutSidebarCaption();         ///< Places the filter field and its × between counter and «.
    void focusLogFilter();               ///< Ctrl+Shift+F: opens the sidebar if need be.
    void onLogFilterChanged();           ///< EN_CHANGE: applies the text of the field to the tree.
    static LRESULT CALLBACK logFilterProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref);
    void onSidebarToggle(const SidebarRef& ref);
    /// Can a double-click / Enter edit this node (search text or value list)?
    bool canEditSidebarNode(const SidebarRef& ref);
    /**
     * Double-click / Enter on a filter (not the quick search text, which has no field):
     * the value popup for value lists (quick filter or rule), in-place editing
     * of the text for text rules.
     */
    void editSidebarNode(const SidebarRef& ref);
    /// TVN_ENDLABELEDIT of a text rule, via a posted message: takes over the new text.
    void renameTextRule(const SidebarRef& ref, std::wstring text);
    void deleteSidebarNode(const SidebarRef& ref);
    void copyFilter(const SidebarRef& ref);
    void pasteFilter(std::optional<SidebarRef> ref, std::optional<lv::Combine> op);
    std::optional<lv::FilterNode> clipboardFilter(bool explain);
    /// Edits the filter of a log; @p edit returns false if nothing changed.
    template <class F> void editFilter(const SidebarRef& ref, F edit, std::optional<SidebarRef> select = std::nullopt);
    void paintSidebarCaption(HDC dc);
    /// The filter node a sidebar item stands for (a log: all its filters; history entries: their remembered filters).
    std::optional<lv::FilterNode> filterNodeOf(const SidebarRef& ref);
    /// Sets the filter of any log, active or not (drag and drop changes two logs at once).
    void changeFilter(Doc& d, lv::FilterState f);
    /// Stores the filter of a log in its history entry, so reopening the log brings it back.
    void rememberFilter(const Doc& d);
    /// Merges the files of log @p from into log @p into; @p keepSource: copy instead of move.
    void mergeDocs(unsigned from, unsigned into, bool keepSource);
    /**
     * Takes file @p file out of the merged log @p from: into log @p into, or
     * (no @p into) into a log of its own at sidebar position @p position.
     * @p keepInSource: copy instead of move.
     */
    void moveFile(unsigned from, std::size_t file, std::optional<unsigned> into, std::optional<std::size_t> position,
                  bool keepInSource);
    /// Removes a file from a merged log (Del on a file node).
    void removeFileFromDoc(unsigned id, std::size_t file);
    /// Splits a merged log into one log per file.
    void splitDoc(unsigned id);

    // --- Drag and drop in the sidebar (OLE, see DragDrop.h) ---
    /**
     * What is being dragged over the sidebar.
     *
     * Kept by value (filter node, files), so the drop does not depend on tree
     * items, which are rebuilt while the drag runs (tailing updates).
     */
    struct DragItem {
        enum class Kind { Filter, Doc, File, Recent, ExternalFiles } kind = Kind::Filter;
        std::optional<SidebarRef> ref;          ///< Source item, if the drag started in our sidebar.
        std::optional<lv::FilterNode> node;     ///< Kind::Filter: the filter.
        bool copyOnly = false;                  ///< Source cannot be removed (history, other programs).
        std::vector<std::filesystem::path> files;   ///< Kind::Recent, Kind::ExternalFiles.
    };
    /// What a drop at a spot would do, and how the sidebar shows it.
    struct DropPlan {
        enum class Action {
            InsertFilter,   ///< Filter into #doc at #parent / #index.
            CombineFilter,  ///< Filter onto filter #target of #doc: asks for AND or OR, then target := op(target, filter).
            Merge,          ///< Log, file or files into log #doc.
            Reorder,        ///< Log to sidebar position #position.
            SplitOff,       ///< File of a merged log into a log of its own at #position.
            Open,           ///< Files (history, Explorer) as new log(s) at #position.
        } action = Action::InsertFilter;
        unsigned doc = 0;
        lv::FilterPath parent;
        std::size_t index = 0;
        std::size_t position = 0;
        bool copy = false;
        std::optional<SidebarRef> target;   ///< CombineFilter: the rule or quick filter dropped onto.
        HTREEITEM item = nullptr;
        Sidebar::Feedback feedback = Sidebar::Feedback::None;
    };
    void beginSidebarDrag(HTREEITEM item);
    std::optional<DropPlan> planDrop(const DragItem& item, POINT screen, bool copy);
    DWORD sidebarDragOver(POINT screen, DWORD keys, DWORD allowed, bool drop);
    void executeDrop(const DragItem& item, const DropPlan& plan);
    void dropCombine(const DragItem& item, const DropPlan& plan);

    // --- History (recently opened logs), HKCU\Software\LogViewer\RecentFiles ---
    void loadRecent();
    void saveRecent();
    void refreshRecent();      ///< Determines missing files, informs the sidebar.
    void recentChanged(std::optional<SidebarRef> select = std::nullopt);   ///< Saves and rebuilds the sidebar.
    void openRecent(std::size_t index, Open mode);
    void removeMissingRecent();
    void clearRecent();
    void openMenu(POINT screenPt);

    // --- Detail ---
    void openDetail();
    void closeDetail();
    /**
     * Undocks the details into a window of their own (DetailFrame) or docks them
     * back. The pane window itself moves, so content, scroll position and text
     * selection stay. Saved as DetailFloating; the frame's position as DetailWindow.
     */
    void setDetailFloating(bool f);
    void showDetailWindow(bool show);   ///< The pane (docked) or the frame (floating).
    bool detailDocked() const { return detailOpen_ && !detailFloat_; }   ///< Takes space in the main window.

    // --- Layout / painting ---
    /// Scales a value at 96 DPI to the current DPI.
    int s(int v) const { return MulDiv(v, static_cast<int>(dpi_), 96); }
    /// Table and detail content: additionally scaled with the zoom.
    UINT zoomDpi() const { return static_cast<UINT>(MulDiv(static_cast<int>(dpi_), zoom_, 100)); }
    int zs(int v) const { return MulDiv(v, static_cast<int>(dpi_) * zoom_, 96 * 100); }
    int unzs(int px) const { return MulDiv(px, 96 * 100, static_cast<int>(dpi_) * zoom_); }
    void remeasureRows();   ///< Makes the ListView ask for the row height again (WM_MEASUREITEM).
    void setZoom(int percent);
    void zoomStep(int steps);
    /// Zoom in, out and the factors 50 to 200 %, above the zoom field in the status bar.
    void showZoomMenu();
    void layout();
    // --- Touch (see Touch.h) ---
    void attachTouch();                  ///< Gestures for table, sidebar and details.
    bool touchGrab(POINT screen);        ///< Touch near a splitter: start dragging it.
    void dragSplitter(POINT client);     ///< Moves the splitter being dragged (#drag_) to @p client.
    void setTouchSetting(TouchSetting t);
    /// Evaluates the setting and Windows' mode (systemTouchMode()); switches the UI when it changed.
    void updateTouchMode();
    /// Subclass of the column header: height and grips in touch mode.
    static LRESULT CALLBACK headerProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref);
    void paintHeaderGrips(HWND header) const;
    /// Header item whose right edge (divider) is within @p pad of @p x (header client), or -1.
    int headerDividerAt(int x, int pad) const;
    void layoutChips(HDC dc);
    std::wstring chipSignature() const;
    std::wstring countText() const;   ///< Text of the counter in the toolbar.   ///< Texts whose width determines the chip layout, see the implementation.
    void refreshChips();                  ///< Re-layouts the chips if the signature changed.
    void paintTop(HDC dc, const RECT& client);
    void onDpiChanged(UINT dpi, const RECT* suggested);
    int chipAt(POINT p) const;
    void onChip(const Chip& c);
    void updateTitle();
    /// Theme choice from the system or toolbar menu: switches, re-themes and repaints.
    void setTheme(theme::Mode mode);
    /// Brings all windows and controls to the current theme (start, switch, Windows setting changed).
    void applyTheme();
    void showAbout();       ///< About dialog (system menu, F1); from there possibly the update dialog.
    void onUpdaterChanged();                          ///< Update chip, system menu.
    std::vector<std::wstring> restartArguments() const; ///< Open logs as command line for the restart after an update.
    void openRequest(const std::vector<std::wstring>& args); ///< Opens the files of a second start (canonical command line, see SingleInstance.h).
    void bringToFront();    ///< Restores the window if minimised and makes it the foreground window.

    // --- Actions ---
    void copySelection(bool invertHeader = false, bool table = false);   ///< Ctrl+C or Ctrl+Shift+C.
    void openFileDialog(Open mode = Open::Separate);
    void openLocation(const std::string& file, int line);
    void openSourceOf(std::uint32_t entry);
    /// File and line of the caret row in the active log (its own file in a merged log), else its first file.
    std::optional<std::pair<std::filesystem::path, int>> currentLogLocation() const;
    /// Opens a file of a log in the editor (see Editor.h); @p line 0: the beginning.
    void openLogInEditor(const std::filesystem::path& file, int line);
    /// Shows the files of log @p docId (or only file @p file of it) in Explorer, selected.
    void showLogInFolder(unsigned docId, std::optional<std::size_t> file = std::nullopt);
    void chooseEditor(bool forLogs);    ///< Editor settings dialog for logs or for source files.

    // --- Settings page (see SettingsPage.h) ---
    void showSettings();
    std::vector<settings::Group> settingsModel() const;
    void onSettingsCard(int id, int option);
    void loadSettings();
    void saveSettings();

    // --- Data ---
    std::optional<lv::Encoding> forced_;
    lv::Workspace ws_;
    std::unique_ptr<Doc> temp_;           ///< Temporary combined view, see updateTempView().
    std::vector<unsigned> tempDocs_;      ///< Logs selected for the temporary view, in sidebar order.
    lv::LogModel* model_ = nullptr;   ///< of the active log
    lv::LogView* view_ = nullptr;
    unsigned generation_ = 0;
    ITaskbarList3* taskbar_ = nullptr;
    UINT msgTaskbarCreated_ = 0;
    static const std::string kNoError;

    // --- UI ---
    UINT dpi_ = 96;
    theme::Fonts fonts_;
    theme::Fonts zoomFonts_;   ///< table, detail content (dpi_ * zoom_)
    int zoom_ = 100;           ///< percent, stored as HKCU\\Software\\LogViewer\\Zoom
    int wheelZoom_ = 0;        ///< accumulated Ctrl+mouse wheel delta
    RECT zoomRc_{};            ///< zoom field in the status bar: click = menu, double click = 100 %
    bool hotZoom_ = false;     ///< mouse over the zoom field
    HWND list_ = nullptr;
    HWND findEdit_ = nullptr; ///< The field of the search bar.
    HWND findTips_ = nullptr; ///< Tooltips of the search bar chips.
    bool findVisible_ = false;
    lv::SearchOptions findOpts_;
    bool findOnly_ = false;                       ///< ≡: show only rows with matches.
    std::shared_ptr<const lv::TextSearch> find_;  ///< Compiled search text; nullptr if empty or invalid.
    std::string findError_;                       ///< Invalid regex of the search field.
    std::vector<std::uint32_t> findRows_;         ///< Rows of the active view with a match, ascending.
    bool findDirty_ = true;                       ///< #findRows_ is out of date.
    bool findCountPending_ = false;               ///< The timer for countFind() runs.
    /// The filter being edited in the search bar ("Edit in search bar"); the disk button writes it back.
    struct FindTarget {
        unsigned doc = 0;
        bool quick = false;            ///< The quick search text of the log (becomes a rule when saved).
        lv::FilterPath path;           ///< The rule, if not #quick.
        lv::FilterNode original;       ///< As it was loaded / last saved, to find it again if the path moved.
    };
    std::optional<FindTarget> findTarget_;
    HWND popup_ = nullptr;
    HWND lastFocus_ = nullptr;
    Sidebar sidebar_;
    HWND logFilterEdit_ = nullptr;       ///< Filter of the open logs, in the caption of the sidebar.
    bool logFilterMiss_ = false;         ///< The filter shows no log (field in the error colour).
    bool ownSelect_ = false;             ///< We are selecting the clicked item ourselves (click, context menu).
    LogSort logSort_ = LogSort::Own;     ///< Saved as LogSort.
    /// Range selection of logs, as lv::Selection does it for rows.
    struct DocRange {
        std::optional<unsigned> anchor, end;   ///< Fixed and moving end.
        std::vector<unsigned> base;            ///< Selected before the range began (Ctrl).
        bool remove = false;                   ///< The range deselects (Ctrl on a selected log).
    } docRange_;
    std::optional<std::vector<unsigned>> docMarks_;   ///< Marked, not shown yet (commitDocMarks()).
    /// Mouse button (finger) down on a log.
    struct DocPress {
        unsigned doc = 0;
        POINT start{}, last{};
        bool shift = false, ctrl = false;
        bool selecting = false;                ///< Held long enough: moving selects.
    };
    std::optional<DocPress> docPress_;
    bool sidebarVisible_ = true;
    int sidebarWidth96_ = 260;
    std::optional<SidebarRef> pendingToggle_;      ///< checkbox clicked, evaluated via a posted message
    std::optional<SidebarRef> pendingDelete_;
    std::optional<std::size_t> pendingRecent_;
    std::optional<SidebarRef> pendingEdit_;        ///< double-click / Enter on a filter, via a posted message
    std::optional<SidebarRef> labelEdit_;          ///< text rule being edited in place; other label edits are refused
    std::optional<std::pair<SidebarRef, std::wstring>> pendingRename_;   ///< end of the in-place edit, via a posted message
    lv::RecentFiles recent_;
    std::optional<DragItem> dragOut_;   ///< Drag started in the sidebar, while it runs.
    std::optional<DragItem> dragIn_;    ///< Drag over the sidebar (ours or from another program).
    std::optional<std::pair<DragItem, DropPlan>> pendingDrop_;   ///< Carried out via a posted message.
    std::vector<std::vector<std::wstring>> openRequests_;          ///< Command lines of second starts, opened via a posted message.
    std::vector<char> recentMissing_;
    DetailPane detail_;
    bool detailOpen_ = false;             ///< Toolbar button "Details"; saved as DetailOpen (shown empty without a row).
    bool detailMax_ = false;                      ///< detail pane over the full width
    int detailWidth96_ = 620;
    std::optional<unsigned> detailWrap_;   ///< Saved word wrap of the detail sections (DetailPane::wrapMask()), if any.
    DetailFrame detailFrame_;             ///< Window of the undocked details; created at the first undock.
    bool detailOpenSaved_ = false;        ///< DetailOpen from the settings, applied once the pane exists.
    bool detailFloat_ = false;            ///< Details undocked (HKCU\\Software\\LogViewer\\DetailFloating).
    std::optional<WINDOWPLACEMENT> detailPlacement_;   ///< Saved position of the frame (DetailWindow), until it is shown.
    HACCEL accel_ = nullptr;
    std::vector<lv::Column> listColumns_;                  ///< ListView column -> Column
    lv::LogFormat listFormat_ = lv::LogFormat::Tsv;        ///< format the columns were created for
    std::array<int, lv::kColumnCount> colWidth96_{};       ///< widths at 96 DPI (TSV logs)
    std::array<int, lv::kColumnCount> efColWidth96_{};     ///< ditto for EfConnector logs (own columns)
    std::array<int, lv::kColumnCount> brColWidth96_{};     ///< ditto for BrServer logs (date in Time, category, client)
    std::array<int, lv::kColumnCount> sqlColWidth96_{};    ///< ditto for SQLite traces (date in Time, operation, long statements)
    std::array<int, lv::kColumnCount> txtColWidth96_{};    ///< ditto for "[time] [LEVEL] message" text logs (only time, level, message)
    /// Width set of the current format: TSV, EfConnector, BrServer, SQLite and text logs fill the columns differently.
    std::array<int, lv::kColumnCount>& widths96() {
        if (listFormat_ == lv::LogFormat::BrServer) return brColWidth96_;
        if (listFormat_ == lv::LogFormat::Sqlite) return sqlColWidth96_;
        if (listFormat_ == lv::LogFormat::Text) return txtColWidth96_;
        return lv::isEfConnector(listFormat_) ? efColWidth96_ : colWidth96_;
    }
    std::vector<Chip> chips_;
    std::wstring chipsSig_;               ///< chipSignature() at the last layoutChips()
    RECT findRc_{}, findStatusRc_{};      ///< Search bar (empty when closed) and its counter.
    RECT headerRc_{}, splitRc_{}, countRc_{}, totalRc_{}, sideCapRc_{}, sideLabelRc_{}, sideSplitRc_{};
    int hotChip_ = -1;
    Drag drag_ = Drag::None;
    int dragOffset_ = 0;
    bool suppressSel_ = false;
    bool ownCaret_ = false;              ///< we are setting the caret ourselves right now
    bool selDragging_ = false;           ///< mouse button down in the table
    bool dragMoved_ = false;
    bool dragPlain_ = false;             ///< started without Shift/Ctrl (a click opens the details)
    /**
     * @brief The current mouse press hit the sole selected row (cell), without Shift/Ctrl.
     *
     * Captured in WM_LBUTTONDOWN before selectAt() runs, because afterwards the clicked
     * row is always the sole selection and the information would be lost. If the button
     * is released without dragging, the click toggles the details: it closes them when
     * this is set, otherwise it opens them. Drag, Shift and Ctrl clicks never close.
     */
    bool clickOnSole_ = false;
    CellHit dragLast_{-1, lv::Column::Line};
    lv::Column caretCol_ = lv::Column::Line;
    bool cellMode_ = false;              ///< setting: select cells instead of rows
    bool copyHeader_ = false;            ///< setting: copy column headers too
    bool autoDetail_ = true;             ///< setting: a click on a row opens / closes the details
    /// #autoDetail_ while docked: undocking switches auto details off, docking brings this back (and it is what is saved).
    bool autoDetailDocked_ = true;
    RECT statusRc_{};
    Toolbar toolbar_;
    HWND settingsPage_ = nullptr;        ///< The settings page while it is open.
    HMENU themeMenu_ = nullptr;          ///< Theme submenu of the system menu (owned by it).
    WORD openAction_ = IDM_OPEN;         ///< Command last chosen from the menu of "Open"; saved as OpenAction.
    WORD closeAction_ = IDM_CLOSE;       ///< The same for "Close"; saved as CloseAction.
    bool toolbarLabels_ = true;          ///< setting: labels next to the icons
    TouchSetting touchSetting_ = TouchSetting::Auto;
    bool touchMode_ = false;             ///< Touch mode in effect: bigger toolbar and column headers, grips.
    /// Column width dragged with a finger at the header.
    struct ColumnDrag {
        int column = -1;
        int startX = 0, startWidth = 0;
    } colDrag_;
};

} // namespace lvw
