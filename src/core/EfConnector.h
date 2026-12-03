#pragma once
// EfConnector-Logs: XML-Datei mit einem <Log>-Element je Abfrage bzw. Antwort.
//
//   <?xml version="1.0" encoding="UTF-8"?>
//   <EfConnectorLog>
//   <Log Zeit="2026-12-03T14:31:16.565+01:00" Prozess="40612" Thread="23592" Typ="Abfrage">
//     <Aufruf>FindSubjekt</Aufruf> <URL>...</URL> <SOAP>...Envelope...</SOAP>
//   </Log>
//   <Log ... Typ="Antwort"> <Dauer>0.01</Dauer> <SOAP>...</SOAP> </Log>
//
// REST-Variante: <Aufruf Method="GET">pfad?query</Aufruf>, <RawHeaders Name= Value=/>,
// Antwort mit <JSON ResponseCode="200" ResponseText="HTTP/1.1 200 OK">...</JSON>.
//
// Die Datei wird laufend fortgeschrieben (kein abschliessendes </EfConnectorLog>), daher
// kein DOM-Parser: EfParser liefert nur vollstaendige <Log>-Elemente (Tailing wie TsvParser),
// EfAssembler fasst Abfrage und Antwort desselben Threads zu einem Aufruf zusammen.

#include "LogEntry.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lv {

// ------------------------------------------------------------ Textformat --

// &lt; &gt; &amp; &quot; &apos; &#n; &#xn; -> UTF-8. Unbekannte Entities bleiben stehen.
std::string xmlUnescape(std::string_view s);

// XML einruecken (2 Leerzeichen). Elemente mit reinem Textinhalt bleiben einzeilig,
// Whitespace zwischen Tags wird verworfen. Tolerant: Kaputtes wird durchgereicht.
std::string prettyXml(std::string_view xml);

// JSON einruecken (4 Leerzeichen, wie JSON.stringify(x, null, 4)). Tolerant: es wird nur
// umformatiert, nicht validiert.
std::string prettyJson(std::string_view json);

// JSON fuer '{'/'[', XML fuer '<', sonst unveraendert.
std::string prettyPayload(std::string_view payload);

// Textwerte aller Blattelemente (unescaped, getrimmt, leere ausgelassen) mit ' ' verbunden.
// Mit `after` nur hinter dem ersten Start-Tag mit diesem lokalen Namen (z.B. "Body").
std::string xmlLeafValues(std::string_view xml, std::string_view after = {});

// "HTTP/1.1 200 OK" -> "200 OK"
std::string_view stripHttpVersion(std::string_view statusLine);

// Beginnt der (dekodierte) Text wie eine XML-Datei? Dann ist es kein TSV-Log.
bool looksLikeXml(std::string_view text);

// ---------------------------------------------------------------- Parser --

struct EfRecord {
    std::uint32_t line = 0;       // Zeile des <Log>-Start-Tags (1-basiert)
    bool request = false;         // Typ="Abfrage" (sonst Antwort)
    std::string time, process, thread, type;
    std::string call;             // <Aufruf> (unescaped)
    std::string method;           // <Aufruf Method="GET">
    std::string url;              // <URL>
    std::string duration;         // <Dauer> wie im Log ("0,14")
    std::vector<std::pair<std::string, std::string>> headers; // <RawHeaders Name Value>
    std::string payloadKind;      // "SOAP", "JSON", ... (Name des Nutzlast-Elements)
    std::string payload;          // XML roh, Text unescaped
    std::string responseCode;     // JSON@ResponseCode
    std::string responseText;     // JSON@ResponseText
};

class EfParser {
public:
    // cb(EfRecord&&) je vollstaendigem <Log>-Element. Liefert die Anzahl verbrauchter Bytes;
    // der Rest (angefangenes Element) bleibt beim Aufrufer liegen.
    template <class Callback>
    std::size_t parse(std::string_view text, Callback&& cb) {
        std::size_t pos = 0;
        EfRecord rec;
        while (next(text, pos, rec)) cb(std::move(rec));
        return pos;
    }

private:
    bool next(std::string_view text, std::size_t& pos, EfRecord& out);
    std::uint32_t line_ = 1;      // Zeilennummer an Position 0 des naechsten parse()-Texts
};

// Ein Aufruf = Abfrage + Antwort (eines davon kann fehlen).
struct EfCall {
    std::optional<EfRecord> request, response;
    std::uint32_t line() const { return request ? request->line : response->line; }
};

// Paart Abfragen und Antworten je Prozess+Thread. Eine Abfrage wartet auf ihre Antwort;
// kommt vorher die naechste Abfrage desselben Threads, wird sie ohne Antwort ausgegeben.
// Eine Antwort ohne offene Abfrage (Log-Anfang abgeschnitten) wird allein ausgegeben.
//
// Tailing: Abfragen, deren Antwort am Ende eines Lesevorgangs noch fehlt, gibt
// provisional() vorlaeufig aus ("No response"); kommt die Antwort spaeter, liefert add()
// den kompletten Aufruf ueber `update` (ersetzt den Eintrag mit derselben Zeile).
class EfAssembler {
public:
    template <class Emit, class Update>
    void add(EfRecord&& r, Emit&& emit, Update&& update) {
        std::string key = r.process + '/' + r.thread;
        auto it = pending_.find(key);
        if (r.request) {
            if (it != pending_.end()) {
                if (!it->second.shown) emit(EfCall{std::move(it->second.request), std::nullopt});
                it->second = {std::move(r), false};
            } else {
                pending_.emplace(std::move(key), Pending{std::move(r), false});
            }
        } else if (it != pending_.end()) {
            const bool shown = it->second.shown;
            EfCall c{std::move(it->second.request), std::move(r)};
            pending_.erase(it);
            if (shown) update(std::move(c));
            else emit(std::move(c));
        } else {
            emit(EfCall{std::nullopt, std::move(r)});
        }
    }

    // Noch nicht ausgegebene offene Abfragen vorlaeufig ausgeben (nach Zeile sortiert).
    template <class Emit>
    void provisional(Emit&& emit) {
        std::vector<const Pending*> open;
        for (auto& [k, p] : pending_)
            if (!p.shown) open.push_back(&p);
        std::sort(open.begin(), open.end(), [](auto* a, auto* b) { return a->request.line < b->request.line; });
        for (auto* p : open) {
            emit(EfCall{p->request, std::nullopt});
            const_cast<Pending*>(p)->shown = true;
        }
    }

    std::size_t pendingCount() const { return pending_.size(); }

private:
    struct Pending {
        EfRecord request;
        bool shown = false;   // bereits vorlaeufig ausgegeben
    };
    std::map<std::string, Pending> pending_;
};

// Format eines Aufrufs (SOAP/REST); nullopt, wenn nicht erkennbar.
std::optional<LogFormat> efFormatOf(const EfCall& c);

// Felder eines LogEntry fuer einen Aufruf (Indizes = Field), Level-Text inklusive.
std::array<std::string, kFieldCount> efFields(const EfCall& c);

// Anzeigetexte fuer den Detailbereich (formatiert):
// Argumente = SOAP-Envelope bzw. "GET pfad?query" + Body, Resultate = Antwort-Nutzlast.
std::string efArgumentsText(const LogEntry& e);
std::string efResultsText(const LogEntry& e);

} // namespace lv
