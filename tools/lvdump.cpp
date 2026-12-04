/**
 * @file lvdump.cpp
 * @brief lvdump: command line front end for the core (testing without UI).
 *
 * Exists so the core can be exercised on any platform, including the Linux
 * builds with ASan/UBSan, and so a log can be searched from a shell or a
 * script. It uses exactly the classes the UI uses (LogModel, LogView), so a
 * result in lvdump is the result in the window.
 *
 * @verbatim
   lvdump [options] file1.log [file2.log ...]
     -s <text>          full-text search       -r                search text is a regex
     -x <column=value>  exclude a value (column: level|process|thread|function|file|status|method)
     --all-levels       do not hide TRACE      --asc             oldest first
     --sort <column>    line|time|level|process|thread|duration|function|message|detail|source|file|status|method
     -n <count>         max. rows              --detail <line>   detail + callstack of a line
     -f                 follow (tailing), Ctrl+C ends
     -e <enc>           force the encoding (utf-8, 1252, utf-16le, ...)
   @endverbatim
 */

#include "../src/core/Callstack.h"
#include "../src/core/EfConnector.h"
#include "../src/core/LogView.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <thread>

using namespace lv;

namespace {

/// Cuts @p s to @p w bytes for a fixed-width column.
std::string clip(std::string s, std::size_t w) {
    for (auto& c : s)
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
    // cut roughly UTF-8-safe
    if (s.size() > w) {
        std::size_t cut = w - 1;
        while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
        s = s.substr(0, cut) + "~";
    }
    return s;
}

/// Prints the summary: sources, format, time span, threads, level counts, visible rows.
void printHeader(const LogModel& m, const LogView& v) {
    std::cout << "Sources:";
    for (std::uint16_t i = 0; i < m.sourceCount(); ++i) {
        auto& src = m.source(i);
        auto enc = const_cast<LogModel&>(m).reader(i).encoding();
        std::cout << "  [" << src.tag << "] " << src.path.filename().string() << " ("
                  << (enc ? encodingName(*enc) : "?") << ")";
    }
    std::cout << "  " << formatName(m.format());
    std::cout << "\n" << m.size() << " entries | " << m.firstTimeText() << " - " << m.lastTimeText()
              << " | " << m.pool(FilterColumn::Thread).size() << " threads |";
    for (Level l : {Level::Fatal, Level::Error, Level::Warning, Level::Info, Level::Debug, Level::Trace})
        if (auto n = m.levelCounts()[l]) std::cout << " " << levelName(l) << ": " << n;
    std::cout << " | visible " << v.size() << " / " << m.size() << "\n";
}

/// Prints the rows [from, to) of the view as a fixed-width table.
void printRows(const LogModel& m, const LogView& v, std::size_t from, std::size_t to) {
    if (m.format() != LogFormat::Tsv) {
        // columns as in the UI (columnsFor), fixed widths
        auto cols = columnsFor(m.format(), m.multiFile());
        auto width = [&m](Column c) -> int {
            switch (c) {
            case Column::Line: return 5;
            case Column::Time: return 23;
            case Column::Thread: return 8;
            case Column::Duration: return m.format() == LogFormat::Sqlite ? 8 : 6;
            case Column::Status: return 12;
            case Column::Method: return 6;
            case Column::Function: return m.format() == LogFormat::BrServer ? 16 : m.format() == LogFormat::Sqlite ? 18 : 34;
            case Column::Level: return 7;
            case Column::Process: return 7;
            case Column::Detail: return 26;
            case Column::LogSource: return 16;
            default: return 40;
            }
        };
        auto upper = [](std::string_view t) {
            std::string u(t);
            for (auto& ch : u) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            return u;
        };
        for (Column c : cols) std::printf("%-*s  ", width(c), clip(upper(columnTitle(c, m.format())), width(c)).c_str());
        std::printf("\n");
        for (std::size_t r = from; r < to && r < v.size(); ++r) {
            for (Column c : cols) std::printf("%-*s  ", width(c), clip(v.cellText(r, c), width(c)).c_str());
            std::printf("\n");
        }
        return;
    }
    std::printf("%5s  %-12s  %-7s  %-20s  %6s  %-28s  %-30s  %s\n", "LINE", "TIME", "LEVEL",
                "THREAD", "DUR", "FUNCTION", "MESSAGE", m.multiFile() ? "FILE" : "DETAILS");
    for (std::size_t r = from; r < to && r < v.size(); ++r) {
        std::printf("%5s  %-12s  %-7s  %-20s  %6s  %-28s  %-30s  %s\n",
                    v.cellText(r, Column::Line).c_str(), clip(v.cellText(r, Column::Time), 12).c_str(),
                    v.cellText(r, Column::Level).c_str(), clip(v.cellText(r, Column::Thread), 20).c_str(),
                    v.cellText(r, Column::Duration).c_str(),
                    clip(v.cellText(r, Column::Function), 28).c_str(),
                    clip(v.cellText(r, Column::Message), 30).c_str(),
                    clip(v.cellText(r, m.multiFile() ? Column::File : Column::Detail), 40).c_str());
    }
}

/// Prints all fields and the parsed callstack of the entry with this line number.
void printDetail(const LogModel& m, std::uint32_t line) {
    // Column titles depend on the format (BrServer: Category, App, Client; SQLite: Operation), padded like "Process ".
    auto label = [&m](Column c) {
        std::string t(columnTitle(c, m.format()));
        if (t.size() < 8) t.resize(8, ' ');
        return t;
    };
    for (const auto& e : m.entries()) {
        if (e.line != line) continue;
        if (isEfConnector(m.format())) {
            std::cout << "Line " << e.line << " - " << e.field(Field::Time) << " - " << e.field(Field::Level)
                      << " - " << e.field(Field::Status) << " - " << e.field(Field::Duration) << " s - ["
                      << m.source(e.source).tag << "]\n"
                      << "  Process : " << e.field(Field::Process) << "\n"
                      << "  Thread  : " << e.field(Field::Thread) << "\n"
                      << "  " << columnTitle(Column::Function, m.format()) << ": " << e.field(Field::Function) << "\n"
                      << "\n[Arguments]\n" << efArgumentsText(e) << "\n"
                      << "\n[Details]\n" << e.field(Field::Detail) << "\n"
                      << "\n[Results]\n" << efResultsText(e) << "\n\n";
            continue;
        }
        std::cout << "Line " << e.line << " - " << e.field(Field::Time) << " - " << e.field(Field::Level)
                  << " - [" << m.source(e.source).tag << "]\n"
                  << "  Process : " << e.field(Field::Process) << "\n"
                  << "  Thread  : " << e.field(Field::Thread) << "\n"
                  << "  " << label(Column::Function) << ": " << e.field(Field::Function) << "\n"
                  << "  " << label(Column::LogSource) << ": " << e.field(Field::LogSource) << "\n"
                  << "  Message : " << e.field(Field::Message) << "\n";
        if (!e.field(Field::Detail).empty())
            std::cout << "  " << label(Column::Detail) << ": " << e.field(Field::Detail) << "\n";
        auto frames = parseCallstack(e.field(Field::Callstack));
        if (!frames.empty()) std::cout << "  Callstack:\n";
        for (auto& f : frames) {
            if (f.number.empty()) { std::cout << "         " << f.raw << "\n"; continue; }
            std::printf("    %3s  %-16s %-40s %s\n", f.number.c_str(), f.module.c_str(), f.function.c_str(),
                        f.location.c_str());
        }
        std::cout << "\n";
    }
}

std::optional<FilterColumn> filterColByName(std::string_view n) { return parseFilterColumnKey(n); }

/// Column for a --sort name.
std::optional<Column> columnByName(std::string_view n) {
    const char* names[] = {"line", "time", "level", "process", "thread", "duration",
                           "function", "message", "detail", "source", "file", "status", "method"};
    for (std::size_t i = 0; i < std::size(names); ++i)
        if (n == names[i]) return static_cast<Column>(i);
    return std::nullopt;
}

} // namespace

