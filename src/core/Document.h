#pragma once
// Ein offenes Log (eine Datei oder mehrere zusammengefuehrte) mit eigenem Zustand:
// Modell, gefilterte/sortierte Sicht, Pause, Selektion und Scrollposition.
// Workspace verwaltet die offenen Logs der Seitenleiste und das aktive Log.
//
// UI-unabhaengig; die Oberflaeche leitet von LogDocument ab, um z.B. ihren
// Watcher-Thread anzuhaengen.

#include "LogView.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lv {

// Wo die Tabelle stand: Eintragsindizes statt Zeilen, damit die Position ein
// Neusortieren/Filtern und das Wechseln zwischen Logs uebersteht.
struct ViewAnchor {
    std::optional<std::uint32_t> selected, top;
    bool atTop = true, atBottom = false;
};

class LogDocument {
public:
    LogDocument(std::vector<std::filesystem::path> files, std::optional<Encoding> forced = {},
                FilterState filter = FilterState::defaults(), SortState sort = {});
    virtual ~LogDocument() = default;
    LogDocument(const LogDocument&) = delete;
    LogDocument& operator=(const LogDocument&) = delete;

    unsigned id() const { return id_; }
    const std::vector<std::filesystem::path>& files() const { return files_; }
    std::optional<Encoding> forcedEncoding() const { return forced_; }
    std::string title() const;      // "a.log" bzw. "a.log + b.log" (UTF-8)

    // Dateien hinzufuegen (Duplikate werden ignoriert). true, wenn sich etwas geaendert hat;
    // danach reset() aufrufen.
    bool addFiles(const std::vector<std::filesystem::path>& files);
    bool contains(const std::filesystem::path& file) const;

    // Modell und Sicht neu anlegen (Neu laden, Dateien hinzugefuegt). Filter und
    // Sortierung bleiben erhalten, Selektion/Position werden zurueckgesetzt.
    void reset();

    LogModel& model() { return *model_; }
    const LogModel& model() const { return *model_; }
    LogView& view() { return *view_; }
    const LogView& view() const { return *view_; }

    // Batch anwenden. Neue Eintraege landen erst mit flush() in der Sicht (Pause,
    // Drosselung beim Laden); bei invalidated wird die Sicht sofort neu aufgebaut und
    // der gemerkte Anker verworfen.
    LogModel::ApplyResult apply(std::uint16_t source, SourceReader::Batch&& batch);
    bool hasPending() const { return pendingFirst_.has_value() || dirty_; }
    std::size_t pendingCount() const { return pendingFirst_ ? model_->size() - *pendingFirst_ : 0; }
    void flush();

    // Filter setzen; false + Fehlertext bei ungueltiger Regex (wird auch in regexError() gemerkt).
    bool setFilter(FilterState f);
    const std::string& regexError() const { return regexError_; }

    bool paused = false;
    ViewAnchor anchor;              // gemerkte Position, solange das Log nicht aktiv ist

private:
    static unsigned nextId_;
    unsigned id_;
    std::vector<std::filesystem::path> files_;
    std::optional<Encoding> forced_;
    std::unique_ptr<LogModel> model_;
    std::unique_ptr<LogView> view_;
    std::optional<std::size_t> pendingFirst_;
    bool dirty_ = false;            // Eintraege ersetzt (ApplyResult::updated) -> beim flush() neu aufbauen
    std::string regexError_;
};

class Workspace {
public:
    LogDocument& add(std::unique_ptr<LogDocument> doc, bool activate = true);
    // Schliesst das Log; aktiv wird danach der Nachbar (wie bei Tabs). Liefert false, wenn unbekannt.
    bool close(unsigned id);

    std::size_t size() const { return docs_.size(); }
    bool empty() const { return docs_.empty(); }
    LogDocument& at(std::size_t i) { return *docs_[i]; }
    const LogDocument& at(std::size_t i) const { return *docs_[i]; }
    LogDocument* find(unsigned id);
    std::optional<std::size_t> indexOf(unsigned id) const;
    // Log, das genau aus dieser einen Datei besteht (erneutes Oeffnen -> dorthin wechseln)
    LogDocument* findSingleFile(const std::filesystem::path& file);

    LogDocument* active() { return activeIndex_ ? docs_[*activeIndex_].get() : nullptr; }
    const LogDocument* active() const { return activeIndex_ ? docs_[*activeIndex_].get() : nullptr; }
    bool activate(unsigned id);
    void activateNext(int delta);   // Strg+Tab / Strg+Umschalt+Tab, zyklisch

private:
    std::vector<std::unique_ptr<LogDocument>> docs_;
    std::optional<std::size_t> activeIndex_;
};

bool sameFile(const std::filesystem::path& a, const std::filesystem::path& b);

} // namespace lv
