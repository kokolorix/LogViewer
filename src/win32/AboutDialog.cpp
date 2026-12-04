/**
 * @file AboutDialog.cpp
 * @brief About dialog: version, commit, shortcuts.
 */

#include "AboutDialog.h"

#include "Resource.h"
#include "Shortcuts.h"
#include "Theme.h"
#include "Updater.h"
#include "Version.h" // generated: tools/GenerateVersion.ps1 or cmake/GenerateVersion.cmake

#include <cstring>
#include <string>
#include <vector>

namespace lvw {

namespace {

constexpr UINT_PTR kCopyFeedbackTimer = 1;  // restores the caption of the copy button
constexpr UINT kCopyFeedbackDelay = 1200;   // that long "Copied" stays on the button (ms)
constexpr wchar_t kCopyCaption[] = L"&Copy";

bool copyText(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    bool ok = false;
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        memcpy(GlobalLock(mem), text.c_str(), bytes);
        GlobalUnlock(mem);
        ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
        if (!ok) GlobalFree(mem);
    }
    CloseClipboard();
    return ok;
}

/// Tooltip for a control of the dialog; destroyed with the dialog.
void addTooltip(HWND dlg, int id, const std::wstring& text) {
    HWND tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                               CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, dlg, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
    if (!tip) return;
    TTTOOLINFOW ti{};
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = dlg;
    ti.uId = reinterpret_cast<UINT_PTR>(GetDlgItem(dlg, id));
    ti.lpszText = const_cast<LPWSTR>(text.c_str());
    SendMessageW(tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
    SendMessageW(tip, TTM_SETMAXTIPWIDTH, 0, 600);
}

void addGroup(HWND list, int id, const wchar_t* header) {
    LVGROUP g{};
    g.cbSize = sizeof(g);
    g.mask = LVGF_HEADER | LVGF_GROUPID;
    g.pszHeader = const_cast<LPWSTR>(header);
    g.iGroupId = id;
    ListView_InsertGroup(list, -1, &g);
}

void addRow(HWND list, int group, const std::wstring& keys, const std::wstring& command) {
    LVITEMW item{};
    item.mask = LVIF_TEXT | LVIF_GROUPID;
    item.iItem = ListView_GetItemCount(list);
    item.iGroupId = group;
    item.pszText = const_cast<LPWSTR>(keys.c_str());
    int row = ListView_InsertItem(list, &item);
    ListView_SetItemText(list, row, 1, const_cast<LPWSTR>(command.c_str()));
}

/// List of shortcuts: first the accelerators (one line per command, e.g.
/// "Pause, Ctrl+P"), then the keys of the controls and the mouse.
void fillShortcutList(HWND list) {
    if (!list) return;
    SetWindowLongPtrW(list, GWL_STYLE,
                      GetWindowLongPtrW(list, GWL_STYLE) | LVS_REPORT | LVS_SINGLESEL | LVS_NOSORTHEADER |
                          LVS_SHOWSELALWAYS);
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    LVCOLUMNW col{};
    col.mask = LVCF_TEXT | LVCF_WIDTH;
    col.pszText = const_cast<LPWSTR>(L"Keys");
    col.cx = 100;
    ListView_InsertColumn(list, 0, &col);
    col.pszText = const_cast<LPWSTR>(L"Command");
    ListView_InsertColumn(list, 1, &col);
    ListView_EnableGroupView(list, TRUE);

    for (int g = static_cast<int>(ShortcutGroup::Logs); g <= static_cast<int>(ShortcutGroup::Mouse); ++g)
        addGroup(list, g, groupName(static_cast<ShortcutGroup>(g)));

    // The ListView shows groups in insertion order of the groups, rows within in insertion order
    for (const Command& c : commands()) {
        std::wstring keys;
        for (const KeyBinding& b : keyBindings())
            if (b.cmd == c.id) keys += (keys.empty() ? L"" : L", ") + shortcutText(b.virt, b.key);
        if (!keys.empty()) addRow(list, static_cast<int>(c.group), keys, c.name);
    }
    for (const OtherKey& k : otherKeys()) addRow(list, static_cast<int>(k.group), k.keys, k.name);

    ListView_SetColumnWidth(list, 0, LVSCW_AUTOSIZE_USEHEADER);
    ListView_SetColumnWidth(list, 1, LVSCW_AUTOSIZE_USEHEADER);
}

INT_PTR CALLBACK aboutProc(HWND dlg, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_INITDIALOG: {
        SetDlgItemTextW(dlg, IDC_ABOUT_VERSION, L"LogViewer  " VER_WIDEN(VER_VERSION_STR));
        SetDlgItemTextW(dlg, IDC_ABOUT_COMMIT, VER_WIDEN(VER_COMMIT_SHORT));
        // The full hash would dominate the dialog: it is in the tooltip and goes to the clipboard
        addTooltip(dlg, IDC_ABOUT_COMMIT, L"" VER_WIDEN(VER_COMMIT_FULL) L"\r\nBranch: " VER_WIDEN(VER_BRANCH));
        const BuildInfo& run = updater::running();
        SetDlgItemTextW(dlg, IDC_ABOUT_BUILT, (L"Built " + formatLinkTime(run.linkTime)).c_str());
#if VER_DIRTY
        SetDlgItemTextW(dlg, IDC_ABOUT_DIRTY,
                        L"Uncommitted changes - binary differs from " VER_WIDEN(VER_COMMIT_SHORT) L".");
#endif
        if (updater::updateAvailable())
            SetDlgItemTextW(dlg, IDC_ABOUT_UPDATES, (L"&Update to " + updater::available().version + L"…").c_str());
        fillShortcutList(GetDlgItem(dlg, IDC_ABOUT_SHORTCUTS));
        theme::applyDialog(dlg);
        // focus OK; the dialog manager would otherwise take the copy button
        SetFocus(GetDlgItem(dlg, IDOK));
        return FALSE;
    }
    case WM_CTLCOLORSTATIC:
        if (GetDlgCtrlID(reinterpret_cast<HWND>(l)) == IDC_ABOUT_DIRTY) {
            HDC dc = reinterpret_cast<HDC>(w);
            HBRUSH bg = theme::ctlColor(msg, w, l);
            SetTextColor(dc, theme::pal().dirty);
            SetBkMode(dc, TRANSPARENT);
            return reinterpret_cast<INT_PTR>(bg ? bg : GetSysColorBrush(COLOR_BTNFACE));
        }
        [[fallthrough]];
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
        return reinterpret_cast<INT_PTR>(theme::ctlColor(msg, w, l));
    case WM_TIMER:
        if (w == kCopyFeedbackTimer) {
            KillTimer(dlg, kCopyFeedbackTimer);
            SetDlgItemTextW(dlg, IDC_ABOUT_COPY, kCopyCaption);
            return TRUE;
        }
        break;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_ABOUT_COMMIT:
            if (HIWORD(w) != STN_CLICKED) break; // SS_NOTIFY: a click on the hash copies it too
            [[fallthrough]];
        case IDC_ABOUT_COPY:
            if (copyText(dlg, VER_WIDEN(VER_COMMIT_FULL))) {
                SetDlgItemTextW(dlg, IDC_ABOUT_COPY, L"Copied");
                SetTimer(dlg, kCopyFeedbackTimer, kCopyFeedbackDelay, nullptr);
            }
            return TRUE;
        case IDC_ABOUT_UPDATES:
        case IDOK:
        case IDCANCEL: EndDialog(dlg, LOWORD(w)); return TRUE;
        }
        break;
    }
    return FALSE;
}

} // namespace

INT_PTR showAboutDialog(HWND parent) {
    return DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_ABOUT), parent, aboutProc, 0);
}

} // namespace lvw
