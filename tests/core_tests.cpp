// Minimal tests without a framework (can later be ported 1:1 to GoogleTest/Catch2).
#include "../src/core/Callstack.h"
#include "../src/core/Document.h"
#include "../src/core/EditorCommand.h"
#include "../src/core/EfConnector.h"
#include "../src/core/GitHubRelease.h"
#include "../src/core/Filter.h"
#include "../src/core/Json.h"
#include "../src/core/RecentFiles.h"
#include "../src/core/LogNames.h"
#include "../src/core/LogView.h"
#include "../src/core/Selection.h"
#include "../src/core/TextParser.h"
#include "../src/core/TextSearch.h"
#include "../src/core/Unzip.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace lv;
namespace fs = std::filesystem;

static int g_fail = 0, g_ok = 0;
#define CHECK(cond)                                                                       \
    do {                                                                                  \
        if (cond) ++g_ok;                                                                 \
        else { ++g_fail; std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK(" #cond ")\n"; } \
    } while (0)
#define CHECK_EQ(a, b)                                                                    \
    do {                                                                                  \
        auto _a = (a); auto _b = (b);                                                     \
        if (_a == _b) ++g_ok;                                                             \
        else { ++g_fail; std::cerr << __FILE__ << ":" << __LINE__ << ": " #a " == " #b    \
                                   << "  [" << _a << "] vs [" << _b << "]\n"; }           \
    } while (0)

static fs::path g_data;

static std::string readAll(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void writeAll(const fs::path& p, std::string_view s, bool append = false) {
    std::ofstream f(p, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
    f.write(s.data(), static_cast<std::streamsize>(s.size()));
}

static std::string toUtf16LE(std::string_view utf8, bool bom) {
    // BMP only, enough for tests
    std::string out;
    if (bom) out += "\xFF\xFE";
    for (std::size_t i = 0; i < utf8.size();) {
        auto b = static_cast<unsigned char>(utf8[i]);
        char32_t cp;
        if (b < 0x80) { cp = b; i += 1; }
        else if ((b & 0xE0) == 0xC0) { cp = ((b & 0x1F) << 6) | (utf8[i + 1] & 0x3F); i += 2; }
        else { cp = ((b & 0x0F) << 12) | ((utf8[i + 1] & 0x3F) << 6) | (utf8[i + 2] & 0x3F); i += 3; }
        out += static_cast<char>(cp & 0xFF);
        out += static_cast<char>(cp >> 8);
    }
    return out;
}

static std::vector<LogEntry> feedAll(std::string_view bytes, std::size_t chunk,
                                     std::optional<Encoding> forced = {}) {
    SourceReader r("mem.log", "mem", 0, forced);
    std::vector<LogEntry> all;
    for (std::size_t i = 0; i < bytes.size(); i += chunk) {
        auto b = r.feed(bytes.substr(i, chunk), false);
        for (auto& e : b.entries) all.push_back(std::move(e));
    }
    auto b = r.feed({}, true);
    for (auto& e : b.entries) all.push_back(std::move(e));
    return all;
}

// ------------------------------------------------------------------------------

static void testSampleParse() {
    LogModel m;
    m.addFile(g_data / "ClipWatch.exe-Debug.log");
    auto r = m.poll();
    CHECK_EQ(r.added, std::size_t(14));
    CHECK_EQ(m.size(), std::size_t(14));
    CHECK(*m.reader(0).encoding() == Encoding::Ascii);
    CHECK_EQ(m.source(0).tag, std::string("ClipWatch"));
    CHECK(m.format() == LogFormat::Tsv && m.source(0).format == LogFormat::Tsv);

    const auto& e = m.entry(0);
    CHECK_EQ(e.line, 2u);
    CHECK_EQ(e.field(Field::Time), std::string_view("18:49:29.104"));
    CHECK_EQ(e.field(Field::Process), std::string_view("12844 (ClipWatch)"));
    CHECK_EQ(e.field(Field::Thread), std::string_view("19972 (MainThread)"));
    CHECK(e.level == Level::Info);
    CHECK_EQ(e.field(Field::Message), std::string_view("ClipWatch started"));
    CHECK_EQ(e.field(Field::Function), std::string_view("wWinMain"));
    CHECK_EQ(e.field(Field::LogSource), std::string_view("D:\\Projects\\ClipWatch\\ClipWatch.cpp(122)"));
    CHECK_EQ(e.field(Field::Detail), std::string_view("1.0.0.188"));
    CHECK(!e.hasDuration);
    CHECK_EQ(e.timeKey, std::int64_t(((18 * 60 + 49) * 60 + 29) * 1000LL + 104));

    const auto& d = m.entry(1);
    CHECK(d.hasDuration);
    CHECK_EQ(d.duration, 0.0);
    CHECK_EQ(m.entry(13).duration, 47.0);

    CHECK_EQ(m.levelCounts()[Level::Info], std::size_t(7));
    CHECK_EQ(m.levelCounts()[Level::Debug], std::size_t(7));
    CHECK_EQ(m.firstTimeText(), std::string("18:49:29.104"));
    CHECK_EQ(m.lastTimeText(), std::string("18:50:47.282"));
    CHECK_EQ(m.pool(FilterColumn::Thread).size(), std::size_t(1));

    // Callstack with a bare CR as frame separator
    auto frames = parseCallstack(e.field(Field::Callstack));
    CHECK_EQ(frames.size(), std::size_t(3));
    CHECK_EQ(frames[0].number, std::string("1"));
    CHECK_EQ(frames[0].module, std::string("ClipWatch"));
    CHECK_EQ(frames[0].function, std::string("__scrt_common_main_seh"));
    CHECK_EQ(frames[0].file, std::string("F:\\1\\s\\src\\vctools\\crt\\vcstartup\\src\\startup\\exe_common.inl"));
    CHECK_EQ(frames[0].line, 288);
    CHECK_EQ(frames[2].module, std::string("ntdll"));
    CHECK_EQ(frames[2].function, std::string("RtlUserThreadStart"));
    CHECK(frames[2].location.empty());

    auto f2 = parseCallstack(m.entry(9).field(Field::Callstack)); // `anonymous namespace'::WindowProc
    CHECK_EQ(f2[0].function, std::string("`anonymous namespace'::WindowProc"));
    CHECK_EQ(f2[0].line, 1176);

    // Same frames when everything is on one line (fCS fallback)
    auto oneLine = parseCallstack("1  # A.exe  f  x.cpp(1) 2  # B.dll  g");
    CHECK_EQ(oneLine.size(), std::size_t(2));
    CHECK_EQ(oneLine[1].module, std::string("B.dll"));
}

// infraDATA writes "Message<TAB>Duration(ms)" into the header, but the data as
// Duration, Message. The columns must be recognised by content and swapped.
static void testSwappedDurationMessage() {
    LogModel m;
    m.addFile(g_data / "infraDATA.exe-Debug.log");
    m.poll();
    CHECK_EQ(m.size(), std::size_t(34));
    CHECK(*m.reader(0).encoding() == Encoding::Cp1252);
    CHECK_EQ(m.source(0).tag, std::string("infraDATA"));

    const auto& e = m.entry(0);
    CHECK_EQ(e.field(Field::Time), std::string_view("21:23:55.455"));
    CHECK(e.level == Level::Debug);
    CHECK_EQ(e.field(Field::Duration), std::string_view(""));
    CHECK_EQ(e.field(Field::Message), std::string_view("Default-Constructor"));
    CHECK_EQ(e.field(Field::Function), std::string_view("TManager"));
    CHECK_EQ(e.field(Field::LogSource), std::string_view("D:\\Dev\\EnvSprint\\Prod12\\Basis\\BrKomp\\BrThread.cpp(1018)"));
    CHECK(!e.hasDuration);

    // the only entry with a duration
    std::size_t withDuration = 0;
    for (std::uint32_t i = 0; i < m.size(); ++i) {
        const auto& x = m.entry(i);
        if (!x.hasDuration) continue;
        ++withDuration;
        CHECK_EQ(x.duration, 2.0);
        CHECK_EQ(x.field(Field::Message), std::string_view("Lade TabellenAenderungszaehler vom Server "));
        CHECK_EQ(x.field(Field::Function), std::string_view("LadeAlleServerTabellenAenderungszaehler"));
    }
    CHECK_EQ(withDuration, std::size_t(1));
    CHECK_EQ(m.entry(33).field(Field::Message), std::string_view("TBrFormularObjekt: 096A2B10, ID: -2518"));
    CHECK(m.entry(33).field(Field::Detail).substr(0, 18) == "TBrFormularObjekt:");

    // A correct header (ClipWatch) is not touched, even if the first
    // lines do not decide anything yet (duration and message empty).
    std::string ok = "Zeit\tProzess\tThread\tLogLevel\tDuration(ms)\tMessage\n"
                     "10:00:00.000\t1\t2\tINFO\t\t\n"
                     "10:00:00.001\t1\t2\tINFO\t5\thallo\n"
                     "10:00:00.002\t1\t2\tINFO\t7\t3\n";
    auto a = feedAll(ok, 7);
    CHECK_EQ(a.size(), std::size_t(3));
    CHECK_EQ(a[1].field(Field::Message), std::string_view("hallo"));
    CHECK_EQ(a[2].field(Field::Message), std::string_view("3"));
    CHECK_EQ(a[2].duration, 7.0);

    // Swapped header, decided only in the second line, fixed afterwards
    std::string bad = "Zeit\tProzess\tThread\tLogLevel\tMessage\tDuration(ms)\n"
                      "10:00:00.000\t1\t2\tINFO\t\t\n"
                      "10:00:00.001\t1\t2\tINFO\t\thallo\n"
                      "10:00:00.002\t1\t2\tINFO\t1,5\t42\n";
    auto b = feedAll(bad, 5);
    CHECK_EQ(b.size(), std::size_t(3));
    CHECK_EQ(b[1].field(Field::Message), std::string_view("hallo"));
    CHECK_EQ(b[2].field(Field::Message), std::string_view("42"));
    CHECK(b[2].hasDuration);
    CHECK_EQ(b[2].duration, 1.5);
}

static void testChunkedFeedIsIdentical() {
    std::string raw = readAll(g_data / "ClipWatch.exe-Debug.log");
    auto whole = feedAll(raw, raw.size());
    for (std::size_t chunk : {1u, 2u, 3u, 7u, 64u}) {
        auto parts = feedAll(raw, chunk);
        CHECK_EQ(parts.size(), whole.size());
        bool same = parts.size() == whole.size();
        for (std::size_t i = 0; same && i < parts.size(); ++i) same = parts[i].text == whole[i].text;
        CHECK(same);
    }
}

/// Line end rules of TsvParser: CR-only files keep CR as record end, CRLF files treat a bare CR as data.
static void testTsvLineEnds() {
    std::vector<std::vector<std::string>> recs;
    auto collect = [&](const std::vector<std::string>& f) { recs.push_back(f); };

    // Old Mac style: the first record ends with a bare CR -> CR stays a record end.
    TsvParser p1;
    p1.parse("a\tb\rc\td\r", collect, true);
    CHECK_EQ(recs.size(), std::size_t(2));
    CHECK(!p1.lfTerminated());

    // CRLF file: a bare CR in an unquoted field is data, the CR of the CRLF is not.
    recs.clear();
    TsvParser p2;
    p2.parse("h1\th2\r\nx\ty1\ry2\r\n", collect, true);
    CHECK(p2.lfTerminated());
    CHECK_EQ(recs.size(), std::size_t(2));
    CHECK_EQ(recs[1].size(), std::size_t(2));
    CHECK_EQ(recs[1][1], std::string("y1\ry2"));

    // BrServer: "message" CR callstack, without a tab -> two fields.
    recs.clear();
    TsvParser p3;
    p3.parse("Meldung\tCallstack\r\n\"msg\"\r1 # a.exe f\r2 # b.dll g\r\r\n", collect, true);
    CHECK_EQ(recs.size(), std::size_t(2));
    CHECK_EQ(recs[1].size(), std::size_t(2));
    CHECK_EQ(recs[1][0], std::string("msg"));
    CHECK_EQ(recs[1][1], std::string("1 # a.exe f\r2 # b.dll g"));

    // Tailing: a closing quote followed by a CR at the end of the text is not decided yet.
    recs.clear();
    TsvParser p4;
    std::string t = "A\tB\r\n\"msg\"\r";
    std::size_t used = p4.parse(t, collect, false);
    CHECK_EQ(recs.size(), std::size_t(1)); // only the header
    t.erase(0, used);
    t += "1 # a.exe f\r\n";
    p4.parse(t, collect, false);
    CHECK_EQ(recs.size(), std::size_t(2));
    CHECK_EQ(recs.back().size(), std::size_t(2));
}

/// BrServer log: own header, date + time, client columns, callstack after the message.
static void testBrServer() {
    LogModel m;
    m.addFile(g_data / "BrServerLog_2026-12-03-21-43-06.log");
    m.poll();
    // One entry per record, not one per callstack frame (each frame ends with a bare CR).
    CHECK_EQ(m.size(), std::size_t(8));
    CHECK(m.format() == LogFormat::BrServer);
    CHECK(!isEfConnector(LogFormat::BrServer));
    CHECK(*m.reader(0).encoding() == Encoding::Cp1252);
    CHECK_EQ(m.levelCounts()[Level::Warning], std::size_t(2));
    CHECK_EQ(m.levelCounts()[Level::Info], std::size_t(6));

    const auto& w = m.entry(0);
    CHECK_EQ(w.line, 2u);
    CHECK_EQ(w.field(Field::Time), std::string_view("2026-12-03 21:43:07.265"));
    CHECK_EQ(w.field(Field::Process), std::string_view("3204"));
    CHECK_EQ(w.field(Field::Thread), std::string_view("42948"));
    CHECK(w.level == Level::Warning);
    CHECK_EQ(w.field(Field::Function), std::string_view("Status"));          // Kategorie
    CHECK_EQ(w.field(Field::LogSource), std::string_view("BrServerApp.exe")); // AppName
    CHECK_EQ(w.field(Field::Message), std::string_view("[demo_Server]: Dossier-Synchronisation ist deaktiviert"));
    CHECK(w.field(Field::Detail).empty()); // no client columns in this record
    auto frames = parseCallstack(w.field(Field::Callstack));
    CHECK_EQ(frames.size(), std::size_t(10));
    if (frames.size() == 10) {
        CHECK_EQ(frames[0].number, std::string("1"));
        CHECK_EQ(frames[0].module, std::string("BrServerApp.exe"));
        CHECK_EQ(frames[0].function, std::string("MainrdmFinalize"));
        CHECK_EQ(frames[6].module, std::string("BOOST_THREAD-BCB32C-MT-X32-1_70.DLL"));
        CHECK_EQ(frames[6].function, std::string("0x67F012D9"));
        CHECK_EQ(frames[9].number, std::string("10"));
        CHECK_EQ(frames[9].function, std::string("RtlGetAppContainerNamedObjectPath"));
    }

    // Record with IpAdresse/ClientPort/Protokoll and without AppName
    const auto& c = m.entry(4);
    CHECK_EQ(c.line, 6u);
    CHECK_EQ(c.field(Field::Detail), std::string_view("192.168.0.10:60431 tcp/ip"));
    CHECK(c.field(Field::LogSource).empty());
    CHECK_EQ(parseCallstack(c.field(Field::Callstack)).size(), std::size_t(11));
    // Modules separated from the function by a single blank only
    const auto& a = m.entry(2);
    auto af = parseCallstack(a.field(Field::Callstack));
    CHECK(!af.empty() && af[0].module == "IndyCore370.bpl");

    // Windows-1252 "ö" decoded; the date makes entries after midnight sort after the evening.
    const auto& l = m.entry(7);
    CHECK(l.field(Field::Message).rfind("L\xC3\xB6sche Verbindung", 0) == 0);
    CHECK(l.timeKey > w.timeKey);
    CHECK_EQ(m.firstTimeText(), std::string("2026-12-03 21:43:07.265"));
    CHECK_EQ(m.lastTimeText(), std::string("2026-12-04 08:50:37.031"));

    // Searchable by category and client
    LogView v(m);
    FilterState f;
    f.search = "tcp/ip";
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(2));

    CHECK(columnsFor(LogFormat::BrServer, false) ==
          (std::vector<Column>{Column::Line, Column::Time, Column::Level, Column::Process, Column::Thread,
                               Column::Function, Column::Message, Column::Detail, Column::LogSource}));
    CHECK_EQ(columnTitle(Column::Function, LogFormat::BrServer), std::string_view("Category"));
    CHECK_EQ(columnTitle(Column::Detail, LogFormat::BrServer), std::string_view("Client"));
    CHECK_EQ(columnTitle(Column::LogSource, LogFormat::BrServer), std::string_view("App"));
    CHECK_EQ(formatName(LogFormat::BrServer), std::string_view("BrServer"));

    // Same result in small chunks: the CR after the closing quote may sit at a chunk border.
    std::string raw = readAll(g_data / "BrServerLog_2026-12-03-21-43-06.log");
    auto whole = feedAll(raw, raw.size());
    CHECK_EQ(whole.size(), std::size_t(8));
    for (std::size_t chunk : {1u, 2u, 3u, 7u, 64u}) {
        auto parts = feedAll(raw, chunk);
        bool same = parts.size() == whole.size();
        for (std::size_t i = 0; same && i < parts.size(); ++i) same = parts[i].text == whole[i].text;
        CHECK(same);
    }
}

/**
 * SQLite trace: recognised by its header, operation split off the message,
 * process id from the file name, CR CR LF inside statements as one line break.
 */
static void testSqlite() {
    LogModel m;
    m.addFile(g_data / "SQLite-4711.log");
    m.poll();
    CHECK_EQ(m.size(), std::size_t(6));
    CHECK(m.format() == LogFormat::Sqlite);
    CHECK_EQ(m.levelCounts()[Level::Info], std::size_t(6));

    const auto& q = m.entry(0);
    CHECK_EQ(q.line, 2u);
    CHECK_EQ(q.field(Field::Time), std::string_view("2026-12-03 20:54:06.939"));
    CHECK_EQ(q.field(Field::Process), std::string_view("4711"));   // from the file name
    CHECK_EQ(q.field(Field::Thread), std::string_view("53700"));
    CHECK(q.hasDuration && q.duration == 66423.0);
    CHECK_EQ(q.field(Field::Function), std::string_view("Command(Dbx.SQL)"));
    const auto msg = q.field(Field::Message);
    CHECK(msg.rfind("SELECT D.ID AS ID,", 0) == 0);
    CHECK(msg.find("\r\r") == std::string_view::npos);              // CR CR LF joined
    CHECK(msg.find("group by ID_Document\r\nunion all\r\nselect") != std::string_view::npos);
    CHECK(msg.find("\r\n ORDER BY D.ID DESC") != std::string_view::npos); // plain CRLF kept
    CHECK(q.field(Field::Callstack).empty());

    // Callstack with frames separated by bare CRs, modules padded with single blanks
    const auto& d = m.entry(1);
    CHECK_EQ(d.field(Field::Function), std::string_view("DbNameVonTabelle"));
    CHECK_EQ(d.field(Field::Message), std::string_view("SELECT * FROM Containers WHERE 0=1"));
    CHECK(!d.hasDuration);
    auto frames = parseCallstack(d.field(Field::Callstack));
    CHECK_EQ(frames.size(), std::size_t(7));
    if (frames.size() == 7) {
        CHECK_EQ(frames[0].module, std::string("DBXSQLite.bpl"));
        CHECK_EQ(frames[1].module, std::string("DbxCommonDriver370.bpl"));
        CHECK_EQ(frames[1].function,
                 std::string("DataDbxmetadatacommandfactoryTDBXMetaDataCommandDerivedExecuteQuery$qqrv"));
        CHECK_EQ(frames[6].function, std::string("RtlGetAppContainerNamedObjectPath"));
    }

    // ": " later in the message does not move the split point
    const auto& o = m.entry(3);
    CHECK_EQ(o.field(Field::Function), std::string_view("OpenDatabase"));
    CHECK_EQ(o.field(Field::Message), std::string_view("D:\\Data\\Sample\\Sample.s3db, BusyTimeout: 5000"));
    CHECK(parseCallstack(m.entry(4).field(Field::Callstack)).empty()); // callstack of a bare CR

    // The date makes the next morning sort after the evening
    CHECK(m.entry(5).timeKey > q.timeKey);
    CHECK_EQ(m.lastTimeText(), std::string("2026-12-04 09:53:02.165"));

    // The operation is a filter column
    LogView v(m);
    FilterState f;
    f.excluded[static_cast<std::size_t>(FilterColumn::Function)].insert("DbNameVonTabelle");
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(4));

    CHECK(columnsFor(LogFormat::Sqlite, false) ==
          (std::vector<Column>{Column::Line, Column::Time, Column::Level, Column::Process, Column::Thread,
                               Column::Duration, Column::Function, Column::Message}));
    CHECK_EQ(columnTitle(Column::Function, LogFormat::Sqlite), std::string_view("Operation"));
    CHECK_EQ(formatName(LogFormat::Sqlite), std::string_view("SQLite"));

    // Same result in small chunks (CR CR LF and the CRs of the callstack at chunk borders)
    std::string raw = readAll(g_data / "SQLite-4711.log");
    auto whole = feedAll(raw, raw.size());
    CHECK_EQ(whole.size(), std::size_t(6));
    for (std::size_t chunk : {1u, 2u, 3u, 7u, 64u}) {
        auto parts = feedAll(raw, chunk);
        bool same = parts.size() == whole.size();
        for (std::size_t i = 0; same && i < parts.size(); ++i) same = parts[i].text == whole[i].text;
        CHECK(same);
    }

    // Only the exact header set is the SQLite trace: with a process column it stays TSV,
    // and the message is not split.
    SourceReader r("SQLite-99.log", "x", 0);
    auto b = r.feed("Timestamp\tProcess\tThread\tLevel\tDuration\tMessage\tCallstack\r\n"
                    "2026-12-03 10:00:00.000\t1\t2\tINFO\t\t\"Command(Dbx.SQL): select 1\"\t\"\"\r\n", true);
    CHECK(r.format() == LogFormat::Tsv);
    CHECK(b.entries.size() == 1 && b.entries[0].field(Field::Function).empty());
    // No "word: " prefix (blank in front of the colon): message unchanged; no pid in the name: no process
    SourceReader r2("trace.log", "x", 0);
    b = r2.feed("Timestamp\tThread\tLevel\tDuration\tMessage\tCallstack\r\n"
                "2026-12-03 10:00:00.000\t2\tINFO\t\t\"select 'a: b'\"\t\"\"\r\n", true);
    CHECK(r2.format() == LogFormat::Sqlite);
    CHECK(b.entries.size() == 1 && b.entries[0].field(Field::Function).empty() &&
          b.entries[0].field(Field::Message) == "select 'a: b'" && b.entries[0].field(Field::Process).empty());
}

/**
 * Text log "[time] [LEVEL] message" (Update-REST-Server): detected by its
 * first line, padded levels trimmed, lines without time stamp appended to
 * the previous message, also when they arrive in a later chunk.
 */
static void testTextLog() {
    LogModel m;
    m.addFile(g_data / "Update-REST-Server.log");
    m.poll();
    CHECK_EQ(m.size(), std::size_t(100));
    CHECK(m.format() == LogFormat::Text);
    CHECK_EQ(m.levelCounts()[Level::Debug], std::size_t(58));
    CHECK_EQ(m.levelCounts()[Level::Info], std::size_t(24));
    CHECK_EQ(m.levelCounts()[Level::Warning], std::size_t(7));
    CHECK_EQ(m.levelCounts()[Level::Error], std::size_t(11));

    const auto& e = m.entry(0);
    CHECK_EQ(e.line, 1u);
    CHECK_EQ(e.field(Field::Time), std::string_view("2026-11-24 14:16:15"));
    CHECK_EQ(e.field(Field::Level), std::string_view("INFO"));        // "INFO " trimmed
    CHECK_EQ(e.field(Field::Message), std::string_view("Update-REST-Server gestartet auf http://+:5102/"));
    CHECK(e.field(Field::Process).empty() && e.field(Field::Function).empty());

    const auto& w = m.entry(12);
    CHECK_EQ(w.line, 13u);
    CHECK(w.level == Level::Warning);
    CHECK_EQ(w.field(Field::Message), std::string_view("Endpoint nicht gefunden: /api/status"));
    CHECK(m.entry(13).level == Level::Error);
    CHECK_EQ(m.entry(4).field(Field::Message), std::string_view("Target-Pfad: D:\\Server\\Files\\TestUmgebung\\Sprint"));
    CHECK(m.entry(99).timeKey > e.timeKey);                            // date in the time key
    CHECK_EQ(m.lastTimeText(), std::string("2026-12-08 12:18:03"));
    // UTF-8 umlauts and typographic quotes survive
    CHECK(m.entry(98).field(Field::Message).find("\xE2\x80\x9E" "FilePath\xE2\x80\x9C") != std::string_view::npos);

    LogView v(m);
    FilterState f;
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("DEBUG");
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(42));

    CHECK(columnsFor(LogFormat::Text, false) ==
          (std::vector<Column>{Column::Line, Column::Time, Column::Level, Column::Message}));
    CHECK_EQ(formatName(LogFormat::Text), std::string_view("Text"));

    // Same entries in small chunks
    std::string raw = readAll(g_data / "Update-REST-Server.log");
    auto whole = feedAll(raw, raw.size());
    CHECK_EQ(whole.size(), std::size_t(100));
    for (std::size_t chunk : {1u, 2u, 5u, 64u}) {
        auto parts = feedAll(raw, chunk);
        bool same = parts.size() == whole.size();
        for (std::size_t i = 0; same && i < parts.size(); ++i) same = parts[i].text == whole[i].text;
        CHECK(same);
    }

    // Line parser: optional level, a bracket after the time that is no level stays in the message
    auto t = parseTextLine("[10:00:00.123] plain message");
    CHECK(t && t->time == "10:00:00.123" && t->level.empty() && t->message == "plain message");
    t = parseTextLine("[2026-12-08 10:00:00] [a b] text");
    CHECK(t && t->level.empty() && t->message == "[a b] text");
    CHECK(!parseTextLine("[not a time] [INFO ] x"));
    CHECK(!parseTextLine("   at Foo.Bar()"));

    // Continuation lines: in the same batch the entry is extended, in a later one replaced by an update
    SourceReader r("x.log", "x", 0);
    auto b = r.feed("\r\n[2026-12-08 10:00:00] [ERROR] Exception: boom\r\n   at A.B()\r\n", false);
    CHECK(r.format() == LogFormat::Text);
    CHECK(b.entries.size() == 1 && b.updates.empty());
    CHECK_EQ(b.entries[0].line, 2u);
    CHECK_EQ(b.entries[0].field(Field::Message), std::string_view("Exception: boom\r\n   at A.B()"));
    b = r.feed("   at C.D()\r\n\r\n   at E.F()\r\n[2026-12-08 10:00:01] [INFO ] next", false);
    CHECK(b.entries.empty() && b.updates.size() == 1);
    CHECK_EQ(b.updates[0].line, 2u);
    CHECK_EQ(b.updates[0].field(Field::Message),
             std::string_view("Exception: boom\r\n   at A.B()\r\n   at C.D()\r\n   at E.F()"));
    b = r.feed({}, true);                                           // last line without line break
    CHECK(b.entries.size() == 1 && b.entries[0].line == 7u && b.entries[0].field(Field::Message) == "next");

    // A '[' that is no time stamp stays TSV
    SourceReader r2("y.log", "y", 0);
    r2.feed("[Zeit]\tProzess\tThread\tLogLevel\r\n", false);
    CHECK(r2.format() == LogFormat::Tsv);
    // The first line decides only once it is complete
    SourceReader r3("z.log", "z", 0);
    r3.feed("[2026-12-08 10:00", false);
    CHECK(!r3.format());
    r3.feed(":00] [INFO ] x\n", false);
    CHECK(r3.format() == LogFormat::Text);
}

static void testEncodings() {
    const std::string umlaut = "Gr\xC3\xB6\xC3\x9F" "e \xE2\x82\xAC";   // "Größe €" in UTF-8
    const std::string hdr = "Zeit\tProzess\tThread\tLogLevel\tDuration(ms)\tMessage\r\n";
    const std::string rec = "10:00:00.000\tp\tt\tINFO\t\t\"" + umlaut + "\"\r\n";

    // UTF-8 without BOM
    {
        CHECK(detectEncoding(hdr + rec) == Encoding::Utf8);
        auto es = feedAll(hdr + rec, 5);
        CHECK_EQ(es.size(), std::size_t(1));
        CHECK_EQ(std::string(es[0].field(Field::Message)), umlaut);
    }
    // UTF-8 with BOM
    {
        std::string s = "\xEF\xBB\xBF" + hdr + rec;
        CHECK(detectEncoding(s) == Encoding::Utf8Bom);
        auto es = feedAll(s, 1);
        CHECK_EQ(es.size(), std::size_t(1));
        CHECK_EQ(std::string(es[0].field(Field::Message)), umlaut);
    }
    // UTF-16 LE with and without BOM
    for (bool bom : {true, false}) {
        std::string s = toUtf16LE(hdr + rec, bom);
        CHECK(detectEncoding(s) == Encoding::Utf16LE);
        auto es = feedAll(s, 3); // odd chunk size
        CHECK_EQ(es.size(), std::size_t(1));
        CHECK_EQ(std::string(es[0].field(Field::Message)), umlaut);
    }
    // Windows-1252: "Größe €" = 47 72 F6 DF 65 20 80
    {
        std::string s = hdr + "10:00:00.000\tp\tt\tINFO\t\tGr\xF6\xDF" "e \x80\r\n";
        CHECK(detectEncoding(s) == Encoding::Cp1252);
        auto es = feedAll(s, 4);
        CHECK_EQ(es.size(), std::size_t(1));
        CHECK_EQ(std::string(es[0].field(Field::Message)), umlaut);
    }
    // ASCII start, umlauts only later (tailing): must still become UTF-8
    {
        SourceReader r("mem.log", "mem", 0);
        auto b1 = r.feed(hdr, false);
        CHECK(*r.encoding() == Encoding::Ascii);
        auto b2 = r.feed(rec, false);
        CHECK(*r.encoding() == Encoding::Utf8);
        CHECK_EQ(b2.entries.size(), std::size_t(1));
        CHECK_EQ(std::string(b2.entries[0].field(Field::Message)), umlaut);
    }
    // Search is case-insensitive for umlauts too
    CHECK_EQ(toLowerUtf8("GR\xC3\x96SSE \xC3\x84"), std::string("gr\xC3\xB6sse \xC3\xA4"));
}

static void testView() {
    LogModel m;
    m.addFile(g_data / "ClipWatch.exe-Debug.log");
    m.poll();
    LogView v(m);
    v.setFilter(FilterState{});

    // Default: newest on top, for equal time the higher line first
    CHECK_EQ(v.size(), std::size_t(14));
    CHECK_EQ(v[0].line, 15u);
    CHECK_EQ(v[1].line, 14u);
    CHECK_EQ(v[13].line, 2u);

    v.setSort({Column::Time, false});
    CHECK_EQ(v[0].line, 2u);
    v.setSort({Column::Duration, true});
    CHECK_EQ(v[0].line, 15u);  // 47 ms
    v.setSort({Column::Level, true});
    CHECK(v[0].level == Level::Info);

    auto f = FilterState{};
    f.search = "HOTKEY";
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(1));

    f.search = "clipboard (formats|image)";
    f.regex = true;
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(3));

    f.search = "(";
    std::string err;
    CHECK(!v.setFilter(f, &err));
    CHECK(!err.empty());
    CHECK_EQ(v.size(), std::size_t(14)); // an invalid regex does not filter

    f = FilterState{};
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("DEBUG");
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(7));

    // Search in the detail, but not in the callstack
    f = FilterState{};
    f.search = "win+alt+x";
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(1));
    f.search = "RtlUserThreadStart";
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(0));

    // Filter values for the popup
    auto vals = v.distinctValues(FilterColumn::Level);
    CHECK_EQ(vals.size(), std::size_t(2));
    CHECK_EQ(vals[0].value, std::string("DEBUG"));
    CHECK_EQ(vals[0].count, std::size_t(7));

    // rowOf (keep the selection after re-sorting)
    v.setFilter(FilterState{});
    v.setSort({Column::Time, true});
    CHECK_EQ(*v.rowOf(0), std::size_t(13));
    CHECK_EQ(*v.rowOf(13), std::size_t(0));
}

