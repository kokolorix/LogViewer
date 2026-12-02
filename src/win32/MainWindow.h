#pragma once
// Hauptfenster: Header-Band (Titel, Zeitspanne, Level-Badges), Toolbar (Suche,
// Regex, Quell-Chips, Zaehler, Live/Pause), virtuelle Tabelle, Detail-Pane.

#include "DetailPane.h"
#include "Theme.h"
#include "Util.h"
#include "Watcher.h"
#include "core/LogView.h"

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

    bool create(std::vector<std::filesystem::path> files, std::optional<lv::Encoding> forced, int nCmdShow);
    bool preTranslate(MSG& m);   // Accelerators, Tastaturnavigation im Filter-Popup
    LRESULT handle(UINT m, WPARAM w, LPARAM l);

private:
    enum class ChipKind { Level, Regex, Source, Pause, Open };
    struct Chip {
        RECT rc;
        ChipKind kind;
        int index;
    };
    struct Snapshot {
        std::optional<std::uint32_t> selected, top;
        bool atTop = false, atBottom = false;
    };
    enum class Keep { Anchor, Selection };

    // Daten
    void loadFiles(std::vector<std::filesystem::path> files, bool append);
    void onBatch(BatchMsg* msg);
    void applyFilter(lv::FilterState f);
    void applySort(lv::SortState s);
    void setPaused(bool p);
    void flushView(const Snapshot& snap);   // gesammelte neue Eintraege in die Tabelle uebernehmen
    bool loading() const;
    void updateTaskbarProgress();
    void toggleLevel(lv::Level l);
    bool levelExcluded(lv::Level l) const;

    // Tabelle
    void createList();
    void setupColumns();
    void updateHeaderMarkers();
    Snapshot snapshot() const;
    void restore(const Snapshot& s, Keep keep);
    std::optional<std::uint32_t> selectedEntry() const;
    void selectRow(int row);
    void drawRow(const DRAWITEMSTRUCT& d);
    void drawCell(HDC dc, RECT cell, lv::Column col, const lv::LogEntry& e) const;
    void onListNotify(NMHDR* hdr, LRESULT& result);
    void contextMenu(POINT screenPt);
    void openFilterPopup(int listColumn);

    // Detail
    void openDetail();
    void closeDetail();

    // Layout / Zeichnen
    int s(int v) const { return MulDiv(v, static_cast<int>(dpi_), 96); }
    void layout();
    void layoutChips(HDC dc);
    void paintTop(HDC dc, const RECT& client);
    void onDpiChanged(UINT dpi, const RECT* suggested);
    int chipAt(POINT p) const;
    void onChip(const Chip& c);
    void updateTitle();
    void showAbout();       // Version, Branch, Commit und Link-Zeit (Systemmenue, F1)

    // Aktionen
    void copySelection();
    void openFileDialog();
    void openLocation(const std::string& file, int line);
    void openSourceOf(std::uint32_t entry);
    void loadSettings();
    void saveSettings();

    // Daten
    std::vector<std::filesystem::path> files_;
    std::optional<lv::Encoding> forced_;
    std::unique_ptr<lv::LogModel> model_;
    std::unique_ptr<lv::LogView> view_;
    std::unique_ptr<Watcher> watcher_;
    unsigned generation_ = 0;
    std::size_t sourcesSeen_ = 0;
    std::vector<char> sourceSeen_;
    bool paused_ = false;
    std::optional<std::size_t> pendingFirst_;   // erster Eintrag, der noch nicht in der View ist
    ULONGLONG lastFlush_ = 0;                    // Drosselung der Tabellen-Updates beim Laden
    ULONGLONG loadStart_ = 0;
    ITaskbarList3* taskbar_ = nullptr;
    UINT msgTaskbarCreated_ = 0;
    std::string regexError_;

    // UI
    UINT dpi_ = 96;
    theme::Fonts fonts_;
    HWND list_ = nullptr;
    HWND search_ = nullptr;
    HWND popup_ = nullptr;
    HWND lastFocus_ = nullptr;
    DetailPane detail_;
    bool detailOpen_ = false;
    bool detailMax_ = false;                      // Detailbereich ueber die ganze Breite
    std::optional<std::uint32_t> clickToggle_;    // Zeile, deren Details der letzte Klick geoeffnet hat
    int detailWidth96_ = 620;
    HACCEL accel_ = nullptr;
    std::vector<lv::Column> listColumns_;                  // ListView-Spalte -> Column
    std::array<int, lv::kColumnCount> colWidth96_{};       // Breiten bei 96 DPI
    std::vector<Chip> chips_;
    RECT headerRc_{}, toolbarRc_{}, splitRc_{}, countRc_{}, totalRc_{};
    int hotChip_ = -1;
    bool dragSplit_ = false;
    int dragOffset_ = 0;
    bool suppressSel_ = false;
};

} // namespace lvw
