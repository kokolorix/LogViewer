/**
 * @file LogEntry.h
 * @brief One log record and the enumerations every other part of the core uses.
 *
 * A LogEntry is the unit of the whole program: the parsers produce them, the
 * LogModel stores them, the LogView sorts and filters indices into them and
 * the UI paints their fields. It is kept deliberately flat and cheap, because
 * large logs hold several hundred thousand of them (see LogEntry for the
 * memory layout).
 */

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

/// Everything of the platform independent core (library @c lvcore).
namespace lv {

/**
 * @brief The columns of a log entry.
 *
 * The first ten are the columns of the tab-separated debug log (header
 * @c "Zeit Prozess Thread LogLevel Duration(ms) Message Function LogSource
 * Detail Callstack"). They are mapped by the header name, not by position,
 * because writers differ in column order and in the header language (German
 * or English); see SourceReader.
 *
 * EfConnector logs (one entry = request + response) reuse the same fields, so
 * that table, filters, search and detail pane work without a second code
 * path: Function = operation (SOAP) or resource (REST), Message = arguments
 * or query, Detail = URL and HTTP headers, Duration = seconds. The fields from
 * Status on exist only for them and stay empty for TSV logs.
 */
enum class Field : std::uint8_t {
    Time, Process, Thread, Level, Duration, Message, Function, LogSource, Detail, Callstack,
    Status,     ///< REST: "200 OK", SOAP: "Fault".
    Method,     ///< REST: GET/POST/...
    Url,        ///< Endpoint of the call.
    Request,    ///< Request payload (SOAP envelope or "GET path?query" + body), unformatted.
    Response,   ///< Response payload (SOAP envelope or JSON), unformatted.
    Count       ///< Number of fields, not a field.
};
/// Fields a TSV file can fill: all before Field::Status.
constexpr std::size_t kTsvFieldCount = static_cast<std::size_t>(Field::Status);
/// Number of fields of an entry.
constexpr std::size_t kFieldCount = static_cast<std::size_t>(Field::Count);

/**
 * @brief Severity of an entry.
 *
 * Ordered by severity, so comparisons such as @c level>=Level::Warning work.
 * Unknown is for empty or unrecognised level texts, which must stay visible
 * instead of being dropped.
 */
enum class Level : std::uint8_t { Unknown, Trace, Debug, Info, Warning, Error, Fatal };
/// Number of values of Level, for arrays indexed by level.
constexpr std::size_t kLevelCount = 7;

/// @brief Display name of a level ("TRACE", "ERROR", ...; empty for Unknown).
std::string_view levelName(Level l);

/// @brief File format of a source, detected while reading (see SourceReader).
enum class LogFormat : std::uint8_t {
    Tsv,      ///< Tab-separated debug log (ClipWatch and the other tools).
    EfSoap,   ///< EfConnector log, SOAP flavour.
    EfRest,   ///< EfConnector log, REST flavour.
    /**
     * Tab-separated log of the BrServer application server. Same parser as
     * Tsv, but its own columns: Datum and Zeit separately, a category
     * instead of a function, the client connection (IP, port, protocol) and
     * the callstack after the message without a separating tab. The reader
     * maps all of that onto the TSV fields; the format only changes column
     * titles and which columns are shown.
     */
    BrServer,
    /**
     * Tab-separated SQL trace of the SQLite database layer (files
     * @c SQLite-<pid>.log). Same parser as Tsv; the reader splits the
     * operation off the message ("Command(Dbx.SQL): SELECT ..." becomes
     * operation and statement), takes the process id from the file name,
     * which is the only place it is written, and joins the CR CR LF line
     * breaks inside the statements into one. Detected by its header, see
     * SourceReader.
     */
    Sqlite,
    /**
     * Plain text log with one record per line, "[time] [LEVEL] message"
     * (e.g. the Update-REST-Server). Not tab-separated: its own line parser,
     * see parseTextLine(). Only time, level and message are filled; lines
     * without a leading time stamp continue the previous message. Detected
     * by its first line, see SourceReader.
     */
    Text,
};
/// @brief Display name of a format for the UI.
std::string_view formatName(LogFormat f);
/// @brief @c true for both EfConnector flavours, which share columns and detail pane.
constexpr bool isEfConnector(LogFormat f) { return f == LogFormat::EfSoap || f == LogFormat::EfRest; }
/**
 * @brief Parses a level text, case insensitive.
 *
 * Accepts the spellings the writers use (e.g. "WARN" and "WARNING"); anything
 * else is Level::Unknown.
 */
Level parseLevel(std::string_view s);

/**
 * @brief Columns with an Excel-like value filter (FCOLS in the HTML viewer).
 *
 * Only these columns are interned in a StringPool: few distinct values, many
 * repetitions. That makes the value list of the filter popup cheap, and the
 * filter itself a comparison of ids instead of strings.
 */
enum class FilterColumn : std::uint8_t { Level, Process, Thread, Function, Source, Status, Method, Count };
/// Number of filter columns.
constexpr std::size_t kFilterColumnCount = static_cast<std::size_t>(FilterColumn::Count);

/**
 * @brief One record of a log file.
 *
 * Memory layout is the main design point: all fields live one after the
 * other in #text and are addressed by the offsets in #off. Ten separate
 * @c std::string members would mean up to ten allocations per line; with one
 * buffer it is one (plus #search). For 200,000 entries that is the difference
 * between a noticeable pause and none.
 *
 * Values that sorting and filtering need over and over are precomputed once
 * when the entry is created: #timeKey, #duration, #level and the interned ids
 * of the filter columns.
 */
struct LogEntry {
    /// All fields one after the other: one allocation per entry.
    std::string text;
    /// Start of field @c i in #text is @c off[i], its end @c off[i+1].
    std::array<std::uint32_t, kFieldCount + 1> off{};

    /**
     * @brief Lower-case search text of the visible columns (without callstack).
     *
     * Built once so the full-text search does not lower-case every field on
     * every keystroke (r[12] in the HTML viewer).
     */
    std::string search;

    std::int64_t timeKey = -1;   ///< Milliseconds (date optional), -1 = not parsable; see parseTimeKey().
    double duration = 0.0;       ///< Duration as number for sorting and the status bar sum.
    bool hasDuration = false;    ///< Distinguishes "0" from "empty".
    Level level = Level::Unknown;///< Parsed Field::Level.
    std::uint16_t source = 0;    ///< Index into LogModel::source().
    /**
     * @brief Record number in its source file (header = 1).
     *
     * Per file rather than position after merging: it is what you need to
     * jump to the line in an editor, and it stays stable while tailing.
     * EfConnector entries carry the line of the request.
     */
    std::uint32_t line = 0;
    std::array<std::uint32_t, kFilterColumnCount> ids{}; ///< Interned values of the filter columns, see LogModel::pool().

    /// @brief View of one field inside #text.
    std::string_view field(Field f) const {
        auto i = static_cast<std::size_t>(f);
        return {text.data() + off[i], off[i + 1] - off[i]};
    }
};

/**
 * @brief Parses a time stamp into a sortable key.
 *
 * Accepts "HH:MM:SS[.fff]", optionally preceded by a date ("YYYY-MM-DD" or
 * "DD.MM.YYYY", separated by ' ' or 'T'). The debug logs usually write the
 * time only; then the key is milliseconds since midnight, which is enough to
 * merge several files of the same day (merges across midnight sort wrongly,
 * as in the PowerShell script).
 *
 * @return Milliseconds, or -1 if the text is not a time.
 */
std::int64_t parseTimeKey(std::string_view s);

} // namespace lv