static void testTailingAndRotation() {
    fs::path dir = fs::temp_directory_path() / "lv_tests";
    fs::create_directories(dir);
    fs::path p = dir / "Tail.exe-Debug.log";
    std::string raw = readAll(g_data / "ClipWatch.exe-Debug.log");
    auto cut = raw.find("18:49:40.708");
    // First part ends in the middle of a record
    writeAll(p, raw.substr(0, cut + 20));

    LogModel m;
    m.addFile(p);
    LogView v(m);
    auto r = m.poll();
    v.rebuild();
    CHECK_EQ(r.added, std::size_t(8));
    CHECK_EQ(v.size(), std::size_t(8));

    writeAll(p, raw.substr(cut + 20), true);
    r = m.poll();
    CHECK(!r.invalidated);
    CHECK_EQ(r.added, std::size_t(6));
    v.appendFrom(r.firstNew);
    CHECK_EQ(v.size(), std::size_t(14));
    CHECK_EQ(v[0].line, 15u);

    // appendFrom gives the same order as rebuild
    std::vector<std::uint32_t> inc;
    for (std::size_t i = 0; i < v.size(); ++i) inc.push_back(v.entryAt(i));
    v.rebuild();
    bool same = true;
    for (std::size_t i = 0; i < v.size(); ++i) same &= inc[i] == v.entryAt(i);
    CHECK(same);

    // Nothing new
    r = m.poll();
    CHECK_EQ(r.added, std::size_t(0));

    // Rotation: file recreated with less content
    auto firstTwo = raw.substr(0, raw.find("18:49:29.112\t12844 (ClipWatch)\t19972 (MainThread)\tINFO\t\t\"Theme switched"));
    writeAll(p, firstTwo);
    r = m.poll();
    CHECK(r.invalidated);
    v.rebuild();
    CHECK_EQ(m.size(), std::size_t(2));
    CHECK_EQ(v.size(), std::size_t(2));
    CHECK_EQ(m.levelCounts()[Level::Info], std::size_t(1));

    // Newly appearing TRACE values are hidden right away (exclusion by name)
    {
        FilterState hideTrace;
        hideTrace.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("TRACE");
        v.setFilter(hideTrace);
    }
    writeAll(p, "18:59:00.000\t1 (x)\t2 (y)\tTRACE\t\t\"t\"\tf\ts\t\t\r\n", true);
    r = m.poll();
    v.appendFrom(r.firstNew);
    CHECK_EQ(m.size(), std::size_t(3));
    CHECK_EQ(v.size(), std::size_t(2));
    fs::remove_all(dir);
}

