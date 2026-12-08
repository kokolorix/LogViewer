/**
 * @file LogModel.h
 * @brief Data model: sources (files), entries, interned filter values, statistics.
 *
 * Reading is split in two halves on purpose, so that large files load and
 * live logs tail without blocking the UI:
 *
 * - SourceReader::readNew() does the I/O, decoding and parsing and touches
 *   only its own state. It runs on the Watcher thread.
 * - LogModel::apply() appends the result. It belongs to the UI thread (or
 *   under the same lock as the LogView), because the views index into
 *   LogModel::entries().
 *
 * The hand-over is a SourceReader::Batch, moved through a window message.
 * No entry is shared between threads while it is being built.
 */

#pragma once

#include "EfConnector.h"
#include "Encoding.h"
#include "LogEntry.h"
#include "TextParser.h"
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

/**
 * @brief Interns strings: every distinct value gets a small, stable id.
 *
 * Used for the filter columns (FilterColumn). A log has hundreds of thousands
 * of entries but only a handful of levels, processes and threads, so the
 * value filter compares ids instead of strings, and the value list of the
 * filter popup is simply the pool. Ids are never removed (see
 * LogModel::unindex()), so they stay valid in filters and views.
 */
class StringPool {
public:
    /// @brief Id of @p s; adds the value if it is new.
    std::uint32_t intern(std::string_view s);
    /// @brief Id of @p s, or @c std::nullopt if the value never occurred.
    std::optional<std::uint32_t> find(std::string_view s) const;
    /// @brief The value of an id.
    const std::string& value(std::uint32_t id) const { return values_[id]; }
    /// @brief Number of distinct values.
    std::size_t size() const { return values_.size(); }
    /// @brief Forgets all values; invalidates every id.
    void clear() { values_.clear(); map_.clear(); }

private:
    /// Transparent hash, so find() with a string_view does not build a std::string.
    struct Hash {
        using is_transparent = void;
        std::size_t operator()(std::string_view s) const { return std::hash<std::string_view>{}(s); }
    };
    std::vector<std::string> values_;
    std::unordered_map<std::string, std::uint32_t, Hash, std::equal_to<>> map_;
};

/**
 * @brief Short name of a source for the source chips and the source filter.
 *
 * "ClipWatch.exe-Debug.log" becomes "ClipWatch" (as MakeFileTag in the
 * PowerShell script): the ".exe", "-Debug" and "-Release" parts are the same
 * for every log and only take up room in the table.
 */
std::string makeFileTag(const std::filesystem::path& p);

/**
 * @brief Reads one file incrementally: encoding, decoding, parsing, entries.
 *
 * Holds everything that is needed to continue where the previous call
 * stopped: the file offset, the decoder (with a half UTF-8 sequence that may
 * be pending), the undecoded rest of the text and the header mapping. That is
 * what makes tailing work: every poll reads only what has been appended.
 *
 * The format is decided at the first non-blank character: @c '<' means an
 * EfConnector XML log; @c '[' followed by a time stamp in brackets on the
 * first line a "[time] [LEVEL] message" text log (LogFormat::Text, see
 * parseTextLine()); anything else a tab-separated log. The file extension
 * is not reliable for these logs, the content is.
 * Among the tab-separated logs, the header tells BrServer and SQLite logs
 * apart (LogFormat::BrServer, LogFormat::Sqlite, see mapHeader()).
 */
class SourceReader {
public:
    /// @brief Result of one read, handed from the reader thread to LogModel::apply().
    struct Batch {
        std::vector<LogEntry> entries;   ///< New entries.
        /**
         * @brief Replace entries of this source that were already delivered with the same line.
         *
         * EfConnector: a call is shown provisionally as "No response" as soon
         * as its request is in the file; when the response arrives, the entry
         * is replaced instead of added a second time.
         */
        std::vector<LogEntry> updates;
        bool reset = false;   ///< File truncated or rotated: drop all previous entries of this source.
        std::string error;    ///< Read error, empty = ok.
        std::optional<Encoding> encoding; ///< Detected encoding (as soon as known).
        std::optional<LogFormat> format;  ///< Detected file format (as soon as known).
        std::uint64_t bytesDone = 0;      ///< Bytes read after this batch.
        std::uint64_t bytesTotal = 0;     ///< File size when reading.
        /// @brief More data is pending: call readNew() again right away.
        bool more() const { return bytesDone < bytesTotal; }
        /**
         * @brief Anything for model and view?
         *
         * Pure updates count too (the response to a provisionally shown call,
         * without a new entry).
         */
        bool hasChanges() const { return !entries.empty() || !updates.empty() || reset; }
    };

