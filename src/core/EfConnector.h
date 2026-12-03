/**
 * @file EfConnector.h
 * @brief EfConnector logs: XML file with one `<Log>` element per request or response.
 *
 * @code{.xml}
 * <?xml version="1.0" encoding="UTF-8"?>
 * <EfConnectorLog>
 * <Log Zeit="2026-12-03T14:31:16.565+01:00" Prozess="40612" Thread="23592" Typ="Abfrage">
 *   <Aufruf>FindSubjekt</Aufruf> <URL>...</URL> <SOAP>...Envelope...</SOAP>
 * </Log>
 * <Log ... Typ="Antwort"> <Dauer>0.01</Dauer> <SOAP>...</SOAP> </Log>
 * @endcode
 *
 * REST flavour: `<Aufruf Method="GET">path?query</Aufruf>`,
 * `<RawHeaders Name= Value=/>`, response with
 * `<JSON ResponseCode="200" ResponseText="HTTP/1.1 200 OK">...</JSON>`.
 *
 * The file is written continuously and never has a closing
 * `</EfConnectorLog>`, so it is never well-formed XML. That rules out a DOM
 * parser; instead EfParser delivers only complete `<Log>` elements (tailing
 * as with TsvParser), and EfAssembler pairs request and response of the same
 * thread into one call. The result is mapped onto the ordinary LogEntry
 * fields (efFields()), so table, filters and search need no special case.
 *
 * The pretty printers are tolerant on purpose: a log is a diagnostic tool,
 * and a truncated or broken payload must still be shown rather than
 * rejected.
 */

#pragma once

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

/// @name Text formatting
///@{

/**
 * @brief Resolves `&lt; &gt; &amp; &quot; &apos; &#n; &#xn;` to UTF-8.
 *
 * Unknown entities stay as they are rather than vanishing.
 */
std::string xmlUnescape(std::string_view s);

/**
 * @brief Indents XML (2 blanks).
 *
 * Elements with pure text content stay on one line, whitespace between tags
 * is dropped. Tolerant: whatever is broken is passed through.
 */
std::string prettyXml(std::string_view xml);

/**
 * @brief Indents JSON (4 blanks, like @c JSON.stringify(x, null, 4) in the HTML viewer).
 *
 * Tolerant: it only reformats, it does not validate.
 */
std::string prettyJson(std::string_view json);

/// @brief JSON for '{' or '[', XML for '<', otherwise unchanged.
std::string prettyPayload(std::string_view payload);

/**
 * @brief Text values of all leaf elements (unescaped, trimmed, empty ones left out), joined with ' '.
 *
 * That is the "Arguments" column of SOAP calls: the values of the request
 * body in one line, searchable and short enough for a table cell.
 * @param xml   The XML text.
 * @param after Only after the first start tag with this local name (e.g. "Body"),
 *              so the SOAP header does not end up in the column.
 */
std::string xmlLeafValues(std::string_view xml, std::string_view after = {});

/// @brief "HTTP/1.1 200 OK" -> "200 OK".
std::string_view stripHttpVersion(std::string_view statusLine);

/// @brief Does the (decoded) text start like an XML file? Then it is not a TSV log.
bool looksLikeXml(std::string_view text);

///@}

/// @brief One `<Log>` element: a request or a response.
struct EfRecord {
    std::uint32_t line = 0;       ///< Line of the `<Log>` start tag (1-based).
    bool request = false;         ///< Typ="Abfrage" (otherwise a response).
    std::string time, process, thread, type;  ///< Attributes Zeit, Prozess, Thread, Typ.
    std::string call;             ///< `<Aufruf>` (unescaped).
    std::string method;           ///< `<Aufruf Method="GET">`.
    std::string url;              ///< `<URL>`.
    std::string duration;         ///< `<Dauer>` as in the log ("0,14").
    std::vector<std::pair<std::string, std::string>> headers; ///< `<RawHeaders Name Value>`.
    std::string payloadKind;      ///< "SOAP", "JSON", ... (name of the payload element).
    std::string payload;          ///< XML raw, text unescaped.
    std::string responseCode;     ///< JSON\@ResponseCode.
    std::string responseText;     ///< JSON\@ResponseText.
};