static void testMultiFileMerge() {
    fs::path dir = fs::temp_directory_path() / "lv_tests_merge";
    fs::create_directories(dir);
    const std::string hdr = "Zeit\tProzess\tThread\tLogLevel\tDuration(ms)\tMessage\tFunction\tLogSource\tDetail\tCallstack\r\n";
    writeAll(dir / "Server.exe-Debug.log",
             hdr + "10:00:00.000\t1 (S)\t1\tINFO\t\ts1\tf\tx\t\t\r\n" + "10:00:02.000\t1 (S)\t1\tERROR\t\ts2\tf\tx\t\t\r\n");
    writeAll(dir / "Client_Release.log",
             hdr + "10:00:01.000\t2 (C)\t5\tWARNING\t\tc1\tg\ty\t\t\r\n" + "10:00:03.000\t2 (C)\t5\tTRACE\t\tc2\tg\ty\t\t\r\n");
    LogModel m;
    m.addFile(dir / "Server.exe-Debug.log");
    m.addFile(dir / "Client_Release.log");
    m.poll();
    CHECK(m.multiFile());
    CHECK_EQ(m.source(0).tag, std::string("Server"));
    CHECK_EQ(m.source(1).tag, std::string("Client"));

    LogView v(m);
    auto f = FilterState{};
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)].clear();
    v.setFilter(f);
    v.setSort({Column::Time, false});
    std::string order;
    for (std::size_t i = 0; i < v.size(); ++i) order += v.cellText(i, Column::Message) + ",";
    CHECK_EQ(order, std::string("s1,c1,s2,c2,"));
    CHECK_EQ(v.cellText(1, Column::File), std::string("Client"));

    // Sources of the selected rows (bold in the sidebar)
    Selection sel;
    using Sources = std::vector<std::uint16_t>;
    CHECK(sel.sources(m).empty());
    sel.beginRange(v, 1, Column::Line, false);
    sel.setRange(v, 1, kAllColumns);
    CHECK(sel.sources(m) == Sources{1});
    sel.setRange(v, 2, kAllColumns);
    CHECK(sel.sources(m) == (Sources{0, 1}));
    sel.beginRange(v, 0, Column::Line, false);
    sel.setRange(v, 0, columnBit(Column::Message));   // a single cell counts as well
    CHECK(sel.sources(m) == Sources{0});
    sel.clear();
    CHECK(sel.sources(m).empty());

    // Source filter (buttons in the header)
    f.excluded[static_cast<std::size_t>(FilterColumn::Source)].insert("Client");
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(2));

    // Full-text search finds the file tag
    f = FilterState{};
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("TRACE");
    f.search = "client";
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(1)); // c2 is TRACE -> hidden

    // Column popup: few ticks become an allow list ("function in [g]"), many an exclusion list
    f = FilterState{};
    f.setVisibleValues(FilterColumn::Function, {"g"}, {"f", "h", "k"});
    CHECK(f.included[static_cast<std::size_t>(FilterColumn::Function)].has_value());
    CHECK(f.excluded[static_cast<std::size_t>(FilterColumn::Function)].empty());
    CHECK_EQ(serialize(quickPartNode(f, quickParts(f)[0])), std::string("function in [\"g\"]"));
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(2));   // c1, c2
    CHECK(f.hidden(FilterColumn::Function, "new"));   // values appearing later stay hidden
    f.setHidden(FilterColumn::Function, "f", false); // edits the allow list
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(4));
    f.setVisibleValues(FilterColumn::Function, {"f", "g", "h"}, {"k"});
    CHECK(!f.included[static_cast<std::size_t>(FilterColumn::Function)]);
    CHECK_EQ(f.excluded[static_cast<std::size_t>(FilterColumn::Function)].size(), std::size_t(1));
    f.setVisibleValues(FilterColumn::Function, {"f", "g"}, {});
    CHECK(f.empty());
    auto rt = FilterState{};
    rt.setVisibleValues(FilterColumn::Thread, {"5"}, {"1", "2"});
    auto back = parseFilterState(serializeFilterState(rt));
    CHECK(back && *back == rt);
    clearQuickPart(rt, quickParts(rt)[0]);
    CHECK(rt.empty());
    fs::remove_all(dir);
}

static void testChunkedReadProgress() {
    LogModel whole;
    whole.addFile(g_data / "ClipWatch.exe-Debug.log");
    whole.poll();

    for (std::size_t chunk : {1u, 97u, 1000u}) {
        LogModel m;
        m.addFile(g_data / "ClipWatch.exe-Debug.log");
        m.reader(0).setChunkSize(chunk);
        std::uint64_t last = 0;
        int batches = 0;
        bool monotonic = true;
        for (;;) {
            auto b = m.reader(0).readNew();
            monotonic &= b.bytesDone >= last && b.bytesDone <= b.bytesTotal;
            last = b.bytesDone;
            const bool more = b.more();
            m.apply(0, std::move(b));
            ++batches;
            CHECK(m.progress().loading() == more);
            if (!more) break;
        }
        CHECK(monotonic);
        CHECK_EQ(last, static_cast<std::uint64_t>(fs::file_size(g_data / "ClipWatch.exe-Debug.log")));
        CHECK(batches > 1);
        CHECK_EQ(m.size(), whole.size());
        bool same = m.size() == whole.size();
        for (std::size_t i = 0; same && i < m.size(); ++i) same = m.entry(static_cast<std::uint32_t>(i)).text == whole.entry(static_cast<std::uint32_t>(i)).text;
        CHECK(same);
        CHECK_EQ(m.progress().fraction(), 1.0);
    }

    // poll() reads everything despite small blocks
    LogModel m;
    m.addFile(g_data / "ClipWatch.exe-Debug.log");
    m.reader(0).setChunkSize(256);
    m.poll();
    CHECK_EQ(m.size(), std::size_t(14));
}

static void testMisc() {
    CHECK_EQ(makeFileTag("ClipWatch.exe-Debug.log"), std::string("ClipWatch"));
    CHECK_EQ(makeFileTag("Server_Debug2.log"), std::string("Server"));
    CHECK_EQ(makeFileTag("app.log"), std::string("app"));
    CHECK_EQ(parseTimeKey("00:00:01.5"), std::int64_t(1500));
    CHECK_EQ(parseTimeKey("1970-01-02 00:00:00.000"), std::int64_t(86'400'000));
    CHECK_EQ(parseTimeKey("02.01.1970 00:00:00"), std::int64_t(86'400'000));
    CHECK_EQ(parseTimeKey("kaputt"), std::int64_t(-1));
    CHECK(parseLevel("Warn") == Level::Warning);

    // File without header -> default order
    auto es = feedAll("10:00:00.000\tp\tt\tERROR\t5\tmsg\r\n", 100);
    CHECK_EQ(es.size(), std::size_t(1));
    CHECK(es[0].level == Level::Error);
    CHECK_EQ(es[0].line, 1u);

    // Header in a different order / with an unknown column
    es = feedAll("Message\tFoo\tLogLevel\tZeit\n\"a\"\"b\"\tx\tDEBUG\t10:00:00\n", 100);
    CHECK_EQ(es.size(), std::size_t(1));
    CHECK_EQ(std::string(es[0].field(Field::Message)), std::string("a\"b"));
    CHECK(es[0].level == Level::Debug);
    CHECK_EQ(es[0].timeKey, std::int64_t(36'000'000));
}

// ------------------------------------------------------------- Filter tree --

static std::size_t countWith(LogView& v, std::vector<FilterNode> rules, FilterState base = FilterState{}) {
    base.rules = std::move(rules);
    v.setFilter(base);
    return v.size();
}

static void testFilterRules() {
    LogModel m;
    m.addFile(g_data / "ClipWatch.exe-Debug.log");
    m.poll();
    LogView v(m);
    using N = FilterNode;
    auto level = [](std::set<std::string> s, bool neg = false) { return N::valuesIn(FilterColumn::Level, std::move(s), neg); };

    CHECK_EQ(countWith(v, {}), std::size_t(14));
    CHECK_EQ(countWith(v, {level({"INFO"})}), std::size_t(7));
    CHECK_EQ(countWith(v, {level({"DEBUG"}, true)}), std::size_t(7));
    CHECK_EQ(countWith(v, {N::text("HOTKEY")}), std::size_t(1));
    CHECK_EQ(countWith(v, {N::text("hotkey", false, true)}), std::size_t(13));
    CHECK_EQ(countWith(v, {N::text("clipboard (formats|image)", true)}), std::size_t(3));

    // AND / OR / NOT
    CHECK_EQ(countWith(v, {N::group(Combine::Or, {level({"DEBUG"}), N::text("hotkey")})}), std::size_t(8));
    CHECK_EQ(countWith(v, {N::group(Combine::And, {level({"INFO"}), N::text("hotkey")})}), std::size_t(1));
    CHECK_EQ(countWith(v, {N::group(Combine::Or, {level({"DEBUG"}), N::text("hotkey")}, true)}), std::size_t(6));
    // several rules are ANDed
    CHECK_EQ(countWith(v, {level({"INFO"}), N::text("hotkey")}), std::size_t(1));

    // disabled / empty -> no restriction (also when negated)
    auto off = level({"INFO"});
    off.enabled = false;
    CHECK_EQ(countWith(v, {off}), std::size_t(14));
    CHECK_EQ(countWith(v, {N::group(Combine::Or, {}, true)}), std::size_t(14));
    CHECK_EQ(countWith(v, {N::group(Combine::Or, {off, N::text("hotkey")})}), std::size_t(1));

    // invalid regex in a rule: report the error, ignore the rule
    auto f = FilterState{};
    f.rules = {N::text("(", true)};
    std::string err;
    CHECK(!v.setFilter(f, &err));
    CHECK(err.rfind("Filter: ", 0) == 0);
    CHECK_EQ(v.size(), std::size_t(14));

    // rules + quick filter == equivalent quick filter
    f = FilterState{};
    f.search = "clipboard";
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("DEBUG");
    v.setFilter(f);
    const std::size_t expected = v.size();
    CHECK(expected > 0);
    f = FilterState{};
    f.search = "clipboard";
    CHECK_EQ(countWith(v, {level({"INFO"})}, f), expected);

    // A value that appears in the pool only while tailing is recognised by a rule
    fs::path dir = fs::temp_directory_path() / "lv_tests_rules";
    fs::create_directories(dir);
    fs::path p = dir / "Rules.exe-Debug.log";
    const std::string hdr = "Zeit\tProzess\tThread\tLogLevel\tDuration(ms)\tMessage\tFunction\tLogSource\tDetail\tCallstack\r\n";
    writeAll(p, hdr + "10:00:00.000\t1 (S)\t1\tINFO\t\ta\tf\tx\t\t\r\n");
    LogModel m2;
    m2.addFile(p);
    m2.poll();
    LogView v2(m2);
    f = FilterState{};
    f.rules = {N::valuesIn(FilterColumn::Level, {"WARNING"})};
    v2.setFilter(f);
    CHECK_EQ(v2.size(), std::size_t(0));
    writeAll(p, "10:00:01.000\t1 (S)\t1\tWARNING\t\tb\tf\tx\t\t\r\n", true);
    auto r = m2.poll();
    v2.appendFrom(r.firstNew);
    CHECK_EQ(v2.size(), std::size_t(1));
    fs::remove_all(dir);
}

static void testFilterSerialize() {
    using N = FilterNode;
    N n = N::group(Combine::And,
                   {N::valuesIn(FilterColumn::Level, {"TRACE", "DEBUG"}, true),
                    N::group(Combine::Or, {N::text("hot\"key\\"), N::text("clip(board)?", true, true)}),
                    N::valuesIn(FilterColumn::Source, {""})});
    n.children[2].enabled = false;
    std::string s = serialize(n);
    CHECK_EQ(s, std::string("and(level not in [\"DEBUG\", \"TRACE\"], or(text \"hot\\\"key\\\\\", not regex "
                            "\"clip(board)?\"), disabled file in [\"\"])"));
    auto back = parseFilter(s);
    CHECK(back.has_value());
    CHECK(back && *back == n);

    // Whitespace, upper case, "not" before the column, control characters
    auto p = parseFilter("  OR ( not thread in [ \"1\" ,\"2\" ] , text \"a\\tb\" )  ");
    CHECK(p.has_value());
    if (p) {
        CHECK(p->op == Combine::Or);
        CHECK_EQ(p->children.size(), std::size_t(2));
        CHECK(p->children[0].negate);
        CHECK(p->children[0].column == FilterColumn::Thread);
        CHECK_EQ(p->children[1].pattern, std::string("a\tb"));
    }
    CHECK(parseFilter("and()").has_value());

    std::string err;
    CHECK(!parseFilter("", &err));
    CHECK(!err.empty());
    CHECK(!parseFilter("and(text \"x\"", &err));
    CHECK(!parseFilter("colour in [\"x\"]", &err));
    CHECK(err.find("colour") != std::string::npos);
    CHECK(!parseFilter("text \"x\" trailing", &err));
    CHECK(!parseFilter("text \"unterminated", &err));
    CHECK(!parseFilter("12:00 ERROR something", &err)); // normal text on the clipboard

    // Display texts
    CHECK_EQ(describe(N::valuesIn(FilterColumn::Level, {"TRACE"}, true)), std::string("Level \xE2\x88\x89 {TRACE}"));
    CHECK_EQ(describe(N::valuesIn(FilterColumn::Thread, {"a", "b", "c", "d", "e"})),
             std::string("Thread \xE2\x88\x88 {a, b, c, +2}"));
    CHECK_EQ(describe(N::text("x")), std::string("Text contains \xE2\x80\x9Cx\xE2\x80\x9D"));
    CHECK_EQ(describe(N::text("a.b", true, true)), std::string("Not regex /a.b/"));
    CHECK_EQ(describe(N::group(Combine::Or, {}, true)), std::string("NOT OR"));
}

