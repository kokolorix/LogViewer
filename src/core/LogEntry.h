#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace lv {

// Spalten der Log-Datei (Header: Zeit Prozess Thread LogLevel Duration(ms)
// Message Function LogSource Detail Callstack). Zuordnung erfolgt ueber den
// Header-Namen, die Reihenfolge in der Datei ist also egal.
//
// EfConnector-Logs (ein Eintrag = Abfrage + Antwort) belegen dieselben Felder:
// Function = Operation (SOAP) bzw. Ressource (REST), Message = Argumente bzw.
// Query, Detail = URL und HTTP-Header, Duration = Dauer in Sekunden. Dazu
// kommen die Felder ab Status, die bei TSV-Logs leer bleiben.
enum class Field : std::uint8_t {
    Time, Process, Thread, Level, Duration, Message, Function, LogSource, Detail, Callstack,
    Status,     // REST: "200 OK", SOAP: "Fault"
    Method,     // REST: GET/POST/...
    Url,
    Request,    // Nutzlast der Abfrage (SOAP-Envelope bzw. "GET pfad?query" + Body), unformatiert
    Response,   // Nutzlast der Antwort (SOAP-Envelope bzw. JSON), unformatiert
    Count
};
constexpr std::size_t kTsvFieldCount = static_cast<std::size_t>(Field::Status); // Felder aus TSV-Dateien
constexpr std::size_t kFieldCount = static_cast<std::size_t>(Field::Count);

enum class Level : std::uint8_t { Unknown, Trace, Debug, Info, Warning, Error, Fatal };
constexpr std::size_t kLevelCount = 7;

std::string_view levelName(Level l);

// Dateiformat einer Quelle (wird beim Lesen erkannt).
enum class LogFormat : std::uint8_t {
    Tsv,      // Tab-separiertes Debug-Log (ClipWatch & Co.)
    EfSoap,   // EfConnector-Log, SOAP-Variante
    EfRest,   // EfConnector-Log, REST-Variante
};
std::string_view formatName(LogFormat f);
constexpr bool isEfConnector(LogFormat f) { return f != LogFormat::Tsv; }
Level parseLevel(std::string_view s);

// Spalten mit Excel-artigem Wertefilter (wie FCOLS im HTML-Viewer).
enum class FilterColumn : std::uint8_t { Level, Process, Thread, Function, Source, Status, Method, Count };
constexpr std::size_t kFilterColumnCount = static_cast<std::size_t>(FilterColumn::Count);

struct LogEntry {
    // Alle Felder hintereinander in einem Puffer: eine Allokation pro Eintrag.
    std::string text;
    std::array<std::uint32_t, kFieldCount + 1> off{};

    // Kleingeschriebener Suchtext der sichtbaren Spalten (ohne Callstack),
    // entspricht r[12] im HTML-Viewer.
    std::string search;

    std::int64_t timeKey = -1;   // ms (Datum optional), -1 = nicht parsebar
    double duration = 0.0;
    bool hasDuration = false;
    Level level = Level::Unknown;
    std::uint16_t source = 0;    // Index in LogModel::sources()
    std::uint32_t line = 0;      // Datensatznummer in der Quelldatei (Header = 1)
    std::array<std::uint32_t, kFilterColumnCount> ids{}; // internierte Werte der Filterspalten

    std::string_view field(Field f) const {
        auto i = static_cast<std::size_t>(f);
        return {text.data() + off[i], off[i + 1] - off[i]};
    }
};

// "HH:MM:SS[.fff]" optional mit Datum davor ("YYYY-MM-DD", "DD.MM.YYYY", Trenner ' ' oder 'T').
// Ergebnis in ms; ohne Datum ms seit Mitternacht. -1 bei Fehler.
std::int64_t parseTimeKey(std::string_view s);

} // namespace lv
