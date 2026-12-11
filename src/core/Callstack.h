/**
 * @file Callstack.h
 * @brief Splits the Callstack column into frames, as fCS() in the HTML viewer.
 *
 * Format per frame: @c "<nr>  # <module>  <function>  <file>(<line>)", the
 * parts separated by at least two blanks (single blanks occur inside function
 * signatures). Frames are separated by CR/LF, or, if a writer put everything
 * on one line, split before each @c "<nr> # ".
 *
 * The detail pane shows the frames as a list and opens @c file:line in the
 * editor on a double-click; that is why file and line are split off.
 */

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace lv {

/// @brief One frame of a callstack.
struct StackFrame {
    std::string number;     ///< "1"
    std::string module;     ///< "ClipWatch.exe"
    std::string function;   ///< "wWinMain"
    std::string location;   ///< `D:\Projects\ClipWatch\ClipWatch.cpp(199)`
    std::string file;       ///< `D:\Projects\ClipWatch\ClipWatch.cpp` (empty if not recognisable)
    int line = 0;           ///< 199
    std::string raw;        ///< Original text; the only content if the frame is not parsable.
};

/**
 * @brief Splits a callstack into frames.
 *
 * Never fails: a line that does not look like a frame becomes a frame with
 * only StackFrame::raw set, so nothing of the callstack is lost.
 */
std::vector<StackFrame> parseCallstack(std::string_view cs);

/**
 * @brief Splits `D:\x\y.cpp(122)` into file and line.
 *
 * Also used for the LogSource column of TSV logs, which has the same form.
 * @return @c false if there is no "(number)" at the end; outputs unchanged then.
 */
bool splitLocation(std::string_view loc, std::string& file, int& line);

/**
 * @brief Finds the full path of a source file in a callstack.
 *
 * For logs whose LogSource column holds only a file name (or a relative
 * path): the frames of the same entry usually carry the absolute path of
 * that file. Compared case-insensitively, at a path separator, with
 * @c / and @c \\ treated alike.
 *
 * @param file      File from the LogSource column, e.g. @c "AppController.cpp".
 * @param callstack The entry's Callstack column.
 * @return The @c file of the first matching frame, or empty when none matches.
 */
std::string findInCallstack(std::string_view file, std::string_view callstack);

} // namespace lv