static void testFilterEditing() {
    using N = FilterNode;
    auto t = [](const char* s) { return N::text(s); };
    std::vector<N> rules{t("a"), t("b"), t("c")};

    // a AND-combined with x -> and(a, x); AND again -> appended; OR -> new group
    auto p = combineAt(rules, {0}, t("x"), Combine::And);
    CHECK(p && *p == FilterPath{0});
    CHECK_EQ(serialize(rules[0]), std::string("and(text \"a\", text \"x\")"));
    combineAt(rules, {0}, t("y"), Combine::And);
    CHECK_EQ(rules[0].children.size(), std::size_t(3));
    combineAt(rules, {0, 1}, t("z"), Combine::Or);
    CHECK_EQ(serialize(rules[0]), std::string("and(text \"a\", or(text \"x\", text \"z\"), text \"y\")"));

    // b with the next one (c) by OR
    CHECK(combineWithNext(rules, {1}, Combine::Or));
    CHECK_EQ(rules.size(), std::size_t(2));
    CHECK_EQ(serialize(rules[1]), std::string("or(text \"b\", text \"c\")"));
    CHECK(!combineWithNext(rules, {1}, Combine::Or)); // no successor

    // Remove: a group with one child is dissolved, NOT moves along
    rules[1].negate = true;
    CHECK(removeAt(rules, {1, 0}));
    CHECK_EQ(serialize(rules[1]), std::string("not text \"c\""));
    CHECK(removeAt(rules, {0, 1, 1}));
    CHECK_EQ(serialize(rules[0]), std::string("and(text \"a\", text \"x\", text \"y\")"));
    CHECK(!removeAt(rules, {5}));
    CHECK(!removeAt(rules, {1, 0})); // not a group node

    // Ungroup: AND in the (AND) root yes, OR no
    CHECK(ungroupAt(rules, {0}));
    CHECK_EQ(rules.size(), std::size_t(4));
    rules = {N::group(Combine::Or, {t("a"), t("b")})};
    CHECK(!ungroupAt(rules, {0}));
    rules[0].negate = true;
    CHECK(!ungroupAt(rules, {0}));

    // An empty group after removing is removed too
    rules = {N::group(Combine::Or, {N::group(Combine::And, {t("a")})})};
    CHECK(removeAt(rules, {0, 0, 0}));
    CHECK(rules.empty());

    // Paste: AND group is dissolved, OR stays
    rules.clear();
    appendRule(rules, N::group(Combine::And, {t("a"), t("b")}));
    appendRule(rules, N::group(Combine::Or, {t("c"), t("d")}));
    CHECK_EQ(rules.size(), std::size_t(3));
    CHECK(nodeAt(rules, {2, 1}) && nodeAt(rules, {2, 1})->pattern == "d");
    CHECK(nodeAt(rules, {0, 0}) == nullptr);
}

static void testQuickParts() {
    auto f = FilterState{};
    CHECK(f.empty() && quickParts(f).empty());   // no default filter (TRACE is rarely written)
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("TRACE");
    auto parts = quickParts(f);
    CHECK_EQ(parts.size(), std::size_t(1)); // TRACE hidden
    CHECK(!parts[0].search && parts[0].column == FilterColumn::Level);
    CHECK_EQ(serialize(quickPartNode(f, parts[0])), std::string("level not in [\"TRACE\"]"));

    f.search = "hot";
    f.regex = true;
    f.excluded[static_cast<std::size_t>(FilterColumn::Thread)].insert("7");
    f.rules.push_back(FilterNode::text("r"));
    parts = quickParts(f);
    CHECK_EQ(parts.size(), std::size_t(3));
    CHECK(parts[0].search);
    CHECK_EQ(serialize(combinedFilter(f)),
             std::string("and(regex \"hot\", level not in [\"TRACE\"], thread not in [\"7\"], text \"r\")"));

    // Pin: becomes the first rule, the quick filter is empty afterwards
    auto idx = pinQuickPart(f, parts[0]);
    CHECK_EQ(idx, std::size_t(0));
    CHECK(f.search.empty());
    CHECK_EQ(f.rules.size(), std::size_t(2));
    CHECK_EQ(serialize(f.rules[0]), std::string("regex \"hot\""));
    clearQuickPart(f, parts[2]);
    CHECK(f.excluded[static_cast<std::size_t>(FilterColumn::Thread)].empty());
    CHECK_EQ(quickParts(f).size(), std::size_t(1));
}

// ---------------------------------------------------- Open logs / Workspace --

static void testLogNames() {
    // Filter of the open logs
    const std::string n = "infraDATA.exe-Debug(26212)1.log";
    CHECK(NameFilter().matches(n));
    CHECK(NameFilter("  ").empty());
    CHECK(NameFilter(" | ").empty());
    CHECK(NameFilter("(26212)").matches(n));        // as written in the name, no regex
    CHECK(NameFilter("INFRAdata").matches(n));
    CHECK(NameFilter("262 infra").matches(n));      // all words, any order
    CHECK(!NameFilter("262 clip").matches(n));
    CHECK(NameFilter("113|262").matches(n));
    CHECK(NameFilter("262|").matches(n));           // while typing the next alternative
    CHECK(!NameFilter("113|").matches(n));
    CHECK(!NameFilter("113|262 clip").matches(n));
    // A merged log is found by each file, but the words belong to one name; the folder does not count
    CHECK(NameFilter("b.log").matches(std::vector<fs::path>{"x/a.log", "x/b.log"}));
    CHECK(!NameFilter("a.log b.log").matches(std::vector<fs::path>{"x/a.log", "x/b.log"}));
    CHECK(!NameFilter("folder").matches(std::vector<fs::path>{"folder/a.log"}));

    // Digits by value, any length
    CHECK(naturalLess("p(8120).log", "P(11316).log"));
    CHECK(!naturalLess("p(11316).log", "p(8120).log"));
    CHECK(naturalLess("a", "ab"));
    CHECK(naturalLess("a1", "a1b"));
    CHECK(naturalLess("a99999999999999999998", "a99999999999999999999"));
    CHECK(!naturalLess("a1", "a1"));
    CHECK(naturalLess("a01", "a1") != naturalLess("a1", "a01"));

    // Files of a folder
    fs::path dir = fs::temp_directory_path() / "lv_tests_names";
    fs::remove_all(dir);
    fs::create_directories(dir / "sub.log");   // a folder, whatever its name
    writeAll(dir / "readme.txt", "x");
    writeAll(dir / "table.csv", "x");
    writeAll(dir / "image.png", "x");
    writeAll(dir / "sub.log" / "inner.log", "x");
    auto names = [&] {
        std::string s;
        for (const auto& f : logFilesIn(dir)) s += f.filename().string() + " ";
        return s;
    };
    CHECK_EQ(names(), std::string("readme.txt table.csv "));   // no *.log: the other text formats
    writeAll(dir / "p(11316).log", "x");
    writeAll(dir / "p(8120).LOG", "x");
    CHECK_EQ(names(), std::string("p(8120).LOG p(11316).log "));
    CHECK(logFilesIn(dir / "missing").empty());

    // Titles stay short with many files
    CHECK_EQ(titleOf({"x/a.log", "x/b.log", "x/c.log", "x/d.log"}), std::string("a.log + b.log + c.log + d.log"));
    CHECK_EQ(titleOf({"a.log", "b.log", "c.log", "d.log", "e.log"}), std::string("a.log + 4 more"));

    // Sorting the open logs by name
    {
        Workspace ws;
        for (const char* n : {"p(11316).log", "q.log", "p(8120).LOG"})
            ws.add(std::make_unique<LogDocument>(std::vector<fs::path>{dir / n}), false);
        auto order = [&] {
            std::string s;
            for (std::size_t i = 0; i < ws.size(); ++i) s += ws.at(i).title() + " ";
            return s;
        };
        CHECK(ws.activate(ws.at(0).id()));
        CHECK(ws.sortByTitle(false));
        CHECK_EQ(order(), std::string("p(8120).LOG p(11316).log q.log "));
        CHECK_EQ(ws.active()->title(), std::string("p(11316).log"));
        CHECK(!ws.sortByTitle(false));
        CHECK(ws.sortByTitle(true));
        CHECK_EQ(order(), std::string("q.log p(11316).log p(8120).LOG "));
        CHECK_EQ(ws.active()->title(), std::string("p(11316).log"));
    }

    // sameFile: names of one folder without asking the file system, other spellings still match
    CHECK(!sameFile(dir / "p(11316).log", dir / "p(8120).LOG"));
    CHECK(sameFile(dir / "p(11316).log", dir / "." / "p(11316).log"));
    CHECK(sameFile(dir / "sub.log" / ".." / "readme.txt", dir / "readme.txt"));
    fs::remove_all(dir);
}

static void testDocuments() {
    fs::path dir = fs::temp_directory_path() / "lv_tests_docs";
    fs::create_directories(dir);
    const std::string hdr = "Zeit\tProzess\tThread\tLogLevel\tDuration(ms)\tMessage\tFunction\tLogSource\tDetail\tCallstack\r\n";
    writeAll(dir / "A.exe-Debug.log", hdr + "10:00:00.000\t1 (A)\t1\tINFO\t\ta1\tf\tx\t\t\r\n" +
                                          "10:00:01.000\t1 (A)\t1\tERROR\t\ta2\tf\tx\t\t\r\n");
    writeAll(dir / "B.exe-Debug.log", hdr + "10:00:00.500\t2 (B)\t2\tDEBUG\t\tb1\tg\ty\t\t\r\n");

    Workspace ws;
    auto& a = ws.add(std::make_unique<LogDocument>(std::vector<fs::path>{dir / "A.exe-Debug.log"}));
    a.model().poll();
    a.view().rebuild();
    CHECK_EQ(a.view().size(), std::size_t(2));
    CHECK_EQ(a.title(), std::string("A.exe-Debug.log"));

    // Set filter, sort order, position of A
    auto f = a.view().filter();
    f.rules.push_back(FilterNode::valuesIn(FilterColumn::Level, {"ERROR"}));
    CHECK(a.setFilter(f));
    a.view().setSort({Column::Message, false});
    a.anchor.selected = 1u;
    a.anchor.atTop = false;
    CHECK_EQ(a.view().size(), std::size_t(1));

    auto& b = ws.add(std::make_unique<LogDocument>(std::vector<fs::path>{dir / "B.exe-Debug.log"}));
    CHECK(ws.active() == &b);
    b.model().poll();
    b.view().rebuild();
    CHECK_EQ(b.view().size(), std::size_t(1));
    CHECK(b.view().filter().rules.empty());   // new log: default filter

    // Back to A: state unchanged
    CHECK(ws.activate(a.id()));
    CHECK(ws.active() == &a);
    CHECK_EQ(a.view().size(), std::size_t(1));
    CHECK(a.view().sort().column == Column::Message);
    CHECK(a.anchor.selected && *a.anchor.selected == 1u);

    // Reload keeps filter + sort order, resets the position
    a.reset();
    a.model().poll();
    a.view().rebuild();
    CHECK_EQ(a.view().size(), std::size_t(1));
    CHECK(a.view().sort().column == Column::Message);
    CHECK(!a.anchor.selected);

    // Add files (merge), ignore duplicates
    CHECK(!a.addFiles({dir / "A.exe-Debug.log"}));
    CHECK(!a.addFiles({dir / "." / "A.exe-Debug.log"}));
    CHECK(a.addFiles({dir / "B.exe-Debug.log"}));
    a.reset();
    a.model().poll();
    CHECK(a.model().multiFile());
    CHECK_EQ(a.title(), std::string("A.exe-Debug.log + B.exe-Debug.log"));

    // Opening again finds only logs that consist of exactly this file
    CHECK(ws.findSingleFile(dir / "B.exe-Debug.log") == &b);
    CHECK(ws.findSingleFile(dir / "A.exe-Debug.log") == nullptr);

    // Pause / batches: new entries reach the view only with flush()
    LogDocument c({dir / "A.exe-Debug.log"});
    c.paused = true;
    auto batch = c.model().reader(0).readNew();
    auto r = c.apply(0, std::move(batch));
    CHECK_EQ(r.added, std::size_t(2));
    CHECK(c.hasPending());
    CHECK_EQ(c.pendingCount(), std::size_t(2));
    CHECK_EQ(c.view().size(), std::size_t(0));
    c.flush();
    CHECK(!c.hasPending());
    CHECK_EQ(c.view().size(), std::size_t(2));
    // an invalid regex is remembered
    auto cf = c.view().filter();
    cf.search = "(";
    cf.regex = true;
    CHECK(!c.setFilter(cf));
    CHECK(!c.regexError().empty());

    // Close: the neighbour becomes active, cyclic switching
    auto& d = ws.add(std::make_unique<LogDocument>(std::vector<fs::path>{dir / "A.exe-Debug.log"}), false);
    CHECK(ws.active() == &a);
    CHECK(ws.activate(b.id()));
    const unsigned bId = b.id(), dId = d.id(), aId = a.id();
    CHECK(ws.close(bId));                         // b was in the middle -> d (to its right)
    CHECK(ws.active() && ws.active()->id() == dId);
    ws.activateNext(1);
    CHECK(ws.active()->id() == aId);
    ws.activateNext(-1);
    CHECK(ws.active()->id() == dId);
    CHECK(ws.close(dId));                         // last one -> left neighbour
    CHECK(ws.active()->id() == aId);
    CHECK(!ws.close(12345));
    CHECK(ws.close(aId));
    CHECK(ws.empty() && !ws.active());
    fs::remove_all(dir);
}

static void testRecentFiles() {
    fs::path dir = fs::temp_directory_path() / "lv_tests_recent";
    fs::create_directories(dir);
    auto a = dir / "a.log", b = dir / "b.log", c = dir / "c.log", gone = dir / "gone.log";
    for (auto& p : {a, b, c}) writeAll(p, "x");

    RecentFiles r(3);
    r.touch({a});
    r.touch({b});
    r.touch({a, c});
    CHECK_EQ(r.size(), std::size_t(3));
    CHECK_EQ(RecentFiles::label(r[0]), std::string("a.log + c.log"));
    CHECK_EQ(RecentFiles::label(r[2]), std::string("a.log"));

    // open again -> to the front, no duplicates (also other order/spelling)
    r.touch({dir / "." / "b.log"});
    CHECK_EQ(r.size(), std::size_t(3));
    CHECK_EQ(RecentFiles::label(r[0]), std::string("b.log"));
    r.touch({c, a});
    CHECK_EQ(r.size(), std::size_t(3));
    CHECK_EQ(RecentFiles::label(r[0]), std::string("c.log + a.log"));

    // Maximum: the oldest drops out
    r.touch({gone});
    CHECK_EQ(r.size(), std::size_t(3));
    CHECK_EQ(RecentFiles::label(r[0]), std::string("gone.log"));
    CHECK_EQ(RecentFiles::label(r[2]), std::string("b.log"));
    CHECK(sameFile(r[0][0], gone)); // stored absolute

    // Serialisation (incl. umlaut) and loading with a smaller maximum
    r.touch({dir / "\xC3\xA4rger.log"});
    std::string text = r.serialize();
    RecentFiles r2(15);
    r2.deserialize(text);
    CHECK_EQ(r2.size(), r.size());
    CHECK_EQ(RecentFiles::label(r2[0]), std::string("\xC3\xA4rger.log"));
    CHECK(sameEntry(r2[1], r[1]));
    CHECK_EQ(r2.serialize(), text);
    RecentFiles r3(2);
    r3.deserialize(text + "\n\n|\r\n" + text);
    CHECK_EQ(r3.size(), std::size_t(2));

    // remove files that no longer exist; an entry stays as long as one file exists
    r2.touch({a, gone});
    auto removed = r2.prune([](const fs::path& p) { std::error_code ec; return fs::exists(p, ec); });
    CHECK_EQ(removed, std::size_t(2)); // aerger.log, gone.log
    CHECK_EQ(r2.size(), std::size_t(2));
    CHECK_EQ(RecentFiles::label(r2[0]), std::string("a.log + gone.log"));
    CHECK(r2.remove(0));
    CHECK(!r2.remove(5));
    CHECK_EQ(r2.size(), std::size_t(1));
    fs::remove_all(dir);
}

