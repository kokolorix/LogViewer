/**
 * @file DetailPane.cpp
 * @brief Detail pane: content preparation, layout, painting, mouse and keyboard.
 */

#include "DetailPane.h"

#include "core/EfConnector.h"

#include <algorithm>
#include <climits>
#include <cstring>
#include <cwctype>

namespace lvw {

namespace {
constexpr wchar_t kPaneClass[] = L"LvDetailPane";
constexpr wchar_t kBodyClass[] = L"LvDetailBody";
constexpr wchar_t kFrameClass[] = L"LvDetailFrame";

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

/// Tabs -> spaces up to the next multiple of 8 (as DT_EXPANDTABS did), so lines can be measured and hit tested.
std::wstring expandTabs(const std::wstring& s) {
    if (s.find(L'\t') == std::wstring::npos) return s;
    std::wstring out;
    out.reserve(s.size() + 64);
    std::size_t col = 0;
    for (wchar_t c : s) {
        if (c == L'\t') {
            std::size_t n = 8 - col % 8;
            out.append(n, L' ');
            col += n;
        } else {
            out += c;
            col = (c == L'\r' || c == L'\n') ? 0 : col + 1;
        }
    }
    return out;
}

void copyToClipboard(HWND owner, const std::wstring& text) {
    if (!OpenClipboard(owner)) return;
    EmptyClipboard();
    std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        memcpy(GlobalLock(mem), text.c_str(), bytes);
        GlobalUnlock(mem);
        if (!SetClipboardData(CF_UNICODETEXT, mem)) GlobalFree(mem);
    }
    CloseClipboard();
}

constexpr UINT_PTR kTimerAutoScroll = 1;

bool isWordChar(wchar_t c) { return iswalnum(c) || c == L'_'; }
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
                        Action onClose, Action onMaximize, Action onFloat) {
    registerClass(kPaneClass, CS_HREDRAW | CS_VREDRAW, nullptr);
    fonts_ = fonts;
    bodyFonts_ = bodyFonts;
    open_ = std::move(open);
    onClose_ = std::move(onClose);
    onMaximize_ = std::move(onMaximize);
    onFloat_ = std::move(onFloat);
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
    if (floating_) return {};   // the frame has a maximise button of its own
    RECT c = closeRect();
    int h = c.bottom;
    return {c.left - h, 0, c.left, h};
}

RECT DetailPane::floatRect() const {
    RECT c = floating_ ? closeRect() : maxRect();
    int h = c.bottom;
    return {c.left - h, 0, c.left, h};
}

int DetailPane::buttonAt(POINT p) const {
    RECT mr = maxRect(), cr = closeRect(), fr = floatRect();
    return PtInRect(&mr, p) ? 1 : PtInRect(&cr, p) ? 2 : PtInRect(&fr, p) ? 3 : 0;
}

