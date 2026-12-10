/**
 * @file Theme.h
 * @brief Colours and fonts, taken over from the CSS of the HTML viewer (:root variables), and the dark theme.
 *
 * Same colours as the HTML viewer, so users switching between both find
 * levels and sources in the colours they know. The dark theme swaps the
 * palette (pal()) and switches the common controls, menus, scroll bars and
 * title bars to their dark styles; see Theme.cpp for the Windows details.
 */

#pragma once

#include "Util.h"
#include "core/LogEntry.h"

/// Colours, fonts, drawing helpers and the light/dark theme.
namespace lvw::theme {

/// @brief Theme choice of the user, stored as HKCU\\Software\\LogViewer\\Theme (DWORD).
enum class Mode : DWORD {
    System = 0,   ///< Follow the Windows setting "Choose your app mode".
    Light = 1,
    Dark = 2,
};

/// @brief Foreground and background colour of a badge or chip.
struct Pair { COLORREF fg, bg; };

/**
 * @brief All colours of the UI for one theme.
 *
 * The light palette is the one of the HTML viewer (:root variables); the dark
 * palette keeps its hues and swaps the lightness, so levels and sources keep
 * the colours users know.
 */
struct Palette {
    bool dark;
    // Header band (dark in both themes)
    COLORREF header, headerText, headerSub, headerTrack, headerBar;
    COLORREF headerMuted, headerMutedBorder;   ///< Excluded level chip.
    COLORREF headerHotMax, headerHotClose;     ///< Hot buttons in the caption of the detail pane.
    // Surfaces and text
    COLORREF bg;        ///< Status bar, sidebar caption.
    COLORREF card;      ///< Toolbar, search bar, detail body, table background.
    COLORREF input;     ///< Edit controls in the dark theme.
    COLORREF text1, text2;
    COLORREF muted;     ///< Disabled or read-only entries in the sidebar.
    COLORREF disabled;  ///< Disabled toolbar buttons.
    COLORREF border;
    COLORREF sectionLine;   ///< Line below a section of the detail pane.
    COLORREF hover;         ///< Hot item on a card (chips, call stack rows).
    COLORREF hoverStrong;   ///< Hot button on the bg surface (sidebar caption).
    // Accent
    COLORREF accent, accentLight;
    COLORREF accentHot;     ///< Hot section header, hot checked toolbar button.
    COLORREF pressed;       ///< Pressed toolbar button.
    COLORREF link;          ///< Source location that can be opened.
    // Table
    COLORREF rowSel, rowEven, rowOdd, rowLine;
    // States
    COLORREF errorText, errorBg;   ///< Regex error: counter text, search field background.
    COLORREF green, greenLight;
    COLORREF onSolid;              ///< Text on a solid level colour (active level chip).
    COLORREF dirty;                ///< "Uncommitted changes" in the About dialog.
    COLORREF findHit;              ///< Background of a search match in the table.
    COLORREF findCurrent;          ///< ... in the selected row (the current match).
};

/// @brief The palette of the current theme.
const Palette& pal();
/// @brief Is the dark theme in effect (for Mode::System: does Windows use dark apps)?
inline bool isDark() { return pal().dark; }
/// @brief The theme choice of the user.
Mode mode();
/**
 * @brief Sets the theme choice and switches the palette, the menus and the
 *        app mode of the common controls; windows are not touched.
 *
 * The caller re-themes its windows afterwards (applyTitleBar(), applyListView()
 * etc.) and repaints them. Returns whether the effective theme changed.
 */
bool setMode(Mode m);
/**
 * @brief Re-reads the Windows setting after @c WM_SETTINGCHANGE ("ImmersiveColorSet").
 * @return Whether the effective theme changed (only possible with Mode::System).
 */
bool refreshSystem();
/// @brief Does Windows use dark apps (AppsUseLightTheme == 0, no high contrast)?
bool systemPrefersDark();

/// @brief Dark or light title bar for a top-level window (DWMWA_USE_IMMERSIVE_DARK_MODE).
void applyTitleBar(HWND top);
/**
 * @brief Theme for a control with scroll bars (ListView, TreeView, custom windows).
 * @param lightTheme Visual style in the light theme (@c L"Explorer" or nullptr for the default).
 */
void applyScrollable(HWND h, const wchar_t* lightTheme);
/**
 * @brief ListView: background, text, scroll bars, header (also its text colour) and tooltips.
 *
 * Installs a subclass on first use that colours the header text, because the
 * dark header style ignores the theme's text colour.
 */
void applyListView(HWND list, const wchar_t* lightTheme);
/// @brief TreeView: background, text, scroll bars, tooltips.
void applyTreeView(HWND tree);
/**
 * @brief Check box state images of @p size pixels in the current palette, for touch mode.
 *
 * Unchecked and checked (accent filled, white tick), drawn 4x larger and scaled
 * down for smooth edges. @p leadingBlank puts an empty image first, as a TreeView
 * with TVS_CHECKBOXES expects it (state 0 = none); a ListView counts from 1 and
 * needs none. The caller owns the list.
 */
HIMAGELIST checkboxImages(int size, bool leadingBlank);
/// @brief Push button, check box or similar.
void applyButton(HWND button);
/// @brief Edit control: border and scroll bars (the colours come from ctlColor()).
void applyEdit(HWND edit);
/// @brief Tooltip window.
void applyTooltip(HWND tip);
/// @brief Title bar and all child controls of a dialog; call from WM_INITDIALOG.
void applyDialog(HWND dlg);
/**
 * @brief Answers WM_CTLCOLOR* of dialogs and windows with edit controls.
 * @return The brush to return from the window procedure, or nullptr in the
 *         light theme (default handling).
 */
HBRUSH ctlColor(UINT msg, WPARAM w, LPARAM l);

/// @brief Colours of a level badge.
inline Pair levelColors(lv::Level l) {
    if (isDark()) {
        switch (l) {
        case lv::Level::Fatal:
        case lv::Level::Error:   return {hex(0xf26b6b), hex(0x45232a)};
        case lv::Level::Warning: return {hex(0xffa94d), hex(0x40301a)};
        case lv::Level::Info:    return {hex(0x6cb6ff), hex(0x1c3250)};
        case lv::Level::Debug:   return {hex(0x9fb0bc), hex(0x2c353c)};
        case lv::Level::Trace:   return {hex(0x84939e), hex(0x262c31)};
        default:                 return {hex(0xa0aec0), hex(0x2a2f36)};
        }
    }
    switch (l) {
    case lv::Level::Fatal:
    case lv::Level::Error:   return {hex(0xd32f2f), hex(0xffebee)};
    case lv::Level::Warning: return {hex(0xe67c00), hex(0xfff3e0)};
    case lv::Level::Info:    return {hex(0x1565c0), hex(0xe3f2fd)};
    case lv::Level::Debug:   return {hex(0x546e7a), hex(0xeceff1)};
    case lv::Level::Trace:   return {hex(0x78909c), hex(0xf5f5f5)};
    default:                 return {hex(0x4a5568), hex(0xf0f0f0)};
    }
}

/// @brief Colours of source @p i (five colours, cyclic; src0..src4 in the HTML viewer).
inline Pair sourceColors(int i) {
    static const Pair light[5] = {
        {hex(0x7c3aed), hex(0xede9fe)}, {hex(0x0891b2), hex(0xe0f7fa)}, {hex(0xb45309), hex(0xfef3c7)},
        {hex(0x059669), hex(0xd1fae5)}, {hex(0xdc2626), hex(0xfee2e2)},
    };
    static const Pair dark[5] = {
        {hex(0xb197fc), hex(0x2f2650)}, {hex(0x4dd4ec), hex(0x133840)}, {hex(0xf5b041), hex(0x3d2f14)},
        {hex(0x4fd1a1), hex(0x143a2e)}, {hex(0xf87171), hex(0x442124)},
    };
    return (isDark() ? dark : light)[((i % 5) + 5) % 5];
}

/// @brief Fonts for one DPI step; recreated on WM_DPICHANGED.
struct Fonts {
    /**
     * Note: do not name a member "small": rpcndr.h (pulled in via shobjidl.h)
     * has <tt>\#define small char</tt>, which would silently turn the member
     * into a syntax error in every file that includes the shell headers.
     */
    GdiObj<HFONT> ui, uiBold, uiSmall, uiSmallBold, mono, title;
    GdiObj<HFONT> uiLarge, uiLargeBold;   ///< Touch mode: search bar.

