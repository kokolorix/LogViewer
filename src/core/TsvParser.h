/**
 * @file TsvParser.h
 * @brief Parser for the tab-separated debug logs.
 *
 * Same rules as @c ConvertFrom-Csv @c -Delimiter "`t", which the logs were
 * written for:
 *
 * - fields optionally in "..." with "" as escape;
 * - inside quotes tabs, CR and LF may occur (callstacks use a bare CR);
 * - end of record: LF, CRLF or a single CR outside quotes;
 * - empty lines are skipped.
 *
 * One exception to the last-but-one rule, see TsvParser::lfTerminated():
 * once the first record has ended with LF or CRLF, a bare CR no longer ends
 * a record. The BrServer logs depend on that: they write the callstack
 * without quotes and without a tab after the quoted message, its frames
 * separated by bare CRs, and end the record with CRLF.
 */

#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lv {

/**
 * @brief Splits text into records of fields.
 *
 * The parser keeps no text across calls: parse() delivers only complete
 * records and returns how many bytes it consumed. The rest stays with the
 * caller, who appends the next block and calls again. That is what tailing
 * needs: a record the writer has only half written (a callstack in quotes,
 * a CR whose LF is still missing) is simply parsed again on the next poll,
 * without a resumable state machine.
 *
 * The field vector is reused between records, so a record costs no
 * allocation once the strings have grown.
 */
class TsvParser {
public:
    /**
     * @brief Parses as many complete records as @p text holds.
     *
     * @param text  Decoded text (UTF-8).
     * @param cb    Called as @c cb(const std::vector<std::string>& fields) for each record;
     *              the vector is only valid during the call.
     * @param final @c true at the end of the file: a last record without
     *              terminating line break is delivered too, an unterminated
     *              quote is accepted.
     * @return Bytes consumed; the caller keeps the rest for the next call.
     */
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

    /**
     * @brief Do records end at LF only (bare CR is data)?
     *
     * Decided by the first record of the text: if it ends with LF or CRLF,
     * the file evidently uses those as line ends, and a bare CR is then
     * treated as data, also outside quotes. A file whose first record ends
     * with a bare CR (old Mac style) keeps CR as record end.
     *
     * In this mode a closing quote followed by a bare CR also ends the
     * field, as a tab would: BrServer writes @c "message"CR followed by the
     * callstack frames, with the tab before the Callstack column missing.
     * Gluing the frames onto the message instead would lose the column.
     */
    bool lfTerminated() const { return lfOnly_.value_or(false); }

private:
    /// Outcome of parseRecord().
    enum class Result {
        Record,      ///< A record is in #fields_.
        Empty,       ///< An empty line, skipped.
        Incomplete   ///< The record is not complete yet; wait for more text.
    };
    /// Parses one record starting at @p pos; on Record/Empty @p next is the start of the following one.
    Result parseRecord(std::string_view text, std::size_t pos, bool final, std::size_t& next);

    std::vector<std::string> fields_;   ///< Fields of the current record, reused between records.
    /// Line end convention, see lfTerminated(); empty until the first record is complete.
    std::optional<bool> lfOnly_;
};

} // namespace lv
