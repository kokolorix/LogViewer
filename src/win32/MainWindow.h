#pragma once
// Hauptfenster: Header-Band (Titel, Zeitspanne, Level-Badges), Toolbar (Suche,
// Regex, Quell-Chips, Zaehler, Live/Pause), Seitenleiste mit den offenen Logs und
// ihren Filtern, virtuelle Tabelle, Detail-Pane.
//
// Jedes offene Log (Doc) hat eigenes Modell, eigene Sicht, eigenen Watcher-Thread und
// merkt sich Filter, Sortierung, Selektion und Scrollposition. Die Tabelle zeigt immer
// das aktive Log; model_/view_ zeigen auf dessen Modell/Sicht.

#include "DetailPane.h"
#include "Sidebar.h"
#include "Theme.h"
#include "Toolbar.h"
#include "Util.h"
#include "Watcher.h"
#include "core/Document.h"
#include "core/Selection.h"

#include <shobjidl.h>

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

namespace lvw {

class MainWindow : public Window<MainWindow> {
public:
    MainWindow();
    ~MainWindow() override;

    // Je Eintrag ein Log; ein Eintrag mit mehreren Dateien wird zusammengefuehrt
    bool create(std::vector<std::vector<std::filesystem::path>> logs, std::optional<lv::Encoding> forced, int nCmdShow);
    bool preTranslate(MSG& m);   // Accelerators, Tastaturnavigation im Filter-Popup
    LRESULT handle(UINT m, WPARAM w, LPARAM l);

private:
    enum class ChipKind { Level, Regex, Source, Pause, Open, Sidebar, Update };
    struct Chip {
        RECT rc;
        ChipKind kind;
        int index;
    };
    using Snapshot = lv::ViewAnchor;
    enum class Keep { Anchor, Selection };
    enum class Open { Separate, Merge, AddToActive };
    enum class Drag { None, Detail, Sidebar };

    // Offenes Log mit Watcher-Thread
    struct Doc : lv::LogDocument {
        using LogDocument::LogDocument;
        ~Doc() override { watcher.reset(); } // Thread vor dem Modell beenden
        std::unique_ptr<Watcher> watcher;
        unsigned generation = 0;
        std::vector<char> sourceSeen;
        std::size_t sourcesSeen = 0;
        ULONGLONG lastFlush = 0, loadStart = 0;
        lv::Selection selection;   // Mehrfachselektion; die Schreibmarke ist die ListView-Selektion
    };
    struct CellHit {
        int row;
        lv::Column column;
    };

    // Daten
    Doc* doc() { return static_cast<Doc*>(ws_.active()); }
    const Doc* doc() const { return static_cast<const Doc*>(ws_.active()); }
    Doc* docByGeneration(unsigned gen);
    void openFiles(std::vector<std::filesystem::path> files, Open mode);
    void startWatcher(Doc& d);
    void reloadDoc(Doc& d);
    void closeDoc(unsigned id);
    void activateDoc(unsigned id);
    void showActiveDoc();                   // Tabelle, Kopf, Suchfeld auf das aktive Log umstellen
    void bindActive();                      // model_/view_ setzen
    void onBatch(BatchMsg* msg);
    void applyFilter(lv::FilterState f, std::optional<SidebarRef> select = std::nullopt);
    void applySort(lv::SortState s);
    void setPaused(bool p);
    void flushView(const Snapshot& snap);   // gesammelte neue Eintraege in die Tabelle uebernehmen
    bool loading() const;
    static bool loading(const Doc& d);
    void updateTaskbarProgress();
    void syncSearchBox();
    bool paused() const { return doc() && doc()->paused; }
    const std::string& regexError() const { return doc() ? doc()->regexError() : kNoError; }
    void toggleLevel(lv::Level l);
    bool levelExcluded(lv::Level l) const;

    // Tabelle
    void createList();
    void setupColumns();
    void updateHeaderMarkers();
    Snapshot snapshot() const;
    void restore(const Snapshot& s, Keep keep);
    std::optional<std::uint32_t> selectedEntry() const;   // Zeile mit der Schreibmarke
    void drawRow(const DRAWITEMSTRUCT& d);
    void drawCell(HDC dc, RECT cell, lv::Column col, const lv::LogEntry& e) const;
    void onListNotify(NMHDR* hdr, LRESULT& result);
    void contextMenu(POINT screenPt);
    void openFilterPopup(int listColumn);

