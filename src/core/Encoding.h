/**
 * @file Encoding.h
 * @brief Encoding detection and incremental decoding to UTF-8.
 *
 * The whole core works with UTF-8 internally. UTF-8 is compact for the
 * mostly ASCII log text, and only the visible cells are converted to UTF-16
 * at the UI boundary (about 50 rows x 11 columns per paint, negligible).
 * Converting every entry to UTF-16 when loading would double the memory.
 *
 * The logs come from different writers: PowerShell (UTF-8 with or without
 * BOM, UTF-16), C++ programs (Windows-1252) and others. Detection follows
 * Detect-FileEncoding of Debug-Log.ps1, with two additions for tailing, see
 * detectEncoding().
 */

#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace lv {

/// @brief Encoding of a log file.
enum class Encoding {
    /**
     * @brief Only 7-bit bytes seen so far.
     *
     * Not a final answer: the first byte above 0x7F decides between UTF-8
     * and Windows-1252 (see Decoder::decode()).
     */
    Ascii,
    Utf8,      ///< UTF-8 without BOM.
    Utf8Bom,   ///< UTF-8 with BOM (PowerShell 5.1 default).
    Utf16LE,   ///< UTF-16 little endian, with or without BOM.
    Utf16BE,   ///< UTF-16 big endian, with or without BOM.
    Cp1252,    ///< Windows-1252, the fallback for anything that is not valid UTF-8.
};

/// @brief Display name for the status bar ("UTF-8", "Windows-1252", ...).
std::string_view encodingName(Encoding e);

/**
 * @brief Detects the encoding of a sample from the start of a file.
 *
 * As Detect-FileEncoding in Debug-Log.ps1: BOM, otherwise UTF-8 validation of
 * the sample (typically the first 100 KB), otherwise Windows-1252. Two
 * additions:
 *
 * - UTF-16 without BOM, by a heuristic over zero bytes: ASCII-heavy UTF-16
 *   text has a zero in every second byte.
 * - Encoding::Ascii for a pure 7-bit sample. A log that writes its first
 *   umlaut only later, while it is being tailed, would otherwise be fixed to
 *   UTF-8 or 1252 too early and possibly wrong.
 *
 * An incomplete UTF-8 sequence at the very end of the sample counts as valid:
 * the sample may simply have cut it.
 */
Encoding detectEncoding(std::string_view sample);

/// @brief Length of the byte order mark of @p e (0 if it has none).
std::size_t bomSize(Encoding e);

/**
 * @brief Encoding override by name ("utf-8", "1252", "utf-16le", ...), for the command line.
 *
 * Accepts the usual aliases and code page numbers.
 * @return @c false for an unknown name; @p out is unchanged then.
 */
bool parseEncodingName(std::string_view name, Encoding& out);

/**
 * @brief Incremental decoder to UTF-8.
 *
 * The file is read in blocks, and while tailing a block ends wherever the
 * writer happened to stop. Incomplete sequences at the end of a block (half
 * a UTF-8 sequence, an odd UTF-16 byte, a lone high surrogate) are therefore
 * held back until the next call instead of being turned into U+FFFD.
 */
class Decoder {
public:
    /// @param e Encoding to decode; Encoding::Ascii is resolved on the first high byte.
    explicit Decoder(Encoding e) : enc_(e) {}

    /// @brief Appends the decoded bytes to @p out as UTF-8.
    void decode(std::string_view bytes, std::string& out);

    /// @brief Current encoding; changes once from Encoding::Ascii to the decided one.
    Encoding encoding() const { return enc_; }

private:
    void decodeUtf8(std::string_view in, std::string& out);
    void decodeUtf16(std::string_view in, std::string& out, bool bigEndian);
    void decode1252(std::string_view in, std::string& out);

    Encoding enc_;
    std::string pending_;   ///< Bytes of an incomplete sequence from the previous call.
};

/// @brief Appends code point @p cp to @p out as UTF-8.
void appendUtf8(char32_t cp, std::string& out);

/**
 * @brief Lower-cases UTF-8 for the full-text search: ASCII and Latin-1 (umlauts etc.).
 *
 * Deliberately simple: it runs over every entry when loading, and the logs
 * are German and English. Full Unicode case folding would need ICU or
 * CompareStringEx and would tie the core to a platform.
 */
void appendLowerUtf8(std::string_view in, std::string& out);
/// @brief appendLowerUtf8() into a new string.
std::string toLowerUtf8(std::string_view in);

} // namespace lv
