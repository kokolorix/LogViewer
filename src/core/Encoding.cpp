/**
 * @file Encoding.cpp
 * @brief Encoding detection, decoders for UTF-8, UTF-16 and Windows-1252, lower-casing.
 */

#include "Encoding.h"

#include <algorithm>
#include <cctype>

namespace lv {

namespace {

/// Code points of the bytes 0x80..0x9F in Windows-1252 (above 0x9F it equals Latin-1).
constexpr char32_t kCp1252High[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

/// Length of a UTF-8 sequence from its lead byte, 0 = invalid (also overlong C0/C1 and > U+10FFFF).
int utf8SeqLen(unsigned char b) {
    if (b < 0x80) return 1;
    if ((b & 0xE0) == 0xC0) return b >= 0xC2 ? 2 : 0;
    if ((b & 0xF0) == 0xE0) return 3;
    if ((b & 0xF8) == 0xF0) return b <= 0xF4 ? 4 : 0;
    return 0;
}

/// Result of checkUtf8().
enum class Utf8Check { Valid, Invalid, NoHighBytes };

/// Validates UTF-8. An incomplete sequence at the very end counts as valid (the sample was cut there).
Utf8Check checkUtf8(std::string_view s) {
    bool high = false;
    std::size_t i = 0;
    while (i < s.size()) {
        auto b = static_cast<unsigned char>(s[i]);
        if (b < 0x80) { ++i; continue; }
        high = true;
        int n = utf8SeqLen(b);
        if (n == 0) return Utf8Check::Invalid;
        for (int k = 1; k < n; ++k) {
            if (i + k >= s.size()) return Utf8Check::Valid;
            if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return Utf8Check::Invalid;
        }
        i += n;
    }
    return high ? Utf8Check::Valid : Utf8Check::NoHighBytes;
}

/// Case-insensitive ASCII comparison, for encoding names.
bool ieq(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) ==
                      std::tolower(static_cast<unsigned char>(y));
           });
}

} // namespace

std::string_view encodingName(Encoding e) {
    switch (e) {
    case Encoding::Ascii:   return "ASCII";
    case Encoding::Utf8:    return "UTF-8";
    case Encoding::Utf8Bom: return "UTF-8 (BOM)";
    case Encoding::Utf16LE: return "UTF-16 LE";
    case Encoding::Utf16BE: return "UTF-16 BE";
    case Encoding::Cp1252:  return "Windows-1252";
    }
    return "?";
}

Encoding detectEncoding(std::string_view s) {
    auto u = [&](std::size_t i) { return static_cast<unsigned char>(s[i]); };
    if (s.size() >= 3 && u(0) == 0xEF && u(1) == 0xBB && u(2) == 0xBF) return Encoding::Utf8Bom;
    if (s.size() >= 2 && u(0) == 0xFF && u(1) == 0xFE) return Encoding::Utf16LE;
    if (s.size() >= 2 && u(0) == 0xFE && u(1) == 0xFF) return Encoding::Utf16BE;

    // UTF-16 without BOM: ASCII-heavy text has a zero in every second byte. More
    // than 40 % zeros on one side and almost none (< 5 %) on the other, so a
    // binary blob with zeros everywhere does not count.
    if (s.size() >= 4) {
        std::size_t n = std::min<std::size_t>(s.size() & ~std::size_t(1), 4096);
        std::size_t zeroEven = 0, zeroOdd = 0;
        for (std::size_t i = 0; i < n; i += 2) {
            zeroEven += u(i) == 0;
            zeroOdd += u(i + 1) == 0;
        }
        std::size_t pairs = n / 2;
        if (zeroOdd * 10 > pairs * 4 && zeroEven * 20 < pairs) return Encoding::Utf16LE;
        if (zeroEven * 10 > pairs * 4 && zeroOdd * 20 < pairs) return Encoding::Utf16BE;
    }

    switch (checkUtf8(s)) {
    case Utf8Check::Valid:       return Encoding::Utf8;
    case Utf8Check::NoHighBytes: return Encoding::Ascii;
    case Utf8Check::Invalid:     break;
    }
    return Encoding::Cp1252;
}

std::size_t bomSize(Encoding e) {
    switch (e) {
    case Encoding::Utf8Bom: return 3;
    case Encoding::Utf16LE:
    case Encoding::Utf16BE: return 2;
    default:                return 0;
    }
}

bool parseEncodingName(std::string_view n, Encoding& out) {
    if (ieq(n, "utf-8") || ieq(n, "utf8") || ieq(n, "65001")) { out = Encoding::Utf8; return true; }
    if (ieq(n, "1252") || ieq(n, "cp1252") || ieq(n, "windows-1252") || ieq(n, "latin1")) { out = Encoding::Cp1252; return true; }
    if (ieq(n, "utf-16") || ieq(n, "utf-16le") || ieq(n, "unicode") || ieq(n, "1200")) { out = Encoding::Utf16LE; return true; }
    if (ieq(n, "utf-16be") || ieq(n, "1201")) { out = Encoding::Utf16BE; return true; }
    return false;
}

