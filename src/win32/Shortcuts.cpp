#include "Shortcuts.h"

#include <vector>

namespace lvw {

namespace {

constexpr Command kCommands[] = {
    {IDM_OPEN, ShortcutGroup::Logs, L"Open log"},
    {IDM_RELOAD, ShortcutGroup::Logs, L"Reload log"},
    {IDM_CLOSE, ShortcutGroup::Logs, L"Close log"},
    {IDM_NEXT, ShortcutGroup::Logs, L"Next log"},
    {IDM_PREV, ShortcutGroup::Logs, L"Previous log"},
    {IDM_PAUSE, ShortcutGroup::Logs, L"Pause / resume live updates"},
    {IDM_SIDEBAR, ShortcutGroup::Logs, L"Show / hide sidebar"},
    {IDM_ABOUT, ShortcutGroup::Logs, L"About LogViewer"},
    {IDM_FIND, ShortcutGroup::Search, L"Search"},
    {IDM_REGEX, ShortcutGroup::Search, L"Regular expression on / off"},
    {IDM_PASTE, ShortcutGroup::Search, L"Paste filter from clipboard"},
    {IDM_ESCAPE, ShortcutGroup::Search, L"Close details, clear search, back to table"},
    {IDM_COPY, ShortcutGroup::Table, L"Copy selected rows"},
    {IDM_DETAIL, ShortcutGroup::Detail, L"Show / hide details"},
};

constexpr KeyBinding kBindings[] = {
    {FVIRTKEY | FCONTROL, 'F', IDM_FIND},     {FVIRTKEY | FCONTROL, 'O', IDM_OPEN},
    {FVIRTKEY, VK_F5, IDM_RELOAD},            {FVIRTKEY | FCONTROL, 'C', IDM_COPY},
    {FVIRTKEY, VK_ESCAPE, IDM_ESCAPE},        {FVIRTKEY | FCONTROL, 'R', IDM_REGEX},
    {FVIRTKEY, VK_PAUSE, IDM_PAUSE},          {FVIRTKEY | FCONTROL, 'P', IDM_PAUSE},
    {FVIRTKEY | FCONTROL, 'D', IDM_DETAIL},   {FVIRTKEY, VK_F1, IDM_ABOUT},
    {FVIRTKEY | FCONTROL, 'V', IDM_PASTE},    {FVIRTKEY | FCONTROL, 'B', IDM_SIDEBAR},
    {FVIRTKEY | FCONTROL, 'W', IDM_CLOSE},    {FVIRTKEY | FCONTROL, VK_F4, IDM_CLOSE},
    {FVIRTKEY | FCONTROL, VK_TAB, IDM_NEXT},  {FVIRTKEY | FCONTROL | FSHIFT, VK_TAB, IDM_PREV},
};

constexpr OtherKey kOther[] = {
    {ShortcutGroup::Table, L"Click", L"Show details; again on the same row: hide"},
    {ShortcutGroup::Table, L"Enter", L"Show / hide details"},
    {ShortcutGroup::Table, L"Double-click", L"Open the source location"},
    {ShortcutGroup::Table, L"Right-click", L"Copy, show only / hide this value"},
    {ShortcutGroup::Table, L"Click on header", L"Sort; again: reverse"},
    {ShortcutGroup::Table, L"Filter button in header", L"Filter by the values of the column"},
    {ShortcutGroup::Sidebar, L"Del", L"Close log / remove filter"},
    {ShortcutGroup::Sidebar, L"Enter", L"Open recent log / back to table"},
    {ShortcutGroup::Sidebar, L"Ctrl+V", L"Paste filter into the selected log"},
    {ShortcutGroup::Sidebar, L"Right-click", L"Negate, combine, copy, delete"},
    {ShortcutGroup::Detail, L"Double-click on title", L"Maximize / restore"},
    {ShortcutGroup::Detail, L"Double-click on frame", L"Open the source location"},
    {ShortcutGroup::Mouse, L"Drop files", L"Open each file as a log"},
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
        default: t += L"#" + std::to_wstring(key); break;
        }
    }
    return t;
}

} // namespace lvw