void DetailPane::setFloating(bool f) {
    floating_ = f;
    hotButton_ = 0;
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void DetailPane::clear() {
    entry_.reset();
    title_.clear();
    overview_.clear();
    overviewBase_ = 0;
    message_.clear();
    detail_.clear();
    arguments_.clear();
    efDetails_.clear();
    results_.clear();
    frames_.clear();
    scrollY_ = 0;
    hotItem_ = -1;
    buildBlocks();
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
        appendSelectionInfo();
        scrollY_ = 0;
        hotItem_ = -1;
        buildBlocks();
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
    appendSelectionInfo();
    scrollY_ = 0;
    hotItem_ = -1;
    buildBlocks();
    relayout();
    InvalidateRect(hwnd_, nullptr, FALSE);
    InvalidateRect(body(), nullptr, FALSE);
}

void DetailPane::appendSelectionInfo() {
    overviewBase_ = overview_.size();
    for (const auto& [label, value] : selInfo_)
        overview_.push_back({label, value, false, {}});
}

void DetailPane::setSelectionInfo(std::vector<InfoRow> rows) {
    if (rows == selInfo_) return;
    selInfo_ = std::move(rows);
    if (!entry_) return;   // shown with the next entry
    overview_.resize(overviewBase_);
    appendSelectionInfo();
    anchor_ = caret_ = {};   // block indices may shift
    buildBlocks();
    relayout();
    InvalidateRect(body(), nullptr, FALSE);
}

void DetailPane::refresh(const lv::LogModel& model) {
    if (!entry_) return;
    const std::uint32_t idx = *entry_;
    const int y = scrollY_;
    const TextPos a = anchor_, c = caret_;
    const std::size_t blocks = blocks_.size();
    entry_.reset();
    show(model, idx);
    // Same entry (response arrived, theme changed): keep the selection where it still fits
    if (blocks_.size() == blocks) {
        auto clampPos = [this](TextPos p) {
            if (p.block >= 0 && p.block < static_cast<int>(blocks_.size()))
                p.pos = std::min(p.pos, static_cast<int>(blocks_[static_cast<std::size_t>(p.block)].text.size()));
            return p;
        };
        anchor_ = clampPos(a);
        caret_ = clampPos(c);
    }
    scrollTo(y);
    InvalidateRect(body(), nullptr, FALSE);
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
    lines_.clear();
    overviewRowY_.assign(overview_.size(), 0);
    for (auto& bl : blocks_) bl.visible = false;
    contentHeight_ = 0;
    HWND b = body();
    if (!b || !bodyFonts_) return;
    RECT rc;
    GetClientRect(b, &rc);
    const int width = std::max<int>(rc.right, zs(120));
    const int pad = zs(14), headerH = zs(26), rowH = zs(19), labelW = zs(110);

    HDC dc = GetDC(b);
    auto of = SelectObject(dc, bodyFonts_->mono);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    lineH_ = std::max<int>(1, tm.tmHeight);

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
            for (std::size_t i = 0; i < overview_.size(); ++i) {
                overviewRowY_[i] = y;
                const int blk = overviewBlock_[i];
                int h = blk < 0 ? rowH
                                : std::max(rowH, layoutText(dc, blk, pad + labelW, y + zs(2), width - pad * 2 - labelW, wrap_[Overview]) + zs(3));
                y += h;
            }
            break;
        case Message:
        case Detail:
        case Arguments:
        case EfDetails:
        case Results:
            y += layoutText(dc, sectionBlock_[static_cast<std::size_t>(sec)], pad, y, width - pad * 2, wrap_[static_cast<std::size_t>(sec)]);
            break;
        case Callstack:
            for (std::size_t i = 0; i < frames_.size(); ++i) {
                const int off = std::max(0, (rowH - lineH_) / 2);
                const int h = layoutText(dc, sectionBlock_[Callstack] + static_cast<int>(i), pad, y + off, width - pad * 2,
                                         wrap_[Callstack]);
                const int rh = std::max(rowH, h + off * 2);
                items_.push_back({Item::StackRow, static_cast<int>(i), {0, y, width, y + rh}});
                y += rh;
            }
            break;
        }
        y += zs(8);
        items_.push_back({Item::Body, sec, {0, top, width, y}});
        y += 1; // separator line
    }
    SelectObject(dc, of);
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

RECT DetailPane::wrapRect(const RECT& h) const {
    const int w = zs(40), hh = zs(16);
    const int top = h.top + (h.bottom - h.top - hh) / 2;
    return {h.right - zs(10) - w, top, h.right - zs(10), top + hh};
}

unsigned DetailPane::wrapMask() const {
    unsigned m = 0;
    for (int sec = 0; sec < SectionCount; ++sec)
        if (wrap_[static_cast<std::size_t>(sec)]) m |= 1u << sec;
    return m;
}

void DetailPane::setWrapMask(unsigned mask) {
    for (int sec = 0; sec < SectionCount; ++sec) wrap_[static_cast<std::size_t>(sec)] = (mask >> sec) & 1u;
    relayout();
    if (body()) InvalidateRect(body(), nullptr, FALSE);
}

void DetailPane::toggleWrap(int sec) {
    if (sec < 0 || sec >= SectionCount) return;
    wrap_[static_cast<std::size_t>(sec)] = !wrap_[static_cast<std::size_t>(sec)];
    relayout();
    InvalidateRect(body(), nullptr, FALSE);
}

// -------------------------------------------------------- Selectable text --

