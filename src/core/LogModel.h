#pragma once
// Datenmodell: Quellen (Dateien), Eintraege, internierte Filterwerte, Statistik.
//
// Threading: SourceReader::readNew() macht IO + Dekodierung + Parsing und
// beruehrt nur eigenen Zustand -> kann auf einem Worker-Thread laufen.
// LogModel::apply() haengt das Ergebnis an und gehoert auf den UI-Thread
// (bzw. unter denselben Lock wie die LogView).

#include "EfConnector.h"
#include "Encoding.h"
#include "LogEntry.h"
#include "TsvParser.h"

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace lv {

class StringPool {
public:
    std::uint32_t intern(std::string_view s);
    std::optional<std::uint32_t> find(std::string_view s) const;
    const std::string& value(std::uint32_t id) const { return values_[id]; }
    std::size_t size() const { return values_.size(); }
    void clear() { values_.clear(); map_.clear(); }

private:
    struct Hash {
        using is_transparent = void;
        std::size_t operator()(std::string_view s) const { return std::hash<std::string_view>{}(s); }
    };
    std::vector<std::string> values_;
    std::unordered_map<std::string, std::uint32_t, Hash, std::equal_to<>> map_;
};

// "ClipWatch.exe-Debug.log" -> "ClipWatch" (wie MakeFileTag im Skript).
std::string makeFileTag(const std::filesystem::path& p);

class SourceReader {
public:
    struct Batch {
        std::vector<LogEntry> entries;
        // Ersetzen bereits gelieferte Eintraege derselben Quelle mit gleicher Zeile
        // (EfConnector: vorlaeufig angezeigter Aufruf, dessen Antwort jetzt da ist).
        std::vector<LogEntry> updates;
        bool reset = false;   // Datei abgeschnitten/rotiert: alle bisherigen Eintraege dieser Quelle verwerfen
        std::string error;
        std::optional<Encoding> encoding; // erkanntes Encoding (sobald bekannt)
        std::optional<LogFormat> format;  // erkanntes Dateiformat (sobald bekannt)
        std::uint64_t bytesDone = 0;      // gelesene Bytes nach diesem Batch
        std::uint64_t bytesTotal = 0;     // Dateigroesse beim Lesen
        bool more() const { return bytesDone < bytesTotal; }
        // Etwas fuer Modell/Sicht dabei? Auch reine Updates zaehlen (Antwort zu einem
        // vorlaeufig angezeigten Aufruf, ohne neuen Eintrag).
        bool hasChanges() const { return !entries.empty() || !updates.empty() || reset; }
    };

    SourceReader(std::filesystem::path path, std::string tag, std::uint16_t index,
                 std::optional<Encoding> forced = {});

    // Liest das Naechste seit dem letzten Aufruf, hoechstens chunkSize() Bytes (Tailing).
    // Batch::more() == true: es liegt noch mehr an, sofort erneut aufrufen.
    // Thread-sicher bzgl. LogModel.
    Batch readNew();

    // Blockgroesse fuer readNew(): begrenzt Speicherspitzen und ermoeglicht Fortschritt.
    void setChunkSize(std::size_t bytes) { chunkSize_ = bytes ? bytes : 1; }
    std::size_t chunkSize() const { return chunkSize_; }

    // Fuer Tests / In-Memory-Quellen: rohe Bytes einspeisen.
    Batch feed(std::string_view bytes, bool final);

    const std::filesystem::path& path() const { return path_; }
    const std::string& tag() const { return tag_; }
    std::optional<Encoding> encoding() const;
    std::optional<LogFormat> format() const { return format_; }

private:
    void restart();
    void emitRecord(const std::vector<std::string>& fields, Batch& out);
    LogEntry makeEntry(const std::array<std::string_view, kFieldCount>& fields, std::uint32_t line) const;
    LogEntry makeEntry(const EfCall& call);
    void mapHeader(const std::vector<std::string>& fields);
    void checkColumnOrder(const std::vector<std::string>& fields);

    std::filesystem::path path_;
    std::string tag_;
    std::uint16_t index_;
    std::optional<Encoding> forced_;
    std::size_t chunkSize_ = 32u << 20;  // 32 MiB

    std::uint64_t offset_ = 0;           // gelesene Bytes der Datei
    std::string headSig_;                // erste Bytes, um Rotation zu erkennen
    std::string sniff_;                  // Bytes bis zur Encoding-Erkennung
    std::optional<Decoder> decoder_;
    std::string text_;                   // dekodierter, noch nicht geparster Rest (UTF-8)
    TsvParser parser_;
    std::optional<bool> xml_;            // EfConnector-XML statt TSV (entschieden am ersten Zeichen)
    std::optional<LogFormat> format_;
    EfParser efParser_;
    EfAssembler efCalls_;
    bool headerDone_ = false;
    std::array<int, kFieldCount> fieldCol_{}; // Field -> Dateispalte (oder -1)
    bool orderChecked_ = false;           // Duration/Message-Reihenfolge am Inhalt geprueft
    std::uint32_t nextLine_ = 1;
};

struct LevelCounts {
    std::array<std::size_t, kLevelCount> n{};
    std::size_t operator[](Level l) const { return n[static_cast<std::size_t>(l)]; }
};

class LogModel {
public:
    struct SourceInfo {
        std::filesystem::path path;
        std::string tag;
        int colorIndex = 0;
        std::optional<Encoding> encoding; // via apply() aus dem Reader-Thread uebernommen
        std::optional<LogFormat> format;  // dito; leer, solange noch nichts gelesen wurde
        std::string error;                // letzter Lesefehler, leer = ok
        std::uint64_t bytesDone = 0;      // Fortschritt laut letztem Batch
        std::uint64_t bytesTotal = 0;
    };

    struct Progress {
        std::uint64_t done = 0, total = 0;
        bool loading() const { return done < total; }
        double fraction() const { return total ? static_cast<double>(done) / static_cast<double>(total) : 1.0; }
    };
    // Summe ueber alle Quellen (nur aus den angewendeten Batches -> UI-Thread-sicher).
    Progress progress() const;

    // Registriert eine Datei (liest noch nichts). Liefert den Quellindex.
    std::uint16_t addFile(const std::filesystem::path& path, std::optional<Encoding> forced = {});

    struct ApplyResult {
        std::size_t firstNew = 0;     // Index des ersten neuen Eintrags
        std::size_t added = 0;
        bool invalidated = false;     // Eintraege wurden entfernt -> Views komplett neu aufbauen
        bool updated = false;         // Eintraege wurden in place ersetzt -> Views neu filtern/sortieren
    };

    // Synchron: alle Quellen pollen (bis jeweils alles gelesen ist) und Ergebnisse anwenden.
    ApplyResult poll();

    // Asynchron: Batch eines Workers anwenden (UI-Thread).
    ApplyResult apply(std::uint16_t source, SourceReader::Batch&& batch);

    SourceReader& reader(std::uint16_t i) { return *readers_[i]; }
    std::size_t sourceCount() const { return sources_.size(); }
    const SourceInfo& source(std::uint16_t i) const { return sources_[i]; }
    bool multiFile() const { return sources_.size() > 1; }
    // Format fuer Spalten/Details: das der ersten Quelle, deren Format bekannt ist (sonst TSV).
    LogFormat format() const;

    const std::vector<LogEntry>& entries() const { return entries_; }
    const LogEntry& entry(std::uint32_t i) const { return entries_[i]; }
    std::size_t size() const { return entries_.size(); }

    const StringPool& pool(FilterColumn c) const { return pools_[static_cast<std::size_t>(c)]; }
    std::string_view filterValue(const LogEntry& e, FilterColumn c) const {
        return pool(c).value(e.ids[static_cast<std::size_t>(c)]);
    }

    const LevelCounts& levelCounts() const { return counts_; }
    std::int64_t firstTime() const { return firstTime_; }
    std::int64_t lastTime() const { return lastTime_; }
    const std::string& firstTimeText() const { return firstTimeText_; }
    const std::string& lastTimeText() const { return lastTimeText_; }

private:
    void index(LogEntry& e);
    void unindex(const LogEntry& e);
    void recomputeStats();

    std::vector<SourceInfo> sources_;
    std::vector<std::unique_ptr<SourceReader>> readers_;
    std::vector<LogEntry> entries_;
    std::array<StringPool, kFilterColumnCount> pools_;
    LevelCounts counts_;
    std::int64_t firstTime_ = -1, lastTime_ = -1;
    std::string firstTimeText_, lastTimeText_;
};

} // namespace lv
