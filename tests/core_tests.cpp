// Minimal-Tests ohne Framework (laesst sich spaeter 1:1 nach GoogleTest/Catch2 portieren).
#include "../src/core/Callstack.h"
#include "../src/core/LogView.h"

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
        for (std::size_t i = 0; same && i < m.size(); ++i) same = m.entry(i).text == whole.entry(i).text;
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

int main(int argc, char** argv) {
    // Testdaten: Argument, sonst LV_TEST_DATA (CMake), sonst "data" neben der EXE (VS-Projekt kopiert sie dorthin)
    if (argc > 1) g_data = argv[1];
#ifdef LV_TEST_DATA
    else g_data = LV_TEST_DATA;
#else
    else g_data = fs::absolute(fs::path(argv[0])).parent_path() / "data";
#endif
    testSampleParse();
    testChunkedFeedIsIdentical();
    testEncodings();
    testView();
    testTailingAndRotation();
    testMultiFileMerge();
    testChunkedReadProgress();
    testMisc();
    std::cout << g_ok << " ok, " << g_fail << " fehlgeschlagen\n";
    return g_fail ? 1 : 0;
}
