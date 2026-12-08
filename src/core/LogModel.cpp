/**
 * @file LogModel.cpp
 * @brief SourceReader (incremental reading, header mapping) and LogModel.
 */

#include "LogModel.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <iterator>
#include <regex>

namespace lv {

// ---------------------------------------------------------------- LogEntry --

namespace {

/// Case-insensitive ASCII comparison, for level names and header names.

bool ieq(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) ==
                      std::tolower(static_cast<unsigned char>(y));
           });
}

/// Strips leading and trailing whitespace.
std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

/// Reads exactly @p n decimal digits at @p pos into @p v; @c false if one is missing.
bool digits(std::string_view s, std::size_t pos, std::size_t n, int& v) {
    if (pos + n > s.size()) return false;
    v = 0;
    for (std::size_t i = pos; i < pos + n; ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
        v = v * 10 + (s[i] - '0');
    }
    return true;
}

/**
 * @brief Days since 1970-01-01 of a calendar date (Howard Hinnant, days_from_civil).
 *
 * Branch-free and independent of time zones and the C runtime: the time key
 * only has to be monotonic, not a real time point.
 */
std::int64_t daysFromCivil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<std::int64_t>(era) * 146097 + doe - 719468;
}

} // namespace

std::string_view levelName(Level l) {
    switch (l) {
    case Level::Trace:   return "TRACE";
    case Level::Debug:   return "DEBUG";
    case Level::Info:    return "INFO";
    case Level::Warning: return "WARNING";
    case Level::Error:   return "ERROR";
    case Level::Fatal:   return "FATAL";
    default:             return "";
    }
}

Level parseLevel(std::string_view s) {
    s = trim(s);
    if (ieq(s, "TRACE") || ieq(s, "VERBOSE")) return Level::Trace;
    if (ieq(s, "DEBUG")) return Level::Debug;
    if (ieq(s, "INFO") || ieq(s, "INFORMATION")) return Level::Info;
    if (ieq(s, "WARNING") || ieq(s, "WARN")) return Level::Warning;
    if (ieq(s, "ERROR") || ieq(s, "ERR")) return Level::Error;
    if (ieq(s, "FATAL") || ieq(s, "CRITICAL")) return Level::Fatal;
    return Level::Unknown;
}

std::int64_t parseTimeKey(std::string_view s) {
    s = trim(s);
    std::int64_t days = 0;
    std::size_t p = 0;
    int y = 0, mo = 0, d = 0;
    if (s.size() >= 10 && s[4] == '-' && s[7] == '-' && digits(s, 0, 4, y) && digits(s, 5, 2, mo) &&
        digits(s, 8, 2, d)) {
        days = daysFromCivil(y, mo, d);
        p = 10;
    } else if (s.size() >= 10 && s[2] == '.' && s[5] == '.' && digits(s, 0, 2, d) &&
               digits(s, 3, 2, mo) && digits(s, 6, 4, y)) {
        days = daysFromCivil(y, mo, d);
        p = 10;
    }
    if (p) {
        if (p >= s.size() || (s[p] != ' ' && s[p] != 'T')) return -1;
        ++p;
    }
    int h = 0, m = 0, sec = 0;
    if (!digits(s, p, 2, h) || p + 2 >= s.size() || s[p + 2] != ':' || !digits(s, p + 3, 2, m) ||
        p + 5 >= s.size() || s[p + 5] != ':' || !digits(s, p + 6, 2, sec))
        return -1;
    p += 8;
    int ms = 0;
    if (p < s.size() && (s[p] == '.' || s[p] == ',')) {
        ++p;
        int scale = 100;
        while (p < s.size() && std::isdigit(static_cast<unsigned char>(s[p]))) {
            ms += (s[p] - '0') * scale;
            scale /= 10;
            ++p;
        }
    }
    return days * 86'400'000 + ((h * 60 + m) * 60 + sec) * 1000LL + ms;
}

// -------------------------------------------------------------- StringPool --

std::uint32_t StringPool::intern(std::string_view s) {
    if (auto it = map_.find(s); it != map_.end()) return it->second;
    auto id = static_cast<std::uint32_t>(values_.size());
    values_.emplace_back(s);
    map_.emplace(values_.back(), id);
    return id;
}

