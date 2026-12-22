/**
 * @file Toolbar.cpp
 * @brief Toolbar: buttons, icons from the symbol font, labels, custom draw.
 */

#include "Toolbar.h"

#include "Shortcuts.h"
#include "Theme.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>

namespace lvw {

namespace {

/// Icons in the order of the image list.
enum Image : int {
    ImgOpen, ImgReload, ImgClose, ImgSidebar, ImgDetail, ImgAutoDetail, ImgPause, ImgClearView, ImgShowAll, ImgFind, ImgRegex, ImgReset, ImgCopy,
    ImgHeader, ImgSelectAll, ImgCells, ImgSettings, ImgAbout, ImgOpenFolder, ImgEditor, ImgShowFolder, ImgCloseAll, ImgCount
};

/// Code points in Segoe Fluent Icons / Segoe MDL2 Assets (both fonts use the same ones).
constexpr wchar_t kGlyphs[ImgCount] = {
    L'\xE8E5',  // OpenFile
    L'\xE72C',  // Refresh
    L'\xE711',  // Cancel: close log
    L'\xE8A0',  // OpenPane: sidebar
    L'\xE90D',  // DockRight: detail pane
    L'\xE7C9',  // TouchPointer: a click opens the details
    L'\xE769',  // Pause
    L'\xE74D',  // Delete (trash can): clear view
    L'\xE7B3',  // RedEye: show all again
    L'\xE721',  // Search
    L'\xE943',  // Code: regular expression
    L'\xE894',  // Clear: reset filters
    L'\xE8C8',  // Copy
    L'\xE8FD',  // BulletedList: copy header too
    L'\xE8B3',  // SelectAll
    L'\xE8A9',  // ViewAll (grid): select cells
    L'\xE713',  // Setting (gear)
    L'\xE946',  // Info: About
    L'\xE838',  // FolderOpen: open all logs of a folder
    L'\xE70F',  // Edit (pencil): open the log in the editor
    L'\xE8DA',  // OpenLocal: show the log in its folder
    L'\xEA39',  // ErrorBadge (cross in a circle): close all logs
};

/// Definition of a toolbar button.
struct Button {
    WORD cmd;          // 0 = separator
    int image;
    BYTE style;
    const wchar_t* text;
    const wchar_t* tip;
};

constexpr BYTE kPush = BTNS_BUTTON | BTNS_AUTOSIZE;
constexpr BYTE kCheck = BTNS_CHECK | BTNS_AUTOSIZE;

constexpr Button kButtons[] = {
    {IDM_OPEN, ImgOpen, kPush | BTNS_DROPDOWN, L"Open", L"Open log files; arrow: more commands and recently opened logs"},
    {IDM_RELOAD, ImgReload, kPush, L"Reload", L"Reload the log"},
    {IDM_CLOSE, ImgClose, kPush | BTNS_DROPDOWN, L"Close", L"Close the log; arrow: close all logs"},
    {0, 0, BTNS_SEP, nullptr, nullptr},
    {IDM_SIDEBAR, ImgSidebar, kCheck, L"Sidebar", L"Show / hide the sidebar"},
    {IDM_DETAIL, ImgDetail, kCheck, L"Details", L"Show / hide the details of the current row"},
    {IDM_AUTO_DETAIL, ImgAutoDetail, kCheck, L"Auto details",
     L"A click on a row opens the details (and a second click closes them); off: only the Details button does"},
    {IDM_PAUSE, ImgPause, kCheck, L"Pause", L"Pause live updates (new entries are collected)"},
    {IDM_CLEAR_VIEW, ImgClearView, kPush, L"Clear", L"Clear the view: hide all entries so far, show only new ones (the file stays unchanged)"},
    {IDM_SHOW_ALL, ImgShowAll, kPush, L"Show all", L"Show the cleared entries again"},
    {0, 0, BTNS_SEP, nullptr, nullptr},
    {IDM_FIND, ImgFind, kCheck, L"Find", L"Search bar: mark and step through matches; click again to close it"},
    {IDM_RESET_FILTERS, ImgReset, kPush, L"Reset filters", L"Reset all column filters (the filter text stays)"},
    {0, 0, BTNS_SEP, nullptr, nullptr},
    {IDM_COPY, ImgCopy, kPush, L"Copy", L"Copy the selection, tab-separated"},
    {IDM_COPY_HEADER, ImgHeader, kCheck, L"With header", L"Copy with the column headers"},
    {IDM_SELECT_ALL, ImgSelectAll, kPush, L"Select all", L"Select all rows (cells)"},
    {IDM_CELLS, ImgCells, kCheck, L"Cells", L"Select cells instead of rows"},
    {0, 0, BTNS_SEP, nullptr, nullptr},
    {IDM_SETTINGS, ImgSettings, kPush, L"Settings", L"Settings: theme, touch, zoom, editor, ..."},
    {IDM_ABOUT, ImgAbout, kPush, L"About", L"About LogViewer, shortcuts, updates"},
};

/// What "Open" and "Close" look like when they stand for another command (setAction()); cmd = that command.
constexpr Button kActions[] = {
    {IDM_OPEN_LOG_FOLDER, ImgOpenFolder, 0, L"Open folder", L"Open all logs of a folder; arrow: more commands and recently opened logs"},
    {IDM_OPEN_EDITOR, ImgEditor, 0, L"Open in editor", L"Open the log in the editor; arrow: more commands and recently opened logs"},
    {IDM_OPEN_FOLDER, ImgShowFolder, 0, L"Show in folder", L"Show the log in its folder; arrow: more commands and recently opened logs"},
    {IDM_CLOSE_ALL, ImgCloseAll, 0, L"Close all", L"Close all logs; arrow: close only the current log"},
};

/// Tooltip with shortcut, e.g. "Copy the selection, tab-separated (Ctrl+C)".
std::wstring tipOf(WORD cmd) {
    std::wstring t;
    for (const Button& b : kButtons)
        if (b.cmd == cmd && b.tip) t = b.tip;
    for (const Button& b : kActions)
        if (b.cmd == cmd) t = b.tip;
    for (const KeyBinding& k : keyBindings())
        if (k.cmd == cmd) {
            t += L" (" + shortcutText(k.virt, k.key) + L")";
            break;
        }
    return t;
}

constexpr int kIconDip = 16, kTouchIconDip = 22;   ///< Icon size at 96 DPI, normal / touch mode.
constexpr int kTouchPadXDip = 12, kTouchPadYDip = 16;   ///< Touch mode: space around icon and label at 96 DPI.

/// Icon from the symbol font, drawn white on black; the brightness becomes the alpha channel.
HIMAGELIST glyphImages(UINT dpi, COLORREF colour, int iconDip) {
    const int size = MulDiv(iconDip, static_cast<int>(dpi), 96);
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return nullptr;
    HFONT font = nullptr;
    for (const wchar_t* face : {L"Segoe Fluent Icons", L"Segoe MDL2 Assets"}) {
        LOGFONTW lf{};
        lf.lfHeight = -size;
        lf.lfCharSet = DEFAULT_CHARSET;
        lf.lfQuality = ANTIALIASED_QUALITY;
        wcscpy_s(lf.lfFaceName, face);
        HFONT f = CreateFontIndirectW(&lf);
        // GDI silently substitutes missing fonts: check the name
        HGDIOBJ old = SelectObject(dc, f);
        wchar_t actual[LF_FACESIZE]{};
        GetTextFaceW(dc, LF_FACESIZE, actual);
        SelectObject(dc, old);
        if (_wcsicmp(actual, face) == 0) {
            font = f;
            break;
        }
        DeleteObject(f);
    }
    if (!font) {
        DeleteDC(dc);
        return nullptr;
    }
    HIMAGELIST list = ImageList_Create(size, size, ILC_COLOR32, ImgCount, 0);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = size;
    bi.bmiHeader.biHeight = -size;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    const std::uint32_t r = GetRValue(colour), g = GetGValue(colour), b = GetBValue(colour);
    for (wchar_t glyph : kGlyphs) {
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp) continue;
        auto* px = static_cast<std::uint32_t*>(bits);
        const std::size_t n = static_cast<std::size_t>(size) * static_cast<std::size_t>(size);
        std::fill(px, px + n, 0u);
        HGDIOBJ ob = SelectObject(dc, bmp);
        HGDIOBJ of = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        RECT area{0, 0, size, size};
        DrawTextW(dc, &glyph, 1, &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        GdiFlush();
        for (std::size_t i = 0; i < n; ++i) {   // premultiplied alpha, as image lists expect it
            const std::uint32_t p = px[i];
            const std::uint32_t a = std::max({(p >> 16) & 0xFF, (p >> 8) & 0xFF, p & 0xFF});
            px[i] = (a << 24) | ((r * a / 255) << 16) | ((g * a / 255) << 8) | (b * a / 255);
        }
        SelectObject(dc, of);
        SelectObject(dc, ob);
        ImageList_Add(list, bmp, nullptr);
        DeleteObject(bmp);
    }
    DeleteObject(font);
    DeleteDC(dc);
    return list;
}

} // namespace

Toolbar::~Toolbar() {
    if (images_) ImageList_Destroy(images_);
    if (disabled_) ImageList_Destroy(disabled_);
}

bool Toolbar::create(HWND parent, int id, HFONT font, bool labels) {
    labels_ = labels;
    hwnd_ = CreateWindowExW(0, TOOLBARCLASSNAMEW, nullptr,
                            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | TBSTYLE_FLAT | TBSTYLE_LIST | TBSTYLE_TOOLTIPS |
                                CCS_TOP | CCS_NODIVIDER | CCS_NORESIZE,
                            0, 0, 0, 0, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                            GetModuleHandleW(nullptr), nullptr);
    if (!hwnd_) return false;
    SendMessageW(hwnd_, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    defaultPadding_ = static_cast<LPARAM>(SendMessageW(hwnd_, TB_GETPADDING, 0, 0));
    SendMessageW(hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    createImages();

    addButtons();
    return true;
}

void Toolbar::createImages() {
    const UINT dpi = dpiOf(GetParent(hwnd_));
    const int icon = touch_ ? kTouchIconDip : kIconDip;
    HIMAGELIST img = glyphImages(dpi, theme::pal().text2, icon);
    HIMAGELIST dis = glyphImages(dpi, theme::pal().disabled, icon);
    glyphs_ = img && dis;
    SendMessageW(hwnd_, TB_SETIMAGELIST, 0, reinterpret_cast<LPARAM>(glyphs_ ? img : nullptr));
    SendMessageW(hwnd_, TB_SETDISABLEDIMAGELIST, 0, reinterpret_cast<LPARAM>(glyphs_ ? dis : nullptr));
    if (images_) ImageList_Destroy(images_);
    if (disabled_) ImageList_Destroy(disabled_);
    images_ = glyphs_ ? img : nullptr;
    disabled_ = glyphs_ ? dis : nullptr;
    if (!glyphs_) {
        if (img) ImageList_Destroy(img);
        if (dis) ImageList_Destroy(dis);
        SendMessageW(hwnd_, TB_SETBITMAPSIZE, 0, MAKELPARAM(0, 0));   // without icons only text
    }
    // Before the buttons are (re)added: the toolbar measures them when they are added.
    // Touch mode: buttons big enough for a finger.
    SendMessageW(hwnd_, TB_SETPADDING, 0,
                 touch_ ? MAKELPARAM(MulDiv(kTouchPadXDip, static_cast<int>(dpi), 96),
                                     MulDiv(kTouchPadYDip, static_cast<int>(dpi), 96))
                        : defaultPadding_);
    const DWORD ex = TBSTYLE_EX_DOUBLEBUFFER | TBSTYLE_EX_DRAWDDARROWS | (glyphs_ ? TBSTYLE_EX_MIXEDBUTTONS : 0);
    SendMessageW(hwnd_, TB_SETEXTENDEDSTYLE, 0, ex);
}

void Toolbar::addButtons() {
    // Buttons are always added anew instead of switching BTNS_SHOWTEXT with
    // TB_SETBUTTONINFO: the toolbar measures a BTNS_AUTOSIZE button when it is
    // added, and a style change afterwards does not make it measure the text
    // again, so the labels stayed invisible although "Show labels" was on.
    // Checked and enabled states survive the rebuild.
    const int old = static_cast<int>(SendMessageW(hwnd_, TB_BUTTONCOUNT, 0, 0));
    BYTE states[std::size(kButtons)]{};
    for (std::size_t i = 0; i < std::size(kButtons); ++i) {
        const LRESULT st = old ? SendMessageW(hwnd_, TB_GETSTATE, kButtons[i].cmd, 0) : -1;
        states[i] = (kButtons[i].cmd && st != -1) ? static_cast<BYTE>(st) : static_cast<BYTE>(TBSTATE_ENABLED);
    }
    for (int i = old - 1; i >= 0; --i) SendMessageW(hwnd_, TB_DELETEBUTTON, static_cast<WPARAM>(i), 0);

    // Mixed buttons: text only with BTNS_SHOWTEXT. Without icons the text is all there is.
    const bool show = labels_ || !glyphs_;
    TBBUTTON buttons[std::size(kButtons)]{};
    for (std::size_t i = 0; i < std::size(kButtons); ++i) {
        const Button& b = kButtons[i];
        const Button* look = &b;   // icon and label
        for (const Button& a : kActions)
            if (b.cmd && a.cmd == action(b.cmd)) look = &a;
        buttons[i].iBitmap = b.cmd ? (glyphs_ ? look->image : I_IMAGENONE) : 0;
        buttons[i].idCommand = b.cmd;
        buttons[i].fsState = states[i];
        buttons[i].fsStyle = static_cast<BYTE>(b.cmd && show ? (b.style | BTNS_SHOWTEXT) : b.style);
        buttons[i].iString = reinterpret_cast<INT_PTR>(look->text);
    }
    SendMessageW(hwnd_, TB_ADDBUTTONSW, std::size(buttons), reinterpret_cast<LPARAM>(buttons));
    SendMessageW(hwnd_, TB_AUTOSIZE, 0, 0);
}

WORD Toolbar::action(WORD button) const {
    if (button == IDM_OPEN && openAction_) return openAction_;
    if (button == IDM_CLOSE && closeAction_) return closeAction_;
    return button;
}

void Toolbar::setAction(WORD button, WORD cmd) {
    if (cmd == action(button)) return;
    if (button == IDM_OPEN) openAction_ = cmd;
    else if (button == IDM_CLOSE) closeAction_ = cmd;
    else return;
    if (hwnd_) {
        addButtons();
        InvalidateRect(hwnd_, nullptr, TRUE);
    }
}

void Toolbar::setLabels(bool on) {
    if (on == labels_) return;
    labels_ = on;
    if (hwnd_) {
        addButtons();
        InvalidateRect(hwnd_, nullptr, TRUE);
    }
}

int Toolbar::height() const {
    if (!hwnd_) return 0;
    // Height of one row of buttons plus some margin
    const DWORD size = static_cast<DWORD>(SendMessageW(hwnd_, TB_GETBUTTONSIZE, 0, 0));
    return HIWORD(size) + MulDiv(4, static_cast<int>(dpiOf(hwnd_)), 96);
}

void Toolbar::layout(int width) {
    if (!hwnd_) return;
    const int pad = MulDiv(2, static_cast<int>(dpiOf(hwnd_)), 96);
    MoveWindow(hwnd_, 0, 0, width, height(), TRUE);
    SendMessageW(hwnd_, TB_SETINDENT, static_cast<WPARAM>(pad * 3), 0);
}

void Toolbar::setTouch(bool on) {
    if (on == touch_) return;
    touch_ = on;
    if (!hwnd_) return;
    createImages();
    SendMessageW(hwnd_, TB_SETBUTTONSIZE, 0, 0);
    addButtons();
    InvalidateRect(hwnd_, nullptr, TRUE);
}

void Toolbar::onDpiChanged(HFONT font) {
    if (!hwnd_) return;
    SendMessageW(hwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    createImages();
    SendMessageW(hwnd_, TB_SETBUTTONSIZE, 0, 0);
    addButtons();   // measures the buttons again with the new font
    InvalidateRect(hwnd_, nullptr, TRUE);
}

void Toolbar::applyTheme() {
    if (!hwnd_) return;
    createImages();   // the glyphs are rendered in the text colour of the theme
    theme::applyTooltip(reinterpret_cast<HWND>(SendMessageW(hwnd_, TB_GETTOOLTIPS, 0, 0)));
    InvalidateRect(hwnd_, nullptr, TRUE);
}

void Toolbar::setChecked(WORD cmd, bool on) {
    if (hwnd_) SendMessageW(hwnd_, TB_CHECKBUTTON, cmd, MAKELPARAM(on ? TRUE : FALSE, 0));
}

void Toolbar::setEnabled(WORD cmd, bool on) {
    if (hwnd_) SendMessageW(hwnd_, TB_ENABLEBUTTON, cmd, MAKELPARAM(on ? TRUE : FALSE, 0));
}

RECT Toolbar::buttonRect(WORD cmd) const {
    RECT r{};
    if (hwnd_ && SendMessageW(hwnd_, TB_GETRECT, cmd, reinterpret_cast<LPARAM>(&r)))
        MapWindowPoints(hwnd_, nullptr, reinterpret_cast<POINT*>(&r), 2);
    return r;
}

COLORREF Toolbar::buttonBackground(UINT state) {
    const theme::Palette& p = theme::pal();
    COLORREF bg = p.card;
    if (state & CDIS_CHECKED) bg = p.accentLight;
    if (state & CDIS_HOT) bg = (state & CDIS_CHECKED) ? p.accentHot : p.hover;
    if (state & CDIS_SELECTED) bg = p.pressed;
    return bg;
}

void Toolbar::paintDropArrow(const NMTBCUSTOMDRAW& cd) const {
    const auto index = SendMessageW(hwnd_, TB_COMMANDTOINDEX, cd.nmcd.dwItemSpec, 0);
    if (index < 0) return;
    // TB_GETITEMDROPDOWNRECT answers for every button, so ask the style first
    TBBUTTON button{};
    if (!SendMessageW(hwnd_, TB_GETBUTTON, static_cast<WPARAM>(index), reinterpret_cast<LPARAM>(&button)) ||
        !(button.fsStyle & BTNS_DROPDOWN) || (button.fsStyle & BTNS_WHOLEDROPDOWN))
        return;   // no separate dropdown part
    RECT dd{};
    if (!SendMessageW(hwnd_, TB_GETITEMDROPDOWNRECT, static_cast<WPARAM>(index), reinterpret_cast<LPARAM>(&dd)))
        return;
    const int dpi = static_cast<int>(dpiOf(hwnd_));
    auto s = [dpi](int v) { return MulDiv(v, dpi, 96); };
    // Cover the dark arrow; the inset keeps the rounded border of a hot or checked button
    RECT inner = dd;
    InflateRect(&inner, -s(2), -s(3));
    theme::fillRect(cd.nmcd.hdc, inner, buttonBackground(cd.nmcd.uItemState));
    // Small triangle pointing down, centred in the dropdown part
    const int w = s(7) | 1, h = (w + 1) / 2;
    const int x = (dd.left + dd.right - w) / 2, y = (dd.top + dd.bottom - h) / 2;
    const POINT tri[3] = {{x, y}, {x + w, y}, {x + w / 2, y + h}};
    const COLORREF c = (cd.nmcd.uItemState & CDIS_DISABLED) ? theme::pal().disabled : theme::pal().text1;
    HDC dc = cd.nmcd.hdc;
    SetDCBrushColor(dc, c);
    SetDCPenColor(dc, c);
    auto ob = SelectObject(dc, GetStockObject(DC_BRUSH));
    auto op = SelectObject(dc, GetStockObject(DC_PEN));
    Polygon(dc, tri, 3);
    SelectObject(dc, ob);
    SelectObject(dc, op);
}

bool Toolbar::onNotify(NMHDR* hdr, LRESULT& result) {
    switch (hdr->code) {
    case NM_CUSTOMDRAW: {
        auto* cd = reinterpret_cast<NMTBCUSTOMDRAW*>(hdr);
        if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) {
            // Background like the search bar below, a line at the bottom
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            theme::fillRect(cd->nmcd.hdc, rc, theme::pal().card);
            RECT line{rc.left, rc.bottom - 1, rc.right, rc.bottom};
            theme::fillRect(cd->nmcd.hdc, line, theme::pal().border);
            result = CDRF_NOTIFYITEMDRAW;
            return true;
        }
        if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
            // Buttons that are on in the accent colour (like the chips), otherwise as usual
            const UINT st = cd->nmcd.uItemState;
            const COLORREF bg = buttonBackground(st);
            if (bg != theme::pal().card) {
                const int rad = MulDiv(4, static_cast<int>(dpiOf(hwnd_)), 96);
                theme::fillRound(cd->nmcd.hdc, cd->nmcd.rc, bg, (st & CDIS_CHECKED) ? theme::pal().accent : bg, rad);
            }
            cd->clrText = (st & CDIS_DISABLED) ? theme::pal().disabled : (st & CDIS_CHECKED) ? theme::pal().accent : theme::pal().text1;
            result = TBCDRF_NOEDGES | TBCDRF_NOBACKGROUND | TBCDRF_USECDCOLORS | TBCDRF_NOOFFSET;
            // The dropdown arrow comes from the visual style, which draws it black whatever the
            // text colour: in the dark theme it is painted over afterwards
            if (theme::isDark()) result |= CDRF_NOTIFYPOSTPAINT;
            return true;
        }
        if (cd->nmcd.dwDrawStage == CDDS_ITEMPOSTPAINT) {
            paintDropArrow(*cd);
            result = CDRF_DODEFAULT;
            return true;
        }
        result = CDRF_DODEFAULT;
        return true;
    }
    case TBN_GETINFOTIPW: {
        auto* tip = reinterpret_cast<NMTBGETINFOTIPW*>(hdr);
        if (tip->cchTextMax > 0)
            wcsncpy_s(tip->pszText, static_cast<std::size_t>(tip->cchTextMax), tipOf(action(static_cast<WORD>(tip->iItem))).c_str(),
                      _TRUNCATE);
        result = 0;
        return true;
    }
    }
    return false;
}

} // namespace lvw