/// Parses the options, loads, prints; with -f keeps polling and prints new rows.
int main(int argc, char** argv) {
    LogModel model;
    // lvdump keeps hiding TRACE by default (--all-levels shows it): a dump is
    // read in full, unlike the UI, where an unused default rule is just noise
    FilterState filter;
    filter.excluded[static_cast<std::size_t>(FilterColumn::Level)].insert("TRACE");
    SortState sort;
    std::size_t maxRows = 50;
    bool follow = false;
    std::optional<std::uint32_t> detailLine;
    std::optional<Encoding> forced;

    for (int i = 1; i < argc; ++i) {
        std::string_view a = argv[i];
        auto next = [&]() -> std::string_view {
            if (i + 1 >= argc) { std::cerr << "missing value for " << a << "\n"; std::exit(2); }
            return argv[++i];
        };
        if (a == "-s") filter.search = next();
        else if (a == "-r") filter.regex = true;
        else if (a == "--all-levels") filter.excluded[0].clear();
        else if (a == "--asc") sort.descending = false;
        else if (a == "--sort") {
            auto c = columnByName(next());
            if (!c) { std::cerr << "unknown column\n"; return 2; }
            sort.column = *c;
        } else if (a == "-x") {
            std::string_view kv = next();
            auto eq = kv.find('=');
            auto fc = filterColByName(kv.substr(0, eq));
            if (eq == std::string_view::npos || !fc) { std::cerr << "-x column=value\n"; return 2; }
            filter.excluded[static_cast<std::size_t>(*fc)].insert(std::string(kv.substr(eq + 1)));
        } else if (a == "-n") maxRows = std::stoul(std::string(next()));
        else if (a == "--detail") detailLine = static_cast<std::uint32_t>(std::stoul(std::string(next())));
        else if (a == "-f") follow = true;
        else if (a == "-e") {
            Encoding e;
            if (!parseEncodingName(next(), e)) { std::cerr << "unknown encoding\n"; return 2; }
            forced = e;
        } else model.addFile(std::string(a), forced);
    }
    if (model.sourceCount() == 0) {
        std::cerr << "usage: lvdump [options] file.log [...]\n";
        return 2;
    }

    model.poll();
    LogView view(model);
    std::string rxErr;
    if (!view.setFilter(filter, &rxErr)) std::cerr << "regex error: " << rxErr << "\n";
    view.setSort(sort);

    if (detailLine) { printDetail(model, *detailLine); return 0; }

    printHeader(model, view);
    printRows(model, view, 0, maxRows);

    while (follow) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        auto r = model.poll();
        if (r.invalidated) { std::cout << "-- file rotated/truncated, reloaded --\n"; view.rebuild(); }
        else if (r.added) view.appendFrom(r.firstNew);
        else continue;
        std::cout << "-- +" << r.added << " --\n";
        printHeader(model, view);
        printRows(model, view, 0, std::min<std::size_t>(maxRows, 10));
    }
    return 0;
}
