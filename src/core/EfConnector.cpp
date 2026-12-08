/**
 * @file EfConnector.cpp
 * @brief EfConnector log parsing, request/response mapping and pretty printers.
 */

#include "EfConnector.h"

#include "Encoding.h"

#include <algorithm>
#include <cctype>
#include <charconv>

namespace lv {

namespace {

/// XML whitespace.
bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

/// Strips XML whitespace.
std::string_view trim(std::string_view s) {
    while (!s.empty() && isSpace(s.front())) s.remove_prefix(1);
    while (!s.empty() && isSpace(s.back())) s.remove_suffix(1);
    return s;
}

/// Character of an XML name (lenient: every non-ASCII byte counts).
bool isNameChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.' || c == ':' ||
           static_cast<unsigned char>(c) >= 0x80;
}

/// "soap:Body" -> "Body".
std::string_view localName(std::string_view qname) {
    auto p = qname.find(':');
    return p == std::string_view::npos ? qname : qname.substr(p + 1);
}

/// Number of LFs, for the line numbers of the records.
std::uint32_t countLines(std::string_view s) {
    return static_cast<std::uint32_t>(std::count(s.begin(), s.end(), '\n'));
}

/// End of a tag starting at '<' (position after '>'), quotes respected. npos = incomplete.
std::size_t tagEnd(std::string_view s, std::size_t lt) {
    char quote = 0;
    for (std::size_t i = lt + 1; i < s.size(); ++i) {
        char c = s[i];
        if (quote) {
            if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '>') {
            return i + 1;
        }
    }
    return std::string_view::npos;
}

/// A parsed start tag: name and attributes (values unescaped).
struct Tag {
    std::string_view name;
    std::vector<std::pair<std::string_view, std::string>> attrs;
    bool selfClosing = false;
    std::string attr(std::string_view n) const {
        for (auto& [k, v] : attrs)
            if (k == n) return v;
        return {};
    }
};

/// Parses a start tag or an empty-element tag: name and attributes (single or double quotes).
Tag parseTag(std::string_view tag) {
    Tag t;
    std::size_t i = 1, n = tag.size();
    std::size_t b = i;
    while (i < n && isNameChar(tag[i])) ++i;
    t.name = tag.substr(b, i - b);
    while (i < n) {
        while (i < n && isSpace(tag[i])) ++i;
        if (i >= n || tag[i] == '>') break;
        if (tag[i] == '/') { t.selfClosing = true; ++i; continue; }
        b = i;
        while (i < n && isNameChar(tag[i])) ++i;
        std::string_view key = tag.substr(b, i - b);
        if (key.empty()) { ++i; continue; }
        while (i < n && isSpace(tag[i])) ++i;
        std::string value;
        if (i < n && tag[i] == '=') {
            ++i;
            while (i < n && isSpace(tag[i])) ++i;
            if (i < n && (tag[i] == '"' || tag[i] == '\'')) {
                char q = tag[i++];
                b = i;
                while (i < n && tag[i] != q) ++i;
                value = xmlUnescape(tag.substr(b, i - b));
                if (i < n) ++i;
            }
        }
        t.attrs.emplace_back(key, std::move(value));
    }
    return t;
}

/// Position of the matching end tag `</name>` from @p from (nesting of the same name respected).
std::size_t findClose(std::string_view s, std::string_view name, std::size_t from, std::size_t& closeEnd) {
    std::size_t depth = 0, i = from;
    while ((i = s.find('<', i)) != std::string_view::npos) {
        if (s.compare(i, 4, "<!--") == 0) {
            auto e = s.find("-->", i + 4);
            if (e == std::string_view::npos) return e;
            i = e + 3;
            continue;
        }
        if (s.compare(i, 9, "<![CDATA[") == 0) {
            auto e = s.find("]]>", i + 9);
            if (e == std::string_view::npos) return e;
            i = e + 3;
            continue;
        }
        const bool close = i + 1 < s.size() && s[i + 1] == '/';
        std::size_t nb = i + (close ? 2 : 1), ne = nb;
        while (ne < s.size() && isNameChar(s[ne])) ++ne;
        auto end = tagEnd(s, i);
        if (end == std::string_view::npos) return end;
        if (s.substr(nb, ne - nb) == name) {
            if (close) {
                if (depth == 0) { closeEnd = end; return i; }
                --depth;
            } else if (s[end - 2] != '/') {
                ++depth;
            }
        }
        i = end;
    }
    return std::string_view::npos;
}

// ---------------------------------------------------------- XML tokens --

/// A token of the lenient XML tokenizer used by the pretty printer.
struct Token {
    enum Kind { Open, Close, Empty, Other, Text } kind;
    std::string_view text;
    std::string_view name; // Open/Close/Empty
};

/// Splits XML into tags and text; never fails (broken rest becomes text).
std::vector<Token> tokenize(std::string_view s) {
    std::vector<Token> out;
    std::size_t i = 0;
    while (i < s.size()) {
        if (s[i] != '<') {
            auto lt = s.find('<', i);
            if (lt == std::string_view::npos) lt = s.size();
            out.push_back({Token::Text, s.substr(i, lt - i), {}});
            i = lt;
            continue;
        }
        std::size_t end;
        Token::Kind kind;
        if (s.compare(i, 4, "<!--") == 0) {
            end = s.find("-->", i + 4);
            end = end == std::string_view::npos ? s.size() : end + 3;
            kind = Token::Other;
        } else if (s.compare(i, 9, "<![CDATA[") == 0) {
            end = s.find("]]>", i + 9);
            end = end == std::string_view::npos ? s.size() : end + 3;
            kind = Token::Text;
        } else {
            end = tagEnd(s, i);
            if (end == std::string_view::npos) { // broken: rest as text
                out.push_back({Token::Text, s.substr(i), {}});
                break;
            }
            char c1 = i + 1 < s.size() ? s[i + 1] : 0;
            if (c1 == '/') kind = Token::Close;
            else if (c1 == '?' || c1 == '!') kind = Token::Other;
            else if (s[end - 2] == '/') kind = Token::Empty;
            else kind = Token::Open;
        }
        Token t{kind, s.substr(i, end - i), {}};
        if (kind == Token::Open || kind == Token::Close || kind == Token::Empty) {
            std::size_t nb = i + (kind == Token::Close ? 2 : 1), ne = nb;
            while (ne < end && isNameChar(s[ne])) ++ne;
            t.name = s.substr(nb, ne - nb);
        }
        out.push_back(t);
        i = end;
    }
    return out;
}

/// Appends trimmed text content.
void appendText(std::string_view text, std::string& out) {
    // CDATA unchanged; otherwise keep whitespace runs (the logger made them from line breaks)
    out += trim(text);
}

/// Content of a CDATA section, or unescaped text (in @p tmp).
std::string_view cdataOrText(std::string_view t, std::string& tmp) {
    t = trim(t);
    if (t.size() >= 12 && t.substr(0, 9) == "<![CDATA[" && t.substr(t.size() - 3) == "]]>") return t.substr(9, t.size() - 12);
    tmp = xmlUnescape(t);
    return tmp;
}

} // namespace

