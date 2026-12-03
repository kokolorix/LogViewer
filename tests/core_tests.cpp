// Minimal-Tests ohne Framework (laesst sich spaeter 1:1 nach GoogleTest/Catch2 portieren).
#include "../src/core/Callstack.h"
#include "../src/core/Document.h"
#include "../src/core/EfConnector.h"
#include "../src/core/Filter.h"
#include "../src/core/Json.h"
#include "../src/core/RecentFiles.h"
#include "../src/core/LogView.h"
#include "../src/core/Selection.h"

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
    // nur BMP, reicht fuer Tests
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

    // Callstack mit nacktem CR als Frame-Trenner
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

    // Gleiche Frames, wenn alles auf einer Zeile steht (fCS-Fallback)
    auto oneLine = parseCallstack("1  # A.exe  f  x.cpp(1) 2  # B.dll  g");
    CHECK_EQ(oneLine.size(), std::size_t(2));
    CHECK_EQ(oneLine[1].module, std::string("B.dll"));
}

// infraDATA schreibt "Message<TAB>Duration(ms)" in den Header, die Daten aber als
// Duration, Message. Die Spalten muessen am Inhalt erkannt und getauscht werden.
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

    // einziger Eintrag mit Dauer
    std::size_t withDuration = 0;
    for (std::size_t i = 0; i < m.size(); ++i) {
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

    // Korrekter Header (ClipWatch) wird nicht angetastet, auch wenn die ersten
    // Zeilen noch nichts entscheiden (Dauer und Meldung leer).
    std::string ok = "Zeit\tProzess\tThread\tLogLevel\tDuration(ms)\tMessage\n"
                     "10:00:00.000\t1\t2\tINFO\t\t\n"
                     "10:00:00.001\t1\t2\tINFO\t5\thallo\n"
                     "10:00:00.002\t1\t2\tINFO\t7\t3\n";
    auto a = feedAll(ok, 7);
    CHECK_EQ(a.size(), std::size_t(3));
    CHECK_EQ(a[1].field(Field::Message), std::string_view("hallo"));
    CHECK_EQ(a[2].field(Field::Message), std::string_view("3"));
    CHECK_EQ(a[2].duration, 7.0);

    // Vertauschter Header, Entscheidung erst in der zweiten Zeile, gilt danach fest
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

static void testEncodings() {
    const std::string umlaut = "Gr\xC3\xB6\xC3\x9F" "e \xE2\x82\xAC";   // "Größe €" in UTF-8
    const std::string hdr = "Zeit\tProzess\tThread\tLogLevel\tDuration(ms)\tMessage\r\n";
    const std::string rec = "10:00:00.000\tp\tt\tINFO\t\t\"" + umlaut + "\"\r\n";

    // UTF-8 ohne BOM
    {
        CHECK(detectEncoding(hdr + rec) == Encoding::Utf8);
        auto es = feedAll(hdr + rec, 5);
        CHECK_EQ(es.size(), std::size_t(1));
        CHECK_EQ(std::string(es[0].field(Field::Message)), umlaut);
    }
    // UTF-8 mit BOM
    {
        std::string s = "\xEF\xBB\xBF" + hdr + rec;
        CHECK(detectEncoding(s) == Encoding::Utf8Bom);
        auto es = feedAll(s, 1);
        CHECK_EQ(es.size(), std::size_t(1));
        CHECK_EQ(std::string(es[0].field(Field::Message)), umlaut);
    }
    // UTF-16 LE mit und ohne BOM
    for (bool bom : {true, false}) {
        std::string s = toUtf16LE(hdr + rec, bom);
        CHECK(detectEncoding(s) == Encoding::Utf16LE);
        auto es = feedAll(s, 3); // ungerade Chunkgroesse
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
    // ASCII-Anfang, Umlaute erst spaeter (Tailing): muss trotzdem UTF-8 werden
    {
        SourceReader r("mem.log", "mem", 0);
        auto b1 = r.feed(hdr, false);
        CHECK(*r.encoding() == Encoding::Ascii);
        auto b2 = r.feed(rec, false);
        CHECK(*r.encoding() == Encoding::Utf8);
        CHECK_EQ(b2.entries.size(), std::size_t(1));
        CHECK_EQ(std::string(b2.entries[0].field(Field::Message)), umlaut);
    }
    // Suche ist case-insensitiv auch fuer Umlaute
    CHECK_EQ(toLowerUtf8("GR\xC3\x96SSE \xC3\x84"), std::string("gr\xC3\xB6sse \xC3\xA4"));
}

static void testView() {
    LogModel m;
    m.addFile(g_data / "ClipWatch.exe-Debug.log");
    m.poll();
    LogView v(m);
    v.setFilter(FilterState::defaults());

    // Standard: neueste zuoberst, bei gleicher Zeit hoehere Zeile zuerst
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

    auto f = FilterState::defaults();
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
    CHECK_EQ(v.size(), std::size_t(14)); // ungueltige Regex filtert nicht

    f = FilterState::defaults();
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("DEBUG");
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(7));

    // Suche im Detail, aber nicht im Callstack
    f = FilterState::defaults();
    f.search = "win+alt+x";
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(1));
    f.search = "RtlUserThreadStart";
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(0));

    // Filterwerte fuer Popup
    auto vals = v.distinctValues(FilterColumn::Level);
    CHECK_EQ(vals.size(), std::size_t(2));
    CHECK_EQ(vals[0].value, std::string("DEBUG"));
    CHECK_EQ(vals[0].count, std::size_t(7));

    // rowOf (Selektion nach Neusortierung halten)
    v.setFilter(FilterState::defaults());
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
    // Erster Teil endet mitten im Datensatz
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

    // appendFrom liefert dieselbe Reihenfolge wie rebuild
    std::vector<std::uint32_t> inc;
    for (std::size_t i = 0; i < v.size(); ++i) inc.push_back(v.entryAt(i));
    v.rebuild();
    bool same = true;
    for (std::size_t i = 0; i < v.size(); ++i) same &= inc[i] == v.entryAt(i);
    CHECK(same);

    // Nichts Neues
    r = m.poll();
    CHECK_EQ(r.added, std::size_t(0));

    // Rotation: Datei neu mit weniger Inhalt
    auto firstTwo = raw.substr(0, raw.find("18:49:29.112\t12844 (ClipWatch)\t19972 (MainThread)\tINFO\t\t\"Theme switched"));
    writeAll(p, firstTwo);
    r = m.poll();
    CHECK(r.invalidated);
    v.rebuild();
    CHECK_EQ(m.size(), std::size_t(2));
    CHECK_EQ(v.size(), std::size_t(2));
    CHECK_EQ(m.levelCounts()[Level::Info], std::size_t(1));

    // Neu angelegte TRACE-Werte sind sofort ausgeblendet (Ausschluss per Name)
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
    auto f = FilterState::defaults();
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)].clear();
    v.setFilter(f);
    v.setSort({Column::Time, false});
    std::string order;
    for (std::size_t i = 0; i < v.size(); ++i) order += v.cellText(i, Column::Message) + ",";
    CHECK_EQ(order, std::string("s1,c1,s2,c2,"));
    CHECK_EQ(v.cellText(1, Column::File), std::string("Client"));

    // Quellfilter (Buttons im Header)
    f.excluded[static_cast<std::size_t>(FilterColumn::Source)].insert("Client");
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(2));

    // Volltextsuche findet Datei-Tag
    f = FilterState::defaults();
    f.search = "client";
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(1)); // c2 ist TRACE -> ausgeblendet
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

    // poll() liest trotz kleiner Bloecke alles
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

    // Datei ohne Header -> Standardreihenfolge
    auto es = feedAll("10:00:00.000\tp\tt\tERROR\t5\tmsg\r\n", 100);
    CHECK_EQ(es.size(), std::size_t(1));
    CHECK(es[0].level == Level::Error);
    CHECK_EQ(es[0].line, 1u);

    // Header in anderer Reihenfolge / mit unbekannter Spalte
    es = feedAll("Message\tFoo\tLogLevel\tZeit\n\"a\"\"b\"\tx\tDEBUG\t10:00:00\n", 100);
    CHECK_EQ(es.size(), std::size_t(1));
    CHECK_EQ(std::string(es[0].field(Field::Message)), std::string("a\"b"));
    CHECK(es[0].level == Level::Debug);
    CHECK_EQ(es[0].timeKey, std::int64_t(36'000'000));
}

