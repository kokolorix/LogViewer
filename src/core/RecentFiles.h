#pragma once
// Zuletzt geoeffnete Logs (MRU). Ein Eintrag ist ein Log, wie es geoeffnet wurde:
// eine Datei oder mehrere zusammengefuehrte. Neueste zuerst, ohne Duplikate.
//
// Persistiert als Text (ein Eintrag pro Zeile, Dateien durch '|' getrennt, UTF-8);
// die Oberflaeche legt ihn z.B. in der Registry ab.

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace lv {

class RecentFiles {
public:
    using Entry = std::vector<std::filesystem::path>;

    explicit RecentFiles(std::size_t maxEntries = 15) : max_(maxEntries ? maxEntries : 1) {}

    // Log wurde geoeffnet: nach vorne holen bzw. neu einfuegen. Liste wird auf max gekuerzt.
    void touch(const Entry& files);
    bool remove(std::size_t index);
    // Eintraege entfernen, fuer die exists() bei keiner Datei true liefert. Liefert die Anzahl.
    std::size_t prune(const std::function<bool(const std::filesystem::path&)>& exists);
    void clear() { entries_.clear(); }

    const std::vector<Entry>& entries() const { return entries_; }
    std::size_t size() const { return entries_.size(); }
    bool empty() const { return entries_.empty(); }
    const Entry& operator[](std::size_t i) const { return entries_[i]; }
    std::size_t maxEntries() const { return max_; }

    std::string serialize() const;
    void deserialize(std::string_view text);   // ersetzt den Inhalt; Ungueltiges wird ignoriert

    // Anzeigetext: "a.log" bzw. "a.log + b.log" (UTF-8)
    static std::string label(const Entry& e);

private:
    std::size_t max_;
    std::vector<Entry> entries_;
};

// Gleiche Dateimenge (Reihenfolge egal)?
bool sameEntry(const RecentFiles::Entry& a, const RecentFiles::Entry& b);

} // namespace lv