static void testFilterMove() {
    using N = FilterNode;
    auto t = [](const char* p) { return N::text(p); };
    auto pat = [](const std::vector<FilterNode>& r, const FilterPath& p) {
        auto* n = nodeAt(r, p);
        return n ? (n->isGroup() ? std::string(combineName(n->op)) : n->pattern) : std::string("<none>");
    };
    // insertAt: root and into a group, index clamped
    std::vector<FilterNode> r{t("a"), N::group(Combine::Or, {t("b"), t("c")})};
    auto p = insertAt(r, {}, 1, t("x"));
    CHECK(p && *p == FilterPath{1});
    CHECK_EQ(pat(r, {1}), std::string("x"));
    p = insertAt(r, {2}, 99, t("y"));
    CHECK(p && *p == (FilterPath{2, 2}));
    CHECK(!insertAt(r, {0}, 0, t("z")));   // a leaf is no group

    // move within the root list, forwards and backwards
    r = {t("a"), t("b"), t("c")};
    p = moveNode(r, {0}, {}, 3);
    CHECK(p && *p == FilterPath{2});
    CHECK_EQ(pat(r, {0}) + pat(r, {1}) + pat(r, {2}), std::string("bca"));
    p = moveNode(r, {2}, {}, 0);
    CHECK(p && *p == FilterPath{0});
    CHECK_EQ(pat(r, {0}) + pat(r, {1}) + pat(r, {2}), std::string("abc"));
    CHECK(!moveNode(r, {1}, {}, 1));   // same place
    CHECK(!moveNode(r, {1}, {}, 2));   // same place (after itself)

    // into a group; out of a group, which then collapses into its last child
    r = {t("a"), N::group(Combine::Or, {t("b"), t("c")})};
    p = moveNode(r, {0}, {1}, 0);
    CHECK(p && *p == (FilterPath{0, 0}));
    CHECK_EQ(r.size(), std::size_t(1));
    CHECK_EQ(pat(r, {0, 0}) + pat(r, {0, 1}) + pat(r, {0, 2}), std::string("abc"));
    p = moveNode(r, {0, 1}, {}, 1);
    CHECK(p && *p == FilterPath{1});
    p = moveNode(r, {0, 1}, {}, 0);   // OR(a, c) -> c, a, ... : group collapses
    CHECK(p && *p == FilterPath{0});
    CHECK_EQ(r.size(), std::size_t(3));
    CHECK_EQ(pat(r, {0}) + pat(r, {1}) + pat(r, {2}), std::string("cab"));

    // the moved node lies inside the sibling that replaces a collapsing group
    r = {N::group(Combine::Or, {t("a"), N::group(Combine::And, {t("b"), t("c")})})};
    p = moveNode(r, {0, 0}, {0, 1}, 2);   // a into AND(b, c); the OR is left with AND only
    CHECK(p && *p == (FilterPath{0, 2}));
    CHECK_EQ(pat(r, {0}), std::string("AND"));
    CHECK_EQ(pat(r, *p), std::string("a"));

    // not into itself
    r = {N::group(Combine::Or, {t("a"), t("b")}), t("c")};
    CHECK(!moveNode(r, {0}, {0}, 0));
    CHECK(!moveNode(r, {5}, {}, 0));
}

// Drag and drop onto a filter: combine the two with AND or OR
static void testFilterCombineMove() {
    using N = FilterNode;
    auto t = [](const char* p) { return N::text(p); };
    auto str = [](const std::vector<FilterNode>& r) {
        std::string s;
        for (const auto& n : r) s += (s.empty() ? "" : "; ") + serialize(n);
        return s;
    };

    // a onto c (forwards): the result moves up by one
    std::vector<FilterNode> r{t("a"), t("b"), t("c")};
    auto p = combineMove(r, {0}, {2}, Combine::Or);
    CHECK(p && *p == FilterPath{1});
    CHECK_EQ(str(r), std::string("text \"b\"; or(text \"c\", text \"a\")"));

    // c onto a (backwards): the result stays
    r = {t("a"), t("b"), t("c")};
    p = combineMove(r, {2}, {0}, Combine::And);
    CHECK(p && *p == FilterPath{0});
    CHECK_EQ(str(r), std::string("and(text \"a\", text \"c\"); text \"b\""));

    // onto a group with the same operator: appended
    r = {N::group(Combine::Or, {t("a"), t("b")}), t("c")};
    p = combineMove(r, {1}, {0}, Combine::Or);
    CHECK(p && *p == FilterPath{0});
    CHECK_EQ(str(r), std::string("or(text \"a\", text \"b\", text \"c\")"));

    // out of a group that collapses into the target's ancestor
    r = {N::group(Combine::Or, {t("a"), N::group(Combine::And, {t("b"), t("c")})})};
    p = combineMove(r, {0, 0}, {0, 1, 1}, Combine::Or);   // a onto c; OR(a, AND(..)) -> AND(..)
    CHECK(p && *p == (FilterPath{0, 1}));
    CHECK_EQ(str(r), std::string("and(text \"b\", or(text \"c\", text \"a\"))"));
    CHECK_EQ(serialize(*nodeAt(r, *p)), std::string("or(text \"c\", text \"a\")"));

    // a rule from inside a group onto a root rule after it
    r = {N::group(Combine::And, {t("a"), t("b"), t("x")}), t("c")};
    p = combineMove(r, {0, 2}, {1}, Combine::Or);
    CHECK(p && *p == FilterPath{1});
    CHECK_EQ(str(r), std::string("and(text \"a\", text \"b\"); or(text \"c\", text \"x\")"));

    // invalid: itself, into itself, onto its own group, bad paths
    r = {N::group(Combine::Or, {t("a"), t("b")}), t("c")};
    CHECK(!combineMove(r, {1}, {1}, Combine::And));
    CHECK(!combineMove(r, {0}, {0, 1}, Combine::And));
    CHECK(!combineMove(r, {0, 1}, {0}, Combine::And));
    CHECK(!combineMove(r, {5}, {0}, Combine::And));
    CHECK(!combineMove(r, {1}, {7}, Combine::And));
    CHECK_EQ(str(r), std::string("or(text \"a\", text \"b\"); text \"c\""));
}

static void testFilterStateText() {
    FilterState f;
    CHECK(serializeFilterState(f).empty());
    auto back = parseFilterState("");
    CHECK(back && back->empty());

    f.search = "a\t\"b\"\\c \xC3\xA4\nd";
    f.regex = true;
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)] = {"TRACE", "DEBUG"};
    f.excluded[static_cast<std::size_t>(FilterColumn::Thread)] = {"7"};
    f.rules.push_back(FilterNode::text("x|y"));
    f.rules.push_back(FilterNode::group(Combine::Or, {FilterNode::text("p", true), FilterNode::text("q")}, true));
    f.rules.back().enabled = false;
    auto text = serializeFilterState(f);
    CHECK(text.find('\n') == std::string::npos && text.find('\t') == std::string::npos);
    back = parseFilterState(text);
    CHECK(back.has_value());
    CHECK(back && *back == f);
    CHECK(!parseFilterState("{\"rules\":[\"and(\"]}"));
    CHECK(!parseFilterState("nonsense"));
    // unknown keys and columns of newer versions are ignored
    back = parseFilterState("{\"future\":1,\"excluded\":{\"colour\":[\"red\"],\"level\":[\"INFO\"]}}");
    CHECK(back && back->excluded[0].count("INFO") == 1 && back->rules.empty());
}

static void testRecentFilters() {
    fs::path dir = fs::temp_directory_path() / "lv_tests_recent_filters";
    fs::create_directories(dir);
    auto a = dir / "a.log", b = dir / "b.log";
    RecentFiles r(5);
    r.touch({a});
    r.touch({a, b});
    CHECK(r.setFilter({b, a}, "F1"));
    CHECK(!r.setFilter({b, a}, "F1"));   // unchanged
    CHECK(!r.setFilter({dir / "x.log"}, "F"));   // no such entry
    r.touch({a});
    CHECK(r.filterOf({a, b}) && *r.filterOf({a, b}) == "F1");
    r.touch({b, a});                     // opened again: keeps its filter
    CHECK_EQ(r.filter(0), std::string("F1"));
    r.touch({a}, "F2");
    CHECK_EQ(r.filter(0), std::string("F2"));

    // persisted separately and matched by files, not by position
    RecentFiles r2(5);
    r2.deserialize(r.serialize());
    r2.touch({b});
    r2.deserializeFilters(r.serializeFilters() + "garbage\n\t\n" + (dir / "zz.log").string() + "\tF9\n");
    CHECK(r2.filterOf({a}) && *r2.filterOf({a}) == "F2");
    CHECK(r2.filterOf({a, b}) && *r2.filterOf({a, b}) == "F1");
    CHECK(r2.filterOf({b}) && r2.filterOf({b})->empty());
    CHECK(r2.remove(0));
    CHECK_EQ(r2.size(), std::size_t(2));
    CHECK_EQ(r2.filter(0), std::string("F2"));
    fs::remove_all(dir);
}

static void testSplitAndReorder() {
    fs::path dir = fs::temp_directory_path() / "lv_tests_split";
    fs::create_directories(dir);
    for (auto n : {"A.exe-Debug.log", "B.exe-Debug.log", "C.exe-Debug.log"}) writeAll(dir / n, "");
    LogDocument d({dir / "A.exe-Debug.log", dir / "B.exe-Debug.log"});
    CHECK(!d.removeFile(dir / "C.exe-Debug.log"));
    CHECK(d.removeFile(dir / "A.exe-Debug.log"));
    CHECK_EQ(d.files().size(), std::size_t(1));
    CHECK(!d.removeFile(dir / "B.exe-Debug.log"));   // the last file stays
    d.reset();
    CHECK_EQ(d.model().sourceCount(), std::size_t(1));

    Workspace ws;
    auto& a = ws.add(std::make_unique<LogDocument>(std::vector<fs::path>{dir / "A.exe-Debug.log"}));
    auto& b = ws.add(std::make_unique<LogDocument>(std::vector<fs::path>{dir / "B.exe-Debug.log"}), false);
    auto& c = ws.add(std::make_unique<LogDocument>(std::vector<fs::path>{dir / "C.exe-Debug.log"}), false);
    CHECK(ws.active() == &a);
    CHECK(ws.move(a.id(), 3));   // to the end
    CHECK(&ws.at(0) == &b && &ws.at(2) == &a && ws.active() == &a);
    CHECK(ws.move(c.id(), 0));
    CHECK(&ws.at(0) == &c && &ws.at(1) == &b && ws.active() == &a);
    CHECK(ws.move(b.id(), 2));   // in front of itself+1: no change
    CHECK(&ws.at(1) == &b);
    CHECK(!ws.move(999, 0));
    fs::remove_all(dir);
}

// ------------------------------------------------------------- EfConnector --

static const LogEntry* byLine(const LogModel& m, std::uint32_t line) {
    for (const auto& e : m.entries())
        if (e.line == line) return &e;
    return nullptr;
}

static std::string fieldOf(const LogModel& m, std::uint32_t line, Field f) {
    auto* e = byLine(m, line);
    return e ? std::string(e->field(f)) : std::string("<missing line ") + std::to_string(line) + ">";
}

static void testPrettyPrinters() {
    CHECK_EQ(xmlUnescape("&lt;a&gt; &amp;amp; &quot;&apos; &#65;&#x42;&#xE4; &unknown; & x"),
             std::string("<a> &amp; \"' AB\xC3\xA4 &unknown; & x"));
    CHECK_EQ(prettyJson(R"({"a":[1, 2,{}],  "b" : "x,\"y\": [", "c":[ ], "d":{"e":null}})"),
             std::string("{\n"
                         "    \"a\": [\n"
                         "        1,\n"
                         "        2,\n"
                         "        {}\n"
                         "    ],\n"
                         "    \"b\": \"x,\\\"y\\\": [\",\n"
                         "    \"c\": [],\n"
                         "    \"d\": {\n"
                         "        \"e\": null\n"
                         "    }\n"
                         "}"));
    CHECK_EQ(prettyXml("<?xml version=\"1.0\"?>  <a x=\"1>2\">  <b>1</b>\t<c/><d>t &amp; u</d><e></e><f><g>x</g></f></a>"),
             std::string("<?xml version=\"1.0\"?>\n"
                         "<a x=\"1>2\">\n"
                         "  <b>1</b>\n"
                         "  <c/>\n"
                         "  <d>t &amp; u</d>\n"
                         "  <e></e>\n"
                         "  <f>\n"
                         "    <g>x</g>\n"
                         "  </f>\n"
                         "</a>"));
    CHECK_EQ(prettyXml("<a><b>unclosed"), std::string("<a>\n  <b>\n    unclosed"));   // tolerant
    CHECK_EQ(prettyPayload("  plain text "), std::string("plain text"));
    CHECK_EQ(prettyPayload(" [1,2]"), std::string("[\n    1,\n    2\n]"));
    CHECK_EQ(xmlLeafValues("<e><h><x>no</x></h><s:Body><op><a>1</a><b> 2 </b><c/><d></d><n><m>&lt;3</m></n>"
                           "<z><![CDATA[a<b]]></z></op></s:Body></e>", "Body"),
             std::string("1 2 <3 a<b"));
    CHECK_EQ(xmlLeafValues("<a><b>1</b></a>", "Body"), std::string("1")); // without Body: everything
    CHECK_EQ(stripHttpVersion("HTTP/1.1 404 Not Found"), std::string_view("404 Not Found"));
    CHECK_EQ(stripHttpVersion("200"), std::string_view("200"));
    CHECK(looksLikeXml("\xEF\xBB\xBF  \r\n<?xml"));
    CHECK(!looksLikeXml("Zeit\tProzess"));
}