std::optional<std::uint32_t> StringPool::find(std::string_view s) const {
    if (auto it = map_.find(s); it != map_.end()) return it->second;
    return std::nullopt;
}

std::string makeFileTag(const std::filesystem::path& p) {
    auto u8 = p.stem().u8string(); // not string(): that is the ANSI code page on Windows
    std::string stem(u8.begin(), u8.end());
    static const std::regex rxExe(R"([._-]exe.*$)", std::regex::icase);
    static const std::regex rxDbg(R"([._-]Debug\d*$)", std::regex::icase);
    static const std::regex rxRel(R"([._-]Release\d*$)", std::regex::icase);
    std::string t = std::regex_replace(stem, rxExe, "");
    t = std::regex_replace(t, rxDbg, "");
    t = std::regex_replace(t, rxRel, "");
    return t.empty() ? stem : t;
}

// ------------------------------------------------------------ SourceReader --

namespace {

/// Bytes at the start of the file compared on every poll to detect rotation.
constexpr std::size_t kSigBytes = 64;
/// Sample size for encoding detection, as in Detect-FileEncoding.
constexpr std::size_t kSniffBytes = 100'000;

/**
 * @brief Header columns that have no LogEntry field of their own.
 *
 * The BrServer logs split what the other writers keep in one column (date and
 * time) or write columns no other writer has (the client connection). Rather
 * than widening every entry by fields that are empty for all other logs, the
 * reader folds them into the existing fields: the date becomes part of
 * Field::Time (so entries across midnight sort right), IP, port and protocol
 * become Field::Detail.
 */
enum class Extra : std::uint8_t { Date, ClientIp, ClientPort, Protocol, Count };

/**
 * @brief A known column header name (German and English spellings of the writers).
 *
 * @c brServer marks names only the BrServer writer uses; one of them in the
 * header is what identifies the format (LogFormat::BrServer), since its file
 * names and the first bytes look like any other TSV log.
 */
struct HeaderName {
    std::string_view name;
    std::optional<Field> field;   ///< Target field, or empty for an Extra column.
    Extra extra = Extra::Count;   ///< Extra column when #field is empty.
    bool brServer = false;
};
/// Header names mapped to fields; compared case-insensitively, first match wins.
constexpr HeaderName kHeaderNames[] = {
    {"zeit", Field::Time},          {"time", Field::Time},           {"timestamp", Field::Time},
    {"prozess", Field::Process},    {"process", Field::Process},     {"pid", Field::Process},
    {"prozessid", Field::Process},  {"processid", Field::Process},
    {"thread", Field::Thread},      {"tid", Field::Thread},          {"threadid", Field::Thread},
    {"loglevel", Field::Level},     {"level", Field::Level},         {"severity", Field::Level},
    {"duration(ms)", Field::Duration}, {"dauer(ms)", Field::Duration}, {"duration", Field::Duration},
    {"message", Field::Message},    {"meldung", Field::Message},     {"msg", Field::Message},
    {"function", Field::Function},  {"funktion", Field::Function},
    {"logsource", Field::LogSource}, {"quelle", Field::LogSource},   {"source", Field::LogSource},
    {"detail", Field::Detail},      {"details", Field::Detail},
    {"callstack", Field::Callstack}, {"stack", Field::Callstack},    {"stacktrace", Field::Callstack},
    {"datum", std::nullopt, Extra::Date}, {"date", std::nullopt, Extra::Date},
    // BrServer: the category is its filterable "what happened" column, which is
    // what Function is for the other logs; the application name is its source.
    {"kategorie", Field::Function, Extra::Count, true}, {"category", Field::Function, Extra::Count, true},
    {"appname", Field::LogSource, Extra::Count, true},
    {"ipadresse", std::nullopt, Extra::ClientIp, true}, {"ipaddress", std::nullopt, Extra::ClientIp, true},
    {"clientport", std::nullopt, Extra::ClientPort, true},
    {"protokoll", std::nullopt, Extra::Protocol, true}, {"protocol", std::nullopt, Extra::Protocol, true},
};

/// Empty or a number (also with a decimal comma): fits the Duration column.
bool durationLike(std::string_view s) {
    s = trim(s);
    if (s.empty()) return true;
    std::string tmp(s);
    std::replace(tmp.begin(), tmp.end(), ',', '.');
    double v = 0;
    auto [p, ec] = std::from_chars(tmp.data(), tmp.data() + tmp.size(), v);
    return ec == std::errc{} && p == tmp.data() + tmp.size();
}

/**
 * @brief Is this the header of the SQLite trace (LogFormat::Sqlite)?
 *
 * Exactly the columns Timestamp, Thread, Level, Duration, Message and
 * Callstack, in any order. Unlike BrServer, the trace has no column name of
 * its own: each one also occurs in other logs. Only the complete set,
 * without a process column, is specific enough; a writer that adds a column
 * falls back to the plain TSV view, which still shows everything.
 */
bool isSqliteHeader(const std::vector<std::string>& fields) {
    static constexpr std::string_view kNames[] = {"timestamp", "thread", "level", "duration", "message", "callstack"};
    constexpr std::size_t kCount = std::size(kNames);
    if (fields.size() != kCount) return false;
    std::array<bool, kCount> seen{};
    for (auto& f : fields) {
        std::size_t k = 0;
        while (k < kCount && !ieq(trim(f), kNames[k])) ++k;
        if (k == kCount || seen[k]) return false;
        seen[k] = true;
    }
    return true;
}

/**
 * @brief Process id from a file name like "SQLite-42260.log".
 *
 * The SQLite trace writes one file per process and puts the process id only
 * into the file name. Shown in the Process column, it tells the processes
 * apart when several of these files are merged.
 * @return The digits after the last '-' of the stem, or empty.
 */
std::string processFromFileName(const std::filesystem::path& p) {
    const std::string stem = p.stem().string();
    const auto dash = stem.rfind('-');
    if (dash == std::string::npos || dash + 1 == stem.size()) return {};
    for (std::size_t i = dash + 1; i < stem.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(stem[i]))) return {};
    return stem.substr(dash + 1);
}