void DetailPane::buildBlocks() {
    blocks_.clear();
    overviewBlock_.assign(overview_.size(), -1);
    sectionBlock_.fill(-1);
    for (std::size_t i = 0; i < overview_.size(); ++i) {
        if (overview_[i].badge) continue;
        overviewBlock_[i] = static_cast<int>(blocks_.size());
        blocks_.push_back({overview_[i].value});
    }
    for (int sec = 0; sec < SectionCount; ++sec) {
        if (sec == Callstack && hasSection(sec)) {
            // One block per frame, columns padded with blanks (mono font), so copying keeps them aligned
            std::size_t numW = 0, modW = 0;
            for (const auto& f : frames_) {
                if (f.number.empty()) continue;
                numW = std::max(numW, widen(f.number).size());
                modW = std::max(modW, widen(f.module).size());
            }
            modW = std::min<std::size_t>(modW, 28);
            sectionBlock_[static_cast<std::size_t>(sec)] = static_cast<int>(blocks_.size());
            for (const auto& f : frames_) {
                TextBlock blk;
                if (f.number.empty()) {
                    blk.text = expandTabs(widen(f.raw));
                } else {
                    std::wstring num = widen(f.number), mod = widen(f.module);
                    if (num.size() < numW) num.insert(0, numW - num.size(), L' ');
                    if (mod.size() < modW) mod.append(modW - mod.size(), L' ');
                    blk.text = num + L"  ";
                    blk.spans.push_back({static_cast<int>(blk.text.size()), Ink::Text2});
                    blk.text += mod + L"  ";
                    blk.spans.push_back({static_cast<int>(blk.text.size()), Ink::Accent});
                    blk.text += widen(f.function);
                    if (!f.location.empty()) {
                        blk.text += L"  ";
                        blk.spans.push_back({static_cast<int>(blk.text.size()), Ink::Text1});
                        blk.text += widen(f.location);
                        blk.spans.push_back({static_cast<int>(blk.text.size()), f.file.empty() ? Ink::Text2 : Ink::Link});
                    }
                }
                blocks_.push_back(std::move(blk));
            }
            continue;
        }
        const std::wstring* t = textOf(sec);
        if (!t || !hasSection(sec)) continue;
        sectionBlock_[static_cast<std::size_t>(sec)] = static_cast<int>(blocks_.size());
        blocks_.push_back({expandTabs(*t)});
    }
    anchor_ = caret_ = {};
    if (selecting_) {
        selecting_ = false;
        if (GetCapture() == body()) ReleaseCapture();
    }
}

int DetailPane::layoutText(HDC dc, int b, int x, int y, int width, bool wrap) {
    if (b < 0) return 0;
    TextBlock& blk = blocks_[static_cast<std::size_t>(b)];
    blk.visible = true;
    const std::wstring& t = blk.text;
    width = std::max(width, 10);
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    const int initialChunk = width / std::max<int>(1, tm.tmAveCharWidth) * 2 + 8;
    const int n = static_cast<int>(t.size());
    const int y0 = y;
    int i = 0;
    do {
        int e = i;   // end of the paragraph
        while (e < n && t[e] != L'\r' && t[e] != L'\n') ++e;
        int p = i;
        do {
            const int rem = e - p;
            int fit = rem;
            if (rem > 0 && wrap) {
                // Measure only a bit more than fits (long paragraphs would make this quadratic)
                int chunk = std::min(rem, initialChunk);
                for (;;) {
                    int f = 0;
                    SIZE sz{};
                    GetTextExtentExPointW(dc, t.data() + p, chunk, width, &f, nullptr, &sz);
                    if (f < chunk || chunk == rem) {
                        fit = f;
                        break;
                    }
                    chunk = std::min(rem, chunk * 2);
                }
            }
            int end = p + fit;
            if (fit < rem) {
                if (t[end] == L' ') {
                    while (end < e && t[end] == L' ') ++end;   // spaces hang over the right edge, like DT_WORDBREAK
                } else {
                    int k = end;
                    while (k > p && t[k - 1] != L' ') --k;
                    if (k > p) end = k;   // break after the last space
                    else {                // one long word: break inside it
                        end = std::max(end, p + 1);
                        if (end < e && IS_LOW_SURROGATE(t[end])) end = end > p + 1 ? end - 1 : end + 1;
                    }
                }
            }
            lines_.push_back({b, p, end - p, x, y, width, false, !wrap});
            y += lineH_;
            p = end;
        } while (p < e);
        if (e < n) {
            lines_.back().brk = true;
            i = e + (t[e] == L'\r' && e + 1 < n && t[e + 1] == L'\n' ? 2 : 1);
            if (i == n) {   // ends with a line break: an empty last line
                lines_.push_back({b, n, 0, x, y, width, false});
                y += lineH_;
            }
        } else {
            i = n;
        }
    } while (i < n);
    return y - y0;
}