// ------------------------------------------------------------- Filterbaum --

static std::size_t countWith(LogView& v, std::vector<FilterNode> rules, FilterState base = FilterState::defaults()) {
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
    // mehrere Regeln sind UND-verknuepft
    CHECK_EQ(countWith(v, {level({"INFO"}), N::text("hotkey")}), std::size_t(1));

    // deaktiviert / leer -> keine Einschraenkung (auch nicht negiert)
    auto off = level({"INFO"});
    off.enabled = false;
    CHECK_EQ(countWith(v, {off}), std::size_t(14));
    CHECK_EQ(countWith(v, {N::group(Combine::Or, {}, true)}), std::size_t(14));
    CHECK_EQ(countWith(v, {N::group(Combine::Or, {off, N::text("hotkey")})}), std::size_t(1));

    // ungueltige Regex in einer Regel: Fehler melden, Regel ignorieren
    auto f = FilterState::defaults();
    f.rules = {N::text("(", true)};
    std::string err;
    CHECK(!v.setFilter(f, &err));
    CHECK(err.rfind("Filter: ", 0) == 0);
    CHECK_EQ(v.size(), std::size_t(14));

    // Regeln + Schnellfilter == gleichwertiger Schnellfilter
    f = FilterState::defaults();
    f.search = "clipboard";
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("DEBUG");
    v.setFilter(f);
    const std::size_t expected = v.size();
    CHECK(expected > 0);
    f = FilterState::defaults();
    f.search = "clipboard";
    CHECK_EQ(countWith(v, {level({"INFO"})}, f), expected);

    // Wert, der erst beim Tailing im Pool auftaucht, wird von einer Regel erkannt
    fs::path dir = fs::temp_directory_path() / "lv_tests_rules";
    fs::create_directories(dir);
    fs::path p = dir / "Rules.exe-Debug.log";
    const std::string hdr = "Zeit\tProzess\tThread\tLogLevel\tDuration(ms)\tMessage\tFunction\tLogSource\tDetail\tCallstack\r\n";
    writeAll(p, hdr + "10:00:00.000\t1 (S)\t1\tINFO\t\ta\tf\tx\t\t\r\n");
    LogModel m2;
    m2.addFile(p);
    m2.poll();
    LogView v2(m2);
    f = FilterState::defaults();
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

    // Leerraum, Grossschreibung, "not" vor der Spalte, Steuerzeichen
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
    CHECK(!parseFilter("12:00 ERROR something", &err)); // normaler Text in der Zwischenablage

    // Anzeigetexte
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

    // a AND-kombiniert mit x -> and(a, x); nochmal AND -> angehaengt; OR -> neue Gruppe
    auto p = combineAt(rules, {0}, t("x"), Combine::And);
    CHECK(p && *p == FilterPath{0});
    CHECK_EQ(serialize(rules[0]), std::string("and(text \"a\", text \"x\")"));
    combineAt(rules, {0}, t("y"), Combine::And);
    CHECK_EQ(rules[0].children.size(), std::size_t(3));
    combineAt(rules, {0, 1}, t("z"), Combine::Or);
    CHECK_EQ(serialize(rules[0]), std::string("and(text \"a\", or(text \"x\", text \"z\"), text \"y\")"));

    // b mit naechstem (c) per OR
    CHECK(combineWithNext(rules, {1}, Combine::Or));
    CHECK_EQ(rules.size(), std::size_t(2));
    CHECK_EQ(serialize(rules[1]), std::string("or(text \"b\", text \"c\")"));
    CHECK(!combineWithNext(rules, {1}, Combine::Or)); // kein Nachfolger

    // Entfernen: Gruppe mit einem Kind wird aufgeloest, NOT wandert mit
    rules[1].negate = true;
    CHECK(removeAt(rules, {1, 0}));
    CHECK_EQ(serialize(rules[1]), std::string("not text \"c\""));
    CHECK(removeAt(rules, {0, 1, 1}));
    CHECK_EQ(serialize(rules[0]), std::string("and(text \"a\", text \"x\", text \"y\")"));
    CHECK(!removeAt(rules, {5}));
    CHECK(!removeAt(rules, {1, 0})); // kein Gruppenknoten

    // Gruppe aufloesen: AND in der (AND-)Wurzel ja, OR nein
    CHECK(ungroupAt(rules, {0}));
    CHECK_EQ(rules.size(), std::size_t(4));
    rules = {N::group(Combine::Or, {t("a"), t("b")})};
    CHECK(!ungroupAt(rules, {0}));
    rules[0].negate = true;
    CHECK(!ungroupAt(rules, {0}));

    // Leere Gruppe nach dem Entfernen wird mit entfernt
    rules = {N::group(Combine::Or, {N::group(Combine::And, {t("a")})})};
    CHECK(removeAt(rules, {0, 0, 0}));
    CHECK(rules.empty());

    // Einfuegen: AND-Gruppe wird aufgeloest, OR bleibt
    rules.clear();
    appendRule(rules, N::group(Combine::And, {t("a"), t("b")}));
    appendRule(rules, N::group(Combine::Or, {t("c"), t("d")}));
    CHECK_EQ(rules.size(), std::size_t(3));
    CHECK(nodeAt(rules, {2, 1}) && nodeAt(rules, {2, 1})->pattern == "d");
    CHECK(nodeAt(rules, {0, 0}) == nullptr);
}