    /// @brief (Re)creates all fonts for @p dpi.
    void create(UINT dpi) {
        auto mk = [dpi](int pt, int weight, const wchar_t* face) {
            LOGFONTW lf{};
            lf.lfHeight = -MulDiv(pt, static_cast<int>(dpi), 72);
            lf.lfWeight = weight;
            lf.lfCharSet = DEFAULT_CHARSET;
            lf.lfQuality = CLEARTYPE_QUALITY;
            wcscpy_s(lf.lfFaceName, face);
            return CreateFontIndirectW(&lf);
        };
        ui.reset(mk(9, FW_NORMAL, L"Segoe UI"));
        uiBold.reset(mk(9, FW_SEMIBOLD, L"Segoe UI"));
        uiSmall.reset(mk(8, FW_NORMAL, L"Segoe UI"));
        uiSmallBold.reset(mk(7, FW_BOLD, L"Segoe UI"));
        title.reset(mk(12, FW_SEMIBOLD, L"Segoe UI"));
        uiLarge.reset(mk(12, FW_NORMAL, L"Segoe UI"));
        uiLargeBold.reset(mk(12, FW_SEMIBOLD, L"Segoe UI"));
        // Cascadia Mono if installed; otherwise GDI would substitute something only
        // Consolas-like -> ask for Consolas explicitly
        mono.reset(mk(9, FW_NORMAL, hasFont(L"Cascadia Mono") ? L"Cascadia Mono" : L"Consolas"));
    }

    /// @brief Is a font family installed?
    static bool hasFont(const wchar_t* face) {
        HDC dc = GetDC(nullptr);
        LOGFONTW lf{};
        lf.lfCharSet = DEFAULT_CHARSET;
        wcscpy_s(lf.lfFaceName, face);
        bool found = false;
        EnumFontFamiliesExW(
            dc, &lf, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM p) -> int {
                *reinterpret_cast<bool*>(p) = true;
                return 0;
            },
            reinterpret_cast<LPARAM>(&found), 0);
        ReleaseDC(nullptr, dc);
        return found;
    }
};

/// @brief Filled rounded rectangle (badges, chips).
inline void fillRound(HDC dc, const RECT& r, COLORREF fill, COLORREF border, int radius) {
    GdiObj<HBRUSH> b(CreateSolidBrush(fill));
    GdiObj<HPEN> p(CreatePen(PS_SOLID, 1, border));
    auto ob = SelectObject(dc, b);
    auto op = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(dc, ob);
    SelectObject(dc, op);
}

/// @brief Filled rectangle with the DC brush (no brush to create and delete).
inline void fillRect(HDC dc, const RECT& r, COLORREF c) {
    SetDCBrushColor(dc, c);
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

} // namespace lvw::theme