/**
 * @brief Splits "Command(Dbx.SQL): SELECT ..." into operation and statement.
 *
 * Every message of the SQLite trace starts with what was done
 * ("Command(Dbx.SQL)", "DbNameVonTabelle", "OpenDatabase") followed by ": ".
 * As its own column the operation can be filtered like a function, and the
 * message column starts with the statement instead of the same prefix in
 * every row. The prefix must be a single word (no blanks, quotes, at most
 * 64 characters), so a statement that merely contains ": " is not split.
 * @return The operation, or empty if @p msg has no such prefix; @p msg is then unchanged.
 */
std::string_view splitOperation(std::string_view& msg) {
    constexpr std::size_t kMaxOp = 64;
    const auto colon = msg.substr(0, kMaxOp + 2).find(": ");
    if (colon == std::string_view::npos || colon == 0) return {};
    const std::string_view op = msg.substr(0, colon);
    if (!std::isalpha(static_cast<unsigned char>(op.front()))) return {};
    for (char c : op)
        if (std::isspace(static_cast<unsigned char>(c)) || c == '"' || c == '\'') return {};
    msg = trim(msg.substr(colon + 2));
    return op;
}

/// Entry of a header name, or @c nullptr for an unknown column.
const HeaderName* headerName(std::string_view s) {
    s = trim(s);
    for (auto& h : kHeaderNames)
        if (ieq(s, h.name)) return &h;
    return nullptr;
}

} // namespace

SourceReader::SourceReader(std::filesystem::path path, std::string tag, std::uint16_t index,
                           std::optional<Encoding> forced)
    : path_(std::move(path)), tag_(std::move(tag)), index_(index), forced_(forced) {
    restart();
}

std::optional<Encoding> SourceReader::encoding() const {
    if (decoder_) return decoder_->encoding();
    return std::nullopt;
}

void SourceReader::restart() {
    offset_ = 0;
    headSig_.clear();
    sniff_.clear();
    decoder_.reset();
    text_.clear();
    parser_ = TsvParser{};
    syntax_.reset();
    textLine_ = 0;
    format_.reset();
    efParser_ = EfParser{};
    efCalls_ = EfAssembler{};
    headerDone_ = false;
    orderChecked_ = false;
    for (std::size_t i = 0; i < kFieldCount; ++i) fieldCol_[i] = i < kTsvFieldCount ? static_cast<int>(i) : -1;
    extraCol_.fill(-1);
    nextLine_ = 1;
}