    // Selektion (Maus und Tastatur selbst behandelt, siehe listProc)
    static LRESULT CALLBACK listProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR ref);
    LRESULT onListMessage(UINT m, WPARAM w, LPARAM l, bool& handled);
    lv::Selection* selection() { return doc() ? &doc()->selection : nullptr; }
    std::vector<lv::Column> displayColumns() const;           // sichtbare Spalten in Anzeigereihenfolge
    std::optional<CellHit> cellAt(POINT client, bool clamp) const;
    lv::ColumnMask rangeMask(lv::Column a, lv::Column b) const; // Spalten zwischen a und b (Zeilen: alle)
    int caretRow() const;
    void selectAt(int row, lv::Column col, bool shift, bool ctrl);  // Klick bzw. Pfeiltaste
    void dragTo(int row, lv::Column col);
    void setCaret(int row);
    void ensureColumnVisible(int row, lv::Column col);
    void onListKey(WPARAM key, bool& handled);
    void dragScroll();
    void selectAll();
    void setCellMode(bool on);
    void setCopyHeader(bool on);
    void selectionChanged();
    std::wstring statusText() const;
    void paintStatus(HDC dc);
    void syncToolbar();                  // Ein/Aus- und Aktiv-Zustand der Knoepfe
    void toolbarMenu(POINT screenPt);    // Rechtsklick: Beschriftungen ein/aus

    // Seitenleiste
    void setSidebarVisible(bool v);
    void onSidebarNotify(NMHDR* hdr, LRESULT& result);
    void sidebarMenu(POINT screenPt, bool fromKeyboard);
    void onSidebarToggle(const SidebarRef& ref);
    void deleteSidebarNode(const SidebarRef& ref);
    void copyFilter(const SidebarRef& ref);
    void pasteFilter(std::optional<SidebarRef> ref, std::optional<lv::Combine> op);
    std::optional<lv::FilterNode> clipboardFilter(bool explain);
    // Filter eines Logs bearbeiten; edit liefert false, wenn sich nichts geaendert hat
    template <class F> void editFilter(const SidebarRef& ref, F edit, std::optional<SidebarRef> select = std::nullopt);
    void paintSidebarCaption(HDC dc);

    // Verlauf (zuletzt geoeffnete Logs), HKCU\Software\LogViewer\RecentFiles
    void loadRecent();
    void saveRecent();
    void refreshRecent();      // fehlende Dateien ermitteln, Seitenleiste informieren
    void recentChanged();      // speichern + Seitenleiste neu aufbauen
    void openRecent(std::size_t index, Open mode);
    void removeMissingRecent();
    void clearRecent();
    void openMenu(POINT screenPt);

    // Detail
    void openDetail();
    void closeDetail();

    // Layout / Zeichnen
    int s(int v) const { return MulDiv(v, static_cast<int>(dpi_), 96); }
    // Tabelle und Detail-Inhalt: zusaetzlich mit dem Zoom skaliert
    UINT zoomDpi() const { return static_cast<UINT>(MulDiv(static_cast<int>(dpi_), zoom_, 100)); }
    int zs(int v) const { return MulDiv(v, static_cast<int>(dpi_) * zoom_, 96 * 100); }
    int unzs(int px) const { return MulDiv(px, 96 * 100, static_cast<int>(dpi_) * zoom_); }
    void remeasureRows();   // Zeilenhoehe neu abfragen lassen (WM_MEASUREITEM)
    void setZoom(int percent);
    void zoomStep(int steps);
    void layout();
    void layoutChips(HDC dc);
    std::wstring chipSignature() const;   // Texte, deren Breite die Chip-Anordnung bestimmt
    void refreshChips();                  // neu anordnen, falls sich die Signatur geaendert hat
    void paintTop(HDC dc, const RECT& client);
    void onDpiChanged(UINT dpi, const RECT* suggested);
    int chipAt(POINT p) const;
    void onChip(const Chip& c);
    void updateTitle();
    void showAbout();       // About-Dialog (Systemmenue, F1), von dort ggf. der Update-Dialog
    void onUpdaterChanged();                          // Update-Chip, Systemmenue
    std::vector<std::wstring> restartArguments() const; // offene Logs fuer den Neustart nach einem Update