void DetailPane::paintLines(HDC dc, int b, int dy, const RECT& client) {
    if (b < 0) return;
    SelectObject(dc, bodyFonts_->mono);
    SetTextColor(dc, theme::pal().text1);
    const std::wstring& t = blocks_[static_cast<std::size_t>(b)].text;
    const auto [lo, hi] = std::minmax(anchor_, caret_);
    const bool any = lo != hi;
    auto extent = [&](int start, int count) {
        if (count <= 0) return 0;
        SIZE sz{};
        GetTextExtentPoint32W(dc, t.data() + start, count, &sz);
        return static_cast<int>(sz.cx);
    };
    auto it = std::lower_bound(lines_.begin(), lines_.end(), b, [](const TextLine& l, int blk) { return l.block < blk; });
    for (; it != lines_.end() && it->block == b; ++it) {
        const int top = it->y + dy;
        if (top + lineH_ <= client.top) continue;
        if (top >= client.bottom) break;
        if (any) {
            const int ls = it->start, le = it->start + it->len;
            const int s0 = lo.block < b ? ls : lo.block > b ? INT_MAX : std::max(lo.pos, ls);
            const int s1 = hi.block > b ? le : hi.block < b ? INT_MIN : std::min(hi.pos, le);
            const bool brkSel = it->brk && lo <= TextPos{b, le} && TextPos{b, le} < hi;
            if (s1 > s0 || (brkSel && s0 <= le)) {
                int x0 = it->x + extent(ls, std::max(s0, ls) - ls);
                int x1 = it->x + extent(ls, std::max(s1, ls) - ls);
                if (brkSel) x1 += std::max(2, lineH_ / 2);   // the selected line break
                x1 = std::min(x1, it->x + it->width + zs(6));
                theme::fillRect(dc, RECT{x0, top, x1, top + lineH_}, theme::pal().rowSel);
            }
        }
        if (it->len <= 0) continue;
        const RECT clipRc{it->x, top, it->x + it->width, top + lineH_};
        const UINT eto = it->clip ? ETO_CLIPPED : 0;
        const RECT* clipP = it->clip ? &clipRc : nullptr;
        const auto& spans = blocks_[static_cast<std::size_t>(b)].spans;
        if (spans.empty()) {
            ExtTextOutW(dc, it->x, top, eto, clipP, t.data() + it->start, static_cast<UINT>(it->len), nullptr);
            continue;
        }
        const int ls = it->start, le = it->start + it->len;
        int from = 0;
        for (const auto& [end, ink] : spans) {
            const int a = std::max(from, ls), z = std::min(end, le);
            from = end;
            if (z <= a) continue;
            const theme::Palette& pal = theme::pal();
            SetTextColor(dc, ink == Ink::Text2 ? pal.text2 : ink == Ink::Accent ? pal.accent : ink == Ink::Link ? pal.link : pal.text1);
            ExtTextOutW(dc, it->x + extent(ls, a - ls), top, eto, clipP, t.data() + a, static_cast<UINT>(z - a), nullptr);
        }
        if (from < le) {   // text after the last run
            SetTextColor(dc, theme::pal().text1);
            const int a = std::max(from, ls);
            ExtTextOutW(dc, it->x + extent(ls, a - ls), top, eto, clipP, t.data() + a, static_cast<UINT>(le - a), nullptr);
        }
    }
}