SourceReader::Batch SourceReader::readNew() {
    Batch out;
    // MSVC: std::ifstream opens with _SH_DENYNO, so the writer is not blocked.
    // The file is reopened on every poll, so rotating or deleting it stays possible.
    std::ifstream f(path_, std::ios::binary);
    if (!f) {
        out.error = "Datei kann nicht geoeffnet werden";
        out.encoding = encoding();
        return out;
    }
    // Take the size from the open handle: NTFS updates the directory entry
    // (file_size / GetFileAttributesEx) of a file that is open for writing only lazily.
    f.seekg(0, std::ios::end);
    const auto size = static_cast<std::uint64_t>(f.tellg());
    f.seekg(0);

    bool rotated = size < offset_;
    if (!rotated && !headSig_.empty()) {
        std::string sig(headSig_.size(), '\0');
        f.read(sig.data(), static_cast<std::streamsize>(sig.size()));
        rotated = f.gcount() != static_cast<std::streamsize>(sig.size()) || sig != headSig_;
        f.clear();
    }
    if (rotated) {
        restart();
        out.reset = true;
    }
    if (size == offset_) {
        out.encoding = encoding();
        out.bytesDone = out.bytesTotal = size;
        return out;
    }

    const auto toRead = std::min<std::uint64_t>(size - offset_, chunkSize_);
    std::string buf(static_cast<std::size_t>(toRead), '\0');
    f.seekg(static_cast<std::streamoff>(offset_));
    f.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    buf.resize(static_cast<std::size_t>(f.gcount()));
    if (headSig_.empty()) headSig_ = buf.substr(0, kSigBytes);
    offset_ += buf.size();

    Batch fed = feed(buf, false);
    fed.reset = out.reset;
    fed.bytesDone = offset_;
    fed.bytesTotal = std::max(size, offset_);
    return fed;
}

SourceReader::Batch SourceReader::feed(std::string_view bytes, bool final) {
    Batch out;
    std::string joined;
    if (!decoder_) {
        if (!sniff_.empty()) {
            joined = std::move(sniff_);
            joined.append(bytes);
            sniff_.clear();
            bytes = joined;
        }
        if (bytes.size() < 4 && !final) { // the BOM may still be incomplete
            sniff_.assign(bytes);
            return out;
        }
        Encoding detected = detectEncoding(bytes.substr(0, kSniffBytes));
        Encoding enc = forced_.value_or(detected);
        if (bomSize(detected) && (!forced_ || bomSize(*forced_))) bytes.remove_prefix(bomSize(detected));
        decoder_.emplace(enc);
    }

    decoder_->decode(bytes, text_);
    if (!syntax_) {
        // Decide the format at the first non-blank character: '<' = EfConnector XML,
        // '[' with a time stamp in brackets on the first line = text log, otherwise TSV
        auto p = text_.find_first_not_of(" \t\r\n");
        if (p != std::string::npos && text_[p] == '[') {
            // A '[' alone is not enough: wait for the first line (or enough of it)
            constexpr std::size_t kMaxProbe = 4096;
            const auto eol = text_.find_first_of("\r\n", p);
            if (eol != std::string::npos || final || text_.size() - p >= kMaxProbe) {
                const std::string_view first = std::string_view(text_).substr(p, eol == std::string::npos ? std::string::npos : eol - p);
                syntax_ = parseTextLine(first) ? Syntax::Text : Syntax::Tsv;
            }
        } else if (p != std::string::npos) {
            syntax_ = text_[p] == '<' ? Syntax::Xml : Syntax::Tsv;
        } else if (final) {
            syntax_ = Syntax::Tsv;
        }
        if (syntax_ == Syntax::Tsv) format_ = LogFormat::Tsv;
        if (syntax_ == Syntax::Text) format_ = LogFormat::Text;
    }
    std::size_t used = 0;
    if (syntax_ == Syntax::Xml) {
        auto emit = [&](EfCall&& c) { out.entries.push_back(makeEntry(c)); };
        auto update = [&](EfCall&& c) { out.updates.push_back(makeEntry(c)); };
        used = efParser_.parse(text_, [&](EfRecord&& r) { efCalls_.add(std::move(r), emit, update); });
        // Show requests without response right away (call in progress, program aborted)
        efCalls_.provisional(emit);
    } else if (syntax_ == Syntax::Text) {
        used = parseText(text_, final, out);
    } else if (syntax_) {
        used = parser_.parse(
            text_, [&](const std::vector<std::string>& f) { emitRecord(f, out); }, final);
    }
    text_.erase(0, used);
    out.encoding = encoding();
    out.format = format_;
    return out;
}

