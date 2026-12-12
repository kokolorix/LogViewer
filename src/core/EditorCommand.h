/**
 * @file EditorCommand.h
 * @brief The command line that opens a source file in an editor.
 *
 * A template with placeholders, expanded per call:
 *
 * | Placeholder | Replaced by                                   | Example                          |
 * |-------------|-----------------------------------------------|----------------------------------|
 * | @c {file}   | full path of the source file                  | `D:\Projects\App\src\Main.cpp`   |
 * | @c {folder} | folder of the file, without trailing backslash| `D:\Projects\App\src`            |
 * | @c {name}   | file name only                                | `Main.cpp`                       |
 * | @c {line}   | line number, 1 when unknown                   | `193`                            |
 * | @c {column} | column number, 1 (the logs carry no column)   | `1`                              |
 *
 * Used by lvw::editor::expand for both editors (log files and source
 * locations). No Win32 here, so the expansion is covered by the core tests.
 */

#pragma once

#include <string>
#include <string_view>

namespace lv {

/**
 * @brief Replaces the placeholders in @p command.
 *
 * Unknown placeholders and lone braces stay as they are. Placeholders are
 * matched case-insensitively ({File} works too).
 *
 * @param command Template, see the table in the file comment.
 * @param file    Full path of the source file (either slash is accepted).
 * @param line    Line, values below 1 become 1.
 * @param column  Column, values below 1 become 1.
 */
std::string expandEditorCommand(std::string_view command, std::string_view file, int line, int column = 1);

} // namespace lv