std::optional<DetailPane::TextPos> DetailPane::textPosAt(POINT client) const {
    if (lines_.empty()) return std::nullopt;
    const POINT p{client.x, client.y + scrollY_};
    auto it = std::partition_point(lines_.begin(), lines_.end(), [&](const TextLine& l) { return l.y + lineH_ <= p.y; });
    if (it == lines_.end()) {
        const TextLine& l = lines_.back();
        return TextPos{l.block, l.start + l.len};
    }
    if (p.y < it->y || p.x <= it->x || it->len == 0) return TextPos{it->block, it->start};   // gap above or left of the line
    const std::wstring& t = blocks_[static_cast<std::size_t>(it->block)].text;
    HDC dc = GetDC(body());
    auto of = SelectObject(dc, bodyFonts_->mono);
    std::vector<int> dx(static_cast<std::size_t>(it->len));
    int fit = 0;
    SIZE sz{};
    GetTextExtentExPointW(dc, t.data() + it->start, it->len, INT_MAX, &fit, dx.data(), &sz);
    SelectObject(dc, of);
    ReleaseDC(body(), dc);
    const int rel = p.x - it->x;
    int prev = 0;
    for (int k = 0; k < it->len; ++k) {
        const int next = dx[static_cast<std::size_t>(k)];
        if (rel < (prev + next) / 2) {
            int pos = it->start + k;
            if (pos > 0 && IS_LOW_SURROGATE(t[static_cast<std::size_t>(pos)])) --pos;
            return TextPos{it->block, pos};
        }
        prev = next;
    }
    return TextPos{it->block, it->start + it->len};
}

bool DetailPane::onText(POINT client) const {
    const POINT p{client.x, client.y + scrollY_};
    auto it = std::partition_point(lines_.begin(), lines_.end(), [&](const TextLine& l) { return l.y + lineH_ <= p.y; });
    return it != lines_.end() && p.y >= it->y && p.x >= it->x && p.x < it->x + it->width;
}

std::wstring DetailPane::selectedText() const {
    const auto [lo, hi] = std::minmax(anchor_, caret_);
    std::wstring r;
    bool first = true;
    for (int b = lo.block; b <= hi.block && b < static_cast<int>(blocks_.size()); ++b) {
        const TextBlock& blk = blocks_[static_cast<std::size_t>(b)];
        if (!blk.visible) continue;   // collapsed section
        const int size = static_cast<int>(blk.text.size());
        const int s = b == lo.block ? std::min(lo.pos, size) : 0;
        const int e = b == hi.block ? std::min(hi.pos, size) : size;
        if (!first) r += L"\r\n";
        first = false;
        if (e > s) r.append(blk.text, static_cast<std::size_t>(s), static_cast<std::size_t>(e - s));
    }
    return r;
}

bool DetailPane::copySelection() {
    if (!hasSelection()) return false;
    std::wstring t = selectedText();
    if (t.empty()) return false;
    copyToClipboard(body(), t);
    return true;
}

void DetailPane::selectAll() {
    int first = -1, last = -1;
    for (int b = 0; b < static_cast<int>(blocks_.size()); ++b)
        if (blocks_[static_cast<std::size_t>(b)].visible) {
            if (first < 0) first = b;
            last = b;
        }
    if (first < 0) return;
    anchor_ = {first, 0};
    caret_ = {last, static_cast<int>(blocks_[static_cast<std::size_t>(last)].text.size())};
    InvalidateRect(body(), nullptr, FALSE);
}

void DetailPane::clearSelection() {
    anchor_ = caret_;
    InvalidateRect(body(), nullptr, FALSE);
}

void DetailPane::selectWordAt(TextPos p) {
    const std::wstring& t = blocks_[static_cast<std::size_t>(p.block)].text;
    const int n = static_cast<int>(t.size());
    if (n == 0) return;
    int i = std::min(p.pos, n - 1);
    if (t[static_cast<std::size_t>(i)] == L'\r' || t[static_cast<std::size_t>(i)] == L'\n') {
        if (i == 0 || !isWordChar(t[static_cast<std::size_t>(i - 1)])) return;
        --i;   // double-click right of the last word of a line
    }
    int s = i, e = i + 1;
    if (isWordChar(t[static_cast<std::size_t>(i)])) {
        while (s > 0 && isWordChar(t[static_cast<std::size_t>(s - 1)])) --s;
        while (e < n && isWordChar(t[static_cast<std::size_t>(e)])) ++e;
    }
    anchor_ = {p.block, s};
    caret_ = {p.block, e};
    InvalidateRect(body(), nullptr, FALSE);
}

