/**
 * @file Shortcuts.cpp
 * @brief Tables of commands, key bindings and other keys; accelerator table.
 */

#include "Shortcuts.h"

#include <vector>

namespace lvw {

namespace {

constexpr Command kCommands[] = {
    {IDM_OPEN, ShortcutGroup::Logs, L"Open log"},
    {IDM_OPEN_LOG_FOLDER, ShortcutGroup::Logs, L"Open all logs of a folder"},
    {IDM_RELOAD, ShortcutGroup::Logs, L"Reload log"},
    {IDM_CLOSE, ShortcutGroup::Logs, L"Close log (or the temporary combined view)"},
    {IDM_CLOSE_ALL, ShortcutGroup::Logs, L"Close all logs"},
    {IDM_OPEN_EDITOR, ShortcutGroup::Logs, L"Open the log in the editor, at the current row"},
    {IDM_OPEN_FOLDER, ShortcutGroup::Logs, L"Show the log file in its folder (Explorer)"},
    {IDM_NEXT, ShortcutGroup::Logs, L"Next log"},
    {IDM_PREV, ShortcutGroup::Logs, L"Previous log"},
    {IDM_PAUSE, ShortcutGroup::Logs, L"Pause / resume live updates"},
    {IDM_CLEAR_VIEW, ShortcutGroup::Logs, L"Clear view: hide all entries so far (the file stays unchanged)"},
    {IDM_SHOW_ALL, ShortcutGroup::Logs, L"Show all entries again after clearing"},
    {IDM_SIDEBAR, ShortcutGroup::Logs, L"Show / hide sidebar"},
    {IDM_SETTINGS, ShortcutGroup::Logs, L"Settings"},
    {IDM_ABOUT, ShortcutGroup::Logs, L"About LogViewer"},
    {IDM_FIND, ShortcutGroup::Search, L"Search bar: open (the Find button closes it again)"},
    {IDM_FIND_NEXT, ShortcutGroup::Search, L"Next match"},
    {IDM_FIND_PREV, ShortcutGroup::Search, L"Previous match"},
    {IDM_FIND_SAVE, ShortcutGroup::Search, L"Save the search: into the filter being edited, otherwise as a new filter rule"},
    {IDM_REGEX, ShortcutGroup::Search, L"Search bar: regular expression on / off"},
    {IDM_PASTE, ShortcutGroup::Search, L"Paste filter from clipboard"},
    {IDM_ESCAPE, ShortcutGroup::Search, L"Close search bar or details, back to table"},
    {IDM_COPY, ShortcutGroup::Table, L"Copy selection (tab-separated, header as set); in the details: the selected text"},
    {IDM_COPY_ALT, ShortcutGroup::Table, L"Copy selection with / without header (the other way round)"},
    {IDM_SELECT_ALL, ShortcutGroup::Table, L"Select all rows (cells); in the details: all text; in the sidebar: all logs"},
    {IDM_FILTER_LOGS, ShortcutGroup::Sidebar, L"Filter the open logs by name, e.g. a process id"},
    {IDM_INVERT_LOGS, ShortcutGroup::Sidebar, L"Invert the selection of logs"},
    {IDM_CELLS, ShortcutGroup::Table, L"Cell selection on / off"},
    {IDM_COPY_HEADER, ShortcutGroup::Table, L"Copy with header on / off"},
    {IDM_DETAIL, ShortcutGroup::Detail, L"Show / hide details"},
    {IDM_DETAIL_FLOAT, ShortcutGroup::Detail, L"Details in a window of their own (e.g. on a second screen) / back into the main window"},
    {IDM_ZOOM_IN, ShortcutGroup::View, L"Zoom in (table and details)"},
    {IDM_ZOOM_OUT, ShortcutGroup::View, L"Zoom out"},
    {IDM_ZOOM_RESET, ShortcutGroup::View, L"Reset zoom to 100%"},
};

constexpr KeyBinding kBindings[] = {
    {FVIRTKEY | FCONTROL, 'F', IDM_FIND},     {FVIRTKEY | FCONTROL, 'O', IDM_OPEN},
    {FVIRTKEY | FCONTROL | FSHIFT, 'O', IDM_OPEN_LOG_FOLDER},
    {FVIRTKEY | FCONTROL | FSHIFT, 'F', IDM_FILTER_LOGS}, {FVIRTKEY | FCONTROL, 'I', IDM_INVERT_LOGS},
    {FVIRTKEY, VK_F5, IDM_RELOAD},            {FVIRTKEY | FCONTROL, 'C', IDM_COPY},
    {FVIRTKEY, VK_ESCAPE, IDM_ESCAPE},        {FVIRTKEY | FCONTROL, 'R', IDM_REGEX},
    {FVIRTKEY, VK_PAUSE, IDM_PAUSE},          {FVIRTKEY | FCONTROL, 'P', IDM_PAUSE},
    {FVIRTKEY | FCONTROL, 'D', IDM_DETAIL},   {FVIRTKEY, VK_F1, IDM_ABOUT},
    {FVIRTKEY | FCONTROL | FSHIFT, 'D', IDM_DETAIL_FLOAT},
    {FVIRTKEY | FCONTROL, 'V', IDM_PASTE},    {FVIRTKEY | FCONTROL, 'B', IDM_SIDEBAR},
    {FVIRTKEY | FCONTROL, 'W', IDM_CLOSE},    {FVIRTKEY | FCONTROL, VK_F4, IDM_CLOSE},
    {FVIRTKEY | FCONTROL | FSHIFT, 'W', IDM_CLOSE_ALL},
    {FVIRTKEY | FCONTROL, VK_TAB, IDM_NEXT},  {FVIRTKEY | FCONTROL | FSHIFT, VK_TAB, IDM_PREV},
    {FVIRTKEY | FCONTROL | FSHIFT, 'C', IDM_COPY_ALT}, {FVIRTKEY | FCONTROL, 'A', IDM_SELECT_ALL},
    {FVIRTKEY | FCONTROL | FSHIFT, 'X', IDM_CELLS},    {FVIRTKEY | FCONTROL | FSHIFT, 'H', IDM_COPY_HEADER},
    {FVIRTKEY | FCONTROL, VK_OEM_PLUS, IDM_ZOOM_IN},   {FVIRTKEY | FCONTROL, VK_ADD, IDM_ZOOM_IN},
    {FVIRTKEY | FCONTROL, VK_OEM_MINUS, IDM_ZOOM_OUT}, {FVIRTKEY | FCONTROL, VK_SUBTRACT, IDM_ZOOM_OUT},
    {FVIRTKEY | FCONTROL, '0', IDM_ZOOM_RESET},        {FVIRTKEY | FCONTROL, VK_NUMPAD0, IDM_ZOOM_RESET},
    {FVIRTKEY | FCONTROL, 'L', IDM_CLEAR_VIEW},        {FVIRTKEY | FCONTROL | FSHIFT, 'L', IDM_SHOW_ALL},
    {FVIRTKEY | FCONTROL, 'S', IDM_FIND_SAVE},
    {FVIRTKEY | FCONTROL, 'E', IDM_OPEN_EDITOR},        {FVIRTKEY | FCONTROL | FSHIFT, 'E', IDM_OPEN_FOLDER},
    {FVIRTKEY | FCONTROL, VK_OEM_COMMA, IDM_SETTINGS},
    {FVIRTKEY, VK_F3, IDM_FIND_NEXT},                  {FVIRTKEY | FSHIFT, VK_F3, IDM_FIND_PREV},
};

constexpr OtherKey kOther[] = {
    {ShortcutGroup::Table, L"Click", L"Select row (cell), show details; again on the same row: hide"},
    {ShortcutGroup::Table, L"Click and drag", L"Select a range of rows (cells)"},
    {ShortcutGroup::Table, L"Shift+Click", L"Select from the anchor to here"},
    {ShortcutGroup::Table, L"Ctrl+Click", L"Add / remove a row (cell), also with dragging"},
    {ShortcutGroup::Table, L"Ctrl+Shift+Click", L"Add the range from the anchor to here"},
    {ShortcutGroup::Table, L"Arrow keys, PgUp/PgDn, Home/End", L"Move; with Shift: extend the selection"},
    {ShortcutGroup::Table, L"Ctrl+Arrow keys", L"Move without changing the selection"},
    {ShortcutGroup::Table, L"Ctrl+Space", L"Add / remove the current row (cell)"},
    {ShortcutGroup::Table, L"Enter", L"Show / hide details"},
    {ShortcutGroup::Table, L"Double-click", L"Open the source location"},
    {ShortcutGroup::Table, L"Right-click", L"Copy, copy settings, show only / hide this value"},
    {ShortcutGroup::Table, L"Click on header", L"Sort; again: reverse"},
    {ShortcutGroup::Table, L"Filter button in header", L"Filter by the values of the column"},
    {ShortcutGroup::Search, L"Enter / Shift+Enter", L"Search bar: next / previous match"},
    {ShortcutGroup::Search, L"Alt+C, Alt+W, Alt+R", L"Search bar: match case, whole word, regular expression"},
    {ShortcutGroup::Search, L"Alt+L", L"Search bar: show only the rows with matches"},
    {ShortcutGroup::Search, L"Esc", L"Search bar: close"},
    {ShortcutGroup::Sidebar, L"Ctrl+Click on a log", L"Add / remove the log: several selected logs are shown combined, temporarily"},
    {ShortcutGroup::Sidebar, L"Shift+Click on a log, Shift+arrow keys", L"Select the logs from the anchor to here"},
    {ShortcutGroup::Sidebar, L"Ctrl+Shift+Click on a log", L"Add the logs from the anchor to here"},
    {ShortcutGroup::Sidebar, L"Click on a log, hold, drag", L"Select a range of logs (dragging at once moves the log)"},
    {ShortcutGroup::Sidebar, L"Click on \"OPEN LOGS\"", L"Sort the logs by name; again: reverse"},
    {ShortcutGroup::Sidebar, L"Ctrl+A", L"Select all logs the filter shows: combined, temporarily"},
    {ShortcutGroup::Sidebar, L"Enter, Down / Esc", L"In the filter field: to the first log / clear the filter"},
    {ShortcutGroup::Sidebar, L"Del", L"Close log (all selected logs) / remove filter"},
    {ShortcutGroup::Sidebar, L"Enter, F2, Double-click", L"Edit filter: value list or text in place"},
    {ShortcutGroup::Sidebar, L"Enter", L"Open recent log / back to table (other items)"},
    {ShortcutGroup::Sidebar, L"Ctrl+V", L"Paste filter into the selected log"},
    {ShortcutGroup::Sidebar, L"Right-click", L"Edit in search bar, negate, combine, copy, delete"},
    {ShortcutGroup::Detail, L"Double-click on title", L"Maximize / restore"},
    {ShortcutGroup::Detail, L"Double-click on frame", L"Open the source location"},
    {ShortcutGroup::View, L"Ctrl+Mouse wheel", L"Zoom in / out"},
    {ShortcutGroup::View, L"Click on zoom in the status bar", L"Reset zoom to 100%"},
    {ShortcutGroup::Mouse, L"Right-click on the toolbar", L"Show / hide the button labels"},
    {ShortcutGroup::Mouse, L"Drop files", L"Open each file as a log; a folder: all its logs"},
    {ShortcutGroup::Mouse, L"Ctrl+Drop files", L"Merge into the current log"},
    {ShortcutGroup::Mouse, L"Double-click on value", L"Column filter: only this value"},
};

} // namespace

std::span<const Command> commands() { return kCommands; }
std::span<const KeyBinding> keyBindings() { return kBindings; }
std::span<const OtherKey> otherKeys() { return kOther; }

const wchar_t* groupName(ShortcutGroup g) {
    switch (g) {
    case ShortcutGroup::Logs: return L"Window and logs";
    case ShortcutGroup::Search: return L"Search and filter";
    case ShortcutGroup::Table: return L"Table";
    case ShortcutGroup::Sidebar: return L"Sidebar";
    case ShortcutGroup::Detail: return L"Details";
    case ShortcutGroup::View: return L"View";
    case ShortcutGroup::Mouse: return L"Mouse";
    }
    return L"";
}

HACCEL createAcceleratorTable() {
    std::vector<ACCEL> acc;
    for (const KeyBinding& b : kBindings) acc.push_back({b.virt, b.key, b.cmd});
    return CreateAcceleratorTableW(acc.data(), static_cast<int>(acc.size()));
}

std::wstring shortcutText(BYTE virt, WORD key) {
    std::wstring t;
    if (virt & FCONTROL) t += L"Ctrl+";
    if (virt & FALT) t += L"Alt+";
    if (virt & FSHIFT) t += L"Shift+";
    if (!(virt & FVIRTKEY)) {
        t += static_cast<wchar_t>(key);
    } else if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) {
        t += static_cast<wchar_t>(key);
    } else if (key >= VK_F1 && key <= VK_F24) {
        t += L"F" + std::to_wstring(key - VK_F1 + 1);
    } else {
        switch (key) {
        case VK_INSERT: t += L"Ins"; break;
        case VK_DELETE: t += L"Del"; break;
        case VK_RETURN: t += L"Enter"; break;
        case VK_ESCAPE: t += L"Esc"; break;
        case VK_TAB: t += L"Tab"; break;
        case VK_SPACE: t += L"Space"; break;
        case VK_PAUSE: t += L"Pause"; break;
        case VK_OEM_PLUS: t += L"+"; break;
        case VK_OEM_MINUS: t += L"-"; break;
        case VK_OEM_COMMA: t += L","; break;
        case VK_ADD: t += L"Num +"; break;
        case VK_SUBTRACT: t += L"Num -"; break;
        case VK_NUMPAD0: t += L"Num 0"; break;
        default: t += L"#" + std::to_wstring(key); break;
        }
    }
    return t;
}

} // namespace lvw
