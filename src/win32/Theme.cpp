/**
 * @file Theme.cpp
 * @brief Palettes and the dark mode of the Win32 controls.
 *
 * Windows has no public API for dark Win32 controls. What Explorer, Notepad
 * and Notepad++ use is:
 *  - the visual styles "DarkMode_Explorer" (scroll bars, TreeView, ListView,
 *    buttons, tooltips), "DarkMode_CFD" (edit controls) and "ItemsView" with
 *    AllowDarkModeForWindow (ListView header);
 *  - SetPreferredAppMode (uxtheme ordinal 135, Windows 10 1903+) for dark
 *    popup and system menus, with FlushMenuThemes (ordinal 136);
 *  - DWMWA_USE_IMMERSIVE_DARK_MODE for the title bar (documented since
 *    Windows 11; attribute 19 on Windows 10 before 20H1).
 * The undocumented functions are looked up by ordinal and only on builds that
 * have them; if anything is missing, the controls simply stay light while the
 * self-painted parts are dark.
 */

#include "Theme.h"

#include <dwmapi.h>
#include <uxtheme.h>

namespace lvw::theme {

namespace {

constexpr wchar_t kPersonalizeKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";
constexpr UINT_PTR kHeaderSubclass = 0x7E4D;   // ListView: header text colour in the dark theme

const Palette kLight = {
    false,
    // header band
    hex(0x1e3a5f), hex(0xffffff), hex(0xc9d3e0), hex(0x2c4f7c), hex(0x5aa0ff),
    hex(0x9fb0c4), hex(0x5a7494),
    hex(0x34557f), hex(0xab3535),
    // surfaces and text
    hex(0xe8ecf0), hex(0xffffff), hex(0xffffff),
    hex(0x1a1a2e), hex(0x4a5568),
    hex(0x9aa5b1), hex(0xa8b0bc),
    hex(0xc8ced6), hex(0xe2e8f0),
    hex(0xf0f4f8), hex(0xdde3ea),
    // accent
    hex(0x2563a8), hex(0xdbeafe), hex(0xc7ddf8), hex(0xbcd4f2), hex(0x2b6cb0),
    // table
    hex(0xc6dcf5), hex(0xf7f9fb), hex(0xffffff), hex(0xedf0f4),
    // states
    hex(0xd32f2f), hex(0xfff5f5),
    hex(0x0a7d3e), hex(0xe6f4ea),
    hex(0xffffff),
    hex(0xb00000),
};

const Palette kDark = {
    true,
    // header band
    hex(0x15263d), hex(0xf2f5f9), hex(0xa9b7c9), hex(0x23395a), hex(0x5aa0ff),
    hex(0x7d8ea4), hex(0x3d5574),
    hex(0x2b4466), hex(0xab3535),
    // surfaces and text
    hex(0x181b20), hex(0x1f2329), hex(0x2a2f37),
    hex(0xe3e7ed), hex(0x9ea8b6),
    hex(0x687280), hex(0x5c6470),
    hex(0x363c46), hex(0x2f353e),
    hex(0x2a3038), hex(0x313843),
    // accent
    hex(0x6aa6f5), hex(0x1f3655), hex(0x29466e), hex(0x30558a), hex(0x7cbcff),
    // table
    hex(0x24466e), hex(0x1c1f24), hex(0x212429), hex(0x2a2e35),
    // states
    hex(0xf26b6b), hex(0x47252a),
    hex(0x4cc38a), hex(0x183a2a),
    hex(0x111418),
    hex(0xff7b7b),
};

enum class PreferredAppMode { Default, AllowDark, ForceDark, ForceLight };
using SetPreferredAppModeFn = PreferredAppMode(WINAPI*)(PreferredAppMode);
using AllowDarkModeForWindowFn = BOOL(WINAPI*)(HWND, BOOL);
using FlushMenuThemesFn = void(WINAPI*)();
using RefreshImmersiveColorPolicyStateFn = void(WINAPI*)();

/// The undocumented uxtheme functions, if this Windows has them.
struct DarkApi {
    SetPreferredAppModeFn setPreferredAppMode = nullptr;
    AllowDarkModeForWindowFn allowDarkModeForWindow = nullptr;
    FlushMenuThemesFn flushMenuThemes = nullptr;
    RefreshImmersiveColorPolicyStateFn refreshImmersiveColorPolicyState = nullptr;
    DWORD build = 0;