/**
 * @brief Finds complete `<Log>` elements in a growing text, without a DOM.
 *
 * Counts lines as it goes, so every record knows the line of its start tag
 * (for "jump to line" and as stable key of the entry).
 */
class EfParser {
public:
    /**
     * @brief Calls @p cb with an EfRecord&& for each complete `<Log>` element.
     *
     * @return Bytes consumed; the rest (an element that has only begun) stays
     *         with the caller for the next call.
     */
    template <class Callback>
    std::size_t parse(std::string_view text, Callback&& cb) {
        std::size_t pos = 0;
        EfRecord rec;
        while (next(text, pos, rec)) cb(std::move(rec));
        return pos;
    }

private:
    /// Finds the next complete element from @p pos; advances @p pos and #line_.
    bool next(std::string_view text, std::size_t& pos, EfRecord& out);
    std::uint32_t line_ = 1;      ///< Line number at position 0 of the next parse() text.
};

/// @brief One call = request + response (one of them may be missing).
struct EfCall {
    std::optional<EfRecord> request, response;
    /// @brief Line of the call: that of the request, so it stays the same when the response arrives.
    std::uint32_t line() const { return request ? request->line : response->line; }
};

/**
 * @brief Pairs requests and responses per process + thread.
 *
 * A connector thread makes one call at a time, so process + thread is the
 * key: a request waits for its response; if the next request of the same
 * thread comes first, the waiting one is emitted without response. A
 * response without open request (start of the log cut off) is emitted on
 * its own. Nothing is dropped.
 *
 * Tailing: requests whose response is still missing at the end of a read are
 * emitted provisionally by provisional() ("No response"), so a hanging call
 * is visible while it hangs. When the response comes later, add() delivers
 * the complete call through @c update, which replaces the entry with the same
 * line (see SourceReader::Batch::updates).
 */
class EfAssembler {
public:
    /**
     * @brief Adds a record.
     * @param r      The record (request or response).
     * @param emit   Called with an EfCall&& for a new call.
     * @param update Called with an EfCall&& for a call that was emitted provisionally before.
     */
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

    /// @brief Emits open requests not yet emitted, provisionally (sorted by line).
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

    /// @brief Number of requests waiting for their response.
    std::size_t pendingCount() const { return pending_.size(); }

private:
    /// An open request.
    struct Pending {
        EfRecord request;
        bool shown = false;   ///< Already emitted provisionally.
    };
    std::map<std::string, Pending> pending_;   ///< Key "process/thread".
};

/**
 * @brief Format of a call (SOAP/REST); @c std::nullopt if not recognisable.
 *
 * REST if there is a method, JSON payload or headers; SOAP for a SOAP payload.
 */
std::optional<LogFormat> efFormatOf(const EfCall& c);

/**
 * @brief Fields of a LogEntry for a call (indices = Field), level text included.
 *
 * HTTP status >= 400 and SOAP faults become ERROR, a call without response
 * WARNING ("No response"): so the level badges and filters work for
 * EfConnector logs exactly as for debug logs.
 */
std::array<std::string, kFieldCount> efFields(const EfCall& c);

/**
 * @brief Arguments text for the detail pane (formatted).
 *
 * SOAP envelope, or "GET path?query" plus body. Formatted only on demand
 * for the selected entry, not when loading: pretty printing every payload
 * would cost time and memory for text that is mostly never looked at.
 */
std::string efArgumentsText(const LogEntry& e);
/// @brief Results text for the detail pane: the response payload, formatted.
std::string efResultsText(const LogEntry& e);

} // namespace lv