void SourceReader::mapHeader(const std::vector<std::string>& fields) {
    static_assert(std::tuple_size_v<decltype(extraCol_)> == static_cast<std::size_t>(Extra::Count));
    fieldCol_.fill(-1);
    extraCol_.fill(-1);
    bool brServer = false;
    for (std::size_t c = 0; c < fields.size(); ++c) {
        const HeaderName* h = headerName(fields[c]);
        if (!h) continue;
        brServer |= h->brServer;
        int& col = h->field ? fieldCol_[static_cast<std::size_t>(*h->field)]
                            : extraCol_[static_cast<std::size_t>(h->extra)];
        if (col < 0) col = static_cast<int>(c);
    }
    if (brServer) format_ = LogFormat::BrServer;
    else if (isSqliteHeader(fields)) {
        format_ = LogFormat::Sqlite;
        processBuf_ = processFromFileName(path_);
    }
}

/**
 * Some loggers write "Message<TAB>Duration(ms)" into the header but the data
 * in the order Duration, Message (e.g. infraDATA). Trusting the header would
 * put every message into the duration column, so the first unambiguous record
 * decides: text in the Duration column and an empty or numeric Message means
 * swap the columns; a number in Duration and text in Message means the header
 * is right. After that the mapping stays fixed for the whole file (until a
 * rotation), so a later odd record cannot flip it back and forth.
 */
void SourceReader::checkColumnOrder(const std::vector<std::string>& fields) {
    if (orderChecked_) return;
    int& cd = fieldCol_[static_cast<std::size_t>(Field::Duration)];
    int& cm = fieldCol_[static_cast<std::size_t>(Field::Message)];
    if (cd < 0 || cm < 0) { orderChecked_ = true; return; }
    auto at = [&](int c) {
        return static_cast<std::size_t>(c) < fields.size() ? std::string_view(fields[c]) : std::string_view{};
    };
    const std::string_view d = at(cd), m = at(cm);
    const bool dNum = durationLike(d), mNum = durationLike(m);
    if (!dNum && mNum) {
        std::swap(cd, cm);
        orderChecked_ = true;
    } else if (dNum && !mNum) {
        orderChecked_ = true;
    }
    // both empty/numeric or both text: still open, the next record decides
}

void SourceReader::emitRecord(const std::vector<std::string>& fields, Batch& out) {
    const std::uint32_t line = nextLine_++;
    if (!headerDone_) {
        headerDone_ = true;
        int known = 0;
        for (auto& f : fields) known += headerName(f) != nullptr;
        // Two known names: a single match could be a message that happens to read "Time".
        if (known >= 2) { mapHeader(fields); return; }
        // no header: default order (fieldCol_ from restart())
    }

    checkColumnOrder(fields);
    std::array<std::string_view, kFieldCount> v{};
    for (std::size_t i = 0; i < kFieldCount; ++i) {
        int c = fieldCol_[i];
        if (c >= 0 && static_cast<std::size_t>(c) < fields.size()) v[i] = fields[c];
    }
    foldExtras(fields, v);
    if (format_ == LogFormat::Sqlite) foldSqlite(v);
    out.entries.push_back(makeEntry(v, line));
}

/**
 * Folds the Extra columns into the fields (see Extra for why): "date time"
 * into Time, "ip:port protocol" into Detail unless the file has a Detail
 * column of its own. The composed texts live in members, so @p v may point
 * into them until makeEntry() has copied the fields.
 */
