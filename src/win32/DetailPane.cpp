/**
 * @file DetailPane.cpp
 * @brief Detail pane: content preparation, layout, painting, mouse and keyboard.
 */

#include "DetailPane.h"

#include "core/EfConnector.h"

#include <algorithm>
#include <cstring>
#include <cwctype>

namespace lvw {

namespace {
constexpr wchar_t kPaneClass[] = L"LvDetailPane";
constexpr wchar_t kBodyClass[] = L"LvDetailBody";

/// Display texts: CR, LF, CRLF -> CRLF (DrawText then wraps correctly).
std::wstring multiline(std::string_view s) { return widenMultiline(s); }

/// Do not paint very large responses completely (DrawText measures everything on every layout).
constexpr std::size_t kMaxSectionBytes = 512 * 1024;
/// multiline(), cut at kMaxSectionBytes (without splitting a UTF-8 sequence) with a note.
std::wstring multilineClipped(const std::string& s) {
    if (s.size() <= kMaxSectionBytes) return multiline(s);
    std::size_t n = kMaxSectionBytes;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;
    return multiline(std::string_view(s).substr(0, n)) + L"\r\n\r\n\u2026 (" + std::to_wstring(s.size() - n) +
           L" more bytes not shown)";
}
} // namespace

// ================================================================ Body ==

HWND DetailBody::create(HWND parent, DetailPane* pane) {
    registerClass(kBodyClass, CS_DBLCLKS, nullptr);
    pane_ = pane;
    CreateWindowExW(0, kBodyClass, L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL, 0, 0, 0, 0, parent, nullptr,
                    GetModuleHandleW(nullptr), this);
    return hwnd_;
}

LRESULT DetailBody::handle(UINT m, WPARAM w, LPARAM l) {
    if (pane_ && hwnd_) return pane_->bodyMessage(m, w, l);
    return DefWindowProcW(hwnd_, m, w, l);
}

// ================================================================ Pane ==

HWND DetailPane::create(HWND parent, const theme::Fonts* fonts, const theme::Fonts* bodyFonts, OpenLocation open,
                        Action onClose, Action onMaximize) {
    registerClass(kPaneClass, CS_HREDRAW | CS_VREDRAW, nullptr);
    fonts_ = fonts;
    bodyFonts_ = bodyFonts;
    open_ = std::move(open);
    onClose_ = std::move(onClose);
    onMaximize_ = std::move(onMaximize);
    CreateWindowExW(0, kPaneClass, L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, nullptr,
                    GetModuleHandleW(nullptr), this);
    return hwnd_;
}

void DetailPane::applyTheme() {
    if (!hwnd_) return;
    theme::applyScrollable(body_.hwnd(), nullptr);
    InvalidateRect(hwnd_, nullptr, FALSE);
    InvalidateRect(body_.hwnd(), nullptr, FALSE);
}

void DetailPane::setZoom(int percent) {
    zoom_ = percent;
    applyFonts();
}

void DetailPane::applyFonts() {
    relayout();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void DetailPane::setMaximized(bool m) {
    maximized_ = m;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

RECT DetailPane::closeRect() const {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    int h = s(34);
    return {rc.right - h, 0, rc.right, h};
}

RECT DetailPane::maxRect() const {
    RECT c = closeRect();
    int h = c.bottom;
    return {c.left - h, 0, c.left, h};
}

void DetailPane::clear() {
    entry_.reset();
    title_.clear();
    overview_.clear();
    message_.clear();
    detail_.clear();
    arguments_.clear();
    efDetails_.clear();
    results_.clear();
    frames_.clear();
    scrollY_ = 0;
    hotItem_ = -1;
    relayout();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void DetailPane::show(const lv::LogModel& model, std::uint32_t idx) {
    if (entry_ == idx) return;
    entry_ = idx;
    const lv::LogEntry& e = model.entry(idx);
    using lv::Field;

    const lv::LogFormat fmt = model.source(e.source).format.value_or(lv::LogFormat::Tsv);
    const bool ef = lv::isEfConnector(fmt) || !e.field(Field::Status).empty();  // format possibly not known yet
    title_ = L"Line " + std::to_wstring(e.line) + L" — " + widen(e.field(Field::Time)) + L" — " +
             widen(e.field(ef ? Field::Status : Field::Level));
    if (model.multiFile()) title_ += L" — " + widen(model.source(e.source).tag);

    overview_.clear();
    auto add = [&](const wchar_t* label, std::string_view v) {
        if (!v.empty()) overview_.push_back({label, widenCell(v)});
    };
    message_.clear();
    detail_.clear();
    frames_.clear();
    arguments_.clear();
    efDetails_.clear();
    results_.clear();
    if (ef) {
        add(L"TIME", e.field(Field::Time));
        add(L"PROCESS", e.field(Field::Process));
        add(L"THREAD", e.field(Field::Thread));
        if (!e.field(Field::Status).empty()) {
            theme::Pair c = e.level == lv::Level::Error || e.level == lv::Level::Warning
                                ? theme::levelColors(e.level)
                                : theme::Pair{theme::pal().green, theme::pal().greenLight};
            overview_.push_back({L"STATUS", widenCell(e.field(Field::Status)), true, c});
        }
        add(L"METHOD", e.field(Field::Method));
        add(L"DURATION (S)", e.field(Field::Duration));
        const bool rest = fmt == lv::LogFormat::EfRest || !e.field(Field::Method).empty();
        add(rest ? L"RESOURCE" : L"OPERATION", e.field(Field::Function));
        add(L"URL", e.field(Field::Url));
        if (model.multiFile()) {
            const auto& src = model.source(e.source);
            overview_.push_back({L"FILE", widen(src.tag), true, theme::sourceColors(src.colorIndex)});
            overview_.push_back({L"PATH", src.path.wstring()});
        }
        arguments_ = multilineClipped(lv::efArgumentsText(e));
        efDetails_ = multiline(e.field(Field::Detail));
        results_ = multilineClipped(lv::efResultsText(e));
        scrollY_ = 0;
        hotItem_ = -1;
        relayout();
        InvalidateRect(hwnd_, nullptr, FALSE);
        InvalidateRect(body(), nullptr, FALSE);
        return;
    }
    add(L"TIME", e.field(Field::Time));
    add(L"PROCESS", e.field(Field::Process));
    add(L"THREAD", e.field(Field::Thread));
    if (!e.field(Field::Level).empty())
        overview_.push_back({L"LEVEL", widenCell(e.field(Field::Level)), true, theme::levelColors(e.level)});
    // BrServer keeps category, app name and client connection in these fields
    // (see SourceReader); the client is short, so it goes into the overview
    // instead of a Detail section of its own.
    const bool br = fmt == lv::LogFormat::BrServer;
    add(L"DURATION (MS)", e.field(Field::Duration));
    // SQLite: Function holds the operation split off the message (see SourceReader)
    add(br ? L"CATEGORY" : fmt == lv::LogFormat::Sqlite ? L"OPERATION" : L"FUNCTION", e.field(Field::Function));
    add(br ? L"APP" : L"SOURCE", e.field(Field::LogSource));
    if (br) add(L"CLIENT", e.field(Field::Detail));
    if (model.multiFile()) {
        const auto& src = model.source(e.source);
        overview_.push_back({L"FILE", widen(src.tag), true, theme::sourceColors(src.colorIndex)});
        overview_.push_back({L"PATH", src.path.wstring()});
    }
    message_ = multiline(e.field(Field::Message));
    if (!br) detail_ = multiline(e.field(Field::Detail));
    frames_ = lv::parseCallstack(e.field(Field::Callstack));
    scrollY_ = 0;
    hotItem_ = -1;
    relayout();
    InvalidateRect(hwnd_, nullptr, FALSE);
    InvalidateRect(body(), nullptr, FALSE);
}

void DetailPane::refresh(const lv::LogModel& model) {
    if (!entry_) return;
    const std::uint32_t idx = *entry_;
    const int y = scrollY_;
    entry_.reset();
    show(model, idx);
    scrollTo(y);
}

bool DetailPane::hasSection(int sec) const {
    switch (sec) {
    case Overview: return !overview_.empty();
    case Message: return entry_.has_value() && arguments_.empty() && results_.empty() && efDetails_.empty();
    case Detail: return !detail_.empty();
    case Callstack: return !frames_.empty();
    case Arguments: return !arguments_.empty();
    case EfDetails: return !efDetails_.empty();
    case Results: return !results_.empty();
    default: return false;
    }
}

std::wstring DetailPane::sectionTitle(int sec) const {
    switch (sec) {
    case Overview: return L"OVERVIEW";
    case Message: return L"MESSAGE";
    case Detail: return L"DETAIL";
    case Callstack: return L"CALLSTACK  (" + std::to_wstring(frames_.size()) + L" frames, double-click opens file)";
    case Arguments: return L"ARGUMENTS";
    case EfDetails: return L"DETAILS";
    case Results: return L"RESULTS";
    default: return {};
    }
}

const std::wstring* DetailPane::textOf(int sec) const {
    switch (sec) {
    case Message: return &message_;
    case Detail: return &detail_;
    case Arguments: return &arguments_;
    case EfDetails: return &efDetails_;
    case Results: return &results_;
    default: return nullptr;
    }
}

std::wstring DetailPane::sectionText(int sec) const {
    std::wstring t;
    switch (sec) {
    case Overview:
        for (auto& f : overview_) {
            std::wstring label = f.label;
            label.resize(std::max<std::size_t>(label.size(), 14), L' ');
            t += label + L" " + f.value + L"\r\n";
        }
        break;
    case Message:
    case Detail:
    case Arguments:
    case EfDetails:
    case Results: t = *textOf(sec) + L"\r\n"; break;
    case Callstack:
        for (auto& f : frames_) {
            t += f.number.empty() ? widen(f.raw)
                                  : widen(f.number) + L"  # " + widen(f.module) + L"  " + widen(f.function) +
                                        (f.location.empty() ? L"" : L"  " + widen(f.location));
            t += L"\r\n";
        }
        break;
    }
    return t;
}

std::wstring DetailPane::allText() const {
    std::wstring t = title_ + L"\r\n";
    for (int sec = 0; sec < SectionCount; ++sec)
        if (hasSection(sec)) t += L"\r\n[" + sectionTitle(sec).substr(0, sectionTitle(sec).find(L"  (")) + L"]\r\n" +
                                  sectionText(sec);
    return t;
}

// --------------------------------------------------------------- Layout --

void DetailPane::relayout() {
    items_.clear();
    contentHeight_ = 0;
    HWND b = body();
    if (!b || !bodyFonts_) return;
    RECT rc;
    GetClientRect(b, &rc);
    const int width = std::max<int>(rc.right, zs(120));
    const int pad = zs(14), headerH = zs(26), rowH = zs(19), labelW = zs(110);

    HDC dc = GetDC(b);
    auto measure = [&](HFONT f, const std::wstring& text, int w) {
        auto of = SelectObject(dc, f);
        RECT r{0, 0, std::max(w, 10), 0};
        DrawTextW(dc, text.empty() ? L" " : text.c_str(), -1, &r,
                  DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_EXPANDTABS | DT_NOPREFIX);
        SelectObject(dc, of);
        return static_cast<int>(r.bottom);
    };

    int y = 0;
    for (int sec = 0; sec < SectionCount; ++sec) {
        if (!hasSection(sec)) continue;
        items_.push_back({Item::Header, sec, {0, y, width, y + headerH}});
        y += headerH;
        if (collapsed_[sec]) { y += 1; continue; }
        int top = y;
        y += zs(8);
        switch (sec) {
        case Overview:
            for (auto& f : overview_) {
                int h = f.badge ? rowH : std::max(rowH, measure(bodyFonts_->mono, f.value, width - pad * 2 - labelW) + zs(3));
                y += h;
            }
            break;
        case Message:
        case Detail:
        case Arguments:
        case EfDetails:
        case Results:
            y += measure(bodyFonts_->mono, *textOf(sec), width - pad * 2);
            break;
        case Callstack:
            for (std::size_t i = 0; i < frames_.size(); ++i) {
                items_.push_back({Item::StackRow, static_cast<int>(i), {0, y, width, y + rowH}});
                y += rowH;
            }
            break;
        }
        y += zs(8);
        items_.push_back({Item::Body, sec, {0, top, width, y}});
        y += 1; // separator line
    }
    ReleaseDC(b, dc);
    contentHeight_ = y;
    updateScroll();
}

void DetailPane::updateScroll() {
    HWND b = body();
    RECT rc;
    GetClientRect(b, &rc);
    scrollY_ = std::clamp(scrollY_, 0, std::max(0, contentHeight_ - static_cast<int>(rc.bottom)));
    SCROLLINFO si{sizeof(si)};
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    si.nMax = std::max(0, contentHeight_ - 1);
    si.nPage = static_cast<UINT>(rc.bottom);
    si.nPos = scrollY_;
    SetScrollInfo(b, SB_VERT, &si, TRUE);
}

void DetailPane::scrollTo(int y) {
    int old = scrollY_;
    scrollY_ = y;
    updateScroll();
    if (scrollY_ != old) InvalidateRect(body(), nullptr, FALSE);
}

const DetailPane::Item* DetailPane::hit(POINT p) const {
    p.y += scrollY_;
    for (const auto& it : items_)
        if (it.kind != Item::Body && PtInRect(&it.rc, p)) return &it;
    return nullptr;
}

// ---------------------------------------------------------------- Paint --

void DetailPane::paintTitle(HDC dc) {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    RECT hdr{0, 0, rc.right, s(34)};
    theme::fillRect(dc, hdr, theme::pal().header);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, theme::pal().headerText);
    auto of = SelectObject(dc, fonts_->uiBold);
    RECT tr = hdr;
    tr.left += s(12);
    tr.right = maxRect().left;
    DrawTextW(dc, title_.empty() ? L"Details" : title_.c_str(), -1, &tr,
              DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    RECT mr = maxRect(), cr = closeRect();
    if (hotButton_ == 1) theme::fillRect(dc, mr, theme::pal().headerHotMax);
    if (hotButton_ == 2) theme::fillRect(dc, cr, theme::pal().headerHotClose);
    DrawTextW(dc, maximized_ ? L"⧉" : L"⊞", -1, &mr, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    DrawTextW(dc, L"✕", -1, &cr, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    SelectObject(dc, of);
}

void DetailPane::paintBody(HDC dc, const RECT& client) {
    theme::fillRect(dc, client, theme::pal().card);
    SetBkMode(dc, TRANSPARENT);
    const int pad = zs(14), labelW = zs(110);
    const int dy = -scrollY_;
    auto shifted = [&](RECT r) {
        OffsetRect(&r, 0, dy);
        return r;
    };

    for (std::size_t i = 0; i < items_.size(); ++i) {
        const Item& it = items_[i];
        RECT r = shifted(it.rc);
        if (r.bottom < client.top || r.top > client.bottom) continue;
        switch (it.kind) {
        case Item::Header: {
            theme::fillRect(dc, r, static_cast<int>(i) == hotItem_ ? theme::pal().accentHot : theme::pal().accentLight);
            SetTextColor(dc, theme::pal().accent);
            SelectObject(dc, bodyFonts_->uiSmallBold);
            RECT tr = r;
            tr.left += zs(10);
            DrawTextW(dc, collapsed_[it.index] ? L"▶" : L"▼", -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
            tr.left += zs(16);
            std::wstring t = sectionTitle(it.index);
            DrawTextW(dc, t.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            break;
        }
        case Item::Body: {
            RECT line{r.left, r.bottom, r.right, r.bottom + 1};
            theme::fillRect(dc, line, theme::pal().sectionLine);
            RECT tr{r.left + pad, r.top + zs(8), r.right - pad, r.bottom - zs(8)};
            if (it.index == Overview) {
                int y = tr.top;
                const int rowH = zs(19);
                for (auto& f : overview_) {
                    RECT lr{tr.left, y, tr.left + labelW, y + rowH};
                    SelectObject(dc, bodyFonts_->uiSmallBold);
                    SetTextColor(dc, theme::pal().text2);
                    DrawTextW(dc, f.label.c_str(), -1, &lr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
                    if (f.badge) {
                        SIZE sz{};
                        GetTextExtentPoint32W(dc, f.value.c_str(), static_cast<int>(f.value.size()), &sz);
                        int bh = zs(16), bw = std::max<int>(sz.cx + zs(14), zs(48));
                        RECT b{tr.left + labelW, y + (rowH - bh) / 2, tr.left + labelW + bw, y + (rowH - bh) / 2 + bh};
                        theme::fillRound(dc, b, f.colors.bg, f.colors.bg, zs(6));
                        SetTextColor(dc, f.colors.fg);
                        DrawTextW(dc, f.value.c_str(), -1, &b, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
                        y += rowH;
                    } else {
                        SelectObject(dc, bodyFonts_->mono);
                        SetTextColor(dc, theme::pal().text1);
                        RECT vr{tr.left + labelW, y + zs(2), tr.right, tr.bottom};
                        RECT calc = vr;
                        DrawTextW(dc, f.value.c_str(), -1, &calc,
                                  DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
                        DrawTextW(dc, f.value.c_str(), -1, &vr, DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
                        y += std::max<int>(rowH, calc.bottom - calc.top + zs(3));
                    }
                }
            } else if (const std::wstring* text = textOf(it.index)) {
                SelectObject(dc, bodyFonts_->mono);
                SetTextColor(dc, theme::pal().text1);
                const std::wstring& t = *text;
                DrawTextW(dc, t.c_str(), -1, &tr, DT_WORDBREAK | DT_EDITCONTROL | DT_EXPANDTABS | DT_NOPREFIX);
            }
            break;
        }
        case Item::StackRow: {
            const auto& f = frames_[static_cast<std::size_t>(it.index)];
            if (static_cast<int>(i) == hotItem_) theme::fillRect(dc, r, theme::pal().hover);
            SelectObject(dc, bodyFonts_->mono);
            RECT nr{r.left + pad, r.top, r.left + pad + zs(26), r.bottom};
            RECT mr{nr.right + zs(8), r.top, nr.right + zs(8) + zs(150), r.bottom};
            RECT fr{mr.right + zs(8), r.top, r.right - pad, r.bottom};
            const UINT fmt = DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS;
            if (f.number.empty()) {
                SetTextColor(dc, theme::pal().text1);
                RECT all{r.left + pad, r.top, r.right - pad, r.bottom};
                std::wstring raw = widen(f.raw);
                DrawTextW(dc, raw.c_str(), -1, &all, fmt);
                break;
            }
            std::wstring num = widen(f.number), mod = widen(f.module), fn = widen(f.function);
            SetTextColor(dc, theme::pal().text2);
            DrawTextW(dc, num.c_str(), -1, &nr, fmt | DT_RIGHT);
            SetTextColor(dc, theme::pal().accent);
            DrawTextW(dc, mod.c_str(), -1, &mr, fmt);
            SetTextColor(dc, theme::pal().text1);
            SIZE sz{};
            GetTextExtentPoint32W(dc, fn.c_str(), static_cast<int>(fn.size()), &sz);
            RECT fnr = fr;
            fnr.right = std::min<LONG>(fr.right, fr.left + sz.cx);
            DrawTextW(dc, fn.c_str(), -1, &fnr, fmt);
            if (!f.location.empty() && fnr.right + zs(12) < fr.right) {
                RECT lr{fnr.right + zs(12), r.top, fr.right, r.bottom};
                std::wstring loc = widen(f.location);
                SetTextColor(dc, f.file.empty() ? theme::pal().text2 : theme::pal().link);
                DrawTextW(dc, loc.c_str(), -1, &lr, (fmt & ~DT_END_ELLIPSIS) | DT_PATH_ELLIPSIS);
            }
            break;
        }
        }
    }
}

// --------------------------------------------------------------- Pane msgs --

LRESULT DetailPane::handle(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE:
        body_.create(hwnd_, this);
        return 0;
    case WM_SIZE: {
        int top = s(34);
        MoveWindow(body(), 0, top, LOWORD(l), std::max(0, HIWORD(l) - top), TRUE);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd_, &ps);
        paintTitle(dc);
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        RECT mr = maxRect(), cr = closeRect();
        int hot = PtInRect(&mr, p) ? 1 : PtInRect(&cr, p) ? 2 : 0;
        if (hot != hotButton_) {
            hotButton_ = hot;
            InvalidateRect(hwnd_, nullptr, FALSE);
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
            TrackMouseEvent(&tme);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (hotButton_) {
            hotButton_ = 0;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        RECT mr = maxRect(), cr = closeRect();
        if (PtInRect(&cr, p) && onClose_) onClose_();
        else if (PtInRect(&mr, p) && onMaximize_) onMaximize_();
        return 0;
    }
    case WM_LBUTTONDBLCLK: // double-click on the caption = maximise (as in the HTML viewer)
        if (onMaximize_) onMaximize_();
        return 0;
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

// --------------------------------------------------------------- Body msgs --

LRESULT DetailPane::bodyMessage(UINT m, WPARAM w, LPARAM l) {
    HWND b = body();
    switch (m) {
    case WM_SIZE:
        relayout();
        InvalidateRect(b, nullptr, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(b, &ps);
        RECT rc;
        GetClientRect(b, &rc);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, std::max<LONG>(1, rc.right), std::max<LONG>(1, rc.bottom));
        auto ob = SelectObject(mem, bmp);
        auto of = SelectObject(mem, bodyFonts_->mono);
        paintBody(mem, rc);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, of);
        SelectObject(mem, ob);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(b, &ps);
        return 0;
    }
    case WM_VSCROLL: {
        SCROLLINFO si{sizeof(si)};
        si.fMask = SIF_ALL;
        GetScrollInfo(b, SB_VERT, &si);
        int y = scrollY_;
        switch (LOWORD(w)) {
        case SB_LINEUP: y -= zs(19); break;
        case SB_LINEDOWN: y += zs(19); break;
        case SB_PAGEUP: y -= static_cast<int>(si.nPage); break;
        case SB_PAGEDOWN: y += static_cast<int>(si.nPage); break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: y = si.nTrackPos; break;
        case SB_TOP: y = 0; break;
        case SB_BOTTOM: y = contentHeight_; break;
        }
        scrollTo(y);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        // Ctrl+mouse wheel: zoom, handled by the main window
        if (GET_KEYSTATE_WPARAM(w) & MK_CONTROL) return SendMessageW(GetAncestor(b, GA_ROOT), m, w, l);
        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        int delta = GET_WHEEL_DELTA_WPARAM(w);
        scrollTo(scrollY_ - MulDiv(delta, static_cast<int>(lines) * zs(19), WHEEL_DELTA));
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(b, &p);
            const Item* it = hit(p);
            bool hand = it && (it->kind == Item::Header ||
                               (it->kind == Item::StackRow && !frames_[static_cast<std::size_t>(it->index)].file.empty()));
            SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        const Item* it = hit(p);
        int hot = it ? static_cast<int>(it - items_.data()) : -1;
        if (hot != hotItem_) {
            hotItem_ = hot;
            InvalidateRect(b, nullptr, FALSE);
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, b, 0};
            TrackMouseEvent(&tme);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (hotItem_ >= 0) {
            hotItem_ = -1;
            InvalidateRect(b, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (const Item* it = hit(p); it && it->kind == Item::Header) {
            collapsed_[static_cast<std::size_t>(it->index)] = !collapsed_[static_cast<std::size_t>(it->index)];
            hotItem_ = -1;
            relayout();
            InvalidateRect(b, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        const Item* it = hit(p);
        if (it && it->kind == Item::StackRow) {
            const auto& f = frames_[static_cast<std::size_t>(it->index)];
            if (!f.file.empty() && open_) open_(f.file, f.line);
        } else if (it && it->kind == Item::Header) { // double-click = toggled twice -> toggle again
            collapsed_[static_cast<std::size_t>(it->index)] = !collapsed_[static_cast<std::size_t>(it->index)];
            relayout();
            InvalidateRect(b, nullptr, FALSE);
        }
        return 0;
    }
    case WM_CONTEXTMENU: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (p.x == -1 && p.y == -1) GetCursorPos(&p);
        bodyContextMenu(p);
        return 0;
    }
    }
    return DefWindowProcW(b, m, w, l);
}

void DetailPane::bodyContextMenu(POINT screen) {
    if (!entry_) return;
    POINT p = screen;
    ScreenToClient(body(), &p);
    // Determine the section under the cursor
    int section = -1, frame = -1;
    POINT cp{p.x, p.y + scrollY_};
    for (const auto& it : items_) {
        if (!PtInRect(&it.rc, cp)) continue;
        if (it.kind == Item::StackRow) { frame = it.index; section = Callstack; }
        else if (section < 0) section = it.index;
    }

    enum { CopySection = 1, CopyAll, ExpandAll, CollapseAll, OpenFile };
    HMENU m = CreatePopupMenu();
    if (frame >= 0 && !frames_[static_cast<std::size_t>(frame)].file.empty()) {
        AppendMenuW(m, MF_STRING, OpenFile, L"Open in editor\tDouble-click");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    }
    if (section >= 0) {
        std::wstring t = sectionTitle(section);
        t = t.substr(0, t.find(L"  ("));
        for (std::size_t i = 1; i < t.size(); ++i) t[i] = static_cast<wchar_t>(towlower(t[i]));
        AppendMenuW(m, MF_STRING, CopySection, (L"Copy " + t).c_str());
    }
    AppendMenuW(m, MF_STRING, CopyAll, L"Copy all details");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, ExpandAll, L"Expand all sections");
    AppendMenuW(m, MF_STRING, CollapseAll, L"Collapse all sections");
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0, body(), nullptr);
    DestroyMenu(m);

    auto copy = [this](const std::wstring& text) {
        if (!OpenClipboard(body())) return;
        EmptyClipboard();
        std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
        if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
            memcpy(GlobalLock(mem), text.c_str(), bytes);
            GlobalUnlock(mem);
            if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
        }
        CloseClipboard();
    };
    switch (cmd) {
    case CopySection: copy(sectionText(section)); break;
    case CopyAll: copy(allText()); break;
    case ExpandAll:
    case CollapseAll:
        collapsed_.fill(cmd == CollapseAll);
        relayout();
        InvalidateRect(body(), nullptr, FALSE);
        break;
    case OpenFile: {
        const auto& f = frames_[static_cast<std::size_t>(frame)];
        if (open_) open_(f.file, f.line);
        break;
    }
    }
}

} // namespace lvw