std::string_view formatName(LogFormat f) {
    switch (f) {
    case LogFormat::Tsv:    return "TSV";
    case LogFormat::EfSoap: return "EfConnector SOAP";
    case LogFormat::EfRest: return "EfConnector REST";
    case LogFormat::BrServer: return "BrServer";
    case LogFormat::Sqlite:   return "SQLite";
    case LogFormat::Text:     return "Text";
    }
    return {};
}

// ------------------------------------------------------------ Text format --

std::string xmlUnescape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (std::size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c != '&') { out += c; continue; }
        auto semi = s.find(';', i + 1);
        if (semi == std::string_view::npos || semi - i > 12) { out += c; continue; }
        std::string_view ent = s.substr(i + 1, semi - i - 1);
        if (ent == "lt") out += '<';
        else if (ent == "gt") out += '>';
        else if (ent == "amp") out += '&';
        else if (ent == "quot") out += '"';
        else if (ent == "apos") out += '\'';
        else if (ent.size() > 1 && ent[0] == '#') {
            unsigned long cp = 0;
            bool hex = ent[1] == 'x' || ent[1] == 'X';
            auto digits = ent.substr(hex ? 2 : 1);
            auto [p, ec] = std::from_chars(digits.data(), digits.data() + digits.size(), cp, hex ? 16 : 10);
            if (ec != std::errc{} || p != digits.data() + digits.size() || cp > 0x10FFFF || digits.empty()) {
                out += c;
                continue;
            }
            appendUtf8(static_cast<char32_t>(cp), out);
        } else {
            out += c;
            continue;
        }
        i = semi;
    }
    return out;
}