static void testEfSoap() {
    LogModel m;
    m.addFile(g_data / "EfConnector-soap.log");
    m.poll();
    CHECK(m.format() == LogFormat::EfSoap);
    CHECK_EQ(m.size(), std::size_t(6));
    CHECK_EQ(makeFileTag("EfConnector1.log"), std::string("EfConnector1"));

    // Line = line of the <Log> element of the request
    CHECK_EQ(fieldOf(m, 4, Field::Function), std::string("FindSubjekt"));
    CHECK_EQ(fieldOf(m, 4, Field::Message), std::string("1 13 K-100001"));
    CHECK_EQ(fieldOf(m, 4, Field::Time), std::string("2026-12-03 14:31:16.565"));
    CHECK_EQ(fieldOf(m, 4, Field::Process), std::string("40612"));
    CHECK_EQ(fieldOf(m, 4, Field::Thread), std::string("23592"));
    CHECK_EQ(fieldOf(m, 4, Field::Duration), std::string("0.01"));
    CHECK_EQ(fieldOf(m, 4, Field::Status), std::string("OK"));
    CHECK_EQ(fieldOf(m, 4, Field::Url), std::string("http://localhost:8092/BasisService"));
    CHECK(byLine(m, 4)->level == Level::Info);
    CHECK(byLine(m, 4)->hasDuration && byLine(m, 4)->duration == 0.01);
    CHECK(byLine(m, 4)->timeKey > 0);

    // Entities in arguments, "0,03" -> 0.03, SOAP fault -> ERROR
    CHECK_EQ(fieldOf(m, 16, Field::Message), std::string("1 12 Muster & Co Bahnhofstrasse*"));
    CHECK_EQ(fieldOf(m, 16, Field::Duration), std::string("0.03"));
    CHECK_EQ(fieldOf(m, 16, Field::Status), std::string("Fault"));
    CHECK(byLine(m, 16)->level == Level::Error);

    // Request without response (next request follows) and running request at the end of the file
    CHECK_EQ(fieldOf(m, 22, Field::Function), std::string("GetObjektzuord"));
    CHECK_EQ(fieldOf(m, 22, Field::Status), std::string("No response"));
    CHECK(byLine(m, 22)->level == Level::Warning);
    CHECK(!byLine(m, 22)->hasDuration);
    CHECK_EQ(fieldOf(m, 25, Field::Function), std::string("FindProjekt"));
    CHECK_EQ(fieldOf(m, 25, Field::Status), std::string("OK"));
    CHECK_EQ(fieldOf(m, 31, Field::Status), std::string("No response"));
    CHECK_EQ(m.levelCounts()[Level::Warning], std::size_t(2));
    CHECK_EQ(m.levelCounts()[Level::Error], std::size_t(1));

    // Detail texts
    auto args = efArgumentsText(*byLine(m, 4));
    CHECK_EQ(args.substr(0, args.find('\n')),
             std::string("<soapenv:Envelope xmlns:soapenv=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                         "xmlns:web=\"http://example.org/webservices/\">"));
    CHECK(args.find("\n      <web:req>\n        <web:AI>1</web:AI>\n") != std::string::npos);
    auto res = efResultsText(*byLine(m, 4));
    CHECK(res.find("\n          <Name>Muster Elektro AG</Name>\n") != std::string::npos);
    CHECK(res.find("<Provisorisch xsi:nil=\"true\"/>") != std::string::npos);
    CHECK(efResultsText(*byLine(m, 10)).find("Kontrolleur (Elektrizität)") != std::string::npos);
    auto det = std::string(byLine(m, 4)->field(Field::Detail));
    CHECK(det.find("URL: http://localhost:8092/BasisService") != std::string::npos);
    CHECK(det.find("(line 7)") != std::string::npos);

    // View: columns, search in the responses too, operation filter
    LogView v(m);
    v.rebuild();
    CHECK_EQ(v.size(), std::size_t(6));
    CHECK(columnsFor(LogFormat::EfSoap, false) ==
          (std::vector<Column>{Column::Line, Column::Time, Column::Thread, Column::Duration, Column::Function,
                               Column::Message}));
    CHECK_EQ(columnTitle(Column::Function, LogFormat::EfSoap), std::string_view("Operation"));
    CHECK_EQ(columnTitle(Column::Message, LogFormat::EfSoap), std::string_view("Arguments"));
    CHECK_EQ(columnTitle(Column::Duration, LogFormat::EfSoap), std::string_view("Duration (s)"));
    CHECK_EQ(columnTitle(Column::Function), std::string_view("Function"));
    FilterState f = FilterState{};
    f.search = "musterhausen";             // only in the response of line 4
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(1));
    CHECK_EQ(v.cellText(0, Column::Line), std::string("4"));
    f.search.clear();
    f.excluded[static_cast<std::size_t>(FilterColumn::Function)] = {"FindSubjekt"};
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(4));
    f = FilterState{};
    v.setFilter(f);
    v.setSort({Column::Duration, true});
    CHECK_EQ(v.cellText(0, Column::Duration), std::string("0.03"));
    CHECK_EQ(v.cellText(v.size() - 1, Column::Duration), std::string(""));
}

static void testEfRest() {
    LogModel m;
    m.addFile(g_data / "EfConnector-rest.log");
    m.poll();
    CHECK(m.format() == LogFormat::EfRest);
    CHECK_EQ(m.size(), std::size_t(4));

    // Response without request (start of the log missing)
    CHECK_EQ(fieldOf(m, 4, Field::Function), std::string(""));
    CHECK_EQ(fieldOf(m, 4, Field::Status), std::string("200 OK"));
    CHECK_EQ(fieldOf(m, 4, Field::Duration), std::string("0.14"));
    CHECK(byLine(m, 4)->level == Level::Info);

    CHECK_EQ(fieldOf(m, 7, Field::Method), std::string("GET"));
    CHECK_EQ(fieldOf(m, 7, Field::Function), std::string("helper/range/objekt.objekttyp"));
    CHECK_EQ(fieldOf(m, 7, Field::Message), std::string(""));
    CHECK_EQ(fieldOf(m, 13, Field::Function), std::string("techanl/zaehlerobjektprojekt"));
    CHECK_EQ(fieldOf(m, 13, Field::Message), std::string("Objekthierarchie=2&ID_Objekt=70&ID_Standort=4"));
    CHECK_EQ(fieldOf(m, 19, Field::Status), std::string("404 Not Found"));
    CHECK(byLine(m, 19)->level == Level::Error);

    CHECK_EQ(efArgumentsText(*byLine(m, 13)),
             std::string("GET techanl/zaehlerobjektprojekt?Objekthierarchie=2&ID_Objekt=70&ID_Standort=4"));
    CHECK_EQ(efResultsText(*byLine(m, 7)),
             std::string("[\n"
                         "    {\n"
                         "        \"Code\": 60,\n"
                         "        \"Bezeichnung\": \"Anschluss\",\n"
                         "        \"Kurzbezeichnung\": null,\n"
                         "        \"Param2Bezeichnung\": \"Schl\xC3\xBCssel/Hinweis suchen\",\n"
                         "        \"IstGueltig\": true\n"
                         "    },\n"
                         "    {\n"
                         "        \"Code\": 18,\n"
                         "        \"Bezeichnung\": \"Bergwerk\",\n"
                         "        \"Tags\": [],\n"
                         "        \"Leer\": {}\n"
                         "    }\n"
                         "]"));
    // JSON inside XML is escaped (&lt;), strings with \" stay intact
    CHECK(efResultsText(*byLine(m, 13)).find("\"Name\": \"Muster \\\"Haus\\\" <A>\",") != std::string::npos);
    CHECK(efResultsText(*byLine(m, 13)).find("\"Werte\": [\n            1,\n            2.5,\n            -3e2\n") !=
          std::string::npos);
    auto det = std::string(byLine(m, 7)->field(Field::Detail));
    CHECK(det.find("Status: HTTP/1.1 200 OK") != std::string::npos);
    CHECK(det.find("Request headers:\n  Host: api.example.invalid:8095\n") != std::string::npos);
    CHECK(det.find("Response headers:\n  Content-Length: ") != std::string::npos);

    LogView v(m);
    v.rebuild();
    CHECK(columnsFor(LogFormat::EfRest, true) ==
          (std::vector<Column>{Column::Line, Column::Time, Column::Thread, Column::Duration, Column::Status,
                               Column::Method, Column::Function, Column::Message, Column::File}));
    CHECK_EQ(columnTitle(Column::Function, LogFormat::EfRest), std::string_view("Resource"));
    CHECK_EQ(columnTitle(Column::Message, LogFormat::EfRest), std::string_view("Query args"));
    CHECK(filterColumnOf(Column::Status) == FilterColumn::Status);
    auto vals = v.distinctValues(FilterColumn::Status);
    CHECK_EQ(vals.size(), std::size_t(2));
    FilterState f = FilterState{};
    f.excluded[static_cast<std::size_t>(FilterColumn::Status)] = {"200 OK"};
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(1));
    CHECK_EQ(v.cellText(0, Column::Status), std::string("404 Not Found"));
    CHECK_EQ(v.cellText(0, Column::Method), std::string("GET"));
    CHECK_EQ(filterColumnKey(FilterColumn::Status), std::string_view("status"));
    CHECK(parseFilterColumnKey("method") == FilterColumn::Method);
}

// Fed byte by byte or in pieces, the result must be the same; provisional entries
// are replaced through Batch::updates on the way.
static std::vector<LogEntry> feedEf(std::string_view bytes, std::size_t chunk, std::size_t* updates = nullptr) {
    SourceReader r("mem.log", "mem", 0);
    std::vector<LogEntry> all;
    auto take = [&](SourceReader::Batch&& b) {
        for (auto& e : b.entries) all.push_back(std::move(e));
        for (auto& u : b.updates) {
            if (updates) ++*updates;
            auto it = std::find_if(all.begin(), all.end(), [&](auto& e) { return e.line == u.line; });
            if (it != all.end()) *it = std::move(u);
            else all.push_back(std::move(u));
        }
    };
    for (std::size_t i = 0; i < bytes.size(); i += chunk) take(r.feed(bytes.substr(i, chunk), false));
    take(r.feed({}, true));
    return all;
}

static void testEfChunked() {
    for (const char* name : {"EfConnector-soap.log", "EfConnector-rest.log"}) {
        std::string bytes = readAll(g_data / name);
        auto whole = feedEf(bytes, bytes.size());
        CHECK(!whole.empty());
        for (std::size_t chunk : {1u, 7u, 64u, 1000u}) {
            std::size_t updates = 0;
            auto parts = feedEf(bytes, chunk, &updates);
            CHECK_EQ(parts.size(), whole.size());
            if (parts.size() != whole.size()) continue;
            if (chunk < 1000) CHECK(updates > 0);
            for (std::size_t i = 0; i < whole.size(); ++i) {
                CHECK_EQ(parts[i].line, whole[i].line);
                CHECK_EQ(parts[i].text, whole[i].text);
                CHECK_EQ(parts[i].search, whole[i].search);
            }
        }
    }
}

static void testEfTailing() {
    auto dir = fs::temp_directory_path() / "lv_ef_tail";
    fs::create_directories(dir);
    auto p = dir / "EfConnector1.log";
    const std::string head = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n<EfConnectorLog>\r\n";
    const std::string req =
        "<Log Zeit=\"2026-12-03T14:35:21.190+01:00\" Prozess=\"1\" Thread=\"2\" Typ=\"Abfrage\">\r\n"
        "  <Aufruf Method=\"POST\">basis/subjekt</Aufruf>    <URL>https://h/api/basis/subjekt</URL>"
        "    <JSON>{\"Name\":\"A&amp;B\"}</JSON>  \r\n</Log>\r\n";
    const std::string rsp =
        "<Log Zeit=\"2026-12-03T14:35:21.331+01:00\" Prozess=\"1\" Thread=\"2\" Typ=\"Antwort\">\r\n"
        "  <Dauer>0,14</Dauer>    <JSON ResponseCode=\"500\" ResponseText=\"HTTP/1.1 500 Internal Server Error\">"
        "{\"Message\":\"boom\"}</JSON>  \r\n</Log>\r\n";
    writeAll(p, head + req.substr(0, 40));

    LogDocument doc({p});
    auto pump = [&] {
        LogModel::ApplyResult total;
        for (;;) {
            auto b = doc.model().reader(0).readNew();
            bool more = b.more();
            auto r = doc.apply(0, std::move(b));
            total.added += r.added;
            total.updated = total.updated || r.updated;
            if (!more) break;
        }
        doc.flush();
        return total;
    };
    auto r = pump();
    CHECK_EQ(doc.model().size(), std::size_t(0));
    CHECK(doc.model().format() == LogFormat::Tsv);  // not known yet

    writeAll(p, req.substr(40), true);
    r = pump();
    CHECK_EQ(r.added, std::size_t(1));                // running call visible right away
    CHECK(doc.model().format() == LogFormat::EfRest);
    CHECK_EQ(doc.view().size(), std::size_t(1));
    CHECK_EQ(doc.view().cellText(0, Column::Status), std::string("No response"));
    CHECK_EQ(doc.view().cellText(0, Column::Line), std::string("3"));
    CHECK_EQ(efArgumentsText(doc.view()[0]), std::string("POST basis/subjekt\n\n{\n    \"Name\": \"A&B\"\n}"));
    CHECK_EQ(doc.model().levelCounts()[Level::Warning], std::size_t(1));

    // Hide warnings: after the update the entry is an error and visible again
    FilterState f = FilterState{};
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("WARNING");
    doc.setFilter(f);
    CHECK_EQ(doc.view().size(), std::size_t(0));

    writeAll(p, rsp, true);
    {
        // Only the response arrived: batch without new entries, but with an update -> must
        // still be delivered (the Watcher drops empty batches otherwise)
        auto b = doc.model().reader(0).readNew();
        CHECK(b.entries.empty());
        CHECK_EQ(b.updates.size(), std::size_t(1));
        CHECK(b.hasChanges());
        auto ar = doc.apply(0, std::move(b));
        CHECK(ar.updated);
        CHECK(doc.hasPending());
        doc.flush();
        CHECK(!doc.model().reader(0).readNew().hasChanges());
    }
    r = pump();
    CHECK(!r.updated);
    CHECK_EQ(r.added, std::size_t(0));
    CHECK_EQ(doc.model().size(), std::size_t(1));
    CHECK_EQ(doc.view().size(), std::size_t(1));
    CHECK_EQ(doc.view().cellText(0, Column::Status), std::string("500 Internal Server Error"));
    CHECK_EQ(doc.view().cellText(0, Column::Duration), std::string("0.14"));
    CHECK(doc.view()[0].level == Level::Error);
    CHECK_EQ(doc.model().levelCounts()[Level::Warning], std::size_t(0));
    CHECK_EQ(doc.model().levelCounts()[Level::Error], std::size_t(1));
    CHECK_EQ(efResultsText(doc.view()[0]), std::string("{\n    \"Message\": \"boom\"\n}"));

    fs::remove_all(dir);
}

static void testJson() {
    // Version stamp as tools/WriteBuildInfo.ps1 writes it (PowerShell 5.1: with BOM)
    std::string err;
    auto marker = json::parse("\xEF\xBB\xBF{\r\n    \"version\":  \"1.0.0.57\",\r\n    \"branch\":  \"master\",\r\n"
                              "    \"dirty\":  false,\r\n    \"linkTime\":  1796318400,\r\n"
                              "    \"size\":  3567616,\r\n    \"sha256\":  \"ab12\"\r\n}", &err);
    CHECK(marker.has_value());
    if (marker) {
        CHECK(marker->isObject());
        CHECK_EQ(marker->getString("version"), std::string("1.0.0.57"));
        CHECK_EQ(marker->getNumber("linkTime"), 1796318400.0);
        CHECK_EQ(marker->getBool("dirty", true), false);
        CHECK_EQ(marker->getString("missing", "x"), std::string("x"));
        CHECK_EQ(marker->getNumber("version", -1), -1.0); // wrong type -> default
    }

    // pCloud answer: paths through objects and arrays, escapes
    auto pc = json::parse(R"({"result":0,"hosts":["c1.pcloud.com","c2"],"path":"\/x\/LogViewer.exe",)"
                          R"("metadata":{"isfolder":true,"contents":[{"name":"x64","isfolder":true},)"
                          R"({"name":"Grüße 😀","fileid":12345678901}]}})");
    CHECK(pc.has_value());
    if (pc) {
        CHECK_EQ(pc->getNumber("result", -1), 0.0);
        CHECK_EQ(pc->getString("hosts.0"), std::string("c1.pcloud.com"));
        CHECK_EQ(pc->getString("hosts.2", "none"), std::string("none"));
        CHECK_EQ(pc->getString("path"), std::string("/x/LogViewer.exe"));
        CHECK_EQ(pc->getBool("metadata.contents.0.isfolder"), true);
        CHECK_EQ(pc->getString("metadata.contents.1.name"), std::string("Gr\xC3\xBC\xC3\x9F" "e \xF0\x9F\x98\x80"));
        CHECK_EQ(pc->getNumber("metadata.contents.1.fileid"), 12345678901.0);
        const json::Value* contents = pc->path("metadata.contents");
        CHECK(contents && contents->isArray() && contents->size() == 2);
    }

    // Invalid
    CHECK(!json::parse("{\"a\":1,}", &err));
    CHECK(err.find("at byte") != std::string::npos);
    CHECK(!json::parse("[1 2]"));
    CHECK(!json::parse("\"open"));
    CHECK(!json::parse("{} x"));
    CHECK(!json::parse(""));
    CHECK(!json::parse(std::string(100, '[') + std::string(100, ']'))); // nested too deeply
    auto num = json::parse("-1.5e3");
    CHECK(num && num->getNumber("") == -1500.0);
}

