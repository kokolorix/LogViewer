#pragma once
// Tab-separierter Parser im Stil von ConvertFrom-Csv -Delimiter "`t":
//  - Felder optional in "..." mit "" als Escape
//  - innerhalb von Quotes duerfen Tabs, CR und LF vorkommen (Callstacks nutzen nacktes CR)
//  - Datensatzende: LF, CRLF oder einzelnes CR ausserhalb von Quotes
//  - Leerzeilen werden uebersprungen
//
// Der Parser ist zustandslos ueber Aufrufe hinweg: parse() liefert nur
// vollstaendige Datensaetze und gibt zurueck, wie viele Bytes verbraucht
// wurden. Der Rest bleibt beim Aufrufer liegen (Tailing: unvollstaendige
// letzte Zeile wird beim naechsten Poll erneut geparst).

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace lv {

class TsvParser {
public:
    // cb(const std::vector<std::string>& fields) wird je Datensatz aufgerufen.
    // final=true: auch ein nicht terminierter letzter Datensatz wird geliefert (Dateiende).
    template <class Callback>
    std::size_t parse(std::string_view text, Callback&& cb, bool final = false) {
        std::size_t pos = 0;
        std::size_t consumed = 0;
        while (pos < text.size()) {
            std::size_t next = 0;
            Result r = parseRecord(text, pos, final, next);
            if (r == Result::Incomplete) break;
            if (r == Result::Record) cb(static_cast<const std::vector<std::string>&>(fields_));
            pos = consumed = next;
        }
        return consumed;
    }

private:
    enum class Result { Record, Empty, Incomplete };
    Result parseRecord(std::string_view text, std::size_t pos, bool final, std::size_t& next);

    std::vector<std::string> fields_;
};

} // namespace lv
