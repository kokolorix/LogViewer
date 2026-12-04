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
    const bool lfOnly = lfTerminated();
    // Characters that end an unquoted field. In LF mode a bare CR is data
    // (BrServer callstack frames); a CR directly before the LF is stripped below.
    auto endsField = [&](char c) { return c == '\t' || c == '\n' || (!lfOnly && c == '\r'); };
    // Remembers the line end convention once the first record is complete.
    auto decide = [&](bool lf) { if (!lfOnly_) lfOnly_ = lf; };

    // Empty line?
    if (t[i] == '\n') { next = i + 1; decide(true); return Result::Empty; }
    if (t[i] == '\r') {
        if (i + 1 < n) {
            const bool crlf = t[i + 1] == '\n';
            next = i + (crlf ? 2 : 1);
            decide(crlf);
            return Result::Empty;
        }
        if (!final) return Result::Incomplete;
        next = n;
        return Result::Empty;
    }

    for (;;) {
        std::string& f = field();
        bool quoted = false;
        if (i < n && t[i] == '"') {
            // Quoted field
            quoted = true;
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
            // rather than dropping text a sloppy writer put there. A CR always stops
            // here: in LF mode it is handled as a separator below.
            while (i < n && t[i] != '\t' && t[i] != '\r' && t[i] != '\n') f += t[i++];
        } else {
            std::size_t s = i;
            while (i < n && !endsField(t[i])) ++i;
            f.assign(t.substr(s, i - s));
        }

        if (i >= n) {
            if (!final) return Result::Incomplete;
            next = n;
            break;
        }
        char c = t[i];
        if (c == '\t') { ++i; continue; }
        if (c == '\n') {
            // LF mode: the CR(s) of the CRLF ended up in the unquoted field.
            while (!f.empty() && f.back() == '\r') f.pop_back();
            next = i + 1;
            decide(true);
            break;
        }
        // '\r' (in LF mode only reached right after a closing quote)
        if (i + 1 >= n) {
            if (!final) return Result::Incomplete; // the LF of a CRLF may still come
            next = n;
            break;
        }
        if (t[i + 1] == '\n') {
            next = i + 2;
            decide(true);
            break;
        }
        if (lfOnly && quoted) { ++i; continue; } // "message"CR<callstack>: CR as field separator
        next = i + 1;
        decide(false);
        break;
    }

    fields_.resize(nFields);
    return Result::Record;
}

} // namespace lv
