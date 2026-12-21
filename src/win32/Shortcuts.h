/**
 * @file Shortcuts.h
 * @brief Commands and shortcuts of the main window, in one place.
 *
 * The accelerator table and the list in the About dialog are both generated
 * from these tables, so they cannot drift apart.
 */

#pragma once

#include "Util.h"

#include <span>
#include <string>

namespace lvw {

/// @brief Command ids (WM_COMMAND) of menus, accelerators and toolbar buttons.
enum Cmd : WORD {
    IDM_FIND = 40001, IDM_OPEN, IDM_RELOAD, IDM_COPY, IDM_ESCAPE, IDM_REGEX, IDM_PAUSE, IDM_DETAIL, IDM_ABOUT,
    IDM_PASTE, IDM_SIDEBAR, IDM_CLOSE, IDM_NEXT, IDM_PREV, IDM_COPY_ALT, IDM_SELECT_ALL, IDM_CELLS, IDM_COPY_HEADER, IDM_RESET_FILTERS,
    IDM_ZOOM_IN, IDM_ZOOM_OUT, IDM_ZOOM_RESET, IDM_CLEAR_VIEW, IDM_SHOW_ALL, IDM_FIND_SAVE, IDM_FIND_NEXT, IDM_FIND_PREV,
    IDM_SETTINGS, IDM_OPEN_EDITOR, IDM_OPEN_FOLDER, IDM_AUTO_DETAIL, IDM_DETAIL_FLOAT, IDM_CLOSE_ALL,
    IDM_OPEN_LOG_FOLDER, IDM_FILTER_LOGS, IDM_INVERT_LOGS,
};

/// @brief Groups of the list in the About dialog, in this order.
enum class ShortcutGroup { Logs = 1, Search, Table, Sidebar, Detail, View, Mouse };

/// @brief A command with its description.
struct Command {
    WORD id;
    ShortcutGroup group;
    const wchar_t* name;
};

/// @brief A key bound to a command (one command can have several).
struct KeyBinding {
    BYTE virt;   ///< FVIRTKEY | FCONTROL | ...
    WORD key;
    WORD cmd;
};

/// @brief Keys without accelerator (handled by controls, mouse), listed in the About dialog only.
struct OtherKey {
    ShortcutGroup group;
    const wchar_t* keys;
    const wchar_t* name;
};

std::span<const Command> commands();         ///< All commands, in the order of the list.
std::span<const KeyBinding> keyBindings();   ///< All key bindings.
std::span<const OtherKey> otherKeys();       ///< Keys without accelerator.
const wchar_t* groupName(ShortcutGroup g);   ///< Display name of a group.

/// @brief Accelerator table from keyBindings().
HACCEL createAcceleratorTable();
/// @brief Display text of a key, e.g. "Ctrl+Shift+Tab".
std::wstring shortcutText(BYTE virt, WORD key);

} // namespace lvw