static void testQuickParts() {
    auto f = FilterState::defaults();
    auto parts = quickParts(f);
    CHECK_EQ(parts.size(), std::size_t(1)); // TRACE ausgeblendet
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

    // Pinnen: wird erste Regel, Schnellfilter ist danach leer
    auto idx = pinQuickPart(f, parts[0]);
    CHECK_EQ(idx, std::size_t(0));
    CHECK(f.search.empty());
    CHECK_EQ(f.rules.size(), std::size_t(2));
    CHECK_EQ(serialize(f.rules[0]), std::string("regex \"hot\""));
    clearQuickPart(f, parts[2]);
    CHECK(f.excluded[static_cast<std::size_t>(FilterColumn::Thread)].empty());
    CHECK_EQ(quickParts(f).size(), std::size_t(1));
}

// ---------------------------------------------------- Offene Logs / Workspace --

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

    // Filter, Sortierung, Position von A setzen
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
    CHECK(b.view().filter().rules.empty());   // neues Log: Standardfilter

    // Zurueck zu A: Zustand unveraendert
    CHECK(ws.activate(a.id()));
    CHECK(ws.active() == &a);
    CHECK_EQ(a.view().size(), std::size_t(1));
    CHECK(a.view().sort().column == Column::Message);
    CHECK(a.anchor.selected && *a.anchor.selected == 1u);

    // Neu laden behaelt Filter + Sortierung, setzt die Position zurueck
    a.reset();
    a.model().poll();
    a.view().rebuild();
    CHECK_EQ(a.view().size(), std::size_t(1));
    CHECK(a.view().sort().column == Column::Message);
    CHECK(!a.anchor.selected);

    // Dateien hinzufuegen (zusammenfuehren), Duplikate ignorieren
    CHECK(!a.addFiles({dir / "A.exe-Debug.log"}));
    CHECK(!a.addFiles({dir / "." / "A.exe-Debug.log"}));
    CHECK(a.addFiles({dir / "B.exe-Debug.log"}));
    a.reset();
    a.model().poll();
    CHECK(a.model().multiFile());
    CHECK_EQ(a.title(), std::string("A.exe-Debug.log + B.exe-Debug.log"));

    // Erneutes Oeffnen findet nur Logs, die genau aus dieser Datei bestehen
    CHECK(ws.findSingleFile(dir / "B.exe-Debug.log") == &b);
    CHECK(ws.findSingleFile(dir / "A.exe-Debug.log") == nullptr);

    // Pause / Batches: neue Eintraege erst mit flush() in der Sicht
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
    // ungueltige Regex wird gemerkt
    auto cf = c.view().filter();
    cf.search = "(";
    cf.regex = true;
    CHECK(!c.setFilter(cf));
    CHECK(!c.regexError().empty());

    // Schliessen: Nachbar wird aktiv, zyklisches Weiterschalten
    auto& d = ws.add(std::make_unique<LogDocument>(std::vector<fs::path>{dir / "A.exe-Debug.log"}), false);
    CHECK(ws.active() == &a);
    CHECK(ws.activate(b.id()));
    const unsigned bId = b.id(), dId = d.id(), aId = a.id();
    CHECK(ws.close(bId));                         // b war in der Mitte -> d (rechts davon)
    CHECK(ws.active() && ws.active()->id() == dId);
    ws.activateNext(1);
    CHECK(ws.active()->id() == aId);
    ws.activateNext(-1);
    CHECK(ws.active()->id() == dId);
    CHECK(ws.close(dId));                         // letztes -> linker Nachbar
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

    // erneut oeffnen -> nach vorne, keine Duplikate (auch andere Reihenfolge/Schreibweise)
    r.touch({dir / "." / "b.log"});
    CHECK_EQ(r.size(), std::size_t(3));
    CHECK_EQ(RecentFiles::label(r[0]), std::string("b.log"));
    r.touch({c, a});
    CHECK_EQ(r.size(), std::size_t(3));
    CHECK_EQ(RecentFiles::label(r[0]), std::string("c.log + a.log"));

    // Maximum: aeltester faellt raus
    r.touch({gone});
    CHECK_EQ(r.size(), std::size_t(3));
    CHECK_EQ(RecentFiles::label(r[0]), std::string("gone.log"));
    CHECK_EQ(RecentFiles::label(r[2]), std::string("b.log"));
    CHECK(sameFile(r[0][0], gone)); // absolut gespeichert

    // Serialisierung (inkl. Umlaut) und Laden mit kleinerem Maximum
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

    // nicht mehr vorhandene Dateien entfernen; Eintrag bleibt, solange eine Datei existiert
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
    CHECK_EQ(xmlLeafValues("<a><b>1</b></a>", "Body"), std::string("1")); // ohne Body: alles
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

    // Zeile = Zeile des <Log>-Elements der Abfrage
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

    // Entities in Argumenten, "0,03" -> 0.03, SOAP-Fault -> ERROR
    CHECK_EQ(fieldOf(m, 16, Field::Message), std::string("1 12 Muster & Co Bahnhofstrasse*"));
    CHECK_EQ(fieldOf(m, 16, Field::Duration), std::string("0.03"));
    CHECK_EQ(fieldOf(m, 16, Field::Status), std::string("Fault"));
    CHECK(byLine(m, 16)->level == Level::Error);

    // Abfrage ohne Antwort (naechste Abfrage folgt) und laufende Abfrage am Dateiende
    CHECK_EQ(fieldOf(m, 22, Field::Function), std::string("GetObjektzuord"));
    CHECK_EQ(fieldOf(m, 22, Field::Status), std::string("No response"));
    CHECK(byLine(m, 22)->level == Level::Warning);
    CHECK(!byLine(m, 22)->hasDuration);
    CHECK_EQ(fieldOf(m, 25, Field::Function), std::string("FindProjekt"));
    CHECK_EQ(fieldOf(m, 25, Field::Status), std::string("OK"));
    CHECK_EQ(fieldOf(m, 31, Field::Status), std::string("No response"));
    CHECK_EQ(m.levelCounts()[Level::Warning], std::size_t(2));
    CHECK_EQ(m.levelCounts()[Level::Error], std::size_t(1));

    // Detailtexte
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

    // Sicht: Spalten, Suche auch in den Antworten, Operation-Filter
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
    FilterState f = FilterState::defaults();
    f.search = "musterhausen";             // nur in der Antwort von Zeile 4
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(1));
    CHECK_EQ(v.cellText(0, Column::Line), std::string("4"));
    f.search.clear();
    f.excluded[static_cast<std::size_t>(FilterColumn::Function)] = {"FindSubjekt"};
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(4));
    f = FilterState::defaults();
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

    // Antwort ohne Abfrage (Log-Anfang fehlt)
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
    // JSON im XML ist escaped (&lt;), Strings mit \" bleiben intakt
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
    FilterState f = FilterState::defaults();
    f.excluded[static_cast<std::size_t>(FilterColumn::Status)] = {"200 OK"};
    v.setFilter(f);
    CHECK_EQ(v.size(), std::size_t(1));
    CHECK_EQ(v.cellText(0, Column::Status), std::string("404 Not Found"));
    CHECK_EQ(v.cellText(0, Column::Method), std::string("GET"));
    CHECK_EQ(filterColumnKey(FilterColumn::Status), std::string_view("status"));
    CHECK(parseFilterColumnKey("method") == FilterColumn::Method);
}