    /**
     * @param path   File to read.
     * @param tag    Display tag, see makeFileTag(); also part of the search text.
     * @param index  Index of the source in the LogModel, stored in LogEntry::source.
     * @param forced Encoding given by the user (command line @c -e); overrides detection.
     */
    SourceReader(std::filesystem::path path, std::string tag, std::uint16_t index,
                 std::optional<Encoding> forced = {});

    /**
     * @brief Reads what was appended since the last call, at most chunkSize() bytes.
     *
     * The file is opened anew on every call and with full sharing, so the
     * writing program is never blocked and the log can be rotated or deleted
     * while it is shown. Rotation is detected by a shrinking size or changed
     * first bytes; the batch then has Batch::reset set.
     *
     * If Batch::more() is @c true, more data is pending: call again right away.
     * Thread safe with respect to LogModel (touches only the reader).
     */
    Batch readNew();

    /**
     * @brief Block size for readNew().
     *
     * Limits the memory peak when opening a large file and lets the UI show
     * progress and the first entries while the rest is still loading.
     */
    void setChunkSize(std::size_t bytes) { chunkSize_ = bytes ? bytes : 1; }
    /// @brief Current block size, 32 MiB by default.
    std::size_t chunkSize() const { return chunkSize_; }

    /**
     * @brief Feeds raw bytes, as readNew() does with what it read.
     *
     * For tests and in-memory sources.
     * @param bytes Raw bytes of the file, in any encoding.
     * @param final @c true at the end of the data: a last record without line
     *              break is delivered too.
     */
    Batch feed(std::string_view bytes, bool final);

    const std::filesystem::path& path() const { return path_; }   ///< The file.
    const std::string& tag() const { return tag_; }                ///< The display tag.
    /// @brief The encoding in use, or @c std::nullopt before the first bytes.
    std::optional<Encoding> encoding() const;
    /// @brief The detected format, or @c std::nullopt before the first non-blank character.
    std::optional<LogFormat> format() const { return format_; }

private:
    void restart();
    void emitRecord(const std::vector<std::string>& fields, Batch& out);
    LogEntry makeEntry(const std::array<std::string_view, kFieldCount>& fields, std::uint32_t line) const;
    LogEntry makeEntry(const EfCall& call);
    void mapHeader(const std::vector<std::string>& fields);
    void checkColumnOrder(const std::vector<std::string>& fields);
    void foldExtras(const std::vector<std::string>& fields, std::array<std::string_view, kFieldCount>& v);
    void foldSqlite(std::array<std::string_view, kFieldCount>& v);
    std::size_t parseText(std::string_view text, bool final, Batch& out);
    LogEntry makeTextEntry() const;

    /// Syntax of the file, decided at the first non-blank character (see the class comment).
    enum class Syntax : std::uint8_t { Tsv, Xml, Text };

    std::filesystem::path path_;
    std::string tag_;
    std::uint16_t index_;
    std::optional<Encoding> forced_;
    std::size_t chunkSize_ = 32u << 20;  ///< 32 MiB.

    std::uint64_t offset_ = 0;           ///< Bytes of the file read so far.
    std::string headSig_;                ///< First bytes, to detect rotation.
    std::string sniff_;                  ///< Bytes collected until the encoding can be detected.
    std::optional<Decoder> decoder_;
    std::string text_;                   ///< Decoded, not yet parsed rest (UTF-8).
    TsvParser parser_;
    std::optional<Syntax> syntax_;       ///< Empty until the first non-blank character (and for Text its line) is read.
    std::optional<LogFormat> format_;
    EfParser efParser_;
    EfAssembler efCalls_;
    bool headerDone_ = false;
    std::array<int, kFieldCount> fieldCol_{}; ///< Field -> column in the file (or -1).
    std::array<int, 4> extraCol_{};       ///< Date, client IP, port, protocol -> column (or -1); see foldExtras().
    std::string timeBuf_;                 ///< "date time" of the current record, see foldExtras().
    std::string detailBuf_;               ///< "ip:port protocol" of the current record, see foldExtras().
    std::string processBuf_;              ///< SQLite: process id from the file name, see mapHeader().
    std::string messageBuf_;              ///< SQLite: statement with joined line breaks, see foldSqlite().
    std::string textTime_, textLevel_;    ///< Text log: fields of the last record, see parseText().
    std::string textMessage_;             ///< Text log: message of the last record with its continuation lines.
    std::uint32_t textLine_ = 0;          ///< Text log: line of the last record, 0 = none yet.
    bool orderChecked_ = false;           ///< Duration/Message order checked against the content.
    std::uint32_t nextLine_ = 1;
};

