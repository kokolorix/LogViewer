// lvdump: Kommandozeilen-Frontend fuer den Kern (zum Testen ohne UI).
//
//   lvdump [optionen] datei1.log [datei2.log ...]
//     -s <text>      Volltextsuche          -r            Suchtext ist Regex
//     -x <Spalte=Wert>  Wert ausschliessen (Spalte: level|process|thread|function|file)
//     --all-levels   TRACE nicht ausblenden --asc         aelteste zuerst
//     --sort <spalte> line|time|level|process|thread|duration|function|message|detail|source|file
//     -n <anzahl>    max. Zeilen            --detail <zeile>   Detail + Callstack einer Zeile
//     -f             Follow (Tailing), Ctrl+C beendet
//     -e <enc>       Encoding erzwingen (utf-8, 1252, utf-16le, ...)

#include "../src/core/Callstack.h"
#include "../src/core/LogView.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <thread>

using namespace lv;

namespace {

std::string clip(std::string s, std::size_t w) {
    for (auto& c : s)
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
    // grob UTF-8-sicher kuerzen
    if (s.size() > w) {
        std::size_t cut = w - 1;
        while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
        s = s.substr(0, cut) + "~";
    }
    return s;
}

void printHeader(const LogModel& m, const LogView& v) {
    std::cout << "Quellen:";
    for (std::uint16_t i = 0; i < m.sourceCount(); ++i) {
        auto& src = m.source(i);
        auto enc = const_cast<LogModel&>(m).reader(i).encoding();
        std::cout << "  [" << src.tag << "] " << src.path.filename().string() << " ("
                  << (enc ? encodingName(*enc) : "?") << ")";
    }
    std::cout << "\n" << m.size() << " Eintr. | " << m.firstTimeText() << " - " << m.lastTimeText()
              << " | " << m.pool(FilterColumn::Thread).size() << " Threads |";
    for (Level l : {Level::Fatal, Level::Error, Level::Warning, Level::Info, Level::Debug, Level::Trace})
        if (auto n = m.levelCounts()[l]) std::cout << " " << levelName(l) << ": " << n;
    std::cout << " | sichtbar " << v.size() << " / " << m.size() << "\n";
}

void printRows(const LogModel& m, const LogView& v, std::size_t from, std::size_t to) {
    std::printf("%5s  %-12s  %-7s  %-20s  %6s  %-28s  %-30s  %s\n", "ZEILE", "ZEIT", "LEVEL",
                "THREAD", "DAUER", "FUNKTION", "MELDUNG", m.multiFile() ? "DATEI" : "DETAILS");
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

void printDetail(const LogModel& m, std::uint32_t line) {
    for (const auto& e : m.entries()) {
        if (e.line != line) continue;
        std::cout << "Zeile " << e.line << " - " << e.field(Field::Time) << " - " << e.field(Field::Level)
                  << " - [" << m.source(e.source).tag << "]\n"
                  << "  Prozess : " << e.field(Field::Process) << "\n"
                  << "  Thread  : " << e.field(Field::Thread) << "\n"
                  << "  Funktion: " << e.field(Field::Function) << "\n"
                  << "  Quelle  : " << e.field(Field::LogSource) << "\n"
                  << "  Meldung : " << e.field(Field::Message) << "\n";
        if (!e.field(Field::Detail).empty()) std::cout << "  Detail  : " << e.field(Field::Detail) << "\n";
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

std::optional<FilterColumn> filterColByName(std::string_view n) {
    if (n == "level") return FilterColumn::Level;
    if (n == "process") return FilterColumn::Process;
    if (n == "thread") return FilterColumn::Thread;
    if (n == "function") return FilterColumn::Function;
    if (n == "file") return FilterColumn::Source;
    return std::nullopt;
}

std::optional<Column> columnByName(std::string_view n) {
    const char* names[] = {"line", "time", "level", "process", "thread", "duration",
                           "function", "message", "detail", "source", "file"};
    for (std::size_t i = 0; i < std::size(names); ++i)
        if (n == names[i]) return static_cast<Column>(i);
    return std::nullopt;
}

} // namespace

int main(int argc, char** argv) {
    LogModel model;
    FilterState filter = FilterState::defaults();
    SortState sort;
    std::size_t maxRows = 50;
    bool follow = false;
    std::optional<std::uint32_t> detailLine;
    std::optional<Encoding> forced;

    for (int i = 1; i < argc; ++i) {
        std::string_view a = argv[i];
        auto next = [&]() -> std::string_view {
            if (i + 1 >= argc) { std::cerr << "Wert fehlt fuer " << a << "\n"; std::exit(2); }
            return argv[++i];
        };
        if (a == "-s") filter.search = next();
        else if (a == "-r") filter.regex = true;
        else if (a == "--all-levels") filter.excluded[0].clear();
        else if (a == "--asc") sort.descending = false;
        else if (a == "--sort") {
            auto c = columnByName(next());
            if (!c) { std::cerr << "unbekannte Spalte\n"; return 2; }
            sort.column = *c;
        } else if (a == "-x") {
            std::string_view kv = next();
            auto eq = kv.find('=');
            auto fc = filterColByName(kv.substr(0, eq));
            if (eq == std::string_view::npos || !fc) { std::cerr << "-x Spalte=Wert\n"; return 2; }
            filter.excluded[static_cast<std::size_t>(*fc)].insert(std::string(kv.substr(eq + 1)));
        } else if (a == "-n") maxRows = std::stoul(std::string(next()));
        else if (a == "--detail") detailLine = static_cast<std::uint32_t>(std::stoul(std::string(next())));
        else if (a == "-f") follow = true;
        else if (a == "-e") {
            Encoding e;
            if (!parseEncodingName(next(), e)) { std::cerr << "unbekanntes Encoding\n"; return 2; }
            forced = e;
        } else model.addFile(std::string(a), forced);
    }
    if (model.sourceCount() == 0) {
        std::cerr << "Aufruf: lvdump [optionen] datei.log [...]\n";
        return 2;
    }

    model.poll();
    LogView view(model);
    std::string rxErr;
    if (!view.setFilter(filter, &rxErr)) std::cerr << "Regex-Fehler: " << rxErr << "\n";
    view.setSort(sort);

    if (detailLine) { printDetail(model, *detailLine); return 0; }

    printHeader(model, view);
    printRows(model, view, 0, maxRows);

    while (follow) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        auto r = model.poll();
        if (r.invalidated) { std::cout << "-- Datei rotiert/abgeschnitten, neu geladen --\n"; view.rebuild(); }
        else if (r.added) view.appendFrom(r.firstNew);
        else continue;
        std::cout << "-- +" << r.added << " --\n";
        printHeader(model, view);
        printRows(model, view, 0, std::min<std::size_t>(maxRows, 10));
    }
    return 0;
}