// Byteweise/stueckweise eingespeist muss dasselbe herauskommen; vorlaeufige Eintraege
// werden dabei ueber Batch::updates ersetzt.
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
    CHECK(doc.model().format() == LogFormat::Tsv);  // noch unbekannt

    writeAll(p, req.substr(40), true);
    r = pump();
    CHECK_EQ(r.added, std::size_t(1));                // laufender Aufruf sofort sichtbar
    CHECK(doc.model().format() == LogFormat::EfRest);
    CHECK_EQ(doc.view().size(), std::size_t(1));
    CHECK_EQ(doc.view().cellText(0, Column::Status), std::string("No response"));
    CHECK_EQ(doc.view().cellText(0, Column::Line), std::string("3"));
    CHECK_EQ(efArgumentsText(doc.view()[0]), std::string("POST basis/subjekt\n\n{\n    \"Name\": \"A&B\"\n}"));
    CHECK_EQ(doc.model().levelCounts()[Level::Warning], std::size_t(1));

    // Warnungen ausblenden: nach dem Update ist der Eintrag ein Fehler und wieder sichtbar
    FilterState f = FilterState::defaults();
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("WARNING");
    doc.setFilter(f);
    CHECK_EQ(doc.view().size(), std::size_t(0));

    writeAll(p, rsp, true);
    {
        // Nur die Antwort kam dazu: Batch ohne neue Eintraege, aber mit Update -> muss
        // trotzdem zugestellt werden (Watcher verwirft sonst leere Batches)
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
    // Versionsmarke, wie tools/WriteBuildInfo.ps1 sie schreibt (PowerShell 5.1: mit BOM)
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
        CHECK_EQ(marker->getNumber("version", -1), -1.0); // falscher Typ -> Vorgabe
    }

    // pCloud-Antwort: Pfade durch Objekte und Arrays, Escapes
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

    // Ungueltiges
    CHECK(!json::parse("{\"a\":1,}", &err));
    CHECK(err.find("at byte") != std::string::npos);
    CHECK(!json::parse("[1 2]"));
    CHECK(!json::parse("\"open"));
    CHECK(!json::parse("{} x"));
    CHECK(!json::parse(""));
    CHECK(!json::parse(std::string(100, '[') + std::string(100, ']'))); // zu tief verschachtelt
    auto num = json::parse("-1.5e3");
    CHECK(num && num->getNumber("") == -1500.0);
}