void SourceReader::foldExtras(const std::vector<std::string>& fields,
                              std::array<std::string_view, kFieldCount>& v) {
    auto extra = [&](Extra x) {
        const int c = extraCol_[static_cast<std::size_t>(x)];
        return c >= 0 && static_cast<std::size_t>(c) < fields.size() ? trim(fields[c]) : std::string_view{};
    };
    auto& time = v[static_cast<std::size_t>(Field::Time)];
    if (auto date = extra(Extra::Date); !date.empty()) {
        timeBuf_.assign(date);
        if (!time.empty()) { timeBuf_ += ' '; timeBuf_.append(time); }
        time = timeBuf_;
    }
    auto& detail = v[static_cast<std::size_t>(Field::Detail)];
    if (fieldCol_[static_cast<std::size_t>(Field::Detail)] < 0) {
        const auto ip = extra(Extra::ClientIp), port = extra(Extra::ClientPort), proto = extra(Extra::Protocol);
        detailBuf_.assign(ip);
        if (!port.empty()) { detailBuf_ += ':'; detailBuf_.append(port); }
        if (!proto.empty()) {
            if (!detailBuf_.empty()) detailBuf_ += ' ';
            detailBuf_.append(proto);
        }
        if (!detailBuf_.empty()) detail = detailBuf_;
    }
}

/**
 * SQLite trace: operation out of the message into Function (see
 * splitOperation()), the process id from the file name into Process.
 *
 * The statements contain CR CR LF where the SQL text had a line break: the
 * writer turns the LF of a CRLF into CRLF once more. Taken literally that is
 * two line breaks and the detail pane shows every UNION on a line of its own
 * between blank lines; a run of CRs before an LF is therefore read as one
 * line break. The joined statement lives in #messageBuf_ until makeEntry()
 * has copied it.
 */
void SourceReader::foldSqlite(std::array<std::string_view, kFieldCount>& v) {
    auto& process = v[static_cast<std::size_t>(Field::Process)];
    if (process.empty()) process = processBuf_;
    auto& msg = v[static_cast<std::size_t>(Field::Message)];
    auto& func = v[static_cast<std::size_t>(Field::Function)];
    if (func.empty()) func = splitOperation(msg);
    if (msg.find("\r\r") == std::string_view::npos) return;
    messageBuf_.clear();
    for (std::size_t i = 0; i < msg.size(); ++i) {
        if (msg[i] == '\r') {
            std::size_t j = i;
            while (j < msg.size() && msg[j] == '\r') ++j;
            if (j < msg.size() && msg[j] == '\n') { messageBuf_ += "\r\n"; i = j; continue; }
        }
        messageBuf_ += msg[i];
    }
    msg = messageBuf_;
}

/**
 * Text log (LogFormat::Text): one record per line, see parseTextLine().
 *
 * Only complete lines are consumed (a line the writer is still writing waits
 * for the next poll, as in the TsvParser). A line that is not a record line
 * continues the previous record: it is appended to its message with CRLF, so
 * the detail pane shows stack traces and multi-line texts as written. The
 * record has usually been delivered already when its continuation arrives
 * (tailing, chunk borders), so the extended entry goes out as an update with
 * the same line, which LogModel::apply() replaces in place; within the same
 * batch the entry is simply replaced. Text before the first record becomes an
 * entry of its own without time and level rather than being dropped.
 *
 * Entry::line is the physical line of the record in the file, blank lines
 * and continuation lines included, so it matches the line in an editor.
 */
std::size_t SourceReader::parseText(std::string_view text, bool final, Batch& out) {
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto nl = text.find('\n', pos);
        if (nl == std::string_view::npos && !final) break;
        const std::size_t end = nl == std::string_view::npos ? text.size() : nl;
        std::string_view line = text.substr(pos, end - pos);
        pos = nl == std::string_view::npos ? text.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        const std::uint32_t lineNo = nextLine_++;
        if (trim(line).empty()) continue;

        if (auto t = parseTextLine(line)) {
            textTime_.assign(t->time);
            textLevel_.assign(t->level);
            textMessage_.assign(t->message);
            textLine_ = lineNo;
            out.entries.push_back(makeTextEntry());
            continue;
        }
        if (!textLine_) {
            textTime_.clear();
            textLevel_.clear();
            textMessage_.assign(trim(line));
            textLine_ = lineNo;
            out.entries.push_back(makeTextEntry());
            continue;
        }
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.remove_suffix(1);
        textMessage_ += "\r\n";
        textMessage_.append(line);
        LogEntry e = makeTextEntry();
        if (!out.entries.empty() && out.entries.back().line == textLine_) out.entries.back() = std::move(e);
        else if (!out.updates.empty() && out.updates.back().line == textLine_) out.updates.back() = std::move(e);
        else out.updates.push_back(std::move(e));
    }
    return pos;
}