    // Aktionen
    void copySelection(bool invertHeader = false, bool table = false);   // Ctrl+C bzw. Ctrl+Shift+C
    void openFileDialog(Open mode = Open::Separate);
    void openLocation(const std::string& file, int line);
    void openSourceOf(std::uint32_t entry);
    void loadSettings();
    void saveSettings();

    // Daten
    std::optional<lv::Encoding> forced_;
    lv::Workspace ws_;
    lv::LogModel* model_ = nullptr;   // des aktiven Logs
    lv::LogView* view_ = nullptr;
    unsigned generation_ = 0;
    ITaskbarList3* taskbar_ = nullptr;
    UINT msgTaskbarCreated_ = 0;
    static const std::string kNoError;

    // UI
    UINT dpi_ = 96;
    theme::Fonts fonts_;
    theme::Fonts zoomFonts_;   // Tabelle, Detail-Inhalt (dpi_ * zoom_)
    int zoom_ = 100;           // Prozent, HKCU\Software\LogViewer\Zoom
    int wheelZoom_ = 0;        // angesammeltes Ctrl+Mausrad-Delta
    RECT zoomRc_{};            // Zoomanzeige in der Statuszeile
    HWND list_ = nullptr;
    HWND search_ = nullptr;
    HWND popup_ = nullptr;
    HWND lastFocus_ = nullptr;
    Sidebar sidebar_;
    bool sidebarVisible_ = true;
    int sidebarWidth96_ = 260;
    bool suppressSearch_ = false;
    std::optional<SidebarRef> pendingToggle_;      // Checkbox geklickt, wird per Nachricht ausgewertet
    std::optional<SidebarRef> pendingDelete_;
    std::optional<std::size_t> pendingRecent_;
    lv::RecentFiles recent_;
    std::vector<char> recentMissing_;
    DetailPane detail_;
    bool detailOpen_ = false;
    bool detailMax_ = false;                      // Detailbereich ueber die ganze Breite
    std::optional<std::uint32_t> clickToggle_;    // Zeile, deren Details der letzte Klick geoeffnet hat
    int detailWidth96_ = 620;
    HACCEL accel_ = nullptr;
    std::vector<lv::Column> listColumns_;                  // ListView-Spalte -> Column
    lv::LogFormat listFormat_ = lv::LogFormat::Tsv;        // Format, fuer das die Spalten angelegt sind
    std::array<int, lv::kColumnCount> colWidth96_{};       // Breiten bei 96 DPI (TSV-Logs)
    std::array<int, lv::kColumnCount> efColWidth96_{};     // dito fuer EfConnector-Logs (eigene Spalten)
    std::array<int, lv::kColumnCount>& widths96() {
        return lv::isEfConnector(listFormat_) ? efColWidth96_ : colWidth96_;
    }
    std::vector<Chip> chips_;
    std::wstring chipsSig_;               // chipSignature() beim letzten layoutChips()
    RECT headerRc_{}, toolbarRc_{}, splitRc_{}, countRc_{}, totalRc_{}, sideCapRc_{}, sideSplitRc_{};
    int hotChip_ = -1;
    Drag drag_ = Drag::None;
    int dragOffset_ = 0;
    bool suppressSel_ = false;
    bool ownCaret_ = false;              // Schreibmarke wird gerade von uns gesetzt
    bool selDragging_ = false;           // Maustaste gedrueckt in der Tabelle
    bool dragMoved_ = false;
    bool dragPlain_ = false;             // ohne Umschalt/Strg begonnen (Klick oeffnet Details)
    CellHit dragLast_{-1, lv::Column::Line};
    lv::Column caretCol_ = lv::Column::Line;
    lv::Column clickToggleCol_ = lv::Column::Line;
    bool cellMode_ = false;              // Einstellung: Zellen statt Zeilen selektieren
    bool copyHeader_ = false;            // Einstellung: Spaltenkoepfe mitkopieren
    RECT statusRc_{};
    Toolbar toolbar_;
    bool toolbarLabels_ = true;          // Einstellung: Beschriftung neben den Symbolen
};

} // namespace lvw
