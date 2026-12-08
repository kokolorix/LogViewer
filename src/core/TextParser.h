/**
 * @file TextParser.h
 * @brief Line parser for plain text logs of the form "[time] [LEVEL] message".
 *
 * Written e.g. by the Update-REST-Server:
 *
 *     [2026-11-24 14:16:15] [INFO ] Update-REST-Server gestartet auf http://+:5102/
 *     [2026-11-24 15:21:06] [WARN ] Endpoint nicht gefunden: /api/status
 *
 * The level is padded to the width of the longest name ("INFO ", "WARN ").
 * One line is one record; a line that does not start with a bracketed time
 * stamp continues the message of the record before it (stack traces,
 * multi-line responses). Splitting into lines and joining continuations is
 * SourceReader's job, see LogFormat::Text; this file only knows one line.
 */

#pragma once

#include <optional>
#include <string_view>

namespace lv {

/// @brief The parts of one record line; views into the line.
struct TextLine {
    std::string_view time;     ///< Text between the first brackets, e.g. "2026-11-24 14:16:15".
    std::string_view level;    ///< Text between the second brackets, trimmed; empty if there are none.
    std::string_view message;  ///< The rest of the line, trimmed.
};

/**
 * @brief Splits a record line "[time] [LEVEL] message".
 *
 * The first bracket must hold a time stamp parseTimeKey() accepts, which is
 * what tells a record from a continuation line that happens to start with
 * '['. The level bracket is optional ("[time] message" is a record without
 * level); it is taken as level only if it is a single short word, so a
 * message that starts with "[...]" stays intact.
 *
 * @param line One line without its line break.
 * @return The parts, or @c std::nullopt if the line is not a record line.
 */
std::optional<TextLine> parseTextLine(std::string_view line);

} // namespace lv