static void testSelection() {
    // TSV-Felder: nur mit Tab/Zeilenumbruch/Anfuehrungszeichen quotieren
    CHECK_EQ(tsvField("plain text"), std::string("plain text"));
    CHECK_EQ(tsvField("a\tb"), std::string("\"a\tb\""));
    CHECK_EQ(tsvField("say \"hi\""), std::string("\"say \"\"hi\"\"\""));
    CHECK_EQ(tsvField("l1\r\nl2"), std::string("\"l1\r\nl2\""));

    LogModel m;
    m.addFile(g_data / "ClipWatch.exe-Debug.log");
    m.poll();
    LogView v(m);
    v.setFilter(FilterState::defaults());
    v.setSort({Column::Time, false});
    CHECK_EQ(v.size(), std::size_t(14));
    const std::vector<Column> cols = {Column::Line, Column::Time, Column::Level};

    Selection s;
    CHECK(s.empty());
    // Klick auf Zeile 2, ziehen bis 5, zurueck bis 3: Bereich schrumpft wieder
    s.beginRange(v, 2, Column::Line, false);
    s.setRange(v, 2, kAllColumns);
    CHECK_EQ(s.entryCount(), std::size_t(1));
    s.setRange(v, 5, kAllColumns);
    CHECK_EQ(s.entryCount(), std::size_t(4));
    s.setRange(v, 3, kAllColumns);
    CHECK_EQ(s.entryCount(), std::size_t(2));
    CHECK(s.contains(v.entryAt(2)) && s.contains(v.entryAt(3)) && !s.contains(v.entryAt(4)));
    // Ziehen nach oben ueber den Anker hinaus
    s.setRange(v, 0, kAllColumns);
    CHECK_EQ(s.entryCount(), std::size_t(3));
    CHECK(!s.contains(v.entryAt(3)));

    // Strg+Klick auf Zeile 8 und Strg+Umschalt bis 9: zweiter Block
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

    // Strg+Klick auf Selektiertes waehlt ab
    s.beginRange(v, 1, Column::Line, true, true);
    s.setRange(v, 1, kAllColumns);
    CHECK_EQ(s.entryCount(), std::size_t(4));
    CHECK_EQ(s.stats(v, cols, false).blocks, std::size_t(3));

    // Selektion haengt an Eintraegen: uebersteht Neusortieren
    const auto e8 = v.entryAt(8);
    s.commit();
    v.setSort({Column::Time, true});
    CHECK(s.contains(e8));
    CHECK_EQ(s.stats(v, cols, false).rows, std::size_t(4));

    // Filtern entfernt Unsichtbares
    auto f = FilterState::defaults();
    f.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("DEBUG");
    v.setFilter(f);
    s.retainVisible(v);
    CHECK_EQ(s.entryCount(), s.stats(v, cols, false).rows);
    v.setFilter(FilterState::defaults());
    v.setSort({Column::Time, false});

    // Kopieren: Zeilen mit allen Spalten, optional mit Kopf
    s.clear();
    s.beginRange(v, 0, Column::Line, false);
    s.setRange(v, 1, kAllColumns);
    std::string tsv = s.toTsv(v, cols, false, false, LogFormat::Tsv);
    CHECK_EQ(tsv, v.cellText(0, Column::Line) + "\t" + v.cellText(0, Column::Time) + "\t" + v.cellText(0, Column::Level) +
                      "\r\n" + v.cellText(1, Column::Line) + "\t" + v.cellText(1, Column::Time) + "\t" +
                      v.cellText(1, Column::Level));
    tsv = s.toTsv(v, cols, false, true, LogFormat::Tsv);
    CHECK_EQ(tsv.substr(0, tsv.find("\r\n")), std::string("Line\tTime\tLevel"));

    // Zellen: Rechteck Zeile 0..1 x Time..Level, dazu eine einzelne Zelle (Zeile 3, Line)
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
    // nur eine Spalte selektiert -> nur diese kopieren
    s.clear();
    s.beginRange(v, 0, Column::Time, false);
    s.setRange(v, 2, columnBit(Column::Time));
    tsv = s.toTsv(v, cols, true, false, LogFormat::Tsv);
    CHECK_EQ(tsv, v.cellText(0, Column::Time) + "\r\n" + v.cellText(1, Column::Time) + "\r\n" + v.cellText(2, Column::Time));
    // Zellen abwaehlen per Strg+Klick
    s.beginRange(v, 1, Column::Time, true, true);
    s.setRange(v, 1, columnBit(Column::Time));
    CHECK_EQ(s.entryCount(), std::size_t(2));
    CHECK(!s.contains(v.entryAt(1)));
}

int main(int argc, char** argv) {
    // Testdaten: Argument, sonst LV_TEST_DATA (CMake), sonst "data" neben der EXE (VS-Projekt kopiert sie dorthin)
    if (argc > 1) g_data = argv[1];
#ifdef LV_TEST_DATA
    else g_data = LV_TEST_DATA;
#else
    else g_data = fs::absolute(fs::path(argv[0])).parent_path() / "data";
#endif
    testSampleParse();
    testSwappedDurationMessage();
    testChunkedFeedIsIdentical();
    testEncodings();
    testView();
    testTailingAndRotation();
    testMultiFileMerge();
    testChunkedReadProgress();
    testMisc();
    testFilterRules();
    testFilterSerialize();
    testFilterEditing();
    testQuickParts();
    testDocuments();
    testRecentFiles();
    testPrettyPrinters();
    testEfSoap();
    testEfRest();
    testEfChunked();
    testEfTailing();
    testJson();
    testSelection();
    std::cout << g_ok << " ok, " << g_fail << " failed\n";
    return g_fail ? 1 : 0;
}
