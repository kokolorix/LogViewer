/**
 * @file EditorDialog.h
 * @brief Choosing the editor that opens source files ("Open source in editor").
 *
 * The command line is a template with the placeholders {file}, {folder},
 * {name}, {line} and {column} (see lv::expandEditorCommand). It is kept in
 * @c HKCU\\Software\\LogViewer\\EditorCommand. Without a stored value the
 * environment variable @c LOGVIEWER_EDITOR applies, as before, and without
 * that lv::kDefaultEditorCommand (VS Code).
 */

#pragma once

#include "Util.h"

#include <string>

namespace lvw {

/// @brief The command template in effect: registry, then LOGVIEWER_EDITOR, then the default.
std::wstring editorCommand();

/**
 * @brief Shows the dialog (modal): preset list, the command line, a Browse
 *        button for the program and the placeholders with an example.
 * @return @c true when the user saved a new command.
 */
bool showEditorDialog(HWND parent);

} // namespace lvw