void appendUtf8(char32_t cp, std::string& out) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

void Decoder::decode(std::string_view bytes, std::string& out) {
    switch (enc_) {
    case Encoding::Ascii: {
        // The first byte > 0x7F decides once and for all between UTF-8 and 1252.
        auto it = std::find_if(bytes.begin(), bytes.end(),
                               [](char c) { return static_cast<unsigned char>(c) >= 0x80; });
        if (it == bytes.end()) { out.append(bytes); return; }
        enc_ = checkUtf8(bytes.substr(it - bytes.begin())) == Utf8Check::Invalid ? Encoding::Cp1252
                                                                                : Encoding::Utf8;
        decode(bytes, out);
        return;
    }
    case Encoding::Utf8:
    case Encoding::Utf8Bom: decodeUtf8(bytes, out); return;
    case Encoding::Utf16LE: decodeUtf16(bytes, out, false); return;
    case Encoding::Utf16BE: decodeUtf16(bytes, out, true); return;
    case Encoding::Cp1252:  decode1252(bytes, out); return;
    }
}

void Decoder::decodeUtf8(std::string_view in, std::string& out) {
    std::string buf;
    if (!pending_.empty()) {
        buf = std::move(pending_);
        buf.append(in);
        pending_.clear();
        in = buf;
    }
    // Cut off an incomplete sequence at the end and keep it for the next call.
    std::size_t keep = 0;
    for (std::size_t back = 1; back <= 3 && back <= in.size(); ++back) {
        auto b = static_cast<unsigned char>(in[in.size() - back]);
        if ((b & 0xC0) == 0x80) continue;          // continuation byte, look further back
        int n = utf8SeqLen(b);
        if (n > static_cast<int>(back)) keep = back; // lead byte without all its continuation bytes
        break;
    }
    out.append(in.substr(0, in.size() - keep));
    pending_.assign(in.substr(in.size() - keep));
}

void Decoder::decodeUtf16(std::string_view in, std::string& out, bool be) {
    std::string buf;
    if (!pending_.empty()) {
        buf = std::move(pending_);
        buf.append(in);
        pending_.clear();
        in = buf;
    }
    out.reserve(out.size() + in.size() / 2);
    std::size_t i = 0;
    auto unit = [&](std::size_t p) -> char16_t {
        auto a = static_cast<unsigned char>(in[p]), b = static_cast<unsigned char>(in[p + 1]);
        return be ? static_cast<char16_t>((a << 8) | b) : static_cast<char16_t>((b << 8) | a);
    };
    while (i + 1 < in.size()) {
        char16_t c = unit(i);
        if (c >= 0xD800 && c <= 0xDBFF) {
            if (i + 3 >= in.size()) break; // low surrogate still missing
            char16_t lo = unit(i + 2);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                appendUtf8(0x10000 + ((char32_t(c) - 0xD800) << 10) + (lo - 0xDC00), out);
                i += 4;
                continue;
            }
            appendUtf8(0xFFFD, out);
            i += 2;
            continue;
        }
        appendUtf8((c >= 0xDC00 && c <= 0xDFFF) ? 0xFFFD : c, out);
        i += 2;
    }
    pending_.assign(in.substr(i));
}

void Decoder::decode1252(std::string_view in, std::string& out) {
    out.reserve(out.size() + in.size());
    for (char ch : in) {
        auto b = static_cast<unsigned char>(ch);
        if (b < 0x80) out += ch;
        else if (b < 0xA0) appendUtf8(kCp1252High[b - 0x80], out);
        else appendUtf8(b, out);
    }
}

void appendLowerUtf8(std::string_view in, std::string& out) {
    out.reserve(out.size() + in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        auto b = static_cast<unsigned char>(in[i]);
        if (b >= 'A' && b <= 'Z') {
            out += static_cast<char>(b + 32);
        } else if (b == 0xC3 && i + 1 < in.size()) {
            // U+00C0..U+00DE (except U+00D7 '×') -> +0x20
            auto c = static_cast<unsigned char>(in[i + 1]);
            out += static_cast<char>(b);
            out += static_cast<char>((c >= 0x80 && c <= 0x9E && c != 0x97) ? c + 0x20 : c);
            ++i;
        } else {
            out += static_cast<char>(b);
        }
    }
}

std::string toLowerUtf8(std::string_view in) {
    std::string s;
    appendLowerUtf8(in, s);
    return s;
}

} // namespace lv