/// @brief Number of entries per level, for the level badges in the header band.
struct LevelCounts {
    std::array<std::size_t, kLevelCount> n{};
    /// @brief Count of one level.
    std::size_t operator[](Level l) const { return n[static_cast<std::size_t>(l)]; }
};

/**
 * @brief All entries of one log, from one or several files.
 *
 * Entries are only appended in file order; the order on screen belongs to
 * the LogView. That keeps apply() cheap while tailing and lets several views
 * (or a filter change) work on the same data without copying it.
 */
class LogModel {
public:
    /// @brief What the UI shows about a source (source chips, status bar).
    struct SourceInfo {
        std::filesystem::path path;
        std::string tag;
        int colorIndex = 0;               ///< One of five source colours, as in the HTML viewer.
        std::optional<Encoding> encoding; ///< Taken over from the reader thread via apply().
        std::optional<LogFormat> format;  ///< Ditto; empty as long as nothing has been read.
        std::string error;                ///< Last read error, empty = ok.
        std::uint64_t bytesDone = 0;      ///< Progress according to the last batch.
        std::uint64_t bytesTotal = 0;
    };

    /// @brief Loading progress over all sources.
    struct Progress {
        std::uint64_t done = 0, total = 0;
        /// @brief Still loading?
        bool loading() const { return done < total; }
        /// @brief Progress from 0 to 1.
        double fraction() const { return total ? static_cast<double>(done) / static_cast<double>(total) : 1.0; }
    };
    /**
     * @brief Sum over all sources.
     *
     * Computed only from the batches already applied, so it is safe on the
     * UI thread while the reader keeps going.
     */
    Progress progress() const;

    /**
     * @brief Registers a file; reads nothing yet.
     *
     * The tag is made unique ("a (2)"), because the source filter and the
     * source colour depend on it.
     * @return The source index.
     */
    std::uint16_t addFile(const std::filesystem::path& path, std::optional<Encoding> forced = {});

    /// @brief What apply() or poll() changed, so the views can update incrementally.
    struct ApplyResult {
        std::size_t firstNew = 0;     ///< Index of the first new entry.
        std::size_t added = 0;        ///< Number of new entries.
        bool invalidated = false;     ///< Entries were removed: rebuild views completely.
        bool updated = false;         ///< Entries were replaced in place: refilter/resort views.
    };

    /**
     * @brief Synchronous: polls all sources (each until everything is read) and applies the results.
     *
     * For lvdump and the tests; the UI uses the Watcher thread and apply().
     */
    ApplyResult poll();

    /// @brief Asynchronous: applies a batch from a worker (UI thread).
    ApplyResult apply(std::uint16_t source, SourceReader::Batch&& batch);

    SourceReader& reader(std::uint16_t i) { return *readers_[i]; }       ///< Reader of a source.
    std::size_t sourceCount() const { return sources_.size(); }          ///< Number of sources.
    const SourceInfo& source(std::uint16_t i) const { return sources_[i]; } ///< Info of a source.
    /// @brief Merged log? Then the table shows the source column and the source chips.
    bool multiFile() const { return sources_.size() > 1; }
    /**
     * @brief Format for columns and details.
     *
     * That of the first source whose format is known (TSV otherwise): a log
     * has one set of columns, mixing TSV and EfConnector files in one log is
     * not supported.
     */
    LogFormat format() const;

    const std::vector<LogEntry>& entries() const { return entries_; }            ///< All entries, in file order.
    const LogEntry& entry(std::uint32_t i) const { return entries_[i]; }       ///< One entry.
    std::size_t size() const { return entries_.size(); }                      ///< Number of entries.

    /// @brief Interned values of a filter column.
    const StringPool& pool(FilterColumn c) const { return pools_[static_cast<std::size_t>(c)]; }
    /// @brief The value of a filter column of @p e, as it is shown in the filter popup.
    std::string_view filterValue(const LogEntry& e, FilterColumn c) const {
        return pool(c).value(e.ids[static_cast<std::size_t>(c)]);
    }

    const LevelCounts& levelCounts() const { return counts_; } ///< Entries per level.
    std::int64_t firstTime() const { return firstTime_; }      ///< Smallest LogEntry::timeKey, -1 if none.
    std::int64_t lastTime() const { return lastTime_; }        ///< Largest LogEntry::timeKey, -1 if none.
    const std::string& firstTimeText() const { return firstTimeText_; } ///< Time text of firstTime(), as in the file.
    const std::string& lastTimeText() const { return lastTimeText_; }   ///< Time text of lastTime(), as in the file.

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
