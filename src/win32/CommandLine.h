/**
 * @file CommandLine.h
 * @brief Command line of LogViewer.exe: parsing and the canonical form.
 *
 * @verbatim
   LogViewer.exe [-n] [-e <encoding>] [-m] [file1.log file2.log ...] [--log "a.log|b.log" ...]
   @endverbatim
 *
 * The parser is shared by the start of the process and by a running instance
 * that receives the command line of a second start (see SingleInstance.h).
 * Between the two the command line travels in its canonical form
 * (toArguments()): absolute paths, every log as one `--log` argument, so the
 * receiver needs neither the working directory nor `-m` of the sender.
 */

#pragma once

#include "core/Encoding.h"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace lvw {

/// @brief A parsed command line.
struct CommandLine {
    /// Logs in the order of the arguments, the last one becomes active; a log with several files is merged.
    std::vector<std::vector<std::filesystem::path>> logs;
    std::optional<lv::Encoding> forced; ///< -e/--encoding
    bool newInstance = false;           ///< -n/--new: never hand the files to a running instance
};

/**
 * @brief Parses the arguments (without the program name).
 *
 * Relative paths are made absolute against the current directory, so they
 * still mean the same file after being handed to another process.
 * -m/--merge is resolved here: all single files become one log at the
 * position of the first one.
 */
CommandLine parseCommandLine(const std::vector<std::wstring>& args);

/// @brief Name of @p e that lv::parseEncodingName() understands (lv::encodingName() returns display names).
std::wstring encodingArgument(lv::Encoding e);

/// @brief Canonical arguments for @p cl: `-e <name>` if forced, then `--log "a|b"` per log; never `-n`.
std::vector<std::wstring> toArguments(const CommandLine& cl);

} // namespace lvw