/// Entry of the last text record (#textTime_, #textLevel_, #textMessage_).
LogEntry SourceReader::makeTextEntry() const {
    std::array<std::string_view, kFieldCount> v{};
    v[static_cast<std::size_t>(Field::Time)] = textTime_;
    v[static_cast<std::size_t>(Field::Level)] = textLevel_;
    v[static_cast<std::size_t>(Field::Message)] = textMessage_;
    return makeEntry(v, textLine_);
}

LogEntry SourceReader::makeEntry(const EfCall& call) {
    if (!format_) format_ = efFormatOf(call);
    auto f = efFields(call);
    std::array<std::string_view, kFieldCount> v{};
    for (std::size_t i = 0; i < kFieldCount; ++i) v[i] = f[i];
    return makeEntry(v, call.line());
}

LogEntry SourceReader::makeEntry(const std::array<std::string_view, kFieldCount>& fields,
                                 std::uint32_t line) const {
    LogEntry e;
    std::size_t total = 0;
    for (auto f : fields) total += f.size();
    e.text.reserve(total);
    for (std::size_t i = 0; i < kFieldCount; ++i) {
        e.off[i] = static_cast<std::uint32_t>(e.text.size());
        e.text += fields[i];
    }
    e.off[kFieldCount] = static_cast<std::uint32_t>(e.text.size());

    e.source = index_;
    e.line = line;
    e.timeKey = parseTimeKey(e.field(Field::Time));
    e.level = parseLevel(e.field(Field::Level));

    std::string_view dur = trim(e.field(Field::Duration));
    if (!dur.empty()) {
        std::string tmp(dur);
        std::replace(tmp.begin(), tmp.end(), ',', '.');
        double v = 0;
        auto [p, ec] = std::from_chars(tmp.data(), tmp.data() + tmp.size(), v);
        if (ec == std::errc{}) { e.duration = v; e.hasDuration = true; }
    }

    // Search text as colOrder in the HTML viewer: line, time, level, process, thread,
    // duration, function, message, details, source, file tag (no callstack: its
    // module and file names would match almost every search); for EfConnector
    // logs also status, method, URL and both payloads. Tabs separate the fields,
    // so a search cannot match across two of them.
    std::string& s = e.search;
    s.reserve(total - e.field(Field::Callstack).size() + 32);
    s += std::to_string(line);
    for (Field f : {Field::Time, Field::Level, Field::Process, Field::Thread, Field::Duration,
                    Field::Function, Field::Message, Field::Detail, Field::LogSource}) {
        s += '\t';
        appendLowerUtf8(e.field(f), s);
    }
    s += '\t';
    appendLowerUtf8(tag_, s);
    for (Field f : {Field::Status, Field::Method, Field::Url, Field::Request, Field::Response}) {
        if (e.field(f).empty()) continue;
        s += '\t';
        appendLowerUtf8(e.field(f), s);
    }
    return e;
}

// ---------------------------------------------------------------- LogModel --

std::uint16_t LogModel::addFile(const std::filesystem::path& path, std::optional<Encoding> forced) {
    auto idx = static_cast<std::uint16_t>(sources_.size());
    std::string tag = makeFileTag(path);
    // Tags must be unique (the source filter and the colour depend on them).
    std::string unique = tag;
    for (int n = 2; pools_[static_cast<std::size_t>(FilterColumn::Source)].find(unique); ++n)
        unique = tag + " (" + std::to_string(n) + ")";
    pools_[static_cast<std::size_t>(FilterColumn::Source)].intern(unique);

    sources_.push_back({path, unique, static_cast<int>(idx % 5), forced, {}, {}});
    readers_.push_back(std::make_unique<SourceReader>(path, unique, idx, forced));
    return idx;
}

LogModel::ApplyResult LogModel::poll() {
    ApplyResult total;
    total.firstNew = entries_.size();
    for (std::uint16_t i = 0; i < readers_.size(); ++i) {
        for (;;) {
            auto batch = readers_[i]->readNew();
            const bool more = batch.more();
            auto r = apply(i, std::move(batch));
            if (r.invalidated) total.invalidated = true;
            if (r.updated) total.updated = true;
            if (!more) break;
        }
    }
    if (total.invalidated) total.firstNew = 0;
    total.added = entries_.size() - total.firstNew;
    return total;
}

