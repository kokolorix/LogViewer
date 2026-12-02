#pragma once
// Encoding-Erkennung und inkrementelle Dekodierung nach UTF-8.
// Intern arbeitet der gesamte Kern mit UTF-8; die UI konvertiert nur die
// sichtbaren Zellen (z.B. MultiByteToWideChar beim Zeichnen).

#include <cstddef>
#include <string>
#include <string_view>

namespace lv {

enum class Encoding {
    Ascii,    // bisher nur 7-Bit gesehen: entscheidet beim ersten Byte > 0x7F (UTF-8 oder 1252)
    Utf8,
    Utf8Bom,
    Utf16LE,
    Utf16BE,
    Cp1252,
};

std::string_view encodingName(Encoding e);

// Wie Detect-FileEncoding in Debug-Log.ps1: BOM, sonst UTF-8-Validierung der
// Stichprobe (typ. die ersten 100 KB), sonst Windows-1252. Zusaetzlich:
// UTF-16 ohne BOM (Heuristik ueber Null-Bytes) und "Ascii" fuer reine 7-Bit-
// Stichproben, damit ein Log, das erst spaeter Umlaute schreibt, beim Tailing
// noch korrekt als UTF-8 erkannt wird.
Encoding detectEncoding(std::string_view sample);

std::size_t bomSize(Encoding e);

// Optionaler Override per Name ("utf-8", "1252", "utf-16le", ...). false bei unbekanntem Namen.
bool parseEncodingName(std::string_view name, Encoding& out);

// Inkrementeller Dekoder: unvollstaendige Sequenzen am Chunk-Ende (halbe
// UTF-8-Sequenz, ungerades UTF-16-Byte, einzelnes High-Surrogate) werden bis
// zum naechsten Aufruf zurueckgehalten.
class Decoder {
public:
    explicit Decoder(Encoding e) : enc_(e) {}

    // Haengt die dekodierten Bytes als UTF-8 an `out` an.
    void decode(std::string_view bytes, std::string& out);

    Encoding encoding() const { return enc_; }

private:
    void decodeUtf8(std::string_view in, std::string& out);
    void decodeUtf16(std::string_view in, std::string& out, bool bigEndian);
    void decode1252(std::string_view in, std::string& out);

    Encoding enc_;
    std::string pending_;
};

void appendUtf8(char32_t cp, std::string& out);

// Kleinschreibung fuer die Volltextsuche: ASCII + Latin-1 (Umlaute etc.).
// Bewusst simpel; fuer volle Unicode-Faltung waere ICU/CompareStringEx noetig.
void appendLowerUtf8(std::string_view in, std::string& out);
std::string toLowerUtf8(std::string_view in);

} // namespace lv
