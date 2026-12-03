/**
 * @file Theme.h
 * @brief Colours and fonts, taken over from the CSS of the HTML viewer (:root variables).
 *
 * Same colours as the HTML viewer, so users switching between both find
 * levels and sources in the colours they know.
 */

#pragma once

#include "Util.h"
#include "core/LogEntry.h"

/// Colours, fonts and drawing helpers.
namespace lvw::theme {

inline const COLORREF kHeader   = hex(0x1e3a5f);
inline const COLORREF kHeaderTx = hex(0xffffff);
inline const COLORREF kBg       = hex(0xe8ecf0);
inline const COLORREF kCard     = hex(0xffffff);
inline const COLORREF kText1    = hex(0x1a1a2e);
inline const COLORREF kText2    = hex(0x4a5568);
inline const COLORREF kBorder   = hex(0xc8ced6);
inline const COLORREF kAccent   = hex(0x2563a8);
inline const COLORREF kAccentL  = hex(0xdbeafe);
inline const COLORREF kRowSel   = hex(0xc6dcf5);
inline const COLORREF kRowEven  = hex(0xf7f9fb);
inline const COLORREF kRowOdd   = hex(0xffffff);
inline const COLORREF kRowLine  = hex(0xedf0f4);
inline const COLORREF kErrorBad = hex(0xd32f2f);
inline const COLORREF kGreen    = hex(0x0a7d3e);

/// @brief Foreground and background colour of a badge or chip.
struct Pair { COLORREF fg, bg; };

/// @brief Colours of a level badge.
inline Pair levelColors(lv::Level l) {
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
    static const Pair p[5] = {
        {hex(0x7c3aed), hex(0xede9fe)}, {hex(0x0891b2), hex(0xe0f7fa)}, {hex(0xb45309), hex(0xfef3c7)},
        {hex(0x059669), hex(0xd1fae5)}, {hex(0xdc2626), hex(0xfee2e2)},
    };
    return p[((i % 5) + 5) % 5];
}

/// @brief Fonts for one DPI step; recreated on WM_DPICHANGED.
struct Fonts {
    /**
     * Note: do not name a member "small": rpcndr.h (pulled in via shobjidl.h)
     * has <tt>\#define small char</tt>, which would silently turn the member
     * into a syntax error in every file that includes the shell headers.
     */
    GdiObj<HFONT> ui, uiBold, uiSmall, uiSmallBold, mono, title;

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
