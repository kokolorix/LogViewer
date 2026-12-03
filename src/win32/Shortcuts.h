#pragma once
// Tastenkuerzel des Hauptfensters an einer Stelle: daraus entstehen die
// Accelerator-Tabelle und die Liste im About-Dialog, sie koennen also nicht
// auseinanderlaufen.

#include "Util.h"

#include <span>
#include <string>

namespace lvw {

enum Cmd : WORD {
    IDM_FIND = 40001, IDM_OPEN, IDM_RELOAD, IDM_COPY, IDM_ESCAPE, IDM_REGEX, IDM_PAUSE, IDM_DETAIL, IDM_ABOUT,
    IDM_PASTE, IDM_SIDEBAR, IDM_CLOSE, IDM_NEXT, IDM_PREV, IDM_COPY_ALT, IDM_SELECT_ALL, IDM_CELLS, IDM_COPY_HEADER, IDM_RESET_FILTERS,
    IDM_ZOOM_IN, IDM_ZOOM_OUT, IDM_ZOOM_RESET,
};

// Gruppen der Liste im About-Dialog, in dieser Reihenfolge
enum class ShortcutGroup { Logs = 1, Search, Table, Sidebar, Detail, View, Mouse };

struct Command {
    WORD id;
    ShortcutGroup group;
    const wchar_t* name;
};

struct KeyBinding {
    BYTE virt;   // FVIRTKEY | FCONTROL | ...
    WORD key;
    WORD cmd;
};

// Tasten ohne Accelerator (Steuerelemente, Maus)
struct OtherKey {
    ShortcutGroup group;
    const wchar_t* keys;
    const wchar_t* name;
};

std::span<const Command> commands();         // Reihenfolge der Liste
std::span<const KeyBinding> keyBindings();
std::span<const OtherKey> otherKeys();
const wchar_t* groupName(ShortcutGroup g);

HACCEL createAcceleratorTable();
std::wstring shortcutText(BYTE virt, WORD key);   // z.B. "Ctrl+Shift+Tab"

} // namespace lvw
