/**
 * @file TsvParser.cpp
 * @brief Record parser of TsvParser.
 */

#include "TsvParser.h"

namespace lv {

TsvParser::Result TsvParser::parseRecord(std::string_view t, std::size_t pos, bool final,
                                         std::size_t& next) {
    std::size_t nFields = 0;
    auto field = [&]() -> std::string& {
        if (fields_.size() <= nFields) fields_.emplace_back();
        std::string& f = fields_[nFields++];
        f.clear();
        return f;
    };

    const std::size_t n = t.size();
    std::size_t i = pos;

    // Empty line?
    if (t[i] == '\n') { next = i + 1; return Result::Empty; }
    if (t[i] == '\r') {
        if (i + 1 < n) { next = i + (t[i + 1] == '\n' ? 2 : 1); return Result::Empty; }
        if (!final) return Result::Incomplete;
        next = n;
        return Result::Empty;
    }

    for (;;) {
        std::string& f = field();
        if (i < n && t[i] == '"') {
            // Quoted field
            ++i;
            for (;;) {
                if (i >= n) {
                    if (!final) return Result::Incomplete;
                    break; // unterminated quote at the end of the file: tolerated
                }
                char c = t[i];
                if (c == '"') {
                    if (i + 1 >= n && !final) return Result::Incomplete; // "" or end? not decided yet
                    if (i + 1 < n && t[i + 1] == '"') { f += '"'; i += 2; continue; }
                    ++i;
                    break;
                }
                f += c;
                ++i;
            }
            // Tolerant: append characters after the closing quote up to the separator,
            // rather than dropping text a sloppy writer put there.
            while (i < n && t[i] != '\t' && t[i] != '\r' && t[i] != '\n') f += t[i++];
        } else {
            std::size_t s = i;
            while (i < n && t[i] != '\t' && t[i] != '\r' && t[i] != '\n') ++i;
            f.assign(t.substr(s, i - s));
        }

        if (i >= n) {
            if (!final) return Result::Incomplete;
            next = n;
            break;
        }
        char c = t[i];
        if (c == '\t') { ++i; continue; }
        if (c == '\n') { next = i + 1; break; }
        // '\r'
        if (i + 1 >= n) {
            if (!final) return Result::Incomplete; // the LF of a CRLF may still come
            next = n;
            break;
        }
        next = i + (t[i + 1] == '\n' ? 2 : 1);
        break;
    }

    fields_.resize(nFields);
    return Result::Record;
}

} // namespace lv