static void testGitHubRelease() {
    using namespace lv::github;
    CHECK(compareVersions("1.0.0.45", "1.0.0.100") < 0);
    CHECK(compareVersions("1.0.0.100", "1.0.0.45") > 0);
    CHECK_EQ(compareVersions("1.0", "1.0.0.0"), 0);
    CHECK(compareVersions("1.1", "1.0.9.9") > 0);
    CHECK(compareVersions("2.0.0.1", "") > 0);
    CHECK_EQ(versionFromTag("Version1.0.0.45"), std::string("1.0.0.45"));
    CHECK_EQ(versionFromTag("v1.2.3"), std::string("1.2.3"));
    CHECK_EQ(versionFromTag("Version 1.0.0.45."), std::string("1.0.0.45"));
    CHECK_EQ(versionFromTag("latest"), std::string());

    // Shortened answer of releases/latest
    const std::string answer =
        R"({"html_url":"https://github.com/kokolorix/LogViewer/releases/tag/Version1.0.0.240",)"
        R"("tag_name":"Version1.0.0.240","name":"Version 1.0.0.240","published_at":"2026-12-19T21:40:00Z",)"
        R"("assets":[{"name":"LogViewer.Version.1.0.0.240.ARM64.zip","size":1200,)"
        R"("browser_download_url":"https://github.com/a/ARM64.zip","digest":"sha256:AB"},)"
        R"({"name":"LogViewer.Version.1.0.0.240.x64.zip","size":1500,)"
        R"("browser_download_url":"https://github.com/a/x64.zip","digest":"sha256:CD"}]})";
    Release r;
    std::string err;
    CHECK(parseLatestRelease(answer, "x64", r, err));
    CHECK_EQ(r.version, std::string("1.0.0.240"));
    CHECK_EQ(r.published, std::string("2026-12-19"));
    CHECK_EQ(r.assetName, std::string("LogViewer.Version.1.0.0.240.x64.zip"));
    CHECK_EQ(r.assetUrl, std::string("https://github.com/a/x64.zip"));
    CHECK_EQ(r.assetSize, std::uint64_t(1500));
    CHECK_EQ(r.assetSha256, std::string("cd"));
    CHECK(parseLatestRelease(answer, "ARM64", r, err));
    CHECK_EQ(r.assetSha256, std::string("ab"));
    CHECK(parseLatestRelease(answer, "Win32", r, err));
    CHECK(r.assetName.empty());
    CHECK(!parseLatestRelease(R"({"tag_name":"latest","name":"x"})", "x64", r, err));
    CHECK(!parseLatestRelease("<html>", "x64", r, err));
}

static void testUnzip() {
    // Made with Python's zipfile: a folder, a stored and a deflated entry
    static const char kZip[] =
        "\x50\x4b\x03\x04\x14\x00\x00\x00\x00\x00\x00\x00\x21\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x04\x00"
        "\x00\x00\x78\x36\x34\x2f\x50\x4b\x03\x04\x14\x00\x00\x00\x00\x00\x6d\xb2\x93\x5d\xea\xe2\x66\x2b\x15\x00\x00\x00"
        "\x15\x00\x00\x00\x1a\x00\x00\x00\x78\x36\x34\x2f\x4c\x6f\x67\x56\x69\x65\x77\x65\x72\x2e\x76\x65\x72\x73\x69\x6f"
        "\x6e\x2e\x6a\x73\x6f\x6e\x7b\x22\x76\x65\x72\x73\x69\x6f\x6e\x22\x3a\x22\x31\x2e\x30\x2e\x30\x2e\x39\x22\x7d\x50"
        "\x4b\x03\x04\x14\x00\x00\x00\x08\x00\x6d\xb2\x93\x5d\x6d\x57\x1f\x26\x56\x01\x00\x00\x18\x16\x00\x00\x11\x00\x00"
        "\x00\x78\x36\x34\x2f\x4c\x6f\x67\x56\x69\x65\x77\x65\x72\x2e\x65\x78\x65\xf3\xc9\x4f\x0f\xcb\x4c\x2d\x4f\x2d\x52"
        "\x28\x2d\x48\x49\x2c\x49\x55\x28\x49\x2d\x2e\x51\xc8\xc9\xcc\x4b\xe5\xf2\x19\x95\x1a\x95\x1a\x95\x1a\x95\x1a\x95"
        "\x1a\x95\x1a\x95\x1a\x95\x1a\x95\x1a\x95\x1a\x95\x1a\x95\x1a\x95\x1a\x95\x1a\x95\x1a\x95\x1a\x95\x1a\x95\x1a\x95"
        "\x1a\x95\x1a\x8e\x52\x0c\x8c\x4c\xcc\x2c\xac\x6c\xec\x1c\x9c\x5c\xdc\x3c\xbc\x7c\xfc\x02\x82\x42\xc2\x22\xa2\x62"
        "\xe2\x12\x92\x52\xd2\x32\xb2\x72\xf2\x0a\x8a\x4a\xca\x2a\xaa\x6a\xea\x1a\x9a\x5a\xda\x3a\xba\x7a\xfa\x06\x86\x46"
        "\xc6\x26\xa6\x66\xe6\x16\x96\x56\xd6\x36\xb6\x76\xf6\x0e\x8e\x4e\xce\x2e\xae\x6e\xee\x1e\x9e\x5e\xde\x3e\xbe\x7e"
        "\xfe\x01\x81\x41\xc1\x21\xa1\x61\xe1\x11\x91\x51\xd1\x31\xb1\x71\xf1\x09\x89\x49\xc9\x29\xa9\x69\xe9\x19\x99\x59"
        "\xd9\x39\xb9\x79\xf9\x05\x85\x45\xc5\x25\xa5\x65\xe5\x15\x95\x55\xd5\x35\xb5\x75\xf5\x0d\x8d\x4d\xcd\x2d\xad\x6d"
        "\xed\x1d\x9d\x5d\xdd\x3d\xbd\x7d\xfd\x13\x26\x4e\x9a\x3c\x65\xea\xb4\xe9\x33\x66\xce\x9a\x3d\x67\xee\xbc\xf9\x0b"
        "\x16\x2e\x5a\xbc\x64\xe9\xb2\xe5\x2b\x56\xae\x5a\xbd\x66\xed\xba\xf5\x1b\x36\x6e\xda\xbc\x65\xeb\xb6\xed\x3b\x76"
        "\xee\xda\xbd\x67\xef\xbe\xfd\x07\x0e\x1e\x3a\x7c\xe4\xe8\xb1\xe3\x27\x4e\x9e\x3a\x7d\xe6\xec\xb9\xf3\x17\x2e\x5e"
        "\xba\x7c\xe5\xea\xb5\xeb\x37\x6e\xde\xba\x7d\xe7\xee\xbd\xfb\x0f\x1e\x3e\x7a\xfc\xe4\xe9\xb3\xe7\x2f\x5e\xbe\x7a"
        "\xfd\xe6\xed\xbb\xf7\x1f\x3e\x7e\xfa\xfc\xe5\xeb\xb7\xef\x3f\x7e\xfe\xfa\xfd\xe7\xef\xbf\xff\x00\x50\x4b\x01\x02"
        "\x14\x03\x14\x00\x00\x00\x00\x00\x00\x00\x21\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x04\x00\x00\x00"
        "\x00\x00\x00\x00\x00\x00\x00\x00\x80\x01\x00\x00\x00\x00\x78\x36\x34\x2f\x50\x4b\x01\x02\x14\x03\x14\x00\x00\x00"
        "\x00\x00\x6d\xb2\x93\x5d\xea\xe2\x66\x2b\x15\x00\x00\x00\x15\x00\x00\x00\x1a\x00\x00\x00\x00\x00\x00\x00\x00\x00"
        "\x00\x00\x80\x01\x22\x00\x00\x00\x78\x36\x34\x2f\x4c\x6f\x67\x56\x69\x65\x77\x65\x72\x2e\x76\x65\x72\x73\x69\x6f"
        "\x6e\x2e\x6a\x73\x6f\x6e\x50\x4b\x01\x02\x14\x03\x14\x00\x00\x00\x08\x00\x6d\xb2\x93\x5d\x6d\x57\x1f\x26\x56\x01"
        "\x00\x00\x18\x16\x00\x00\x11\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x80\x01\x6f\x00\x00\x00\x78\x36\x34\x2f"
        "\x4c\x6f\x67\x56\x69\x65\x77\x65\x72\x2e\x65\x78\x65\x50\x4b\x05\x06\x00\x00\x00\x00\x03\x00\x03\x00\xb9\x00\x00"
        "\x00\xf4\x01\x00\x00\x00\x00";
    const std::string_view data(kZip, sizeof(kZip) - 1);
    zip::Archive archive;
    std::wstring err;
    CHECK(archive.Open(data, err));
    CHECK_EQ(archive.entries().size(), std::size_t(3));
    CHECK(archive.entries()[0].isFolder());
    const zip::Entry* marker = archive.Find("X64\\logviewer.VERSION.json");
    CHECK(marker != nullptr);
    std::string out;
    if (marker) {
        CHECK(archive.Extract(*marker, out, err));
        CHECK_EQ(out, std::string(R"({"version":"1.0.0.9"})"));
    }
    const zip::Entry* exe = archive.Find("x64/LogViewer.exe");
    CHECK(exe != nullptr && exe->method == 8);
    if (exe) {
        std::string expected;
        for (int i = 0; i < 200; ++i) expected += "LogViewer update test line\n";
        for (int i = 0; i < 256; ++i) expected += static_cast<char>(i);
        CHECK(archive.Extract(*exe, out, err));
        CHECK(out == expected);
    }
    CHECK_EQ(zip::Crc32("123456789"), std::uint32_t(0xCBF43926));
    // Cut off: no end of central directory any more
    CHECK(!zip::Archive().Open(data.substr(0, data.size() - 10), err));
    // A flipped byte in the deflated data fails the CRC-32 or the inflater
    if (exe) {
        std::string damaged(data);
        damaged[static_cast<std::size_t>(exe->headerOffset) + 30 + 17 + 40] ^= 0x55;
        zip::Archive a;
        CHECK(a.Open(damaged, err));
        const zip::Entry* e = a.Find("x64/LogViewer.exe");
        CHECK(e && !a.Extract(*e, out, err));
    }
    CHECK(!zip::Archive().Open("not a zip", err));
}

static void testSelection() {
    // TSV fields: quote only with tab/line break/quote
    CHECK_EQ(tsvField("plain text"), std::string("plain text"));
    CHECK_EQ(tsvField("a\tb"), std::string("\"a\tb\""));
    CHECK_EQ(tsvField("say \"hi\""), std::string("\"say \"\"hi\"\"\""));
    CHECK_EQ(tsvField("l1\r\nl2"), std::string("\"l1\r\nl2\""));

    LogModel m;
    m.addFile(g_data / "ClipWatch.exe-Debug.log");
    m.poll();
    LogView v(m);
    v.setFilter(FilterState{});
    v.setSort({Column::Time, false});
    CHECK_EQ(v.size(), std::size_t(14));
    const std::vector<Column> cols = {Column::Line, Column::Time, Column::Level};

    Selection s;
    CHECK(s.empty());
    // Click on row 2, drag to 5, back to 3: the range shrinks again
    s.beginRange(v, 2, Column::Line, false);
    s.setRange(v, 2, kAllColumns);
    CHECK_EQ(s.entryCount(), std::size_t(1));
    s.setRange(v, 5, kAllColumns);
    CHECK_EQ(s.entryCount(), std::size_t(4));
    s.setRange(v, 3, kAllColumns);
    CHECK_EQ(s.entryCount(), std::size_t(2));
    CHECK(s.contains(v.entryAt(2)) && s.contains(v.entryAt(3)) && !s.contains(v.entryAt(4)));
    // Drag upwards beyond the anchor
    s.setRange(v, 0, kAllColumns);
    CHECK_EQ(s.entryCount(), std::size_t(3));
    CHECK(!s.contains(v.entryAt(3)));

    // Ctrl+click on row 8 and Ctrl+Shift to 9: second block
    s.beginRange(v, 8, Column::Line, true);
    s.setRange(v, 8, kAllColumns);
    s.setRange(v, 9, kAllColumns);
    CHECK_EQ(s.entryCount(), std::size_t(5));
    auto st = s.stats(v, cols, false);
    CHECK_EQ(st.rows, std::size_t(5));
    CHECK_EQ(st.blocks, std::size_t(2));
    CHECK_EQ(st.firstRow, std::size_t(0));
    CHECK_EQ(st.lastRow, std::size_t(9));
    CHECK_EQ(st.cells, std::size_t(15));
    CHECK(st.earliest && st.latest && st.span >= 0);

    // Ctrl+click on a selected one deselects
    s.beginRange(v, 1, Column::Line, true, true);
    s.setRange(v, 1, kAllColumns);
    CHECK_EQ(s.entryCount(), std::size_t(4));
    CHECK_EQ(s.stats(v, cols, false).blocks, std::size_t(3));

    // The selection belongs to entries: survives re-sorting
    const auto e8 = v.entryAt(8);
    s.commit();
    v.setSort({Column::Time, true});
    CHECK(s.contains(e8));
    CHECK_EQ(s.stats(v, cols, false).rows, std::size_t(4));

    // Filtering removes what is invisible
    auto f = FilterState{};
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("DEBUG");
    v.setFilter(f);
    s.retainVisible(v);
    CHECK_EQ(s.entryCount(), s.stats(v, cols, false).rows);
    v.setFilter(FilterState{});
    v.setSort({Column::Time, false});

    // Copy: rows with all columns, optionally with header
    s.clear();
    s.beginRange(v, 0, Column::Line, false);
    s.setRange(v, 1, kAllColumns);
    std::string tsv = s.toTsv(v, cols, false, false, LogFormat::Tsv);
    CHECK_EQ(tsv, v.cellText(0, Column::Line) + "\t" + v.cellText(0, Column::Time) + "\t" + v.cellText(0, Column::Level) +
                      "\r\n" + v.cellText(1, Column::Line) + "\t" + v.cellText(1, Column::Time) + "\t" +
                      v.cellText(1, Column::Level));
    tsv = s.toTsv(v, cols, false, true, LogFormat::Tsv);
    CHECK_EQ(tsv.substr(0, tsv.find("\r\n")), std::string("Line\tTime\tLevel"));

    // Cells: rectangle row 0..1 x Time..Level, plus a single cell (row 3, Line)
    s.clear();
    const ColumnMask tl = static_cast<ColumnMask>(columnBit(Column::Time) | columnBit(Column::Level));
    s.beginRange(v, 0, Column::Time, false);
    s.setRange(v, 1, tl);
    s.beginRange(v, 3, Column::Line, true);
    s.setRange(v, 3, columnBit(Column::Line));
    CHECK(s.contains(v.entryAt(0), Column::Time) && !s.contains(v.entryAt(0), Column::Line));
    st = s.stats(v, cols, true);
    CHECK_EQ(st.rows, std::size_t(3));
    CHECK_EQ(st.cells, std::size_t(5));
    CHECK_EQ(st.columns, columnMask(cols));
    tsv = s.toTsv(v, cols, true, true, LogFormat::Tsv);
    CHECK_EQ(tsv, "Line\tTime\tLevel\r\n\t" + v.cellText(0, Column::Time) + "\t" + v.cellText(0, Column::Level) +
                      "\r\n\t" + v.cellText(1, Column::Time) + "\t" + v.cellText(1, Column::Level) + "\r\n" +
                      v.cellText(3, Column::Line) + "\t\t");
    // only one column selected -> copy only that one
    s.clear();
    s.beginRange(v, 0, Column::Time, false);
    s.setRange(v, 2, columnBit(Column::Time));
    tsv = s.toTsv(v, cols, true, false, LogFormat::Tsv);
    CHECK_EQ(tsv, v.cellText(0, Column::Time) + "\r\n" + v.cellText(1, Column::Time) + "\r\n" + v.cellText(2, Column::Time));
    // Deselect cells by Ctrl+click
    s.beginRange(v, 1, Column::Time, true, true);
    s.setRange(v, 1, columnBit(Column::Time));
    CHECK_EQ(s.entryCount(), std::size_t(2));
    CHECK(!s.contains(v.entryAt(1)));
}