LogModel::ApplyResult LogModel::apply(std::uint16_t src, SourceReader::Batch&& batch) {
    ApplyResult r;
    sources_[src].error = std::move(batch.error);
    sources_[src].bytesDone = batch.bytesDone;
    sources_[src].bytesTotal = batch.bytesTotal;
    if (batch.encoding) sources_[src].encoding = batch.encoding;
    if (batch.format) sources_[src].format = batch.format;
    if (batch.reset) {
        std::erase_if(entries_, [src](const LogEntry& e) { return e.source == src; });
        recomputeStats();
        r.invalidated = true;
    }
    r.firstNew = entries_.size();
    entries_.reserve(entries_.size() + batch.entries.size());
    for (auto& e : batch.entries) {
        index(e);
        entries_.push_back(std::move(e));
    }
    r.added = batch.entries.size();
    for (auto& u : batch.updates) {
        // provisional entries are at the end -> search from the back
        auto it = std::find_if(entries_.rbegin(), entries_.rend(),
                               [&](const LogEntry& e) { return e.source == src && e.line == u.line; });
        index(u);
        if (it == entries_.rend()) {
            entries_.push_back(std::move(u));
            ++r.added;
        } else {
            unindex(*it);
            *it = std::move(u);
            r.updated = true;
        }
    }
    return r;
}

LogFormat LogModel::format() const {
    for (const auto& s : sources_)
        if (s.format) return *s.format;
    return LogFormat::Tsv;
}

LogModel::Progress LogModel::progress() const {
    Progress p;
    for (const auto& s : sources_) {
        p.done += s.bytesDone;
        p.total += std::max(s.bytesTotal, s.bytesDone);
    }
    return p;
}

void LogModel::index(LogEntry& e) {
    auto& ids = e.ids;
    auto pool = [&](FilterColumn c) -> StringPool& { return pools_[static_cast<std::size_t>(c)]; };
    auto id = [](FilterColumn c) { return static_cast<std::size_t>(c); };

    // Level filter value normalised (upper case), so "Info" and "INFO" are one
    // filter value; unknown levels stay as written.
    std::string lv(trim(e.field(Field::Level)));
    for (auto& ch : lv) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    ids[id(FilterColumn::Level)] = pool(FilterColumn::Level).intern(lv);
    ids[id(FilterColumn::Process)] = pool(FilterColumn::Process).intern(e.field(Field::Process));
    ids[id(FilterColumn::Thread)] = pool(FilterColumn::Thread).intern(e.field(Field::Thread));
    ids[id(FilterColumn::Function)] = pool(FilterColumn::Function).intern(e.field(Field::Function));
    ids[id(FilterColumn::Source)] = e.source;
    ids[id(FilterColumn::Status)] = pool(FilterColumn::Status).intern(e.field(Field::Status));
    ids[id(FilterColumn::Method)] = pool(FilterColumn::Method).intern(e.field(Field::Method));

    ++counts_.n[static_cast<std::size_t>(e.level)];
    if (e.timeKey >= 0) {
        if (firstTime_ < 0 || e.timeKey < firstTime_) {
            firstTime_ = e.timeKey;
            firstTimeText_ = e.field(Field::Time);
        }
        if (e.timeKey > lastTime_) {
            lastTime_ = e.timeKey;
            lastTimeText_ = e.field(Field::Time);
        }
    }
}

void LogModel::unindex(const LogEntry& e) {
    // The time span stays (the replacement has the same time), pool entries stay
    // (ids must remain valid in filters).
    --counts_.n[static_cast<std::size_t>(e.level)];
}

void LogModel::recomputeStats() {
    counts_ = {};
    firstTime_ = lastTime_ = -1;
    firstTimeText_.clear();
    lastTimeText_.clear();
    std::vector<LogEntry> tmp;
    tmp.swap(entries_);
    entries_.reserve(tmp.size());
    for (auto& e : tmp) {
        index(e);
        entries_.push_back(std::move(e));
    }
}

} // namespace lv
