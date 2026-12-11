/**
 * @file Editor.h
 * @brief External editor and Explorer: open a file (at a line), show files in their folder.
 *
 * The editor is a command template with the placeholders @c {file} and
 * @c {line}, e.g. @c code -g "{file}:{line}" or
 * @c "C:\Program Files\Notepad++\notepad++.exe" -n{line} "{file}". It runs
 * through @c cmd.exe, so PATH, @c .cmd wrappers (VS Code) and environment
 * variables such as @c %ProgramFiles% work.
 *
 * Where the template comes from, first match wins:
 *  1. the setting in the registry (value @c Editor under Software\\LogViewer),
 *     set in the dialog showDialog();
 *  2. the environment variable @c LOGVIEWER_EDITOR (the older way, kept);
 *  3. VS Code (@c code -g "{file}:{line}").
 *
 * If the program of the command is not found (cmd.exe exit code 9009, 2 or 3;
 * other exit codes count as success, devenv /Edit returns such), the file is opened with
 * the program Windows associates with it, Notepad as the last resort. Used
 * for source locations (detail pane, double-click) and for the log files
 * themselves.
 */

#pragma once

#include "Util.h"

#include <filesystem>
#include <string>
#include <vector>

namespace lvw::editor {

/// @brief The template stored in the registry; empty = not set.
std::wstring storedCommand();
/// @brief Stores the template (empty removes the setting).
void storeCommand(const std::wstring& command);
/// @brief The template in effect: setting, LOGVIEWER_EDITOR, VS Code (see the file description).
std::wstring command();

/// @brief Replaces {file} and {line} in @p tmpl; a line < 1 counts as 1.
std::wstring expand(const std::wstring& tmpl, const std::wstring& file, int line);

/**
 * @brief Opens @p file in the editor, at @p line if the template uses it.
 *
 * Asynchronous (the command runs in a thread, so a slow editor start does
 * not block the window). A missing file is reported with a message box.
 */
void open(HWND owner, const std::filesystem::path& file, int line);

/**
 * @brief Opens the folder(s) of @p files in Explorer with the files selected.
 *
 * Files in several folders open one Explorer window per folder. Missing
 * files: their folder opens without a selection, if it exists.
 */
void showInFolder(HWND owner, const std::vector<std::filesystem::path>& files);

/// @brief Settings dialog for the editor template (modal). @return @c true after OK.
bool showDialog(HWND parent);

} // namespace lvw::editor