    DarkApi() {
        // GetVersionEx lies without a matching manifest entry; RtlGetNtVersionNumbers does not
        using RtlGetNtVersionNumbersFn = void(WINAPI*)(DWORD*, DWORD*, DWORD*);
        DWORD major = 0, minor = 0;
        if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll"))
            if (auto fn = reinterpret_cast<RtlGetNtVersionNumbersFn>(
                    reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetNtVersionNumbers"))))
                fn(&major, &minor, &build);
        build &= ~0xF0000000u;
        // Ordinal 135 is SetPreferredAppMode only from 1903 (18362) on; before it had another signature
        if (major < 10 || build < 18362) return;
        HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!ux) return;
        auto ord = [ux](WORD n) { return reinterpret_cast<void*>(GetProcAddress(ux, MAKEINTRESOURCEA(n))); };
        refreshImmersiveColorPolicyState = reinterpret_cast<RefreshImmersiveColorPolicyStateFn>(ord(104));
        allowDarkModeForWindow = reinterpret_cast<AllowDarkModeForWindowFn>(ord(133));
        setPreferredAppMode = reinterpret_cast<SetPreferredAppModeFn>(ord(135));
        flushMenuThemes = reinterpret_cast<FlushMenuThemesFn>(ord(136));
    }
};

const DarkApi& api() {
    static const DarkApi a;
    return a;
}

/// Current state; the UI thread is the only one that touches it.
struct State {
    Mode mode = Mode::System;
    const Palette* palette = &kLight;
    GdiObj<HBRUSH> card, input;   ///< for ctlColor()
};

State& state() {
    static State s;
    return s;
}

bool effectiveDark(Mode m) {
    switch (m) {
    case Mode::Light: return false;
    case Mode::Dark: return true;
    default: return systemPrefersDark();
    }
}

/// Switches palette, brushes and the app mode of uxtheme; true if dark/light changed.
bool update() {
    State& st = state();
    const bool dark = effectiveDark(st.mode);
    const bool changed = dark != st.palette->dark;
    st.palette = dark ? &kDark : &kLight;
    st.card.reset(CreateSolidBrush(st.palette->card));
    st.input.reset(CreateSolidBrush(st.palette->input));
    const DarkApi& a = api();
    if (a.setPreferredAppMode) {
        a.setPreferredAppMode(dark ? PreferredAppMode::ForceDark : PreferredAppMode::ForceLight);
        if (a.refreshImmersiveColorPolicyState) a.refreshImmersiveColorPolicyState();
        if (a.flushMenuThemes) a.flushMenuThemes();
    }
    return changed;
}

void allowDark(HWND h) {
    if (api().allowDarkModeForWindow) api().allowDarkModeForWindow(h, isDark());
}

/// Header text: the dark "ItemsView" header draws its text black unless told otherwise.
LRESULT CALLBACK headerTextProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    if (m == WM_NCDESTROY) RemoveWindowSubclass(h, &headerTextProc, id);
    if (m == WM_NOTIFY && isDark()) {
        auto* hdr = reinterpret_cast<NMHDR*>(l);
        if (hdr->code == NM_CUSTOMDRAW && hdr->hwndFrom == ListView_GetHeader(h)) {
            auto* cd = reinterpret_cast<NMCUSTOMDRAW*>(l);
            if (cd->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->dwDrawStage == CDDS_ITEMPREPAINT) {
                SetTextColor(cd->hdc, pal().text1);
                return CDRF_DODEFAULT;
            }
        }
    }
    return DefSubclassProc(h, m, w, l);
}

} // namespace

const Palette& pal() { return *state().palette; }

Mode mode() { return state().mode; }

bool setMode(Mode m) {
    if (m != Mode::Light && m != Mode::Dark) m = Mode::System;
    state().mode = m;
    return update();
}

bool refreshSystem() {
    if (api().refreshImmersiveColorPolicyState) api().refreshImmersiveColorPolicyState();
    return state().mode == Mode::System && update();
}

bool systemPrefersDark() {
    HIGHCONTRASTW hc{sizeof(hc)};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON))
        return false;   // high contrast brings its own colours; the light palette follows them best
    DWORD light = 1, size = sizeof(light);
    if (RegGetValueW(HKEY_CURRENT_USER, kPersonalizeKey, L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light,
                     &size) != ERROR_SUCCESS)
        return false;
    return light == 0;
}