std::string prettyXml(std::string_view xml) {
    auto toks = tokenize(xml);
    std::string out;
    out.reserve(xml.size() + xml.size() / 4);
    int depth = 0;
    auto line = [&](auto&&... parts) {
        if (!out.empty()) out += '\n';
        out.append(static_cast<std::size_t>(std::max(depth, 0)) * 2, ' ');
        (appendText(parts, out), ...);
    };
    auto isBlank = [](const Token& t) { return t.kind == Token::Text && trim(t.text).empty(); };
    for (std::size_t i = 0; i < toks.size(); ++i) {
        const Token& t = toks[i];
        switch (t.kind) {
        case Token::Open: {
            std::size_t j = i + 1;
            // <a>text</a> or <a></a> on one line
            if (j < toks.size() && toks[j].kind == Token::Text && j + 1 < toks.size() &&
                toks[j + 1].kind == Token::Close && toks[j + 1].name == t.name) {
                line(t.text, toks[j].text, toks[j + 1].text);
                i = j + 1;
            } else if (j < toks.size() && toks[j].kind == Token::Close && toks[j].name == t.name) {
                line(t.text, toks[j].text);
                i = j;
            } else {
                line(t.text);
                ++depth;
            }
            break;
        }
        case Token::Close:
            --depth;
            line(t.text);
            break;
        case Token::Text:
            if (!isBlank(t)) line(t.text);
            break;
        default:
            line(t.text);
            break;
        }
    }
    return out;
}

std::string prettyJson(std::string_view s) {
    std::string out;
    out.reserve(s.size() + s.size() / 2);
    int depth = 0;
    auto newline = [&] {
        out += '\n';
        out.append(static_cast<std::size_t>(std::max(depth, 0)) * 4, ' ');
    };
    auto nextNonSpace = [&](std::size_t i) {
        while (i < s.size() && isSpace(s[i])) ++i;
        return i;
    };
    for (std::size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        switch (c) {
        case '"': {
            std::size_t b = i++;
            while (i < s.size() && s[i] != '"') i += s[i] == '\\' ? 2 : 1;
            out.append(s.substr(b, std::min(i, s.size() - 1) - b + 1));
            break;
        }
        case '{':
        case '[': {
            std::size_t j = nextNonSpace(i + 1);
            if (j < s.size() && s[j] == (c == '{' ? '}' : ']')) {
                out += c;
                out += s[j];
                i = j;
            } else {
                out += c;
                ++depth;
                newline();
            }
            break;
        }
        case '}':
        case ']':
            --depth;
            newline();
            out += c;
            break;
        case ',':
            out += c;
            newline();
            break;
        case ':':
            out += ": ";
            break;
        case ' ': case '\t': case '\r': case '\n':
            break;
        default:
            out += c;
            break;
        }
    }
    return out;
}

std::string prettyPayload(std::string_view p) {
    std::string_view t = trim(p);
    if (t.empty()) return {};
    if (t.front() == '{' || t.front() == '[') return prettyJson(t);
    if (t.front() == '<') return prettyXml(t);
    return std::string(t);
}

std::string xmlLeafValues(std::string_view xml, std::string_view after) {
    auto toks = tokenize(xml);
    std::size_t i = 0;
    if (!after.empty()) {
        while (i < toks.size() && !(toks[i].kind == Token::Open && localName(toks[i].name) == after)) ++i;
        if (i == toks.size()) i = 0; // not found: everything
    }
    std::string out, tmp;
    for (; i < toks.size(); ++i) {
        const Token& t = toks[i];
        if (t.kind != Token::Open || i + 2 >= toks.size()) continue;
        if (toks[i + 1].kind == Token::Text && toks[i + 2].kind == Token::Close && toks[i + 2].name == t.name) {
            std::string_view v = cdataOrText(toks[i + 1].text, tmp);
            v = trim(v);
            if (!v.empty()) {
                if (!out.empty()) out += ' ';
                out += v;
            }
            i += 2;
        }
    }
    return out;
}

std::string_view stripHttpVersion(std::string_view s) {
    s = trim(s);
    if (s.substr(0, 5) == "HTTP/") {
        auto sp = s.find(' ');
        if (sp != std::string_view::npos) s = trim(s.substr(sp));
    }
    return s;
}

bool looksLikeXml(std::string_view text) {
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    while (!text.empty() && isSpace(text.front())) text.remove_prefix(1);
    return !text.empty() && text.front() == '<';
}