void DetailPane::autoScroll() {
    if (!selecting_) {
        KillTimer(body(), kTimerAutoScroll);
        return;
    }
    RECT rc;
    GetClientRect(body(), &rc);
    int step = 0;
    if (lastMouse_.y < 0) step = std::clamp(static_cast<int>(-lastMouse_.y), lineH_, lineH_ * 8);
    else if (lastMouse_.y >= rc.bottom) step = -std::clamp(static_cast<int>(lastMouse_.y - rc.bottom + 1), lineH_, lineH_ * 8);
    if (step == 0) return;
    scrollTo(scrollY_ - step);
    if (auto pos = textPosAt(lastMouse_)) caret_ = *pos;
    InvalidateRect(body(), nullptr, FALSE);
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
    tr.right = floatRect().left;
    DrawTextW(dc, title_.empty() ? L"Details" : title_.c_str(), -1, &tr,
              DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    RECT mr = maxRect(), cr = closeRect(), fr = floatRect();
    if (hotButton_ == 1) theme::fillRect(dc, mr, theme::pal().headerHotMax);
    if (hotButton_ == 2) theme::fillRect(dc, cr, theme::pal().headerHotClose);
    if (hotButton_ == 3) theme::fillRect(dc, fr, theme::pal().headerHotMax);
    if (!floating_) DrawTextW(dc, maximized_ ? L"⧉" : L"⊞", -1, &mr, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    // Float: arrow out to the upper right; dock: back in to the lower left
    DrawTextW(dc, floating_ ? L"⇙" : L"⇗", -1, &fr, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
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
            const RECT wr = wrapRect(r);
            tr.right = wr.left - zs(6);
            std::wstring t = sectionTitle(it.index);
            DrawTextW(dc, t.c_str(), -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            // Word wrap toggle: filled = on
            const bool on = wrap_[static_cast<std::size_t>(it.index)];
            theme::fillRound(dc, wr, on ? theme::pal().accent : theme::pal().accentLight, theme::pal().accent, zs(6));
            SetTextColor(dc, on ? theme::pal().onSolid : theme::pal().accent);
            RECT wt = wr;
            DrawTextW(dc, L"Wrap", -1, &wt, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
            break;
        }
        case Item::Body: {
            RECT line{r.left, r.bottom, r.right, r.bottom + 1};
            theme::fillRect(dc, line, theme::pal().sectionLine);
            RECT tr{r.left + pad, r.top + zs(8), r.right - pad, r.bottom - zs(8)};
            if (it.index == Overview) {
                const int rowH = zs(19);
                for (std::size_t fi = 0; fi < overview_.size(); ++fi) {
                    const Field& f = overview_[fi];
                    const int y = overviewRowY_[fi] + dy;
                    if (y > client.bottom) break;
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
                    } else {
                        paintLines(dc, overviewBlock_[fi], dy, client);
                    }
                }
            } else if (textOf(it.index)) {
                paintLines(dc, sectionBlock_[static_cast<std::size_t>(it.index)], dy, client);
            }
            break;
        }
        case Item::StackRow: {
            if (static_cast<int>(i) == hotItem_) theme::fillRect(dc, r, theme::pal().hover);
            paintLines(dc, sectionBlock_[Callstack] + it.index, dy, client);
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
        int hot = buttonAt(p);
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
    case WM_LBUTTONDOWN:
        // Floating: the caption moves the frame (the system's move loop, as on a title bar)
        if (POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)}; floating_ && buttonAt(p) == 0) {
            HWND frame = GetAncestor(hwnd_, GA_ROOT);
            ClientToScreen(hwnd_, &p);
            ReleaseCapture();
            SendMessageW(frame, WM_NCLBUTTONDOWN, HTCAPTION, MAKELPARAM(p.x, p.y));
        }
        return 0;
    case WM_LBUTTONUP: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        switch (buttonAt(p)) {
        case 1: if (onMaximize_) onMaximize_(); break;
        case 2: if (onClose_) onClose_(); break;
        case 3: if (onFloat_) onFloat_(); break;
        }
        return 0;
    }
    case WM_LBUTTONDBLCLK: // double-click on the caption = maximise (as in the HTML viewer)
        if (!floating_ && onMaximize_) onMaximize_();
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
        // (GA_ROOTOWNER: when floating the root is the frame, its owner the main window)
        if (GET_KEYSTATE_WPARAM(w) & MK_CONTROL) return SendMessageW(GetAncestor(b, GA_ROOTOWNER), m, w, l);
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
            bool hand = it && it->kind == Item::Header;
            SetCursor(LoadCursorW(nullptr, hand ? IDC_HAND : onText(p) ? IDC_IBEAM : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_MOUSEMOVE: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        if (selecting_) {
            lastMouse_ = p;
            if (auto pos = textPosAt(p); pos && *pos != caret_) {
                caret_ = *pos;
                InvalidateRect(b, nullptr, FALSE);
            }
            return 0;
        }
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
            RECT hr = it->rc;
            OffsetRect(&hr, 0, -scrollY_);
            if (RECT wr = wrapRect(hr); PtInRect(&wr, p)) {
                toggleWrap(it->index);
                return 0;
            }
            collapsed_[static_cast<std::size_t>(it->index)] = !collapsed_[static_cast<std::size_t>(it->index)];
            hotItem_ = -1;
            relayout();
            InvalidateRect(b, nullptr, FALSE);
        } else if (auto pos = textPosAt(p)) {
            HWND f = GetFocus();
            focusBefore_ = f != b ? f : nullptr;
            SetFocus(b);
            if (!(w & MK_SHIFT)) anchor_ = *pos;
            caret_ = *pos;
            selecting_ = true;
            lastMouse_ = p;
            SetCapture(b);
            SetTimer(b, kTimerAutoScroll, 50, nullptr);
            InvalidateRect(b, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (selecting_) {
            selecting_ = false;
            KillTimer(b, kTimerAutoScroll);
            ReleaseCapture();
            // A plain click selected nothing: the table keeps the keyboard (arrow keys move the row as before)
            if (!hasSelection() && focusBefore_ && IsWindow(focusBefore_) && IsWindowVisible(focusBefore_))
                SetFocus(focusBefore_);
            focusBefore_ = nullptr;
        }
        return 0;
    case WM_CAPTURECHANGED:
        selecting_ = false;
        KillTimer(b, kTimerAutoScroll);
        return 0;
    case WM_TIMER:
        if (w == kTimerAutoScroll) autoScroll();
        return 0;
    case WM_KEYDOWN: {
        // Ctrl+C, Ctrl+A and Esc arrive as commands of the main window (accelerators)
        const int page = [&] { RECT rc; GetClientRect(b, &rc); return std::max<int>(lineH_, rc.bottom - lineH_); }();
        switch (w) {
        case VK_UP: scrollTo(scrollY_ - lineH_); return 0;
        case VK_DOWN: scrollTo(scrollY_ + lineH_); return 0;
        case VK_PRIOR: scrollTo(scrollY_ - page); return 0;
        case VK_NEXT: scrollTo(scrollY_ + page); return 0;
        case VK_HOME: scrollTo(0); return 0;
        case VK_END: scrollTo(contentHeight_); return 0;
        }
        break;
    }
    case WM_LBUTTONDBLCLK: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        const Item* it = hit(p);
        if (it && it->kind == Item::StackRow && !frames_[static_cast<std::size_t>(it->index)].file.empty()) {
            const auto& f = frames_[static_cast<std::size_t>(it->index)];
            if (open_) open_(f.file, f.line);
        } else if (it && it->kind == Item::Header) { // double-click = toggled twice -> toggle again
            RECT hr = it->rc;
            OffsetRect(&hr, 0, -scrollY_);
            if (RECT wr = wrapRect(hr); PtInRect(&wr, p)) {
                toggleWrap(it->index);
                return 0;
            }
            collapsed_[static_cast<std::size_t>(it->index)] = !collapsed_[static_cast<std::size_t>(it->index)];
            relayout();
            InvalidateRect(b, nullptr, FALSE);
        } else if ((!it || it->kind == Item::StackRow) && onText(p)) {
            if (auto pos = textPosAt(p)) {
                SetFocus(b);
                selectWordAt(*pos);
            }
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

    enum { CopySection = 1, CopyAll, ExpandAll, CollapseAll, OpenFile, CopySel, SelectAll, WrapSection };
    HMENU m = CreatePopupMenu();
    if (hasSelection()) {
        AppendMenuW(m, MF_STRING, CopySel, L"Copy\tCtrl+C");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    }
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
    AppendMenuW(m, MF_STRING, SelectAll, L"Select all text\tCtrl+A");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    if (section >= 0)
        AppendMenuW(m, MF_STRING | (wrap_[static_cast<std::size_t>(section)] ? MF_CHECKED : 0), WrapSection, L"Word wrap");
    AppendMenuW(m, MF_STRING, ExpandAll, L"Expand all sections");
    AppendMenuW(m, MF_STRING, CollapseAll, L"Collapse all sections");
    int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0, body(), nullptr);
    DestroyMenu(m);

    auto copy = [this](const std::wstring& text) { copyToClipboard(body(), text); };
    switch (cmd) {
    case CopySel: copySelection(); break;
    case WrapSection: toggleWrap(section); break;
    case SelectAll:
        SetFocus(body());
        selectAll();
        break;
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

// =============================================================== Frame ==

HWND DetailFrame::create(std::function<void()> onClose) {
    registerClass(kFrameClass, CS_HREDRAW | CS_VREDRAW, nullptr);
    onClose_ = std::move(onClose);
    // Not owned by the main window: each can be minimised on its own, each has its taskbar button
    CreateWindowExW(WS_EX_APPWINDOW, kFrameClass, L"Details - LogViewer", WS_OVERLAPPEDWINDOW,
                    CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, nullptr, nullptr,
                    GetModuleHandleW(nullptr), this);
    return hwnd_;
}

void DetailFrame::setContent(HWND content, HWND focus) {
    content_ = content;
    focus_ = focus;
    RECT rc;
    GetClientRect(hwnd_, &rc);
    if (content_) MoveWindow(content_, 0, 0, rc.right, rc.bottom, TRUE);
}

void DetailFrame::show(const WINDOWPLACEMENT* placement) {
    if (!hwnd_ || IsWindowVisible(hwnd_)) return;
    if (!shown_ && placement) {
        WINDOWPLACEMENT wp = *placement;
        bool max = wp.showCmd == SW_SHOWMAXIMIZED;
        wp.showCmd = SW_HIDE;    // only the position; shown below without activating
        wp.flags = 0;
        SetWindowPlacement(hwnd_, &wp);   // moves it onto a screen if that one is gone
        if (max) {
            // Maximised on the screen of its normal position; SW_SHOWMAXIMIZED activates, give the focus back
            HWND active = GetActiveWindow();
            ShowWindow(hwnd_, SW_SHOWMAXIMIZED);
            if (active && active != hwnd_) SetActiveWindow(active);
            shown_ = true;
            return;
        }
    }
    ShowWindow(hwnd_, shown_ && !IsIconic(hwnd_) ? SW_SHOWNA : SW_SHOWNOACTIVATE);
    shown_ = true;
}

void DetailFrame::restore() {
    if (hwnd_ && IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
}

void DetailFrame::hide() {
    if (hwnd_) ShowWindow(hwnd_, SW_HIDE);
}

LRESULT DetailFrame::handle(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_SIZE:
        if (content_) MoveWindow(content_, 0, 0, LOWORD(l), HIWORD(l), TRUE);
        return 0;
    case WM_WINDOWPOSCHANGED: {
        if (IsWindowVisible(hwnd_) && !IsIconic(hwnd_)) {   // minimised: keep the last restored position
            WINDOWPLACEMENT wp{sizeof(wp)};
            if (GetWindowPlacement(hwnd_, &wp)) placement_ = wp;
        }
        break;   // DefWindowProc sends WM_SIZE / WM_MOVE
    }
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(l);
        int dpi = static_cast<int>(dpiOf(hwnd_));
        mmi->ptMinTrackSize = {MulDiv(240, dpi, 96), MulDiv(160, dpi, 96)};
        return 0;
    }
    case WM_DPICHANGED: {   // moved to a screen with another scale: take the size Windows suggests
        const RECT* r = reinterpret_cast<const RECT*>(l);
        SetWindowPos(hwnd_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SETFOCUS:
        if (focus_ && IsWindow(focus_)) SetFocus(focus_);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_CLOSE:   // hides the details; the frame is kept for the next time
        if (onClose_) onClose_();
        return 0;
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

} // namespace lvw