void applyTitleBar(HWND top) {
    if (!top) return;
    allowDark(top);
    const BOOL dark = isDark();
    constexpr DWORD kImmersiveDarkMode = 20, kImmersiveDarkModeBefore20H1 = 19;
    if (FAILED(DwmSetWindowAttribute(top, kImmersiveDarkMode, &dark, sizeof(dark))))
        DwmSetWindowAttribute(top, kImmersiveDarkModeBefore20H1, &dark, sizeof(dark));
    // Windows 10 repaints the caption only on the next activation change
    if (IsWindowVisible(top)) {
        const bool active = GetActiveWindow() == top;
        SendMessageW(top, WM_NCACTIVATE, !active, 0);
        SendMessageW(top, WM_NCACTIVATE, active, 0);
    }
}

void applyScrollable(HWND h, const wchar_t* lightTheme) {
    if (!h) return;
    allowDark(h);
    SetWindowTheme(h, isDark() ? L"DarkMode_Explorer" : lightTheme, nullptr);
}

void applyTooltip(HWND tip) {
    if (!tip) return;
    allowDark(tip);
    SetWindowTheme(tip, isDark() ? L"DarkMode_Explorer" : nullptr, nullptr);
}

void applyListView(HWND list, const wchar_t* lightTheme) {
    if (!list) return;
    applyScrollable(list, lightTheme);
    const Palette& p = pal();
    const COLORREF bk = p.dark ? p.card : GetSysColor(COLOR_WINDOW);
    ListView_SetBkColor(list, bk);
    ListView_SetTextBkColor(list, bk);
    ListView_SetTextColor(list, p.dark ? p.text1 : GetSysColor(COLOR_WINDOWTEXT));
    if (HWND header = ListView_GetHeader(list)) {
        allowDark(header);
        SetWindowTheme(header, isDark() ? L"ItemsView" : lightTheme, nullptr);
    }
    applyTooltip(ListView_GetToolTips(list));
    DWORD_PTR unused = 0;
    if (!GetWindowSubclass(list, &headerTextProc, kHeaderSubclass, &unused))
        SetWindowSubclass(list, &headerTextProc, kHeaderSubclass, 0);
    InvalidateRect(list, nullptr, TRUE);
}

void applyTreeView(HWND tree) {
    if (!tree) return;
    applyScrollable(tree, L"Explorer");
    const Palette& p = pal();
    // -1: back to the system colours
    TreeView_SetBkColor(tree, p.dark ? p.card : static_cast<COLORREF>(-1));
    TreeView_SetTextColor(tree, p.dark ? p.text1 : static_cast<COLORREF>(-1));
    applyTooltip(TreeView_GetToolTips(tree));
    InvalidateRect(tree, nullptr, TRUE);
}

void applyButton(HWND button) {
    if (!button) return;
    allowDark(button);
    SetWindowTheme(button, isDark() ? L"DarkMode_Explorer" : nullptr, nullptr);
}

void applyEdit(HWND edit) {
    if (!edit) return;
    allowDark(edit);
    SetWindowTheme(edit, isDark() ? L"DarkMode_CFD" : nullptr, nullptr);
}

void applyDialog(HWND dlg) {
    applyTitleBar(dlg);
    EnumChildWindows(
        dlg,
        [](HWND child, LPARAM) -> BOOL {
            wchar_t cls[32]{};
            GetClassNameW(child, cls, 32);
            if (_wcsicmp(cls, WC_BUTTONW) == 0) applyButton(child);
            else if (_wcsicmp(cls, WC_EDITW) == 0) applyEdit(child);
            else if (_wcsicmp(cls, WC_LISTVIEWW) == 0) applyListView(child, L"Explorer");
            else if (_wcsicmp(cls, WC_TREEVIEWW) == 0) applyTreeView(child);
            else if (_wcsicmp(cls, WC_COMBOBOXW) == 0) applyScrollable(child, nullptr);
            return TRUE;
        },
        0);
    InvalidateRect(dlg, nullptr, TRUE);
}

HBRUSH ctlColor(UINT msg, WPARAM w, LPARAM) {
    if (!isDark()) return nullptr;
    const Palette& p = pal();
    HDC dc = reinterpret_cast<HDC>(w);
    switch (msg) {
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        SetTextColor(dc, p.text1);
        SetBkColor(dc, p.input);
        return state().input;
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:   // also read-only and disabled edit controls
    case WM_CTLCOLORBTN:
        SetTextColor(dc, p.text1);
        SetBkColor(dc, p.card);
        return state().card;
    default: return nullptr;
    }
}

} // namespace lvw::theme