// ---------------------------------------------------------------- Parser --

bool EfParser::next(std::string_view text, std::size_t& pos, EfRecord& out) {
    for (;;) {
        std::size_t s = text.find("<Log", pos);
        if (s == std::string_view::npos) {
            // consume everything except a "<Log" that may have only begun
            std::size_t safe = text.size() >= 3 ? text.size() - 3 : 0;
            if (safe > pos) {
                line_ += countLines(text.substr(pos, safe - pos));
                pos = safe;
            }
            return false;
        }
        if (s + 4 >= text.size()) {
            line_ += countLines(text.substr(pos, s - pos));
            pos = s;
            return false;
        }
        char after = text[s + 4];
        if (!(isSpace(after) || after == '>' || after == '/')) { // <LogXyz>
            line_ += countLines(text.substr(pos, s + 4 - pos));
            pos = s + 4;
            continue;
        }
        std::size_t openEnd = tagEnd(text, s);
        if (openEnd == std::string_view::npos) {
            line_ += countLines(text.substr(pos, s - pos));
            pos = s;
            return false;
        }
        Tag open = parseTag(text.substr(s, openEnd - s));
        std::size_t contentEnd = openEnd, end = openEnd;
        if (!open.selfClosing) {
            contentEnd = findClose(text, "Log", openEnd, end);
            if (contentEnd == std::string_view::npos) {
                line_ += countLines(text.substr(pos, s - pos));
                pos = s;
                return false;
            }
        }

        out = EfRecord{};
        out.line = line_ + countLines(text.substr(pos, s - pos));
        out.time = open.attr("Zeit");
        out.process = open.attr("Prozess");
        out.thread = open.attr("Thread");
        out.type = open.attr("Typ");
        out.request = out.type == "Abfrage" || out.type == "Request";

        // child elements
        std::string_view content = text.substr(openEnd, contentEnd - openEnd);
        std::size_t i = 0;
        while ((i = content.find('<', i)) != std::string_view::npos) {
            if (content.compare(i, 2, "</") == 0 || content.compare(i, 2, "<?") == 0 ||
                content.compare(i, 2, "<!") == 0) {
                auto e = content.compare(i, 4, "<!--") == 0 ? content.find("-->", i) : tagEnd(content, i);
                if (e == std::string_view::npos) break;
                i = e;
                continue;
            }
            auto te = tagEnd(content, i);
            if (te == std::string_view::npos) break;
            Tag child = parseTag(content.substr(i, te - i));
            std::string_view inner;
            std::size_t next = te;
            if (!child.selfClosing) {
                std::size_t ce = 0;
                auto cs = findClose(content, child.name, te, ce);
                if (cs == std::string_view::npos) {
                    inner = content.substr(te);
                    next = content.size();
                } else {
                    inner = content.substr(te, cs - te);
                    next = ce;
                }
            }
            std::string tmp;
            std::string_view name = child.name;
            if (name == "Aufruf") {
                out.call = cdataOrText(inner, tmp);
                out.method = child.attr("Method");
            } else if (name == "URL") {
                out.url = cdataOrText(inner, tmp);
            } else if (name == "Dauer") {
                out.duration = cdataOrText(inner, tmp);
            } else if (name == "RawHeaders") {
                out.headers.emplace_back(child.attr("Name"), child.attr("Value"));
            } else if (out.payloadKind.empty()) {
                out.payloadKind = name;
                std::string_view t = trim(inner);
                bool markup = t.find('<') != std::string_view::npos && t.substr(0, 9) != "<![CDATA[";
                out.payload = markup ? std::string(t) : std::string(cdataOrText(inner, tmp));
                out.responseCode = child.attr("ResponseCode");
                out.responseText = child.attr("ResponseText");
            }
            i = next;
        }

        line_ += countLines(text.substr(pos, end - pos));
        pos = end;
        return true;
    }
}

// ---------------------------------------------------------------- Entries --

std::optional<LogFormat> efFormatOf(const EfCall& c) {
    for (const auto* r : {c.request ? &*c.request : nullptr, c.response ? &*c.response : nullptr}) {
        if (!r) continue;
        if (!r->method.empty() || r->payloadKind == "JSON" || !r->headers.empty()) return LogFormat::EfRest;
        if (r->payloadKind == "SOAP") return LogFormat::EfSoap;
    }
    return std::nullopt;
}