// ------------------------------------------------------------- Clear view --

static void testClearView() {
    fs::path dir = fs::temp_directory_path() / "lv_tests_clear";
    fs::create_directories(dir);
    const std::string hdr = "Zeit\tProzess\tThread\tLogLevel\tDuration(ms)\tMessage\tFunction\tLogSource\tDetail\tCallstack\r\n";
    auto line = [](const char* t, const char* lvl, const char* msg) {
        return std::string(t) + "\t1 (A)\t1\t" + lvl + "\t\t" + msg + "\tf\tx\t\t\r\n";
    };
    const fs::path a = dir / "A.exe-Debug.log", b = dir / "B.exe-Debug.log";
    writeAll(a, hdr + line("10:00:00.000", "INFO", "a1") + line("10:00:01.000", "ERROR", "a2"));
    writeAll(b, hdr + line("10:00:00.500", "INFO", "b1"));

    LogDocument doc({a, b});
    auto pump = [&] {
        for (std::uint16_t s = 0; s < doc.model().sourceCount(); ++s)
            for (;;) {
                auto bt = doc.model().reader(s).readNew();
                bool more = bt.more();
                doc.apply(s, std::move(bt));
                if (!more) break;
            }
        if (!doc.paused) doc.flush();
    };
    pump();
    CHECK_EQ(doc.view().size(), std::size_t(3));
    CHECK(!doc.cleared());

    // Clear: nothing visible, the file is untouched, new lines appear
    doc.clearView();
    CHECK(doc.cleared());
    CHECK_EQ(doc.clearedCount(), std::size_t(3));
    CHECK_EQ(doc.view().size(), std::size_t(0));
    CHECK_EQ(readAll(a).size(), (hdr + line("10:00:00.000", "INFO", "a1") + line("10:00:01.000", "ERROR", "a2")).size());
    writeAll(a, line("10:00:02.000", "INFO", "a3"), true);
    writeAll(b, line("10:00:02.500", "INFO", "b2"), true);
    pump();
    CHECK_EQ(doc.view().size(), std::size_t(2));
    CHECK_EQ(doc.view().cellText(0, Column::Message), std::string("b2"));   // newest first
    CHECK_EQ(doc.view().cellText(1, Column::Message), std::string("a3"));

    // Filter changes and resetting the filters do not bring cleared entries back
    FilterState f = FilterState{};
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("ERROR");
    CHECK(doc.setFilter(f));
    CHECK_EQ(doc.view().size(), std::size_t(2));
    CHECK(doc.setFilter(FilterState{}));
    CHECK_EQ(doc.view().size(), std::size_t(2));

    // Paused: entries read but not yet shown are cleared too
    doc.paused = true;
    writeAll(a, line("10:00:03.000", "INFO", "a4"), true);
    pump();
    CHECK(doc.hasPending());
    doc.clearView();
    CHECK(!doc.hasPending());
    CHECK_EQ(doc.view().size(), std::size_t(0));
    doc.paused = false;
    writeAll(a, line("10:00:04.000", "INFO", "a5"), true);
    pump();
    CHECK_EQ(doc.view().size(), std::size_t(1));
    CHECK_EQ(doc.view().cellText(0, Column::Message), std::string("a5"));

    // Rotation of A: its old entries are dropped, the boundary moves with them;
    // A's new content is visible, B stays cleared
    const std::size_t clearedBefore = doc.clearedCount();
    writeAll(a, hdr + line("11:00:00.000", "INFO", "r1"));
    pump();
    CHECK_EQ(doc.clearedCount(), clearedBefore - 4);   // a1..a4 were below the boundary
    CHECK_EQ(doc.view().size(), std::size_t(1));
    CHECK_EQ(doc.view().cellText(0, Column::Message), std::string("r1"));

    // Show all
    doc.showAll();
    CHECK(!doc.cleared());
    CHECK_EQ(doc.view().size(), doc.model().size());
    CHECK_EQ(doc.view().size(), std::size_t(3));   // b1, b2, r1

    // Reload shows everything again
    doc.clearView();
    doc.reset();
    pump();
    CHECK(!doc.cleared());
    CHECK_EQ(doc.view().size(), std::size_t(3));
}

/// Default sort order: by line for one file (logs past midnight), by time for merged logs.
static void testDefaultSort() {
    fs::path dir = fs::temp_directory_path() / "lv_tests_defaultsort";
    fs::create_directories(dir);
    const std::string hdr = "Zeit\tProzess\tThread\tLogLevel\tDuration(ms)\tMessage\tFunction\tLogSource\tDetail\tCallstack\r\n";
    // Time without date: after midnight the time is smaller than before
    writeAll(dir / "A.exe-Debug.log", hdr + "23:59:58.000\t1 (A)\t1\tINFO\t\tevening\tf\tx\t\t\r\n" +
                                          "00:00:01.000\t1 (A)\t1\tINFO\t\tmorning\tf\tx\t\t\r\n");
    writeAll(dir / "B.exe-Debug.log", hdr + "10:00:00.500\t2 (B)\t2\tDEBUG\t\tb1\tg\ty\t\t\r\n");

    CHECK(defaultSort(1) == (SortState{Column::Line, true}));
    CHECK(defaultSort(2) == (SortState{Column::Time, true}));
    CHECK(SortState{} == defaultSort(1));

    LogDocument a({dir / "A.exe-Debug.log"});
    a.model().poll();
    a.view().rebuild();
    CHECK(a.view().sort() == defaultSort(1));
    CHECK_EQ(a.view().size(), std::size_t(2));
    CHECK_EQ(a.view().cellText(0, Column::Message), std::string("morning"));   // last line on top
    CHECK_EQ(a.view().cellText(1, Column::Message), std::string("evening"));

    // Merging: the default order becomes "by time", splitting again "by line"
    CHECK(a.addFiles({dir / "B.exe-Debug.log"}));
    a.reset();
    CHECK(a.view().sort() == defaultSort(2));
    CHECK(a.removeFile(dir / "B.exe-Debug.log"));
    a.reset();
    CHECK(a.view().sort() == defaultSort(1));

    // A chosen order stays
    a.view().setSort({Column::Message, false});
    CHECK(a.addFiles({dir / "B.exe-Debug.log"}));
    a.reset();
    CHECK(a.view().sort() == (SortState{Column::Message, false}));

    // Given explicitly: taken as is; merged from the start: by time
    LogDocument b({dir / "A.exe-Debug.log"}, {}, {}, SortState{Column::Time, false});
    CHECK(b.view().sort() == (SortState{Column::Time, false}));
    LogDocument c({dir / "A.exe-Debug.log", dir / "B.exe-Debug.log"});
    CHECK(c.view().sort() == defaultSort(2));
    fs::remove_all(dir);
}

static void testTextSearch() {
    std::string err;
    auto make = [&](std::string t, bool matchCase, bool wholeWord, bool regex) {
        return TextSearch::make(std::move(t), SearchOptions{matchCase, wholeWord, regex}, err);
    };
    CHECK(!make("", false, false, false));
    CHECK(!make("(", false, false, true));
    CHECK(!err.empty());

    // Plain, ignoring case; positions in the original text (also after umlauts)
    auto s = make("hotkey", false, false, false);
    auto r = s->find("Global HotKey, \xC3\x84 hotkey");
    CHECK_EQ(r.size(), std::size_t(2));
    CHECK_EQ(r[0].first, std::size_t(7));
    CHECK_EQ(r[1].first, std::size_t(18));
    s = make("\xC3\xA4rger", false, false, false);   // "ärger" finds "Ärger"
    CHECK(s->contains("Viel \xC3\x84rger"));

    // Match case
    s = make("HotKey", true, false, false);
    CHECK(s->contains("Global HotKey"));
    CHECK(!s->contains("Global hotkey"));

    // Whole word
    s = make("key", false, true, false);
    CHECK(!s->contains("hotkey"));
    CHECK(s->contains("hot key."));
    CHECK(s->contains("key"));
    CHECK(!s->contains("key_1"));
    CHECK_EQ(s->find("key keys key").size(), std::size_t(2));

    // Regex, with case and whole word
    s = make("clip(board)?", false, false, true);
    CHECK_EQ(s->find("ClipBoard clip").size(), std::size_t(2));
    s = make("Clip", true, true, true);
    CHECK(!s->contains("ClipBoard clip"));
    CHECK(s->contains("a Clip."));
    s = make("x*", false, false, true);   // only empty matches: nothing to mark
    CHECK(s->find("abc").empty());

    // Rows of a log: the same columns as the filter (detail yes, callstack no)
    LogModel m;
    m.addFile(g_data / "ClipWatch.exe-Debug.log");
    m.poll();
    auto count = [&](const std::shared_ptr<const TextSearch>& t) {
        std::size_t n = 0;
        for (const auto& e : m.entries()) n += t->matches(e, m) ? 1 : 0;
        return n;
    };
    CHECK_EQ(count(make("HOTKEY", false, false, false)), std::size_t(1));
    CHECK_EQ(count(make("HOTKEY", true, false, false)), std::size_t(0));
    CHECK_EQ(count(make("hotkey", true, false, false)), std::size_t(1));
    CHECK_EQ(count(make("Win+Alt+X", true, false, false)), std::size_t(1));
    CHECK_EQ(count(make("RtlUserThreadStart", false, false, false)), std::size_t(0));
    CHECK_EQ(count(make("Clipboard (formats|image)", false, false, true)), std::size_t(3));
    CHECK_EQ(count(make("clipboard (formats|image)", true, false, true)), std::size_t(0));
    CHECK_EQ(count(make("Clip", false, true, false)), std::size_t(0));   // only as part of ClipWatch, Clipboard

    // "Show only matches": a view with a row search, kept by the document across reset()
    LogView v(m);
    v.setFilter(FilterState{});
    v.setRowSearch(make("hotkey", false, false, false));
    CHECK_EQ(v.size(), std::size_t(1));
    v.setRowSearch(nullptr);
    CHECK_EQ(v.size(), std::size_t(14));

    LogDocument d({g_data / "ClipWatch.exe-Debug.log"});
    d.model().poll();
    d.flush();
    d.view().rebuild();
    d.setRowSearch(make("hotkey", false, false, false));
    CHECK_EQ(d.view().size(), std::size_t(1));
    d.reset();
    CHECK(d.view().rowSearch() != nullptr);

    // Saved as a filter rule (disk button): match case and whole word survive the text form
    auto rule = FilterNode::text("Key", false);
    rule.matchCase = true;
    rule.wholeWord = true;
    CHECK_EQ(serialize(rule), std::string("text \"Key\" case word"));
    auto back = parseFilter(serialize(rule));
    CHECK(back && *back == rule);
    auto onlyWord = parseFilter("not regex \"x\" word");
    CHECK(onlyWord && onlyWord->wholeWord && !onlyWord->matchCase && onlyWord->negate && onlyWord->regex);
    CHECK(describe(rule).find("(Aa, W)") != std::string::npos);
    FilterState fs;
    fs.rules.push_back(FilterNode::text("hotkey"));
    fs.rules.back().matchCase = true;
    v.setFilter(fs);
    CHECK_EQ(v.size(), std::size_t(1));
    fs.rules.back().pattern = "HOTKEY";
    v.setFilter(fs);
    CHECK_EQ(v.size(), std::size_t(0));
    fs.rules.back() = FilterNode::text("Clip");
    fs.rules.back().wholeWord = true;
    v.setFilter(fs);
    CHECK_EQ(v.size(), std::size_t(0));

    // Editing a rule in the search bar suspends it in the view; the other parts keep filtering
    fs = FilterState{};
    fs.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("DEBUG");
    fs.rules.push_back(FilterNode::text("hotkey"));
    v.setFilter(fs);
    CHECK_EQ(v.size(), std::size_t(1));
    v.setSuspended(LogView::Suspended{false, {0}});
    CHECK_EQ(v.size(), std::size_t(7));          // only the level filter
    CHECK(v.filter() == fs);                      // the filter itself is unchanged
    v.setFilter(fs);                              // stays suspended across filter changes
    CHECK_EQ(v.size(), std::size_t(7));
    v.setSuspended(LogView::Suspended{false, {5}});   // no such rule: nothing suspended
    CHECK_EQ(v.size(), std::size_t(1));
    fs.search = "hotkey";
    fs.rules.clear();
    v.setFilter(fs);
    v.setSuspended(LogView::Suspended{true, {}});
    CHECK_EQ(v.size(), std::size_t(7));
    v.setSuspended(std::nullopt);
    CHECK_EQ(v.size(), std::size_t(1));
}

static void testEditorCommand() {
    // Placeholders, case-insensitive; forward slashes become backslashes
    CHECK_EQ(expandEditorCommand(R"(code -g "{file}:{line}:{column}")", "D:/App/src/Main.cpp", 193),
             std::string(R"(code -g "D:\App\src\Main.cpp:193:1")"));
    CHECK_EQ(expandEditorCommand(R"(x "{Folder}" {NAME} -n{line} -c{column})", R"(D:\App\src\Main.cpp)", 7, 3),
             std::string(R"(x "D:\App\src" Main.cpp -n7 -c3)"));
    // Unknown placeholders and lone braces stay; line below 1 becomes 1
    CHECK_EQ(expandEditorCommand("a {nope} { {line", "f.cpp", 0), std::string("a {nope} { {line"));
    CHECK_EQ(expandEditorCommand("{line}", "f.cpp", 0), std::string("1"));
    CHECK_EQ(expandEditorCommand("[{folder}] {name}", "f.cpp", 1), std::string("[] f.cpp"));

    // LogSource with only a file name: the full path comes from the callstack
    const std::string cs = "1  # minflyout.exe  mfly::DialogLog  D:\\App\\src\\DialogLog.cpp(10)\r"
                           "2  # minflyout.exe  mfly::AppController::HandleMouseMove  D:/App/src/AppController.cpp(193)\r"
                           "3  # user32.dll  DispatchMessageWorker";
    CHECK_EQ(findInCallstack("AppController.cpp", cs), std::string("D:/App/src/AppController.cpp"));
    CHECK_EQ(findInCallstack("appcontroller.CPP", cs), std::string("D:/App/src/AppController.cpp"));
    CHECK_EQ(findInCallstack("src\\AppController.cpp", cs), std::string("D:/App/src/AppController.cpp"));
    CHECK_EQ(findInCallstack("Log.cpp", cs), std::string());   // not DialogLog.cpp
    CHECK_EQ(findInCallstack("", cs), std::string());
    CHECK_EQ(findInCallstack("Main.cpp", ""), std::string());
}

int main(int argc, char** argv) {
    // Test data: argument, otherwise LV_TEST_DATA (CMake), otherwise "data" next to the EXE (the VS project copies it there)
    if (argc > 1) g_data = argv[1];
#ifdef LV_TEST_DATA
    else g_data = LV_TEST_DATA;
#else
    else g_data = fs::absolute(fs::path(argv[0])).parent_path() / "data";
#endif
    testSampleParse();
    testSwappedDurationMessage();
    testChunkedFeedIsIdentical();
    testTsvLineEnds();
    testBrServer();
    testSqlite();
    testTextLog();
    testEncodings();
    testView();
    testTextSearch();
    testTailingAndRotation();
    testMultiFileMerge();
    testChunkedReadProgress();
    testMisc();
    testFilterRules();
    testFilterSerialize();
    testFilterEditing();
    testQuickParts();
    testDocuments();
    testLogNames();
    testDefaultSort();
    testClearView();
    testRecentFiles();
    testFilterMove();
    testFilterCombineMove();
    testFilterStateText();
    testRecentFilters();
    testSplitAndReorder();
    testPrettyPrinters();
    testEfSoap();
    testEfRest();
    testEfChunked();
    testEfTailing();
    testJson();
    testGitHubRelease();
    testUnzip();
    testSelection();
    testEditorCommand();
    std::cout << g_ok << " ok, " << g_fail << " failed\n";
    return g_fail ? 1 : 0;
}
