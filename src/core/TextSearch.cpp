/**
 * @file TextSearch.cpp
 * @brief Search of the search bar, see TextSearch.h.
 */

#include "TextSearch.h"

#include "Encoding.h"
#include "LogModel.h"

namespace lv {

namespace {

/// Letters, digits and '_'; every byte of a multi-byte UTF-8 sequence counts as a letter (umlauts).
bool wordByte(char c) {
    auto b = static_cast<unsigned char>(c);
    return b >= 0x80 || b == '_' || (b >= '0' && b <= '9') || (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z');
}

} // namespace

std::shared_ptr<const TextSearch> TextSearch::make(std::string text, SearchOptions options, std::string& error) {
    error.clear();
    if (text.empty()) return nullptr;
    std::shared_ptr<TextSearch> s(new TextSearch);
    s->lower_ = toLowerUtf8(text);
    s->options_ = options;
    if (options.regex) {
        // Whole word: \b around the expression, as editors do it
        std::string pattern = options.wholeWord ? "\\b(?:" + text + ")\\b" : text;
        auto flags = std::regex::ECMAScript | std::regex::optimize;
        if (!options.matchCase) flags |= std::regex::icase;
        try {
            s->rx_ = std::regex(pattern, flags);
        } catch (const std::regex_error& e) {
            error = e.what();
            if (error.empty()) error = "Invalid regex";
            return nullptr;
        }
    }
    s->text_ = std::move(text);
    return s;
}

bool TextSearch::wordBounded(std::string_view t, std::size_t b, std::size_t e) {
    return (b == 0 || !wordByte(t[b - 1])) && (e >= t.size() || !wordByte(t[e]));
}

std::size_t TextSearch::findFrom(std::string_view t, std::size_t from, std::size_t& end, bool lowered) const {
    if (options_.regex) {
        while (from <= t.size()) {
            std::cmatch m;
            auto flags = from > 0 ? std::regex_constants::match_prev_avail : std::regex_constants::match_default;
            if (!std::regex_search(t.data() + from, t.data() + t.size(), m, rx_, flags)) return std::string_view::npos;
            const auto b = from + static_cast<std::size_t>(m.position(0));
            const auto len = static_cast<std::size_t>(m.length(0));
            if (len > 0) {
                end = b + len;
                return b;
            }
            from = b + 1;   // an empty match ("^", "x*"): nothing to mark, look further
        }
        return std::string_view::npos;
    }
    const std::string& needle = options_.matchCase && !lowered ? text_ : lower_;
    for (auto p = t.find(needle, from); p != std::string_view::npos; p = t.find(needle, p + 1)) {
        if (!options_.wholeWord || wordBounded(t, p, p + needle.size())) {
            end = p + needle.size();
            return p;
        }
    }
    return std::string_view::npos;
}

bool TextSearch::contains(std::string_view text) const {
    std::size_t end = 0;
    if (!options_.regex && !options_.matchCase) return findFrom(toLowerUtf8(text), 0, end, true) != std::string_view::npos;
    return findFrom(text, 0, end, false) != std::string_view::npos;
}

std::vector<std::pair<std::size_t, std::size_t>> TextSearch::find(std::string_view text, std::size_t max) const {
    std::vector<std::pair<std::size_t, std::size_t>> out;
    // Ignoring case, the plain search runs on the lower-case text; toLowerUtf8 keeps
    // the byte length of every character, so the positions are those of @p text.
    std::string lowered;
    const bool lower = !options_.regex && !options_.matchCase;
    if (lower) lowered = toLowerUtf8(text);
    std::string_view t = lower ? std::string_view(lowered) : text;
    std::size_t from = 0, end = 0;
    while (out.size() < max) {
        auto b = findFrom(t, from, end, lower);
        if (b == std::string_view::npos) break;
        out.emplace_back(b, end);
        from = end;
    }
    return out;
}

bool TextSearch::matches(const LogEntry& e, const LogModel& model) const {
    std::size_t end = 0;
    // LogEntry::search is lower case: enough when case does not matter (icase regex included)
    if (!options_.matchCase) return findFrom(e.search, 0, end, true) != std::string_view::npos;
    // Matching case: a row without the text in any case cannot match
    if (!options_.regex && e.search.find(lower_) == std::string::npos) return false;
    const std::string row = rowText(e, model.source(e.source).tag);
    return findFrom(row, 0, end, false) != std::string_view::npos;
}

std::string TextSearch::rowText(const LogEntry& e, std::string_view tag) {
    // The same parts as LogEntry::search (see SourceReader::makeEntry), in original case
    std::string s;
    s.reserve(e.search.size());
    s += std::to_string(e.line);
    for (Field f : {Field::Time, Field::Level, Field::Process, Field::Thread, Field::Duration, Field::Function,
                    Field::Message, Field::Detail, Field::LogSource}) {
        s += '\t';
        s += e.field(f);
    }
    s += '\t';
    s += tag;
    for (Field f : {Field::Status, Field::Method, Field::Url, Field::Request, Field::Response}) {
        if (e.field(f).empty()) continue;
        s += '\t';
        s += e.field(f);
    }
    return s;
}

} // namespace lv