std::array<std::string, kFieldCount> efFields(const EfCall& c) {
    std::array<std::string, kFieldCount> f;
    auto at = [&](Field x) -> std::string& { return f[static_cast<std::size_t>(x)]; };
    const EfRecord* rq = c.request ? &*c.request : nullptr;
    const EfRecord* rs = c.response ? &*c.response : nullptr;
    const EfRecord& first = rq ? *rq : *rs;
    const bool rest = efFormatOf(c) == LogFormat::EfRest;

    // "2026-12-03T14:31:16.565+01:00" -> "2026-12-03 14:31:16.565" (time zone dropped:
    // all entries of a log come from one machine, and the key sorts by timeKey)
    std::string t = first.time;
    if (t.size() > 19 && t[10] == 'T') {
        t[10] = ' ';
        auto z = t.find_first_of("+-Z", 19);
        if (z != std::string::npos) t.resize(z);
    }
    at(Field::Time) = t;
    at(Field::Process) = first.process;
    at(Field::Thread) = first.thread;

    if (rs) {
        std::string d = rs->duration;
        std::replace(d.begin(), d.end(), ',', '.');
        at(Field::Duration) = std::string(trim(d));
    }

    if (rq) {
        at(Field::Method) = rq->method;
        at(Field::Url) = rq->url;
        if (rest) {
            std::string_view call = rq->call;
            auto q = call.find('?');
            at(Field::Function) = std::string(call.substr(0, q));
            if (q != std::string_view::npos) at(Field::Message) = std::string(call.substr(q + 1));
        } else {
            at(Field::Function) = rq->call;
            at(Field::Message) = xmlLeafValues(rq->payload, "Body");
        }
        at(Field::Request) = rq->payload;
    }

    bool error = false;
    if (rs) {
        at(Field::Response) = rs->payload;
        if (!rs->responseText.empty() || !rs->responseCode.empty()) {
            at(Field::Status) = rs->responseText.empty() ? rs->responseCode
                                                         : std::string(stripHttpVersion(rs->responseText));
            int code = 0;
            std::string_view codeText = rs->responseCode.empty() ? std::string_view(at(Field::Status))
                                                                 : std::string_view(rs->responseCode);
            std::from_chars(codeText.data(), codeText.data() + codeText.size(), code);
            error = code >= 400;
        } else if (rs->payload.find(":Fault>") != std::string::npos ||
                   rs->payload.find("<Fault>") != std::string::npos ||
                   rs->payload.find("<Fault ") != std::string::npos) {
            at(Field::Status) = "Fault";
            error = true;
        } else {
            at(Field::Status) = "OK";
        }
    } else {
        at(Field::Status) = "No response";
    }
    at(Field::Level) = error ? "ERROR" : (rs ? "INFO" : "WARNING");

    // Details: URL, headers, lines of both <Log> elements
    std::string& d = at(Field::Detail);
    auto kv = [&](std::string_view k, std::string_view v) {
        if (v.empty()) return;
        d += k;
        d += ": ";
        d += v;
        d += '\n';
    };
    if (rq) {
        kv("URL", rq->url);
        kv("Request", rq->time + " (line " + std::to_string(rq->line) + ")");
    }
    if (rs) {
        kv("Response", rs->time + " (line " + std::to_string(rs->line) + ")");
        kv("Status", rs->responseText);
    }
    auto headers = [&](std::string_view title, const EfRecord* r) {
        if (!r || r->headers.empty()) return;
        d += '\n';
        d += title;
        d += ":\n";
        for (auto& [k, v] : r->headers) {
            d += "  ";
            d += k;
            d += ": ";
            d += v;
            d += '\n';
        }
    };
    headers("Request headers", rq);
    headers("Response headers", rs);
    while (!d.empty() && d.back() == '\n') d.pop_back();
    return f;
}

std::string efArgumentsText(const LogEntry& e) {
    std::string out;
    if (!e.field(Field::Method).empty()) {
        out += e.field(Field::Method);
        out += ' ';
        out += e.field(Field::Function);
        if (!e.field(Field::Message).empty()) {
            out += '?';
            out += e.field(Field::Message);
        }
        std::string body = prettyPayload(e.field(Field::Request));
        if (!body.empty()) {
            out += "\n\n";
            out += body;
        }
        return out;
    }
    return prettyPayload(e.field(Field::Request));
}

std::string efResultsText(const LogEntry& e) { return prettyPayload(e.field(Field::Response)); }

} // namespace lv
