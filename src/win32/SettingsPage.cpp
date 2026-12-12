/**
 * @file SettingsPage.cpp
 * @brief The settings page, see SettingsPage.h. Layout and look follow ClipWatch's SettingsPage.
 */

#include "SettingsPage.h"

#include "Theme.h"
#include "Touch.h"

#include <windowsx.h>

#include <algorithm>
#include <utility>

namespace lvw::settings {

namespace {

constexpr wchar_t kClassName[] = L"LogViewerSettingsPage";

// Sizes at 96 DPI, as in the Windows 11 settings (and ClipWatch).
constexpr int kHeaderHeight = 64;
constexpr int kBackSize = 40;
constexpr int kMargin = 24;           ///< Left and right of the cards.
constexpr int kMaxWidth = 1000;       ///< Of the cards; wider windows centre them.
constexpr int kGroupHeight = 44;      ///< Group heading with the space above it.
constexpr int kCardHeight = 56;
constexpr int kCardHeightTwoLines = 68;
constexpr int kOptionHeight = 48;
constexpr int kCardGap = 4;
constexpr int kIconColumn = 56;
constexpr int kTextLeft = 20;
constexpr int kRadius = 8;            ///< RoundRect takes the diameter.
constexpr int kSwitchWidth = 40;
constexpr int kSwitchHeight = 20;
constexpr int kRadioSize = 20;
constexpr int kValueMax = 320;        ///< Widest value text of an action card.

constexpr wchar_t kGlyphBack = L'\xE72B';
constexpr wchar_t kGlyphChevronDown = L'\xE70D';
constexpr wchar_t kGlyphChevronUp = L'\xE70E';
constexpr wchar_t kGlyphChevronRight = L'\xE76C';

COLORREF blend(COLORREF a, COLORREF b, int percentB) {
    auto mix = [&](int x, int y) { return static_cast<BYTE>((x * (100 - percentB) + y * percentB) / 100); };
    return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}

void fillRounded(HDC dc, const RECT& r, int diameter, COLORREF c) { theme::fillRound(dc, r, c, c, diameter); }

void frameRounded(HDC dc, const RECT& r, int diameter, COLORREF c) {
    GdiObj<HPEN> p(CreatePen(PS_SOLID, 1, c));
    auto ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
    auto op = SelectObject(dc, p);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, diameter, diameter);
    SelectObject(dc, ob);
    SelectObject(dc, op);
}

void drawGlyph(HDC dc, HFONT font, wchar_t glyph, RECT r, COLORREF c) {
    if (!font || !glyph) return;
    auto of = SelectObject(dc, font);
    SetTextColor(dc, c);
    DrawTextW(dc, &glyph, 1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, of);
}

/// A switch as in Windows 11: accent pill with a white knob on the right, or an outline with the knob left.
void drawToggle(HDC dc, const RECT& r, bool on, bool enabled, COLORREF back) {
    const auto& p = theme::pal();
    const int h = r.bottom - r.top;
    const int knob = h * 3 / 5 - (on ? 0 : 2);
    const int cy = (r.top + r.bottom) / 2;
    if (on) {
        const COLORREF fill = enabled ? p.accent : p.disabled;
        theme::fillRound(dc, r, fill, fill, h);
        const int cx = r.right - h / 2;
        RECT k{cx - knob / 2, cy - knob / 2, cx - knob / 2 + knob, cy - knob / 2 + knob};
        theme::fillRound(dc, k, RGB(255, 255, 255), RGB(255, 255, 255), knob);
    } else {
        const COLORREF line = enabled ? p.text2 : p.disabled;
        theme::fillRound(dc, r, back, line, h);
        const int cx = r.left + h / 2;
        RECT k{cx - knob / 2, cy - knob / 2, cx - knob / 2 + knob, cy - knob / 2 + knob};
        theme::fillRound(dc, k, line, line, knob);
    }
}

void drawRadio(HDC dc, const RECT& r, bool on, bool enabled, COLORREF back) {
    const auto& p = theme::pal();
    const int d = r.right - r.left;
    if (on) {
        const COLORREF fill = enabled ? p.accent : p.disabled;
        theme::fillRound(dc, r, fill, fill, d);
        RECT inner = r;
        InflateRect(&inner, -d / 4, -d / 4);
        theme::fillRound(dc, inner, RGB(255, 255, 255), RGB(255, 255, 255), d / 2);
    } else {
        theme::fillRound(dc, r, back, enabled ? p.text2 : p.disabled, d);
    }
}

HFONT makeFont(UINT dpi, int px, int weight, const wchar_t* face) {
    LOGFONTW lf{};
    lf.lfHeight = -MulDiv(px, static_cast<int>(dpi), 96);
    lf.lfWeight = weight;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(lf.lfFaceName, face);
    return CreateFontIndirectW(&lf);
}

/// Something on the page that reacts to a click or tap.
struct Hit {
    enum class Type { Back, Card, Option };
    Type type = Type::Card;
    int card = -1;     ///< Index into the flat card list.
    int option = -1;
    RECT rect{};       ///< Content coordinates; the back button: client coordinates.
};

/// A heading or a card as laid out.
struct Block {
    int group = -1;    ///< A heading if >= 0.
    int card = -1;     ///< Otherwise the card.
    RECT rect{};       ///< Content coordinates, unfolded rows included.
};

class Page : public Window<Page> {
public:
    Page(HWND owner, Host host) : owner_(owner), host_(std::move(host)) {}

    bool create() {
        registerClass(kClassName);
        dpi_ = dpiOf(owner_);
        createFonts();
        if (!CreateWindowExW(WS_EX_TOOLWINDOW, kClassName, L"Settings", WS_POPUP | WS_CLIPCHILDREN, 0, 0, 0, 0, owner_,
                             nullptr, GetModuleHandleW(nullptr), this))
            return false;
        theme::applyScrollable(hwnd_, nullptr);
        TouchGestures::Callbacks cb;
        cb.tap = [this](POINT p) {
            const int hit = hitAt(p);
            if (hitEnabled(hit)) activate(hit);
        };
        cb.pan = [this](int, int dy) { setScroll(scroll_ - dy); };
        TouchGestures::attach(hwnd_, std::move(cb));
        refresh();
        place();
        return true;
    }

    void place() {
        RECT client{};
        GetClientRect(owner_, &client);
        MapWindowPoints(owner_, nullptr, reinterpret_cast<POINT*>(&client), 2);
        SetWindowPos(hwnd_, nullptr, client.left, client.top, client.right - client.left, client.bottom - client.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        layout();
    }

    void refresh() {
        groups_ = host_.model ? host_.model() : std::vector<Group>{};
        cards_.clear();
        for (const Group& g : groups_)
            for (const Card& c : g.cards) cards_.push_back(&c);
        expanded_.resize(cards_.size(), false);
        layout();
    }

    LRESULT handle(UINT m, WPARAM w, LPARAM l);
    /// The window owns the page; tells the host after the page is gone.
    void onFinalDestroy() override {
        auto closed = std::move(host_.closed);
        delete this;
        if (closed) closed();
    }

private:

    int px(int v) const { return MulDiv(v, static_cast<int>(dpi_), 96); }

    void createFonts() {
        const wchar_t* icons = theme::Fonts::hasFont(L"Segoe Fluent Icons") ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
        titleFont_.reset(makeFont(dpi_, 28, FW_SEMIBOLD, L"Segoe UI"));
        groupFont_.reset(makeFont(dpi_, 14, FW_SEMIBOLD, L"Segoe UI"));
        font_.reset(makeFont(dpi_, 14, FW_NORMAL, L"Segoe UI"));
        smallFont_.reset(makeFont(dpi_, 12, FW_NORMAL, L"Segoe UI"));
        iconFont_.reset(makeFont(dpi_, 18, FW_NORMAL, icons));
        smallIconFont_.reset(makeFont(dpi_, 12, FW_NORMAL, icons));
    }

    RECT scrollArea() const {
        RECT r{};
        GetClientRect(hwnd_, &r);
        r.top = std::min(r.bottom, static_cast<LONG>(px(kHeaderHeight)));
        return r;
    }

    int maxScroll() const {
        const RECT a = scrollArea();
        return std::max(0, contentHeight_ - static_cast<int>(a.bottom - a.top));
    }

    void setScroll(int s) {
        scroll_ = std::clamp(s, 0, maxScroll());
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    int cardHeight(const Card& c) const { return px(c.description.empty() ? kCardHeight : kCardHeightTwoLines); }

    void layout() {
        RECT client{};
        GetClientRect(hwnd_, &client);
        const int width = std::min(px(kMaxWidth), std::max(0, static_cast<int>(client.right) - 2 * px(kMargin)));
        const int left = std::max(px(kMargin), (static_cast<int>(client.right) - width) / 2);
        blocks_.clear();
        hits_.clear();
        hits_.push_back({Hit::Type::Back, -1, -1,
                         RECT{px(12), (px(kHeaderHeight) - px(kBackSize)) / 2, px(12) + px(kBackSize),
                              (px(kHeaderHeight) + px(kBackSize)) / 2}});
        int y = 0, index = 0;
        for (int g = 0; g < static_cast<int>(groups_.size()); ++g) {
            blocks_.push_back({g, -1, RECT{left, y, left + width, y + px(kGroupHeight)}});
            y += px(kGroupHeight);
            for (std::size_t i = 0; i < groups_[static_cast<std::size_t>(g)].cards.size(); ++i, ++index) {
                const Card& c = *cards_[static_cast<std::size_t>(index)];
                const int h = cardHeight(c);
                hits_.push_back({Hit::Type::Card, index, -1, RECT{left, y, left + width, y + h}});
                int bottom = y + h;
                if (c.kind == Kind::Choice && expanded_[static_cast<std::size_t>(index)]) {
                    for (std::size_t o = 0; o < c.options.size(); ++o) {
                        hits_.push_back({Hit::Type::Option, index, static_cast<int>(o),
                                         RECT{left, bottom, left + width, bottom + px(kOptionHeight)}});
                        bottom += px(kOptionHeight);
                    }
                }
                blocks_.push_back({-1, index, RECT{left, y, left + width, bottom}});
                y = bottom + px(kCardGap);
            }
        }
        contentHeight_ = y + px(kMargin);
        if (focus_ >= static_cast<int>(hits_.size())) focus_ = -1;
        hot_ = -1;
        setScroll(scroll_);
    }

    RECT hitRect(int i) const {
        const Hit& h = hits_[static_cast<std::size_t>(i)];
        if (h.type == Hit::Type::Back) return h.rect;
        RECT r = h.rect;
        OffsetRect(&r, 0, scrollArea().top - scroll_);
        return r;
    }

    int hitAt(POINT p) const {
        const RECT area = scrollArea();
        for (int i = 0; i < static_cast<int>(hits_.size()); ++i) {
            const RECT r = hitRect(i);
            const bool scrolled = hits_[static_cast<std::size_t>(i)].type != Hit::Type::Back;
            if (PtInRect(&r, p) && (!scrolled || PtInRect(&area, p))) return i;
        }
        return -1;
    }

    bool hitEnabled(int i) const {
        if (i < 0 || i >= static_cast<int>(hits_.size())) return false;
        const Hit& h = hits_[static_cast<std::size_t>(i)];
        return h.type == Hit::Type::Back || cards_[static_cast<std::size_t>(h.card)]->enabled;
    }

    int hitIndex(Hit::Type t, int card, int option) const {
        for (int i = 0; i < static_cast<int>(hits_.size()); ++i) {
            const Hit& h = hits_[static_cast<std::size_t>(i)];
            if (h.type == t && h.card == card && h.option == option) return i;
        }
        return -1;
    }

    void scrollIntoView(int i) {
        if (i < 0 || hits_[static_cast<std::size_t>(i)].type == Hit::Type::Back) return;
        const RECT a = scrollArea();
        const RECT& r = hits_[static_cast<std::size_t>(i)].rect;
        const int h = a.bottom - a.top;
        if (r.top < scroll_) setScroll(r.top - px(kGroupHeight));
        else if (r.bottom > scroll_ + h) setScroll(r.bottom - h + px(kCardGap));
    }

    void moveFocus(int step) {
        const int n = static_cast<int>(hits_.size());
        int i = focus_;
        for (int tries = 0; tries < n; ++tries) {
            i = i < 0 ? (step > 0 ? 0 : n - 1) : (i + step + n) % n;
            if (hitEnabled(i)) {
                focus_ = i;
                scrollIntoView(i);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return;
            }
        }
    }

    void setHot(int i) {
        if (i == hot_) return;
        hot_ = i;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void activate(int i) {
        if (!hitEnabled(i)) return;
        const Hit h = hits_[static_cast<std::size_t>(i)];
        if (h.type == Hit::Type::Back) {
            DestroyWindow(hwnd_);
            return;
        }
        const Card& c = *cards_[static_cast<std::size_t>(h.card)];
        if (c.kind == Kind::Choice && h.type == Hit::Type::Card) {
            auto&& e = expanded_[static_cast<std::size_t>(h.card)];
            e = !e;
            layout();
            focus_ = focus_ >= 0 ? hitIndex(Hit::Type::Card, h.card, -1) : -1;
            if (e) {
                scrollIntoView(hitIndex(Hit::Type::Option, h.card, static_cast<int>(c.options.size()) - 1));
                scrollIntoView(hitIndex(Hit::Type::Card, h.card, -1));
            }
            return;
        }
        // The host may open a dialog or close the page (and delete this)
        const HWND self = hwnd_;
        const int id = c.id;
        if (host_.activate) host_.activate(id, h.type == Hit::Type::Option ? h.option : -1);
        if (IsWindow(self) && GetWindowLongPtrW(self, GWLP_USERDATA) == reinterpret_cast<LONG_PTR>(this)) refresh();
    }

    void paint(HDC target);
    void paintCard(HDC dc, int index, RECT rect);

    HWND owner_;
    Host host_;
    UINT dpi_ = 96;
    std::vector<Group> groups_;
    std::vector<const Card*> cards_;   ///< Into groups_, flat.
    std::vector<bool> expanded_;
    std::vector<Block> blocks_;
    std::vector<Hit> hits_;
    int contentHeight_ = 0, scroll_ = 0;
    int hot_ = -1, pressed_ = -1, focus_ = -1;
    bool tracking_ = false;
    GdiObj<HFONT> titleFont_, groupFont_, font_, smallFont_, iconFont_, smallIconFont_;
};

void Page::paint(HDC target) {
    RECT client{};
    GetClientRect(hwnd_, &client);
    const auto& p = theme::pal();
    const COLORREF pageBack = p.bg;

    HDC dc = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, std::max(1L, client.right), std::max(1L, client.bottom));
    auto ob = SelectObject(dc, bmp);
    theme::fillRect(dc, client, pageBack);
    SetBkMode(dc, TRANSPARENT);

    const RECT area = scrollArea();
    HRGN clip = CreateRectRgnIndirect(&area);
    SelectClipRgn(dc, clip);
    for (const Block& b : blocks_) {
        RECT r = b.rect;
        OffsetRect(&r, 0, area.top - scroll_);
        if (r.bottom < area.top || r.top > area.bottom) continue;
        if (b.group >= 0) {
            RECT t = r;
            t.left += px(2);
            t.bottom -= px(8);
            auto of = SelectObject(dc, groupFont_);
            SetTextColor(dc, p.text1);
            DrawTextW(dc, groups_[static_cast<std::size_t>(b.group)].title.c_str(), -1, &t,
                      DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(dc, of);
        } else {
            paintCard(dc, b.card, r);
        }
    }
    SelectClipRgn(dc, nullptr);
    DeleteObject(clip);

    // Header: back button and title, fixed
    RECT header{0, 0, client.right, area.top};
    theme::fillRect(dc, header, pageBack);
    const RECT back = hitRect(0);
    if (pressed_ == 0 || hot_ == 0 || focus_ == 0)
        fillRounded(dc, back, px(kRadius), pressed_ == 0 ? p.pressed : p.hoverStrong);
    drawGlyph(dc, iconFont_, kGlyphBack, back, p.text1);
    RECT title{back.right + px(12), 0, client.right - px(kMargin), header.bottom};
    auto of = SelectObject(dc, titleFont_);
    SetTextColor(dc, p.text1);
    DrawTextW(dc, L"Settings", -1, &title, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, of);

    // Thin bar: where the page is scrolled to
    if (maxScroll() > 0) {
        const int h = area.bottom - area.top;
        const int thumb = std::max(px(32), h * h / std::max(1, contentHeight_));
        const int top = area.top + (h - thumb) * scroll_ / std::max(1, maxScroll());
        RECT bar{client.right - px(5), top, client.right - px(2), top + thumb};
        fillRounded(dc, bar, px(3), p.muted);
    }

    BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, ob);
    DeleteObject(bmp);
    DeleteDC(dc);
}

void Page::paintCard(HDC dc, int index, RECT rect) {
    const auto& p = theme::pal();
    const COLORREF back = p.card;
    const Card& c = *cards_[static_cast<std::size_t>(index)];
    const bool expanded = expanded_[static_cast<std::size_t>(index)];
    const COLORREF text = c.enabled ? p.text1 : p.disabled;
    const int areaTop = scrollArea().top - scroll_;

    fillRounded(dc, rect, px(kRadius), back);
    for (int i = 0; i < static_cast<int>(hits_.size()); ++i) {
        const Hit& h = hits_[static_cast<std::size_t>(i)];
        if (h.card != index || !(i == hot_ || i == pressed_ || i == focus_) || !hitEnabled(i)) continue;
        RECT r = h.rect;
        OffsetRect(&r, 0, areaTop);
        fillRounded(dc, r, px(kRadius), i == pressed_ ? blend(back, p.pressed, 70) : blend(back, p.hover, 70));
        if (i == focus_) frameRounded(dc, r, px(kRadius), p.text1);
    }

    const RECT top{rect.left, rect.top, rect.right, rect.top + cardHeight(c)};
    int textLeft = top.left + px(kTextLeft);
    if (c.glyph) {
        drawGlyph(dc, iconFont_, c.glyph, RECT{top.left, top.top, top.left + px(kIconColumn), top.bottom}, text);
        textLeft = top.left + px(kIconColumn);
    }

    int textRight = top.right - px(kTextLeft);
    const int cy = (top.top + top.bottom) / 2;
    auto drawRightText = [&](const std::wstring& value, int right, int maxWidth) {
        auto of = SelectObject(dc, font_);
        SIZE sz{};
        GetTextExtentPoint32W(dc, value.c_str(), static_cast<int>(value.size()), &sz);
        const int w = std::min(static_cast<int>(sz.cx), maxWidth);
        RECT a{right - w, top.top, right, top.bottom};
        SetTextColor(dc, c.enabled ? p.text2 : p.disabled);
        DrawTextW(dc, value.c_str(), static_cast<int>(value.size()), &a,
                  DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_PATH_ELLIPSIS);
        SelectObject(dc, of);
        return right - w;
    };
    switch (c.kind) {
    case Kind::Toggle: {
        const bool on = c.value != 0;
        const RECT t{textRight - px(kSwitchWidth), cy - px(kSwitchHeight) / 2, textRight,
                     cy - px(kSwitchHeight) / 2 + px(kSwitchHeight)};
        drawToggle(dc, t, on, c.enabled, back);
        textRight = drawRightText(on ? L"On" : L"Off", t.left - px(12), px(60)) - px(12);
        break;
    }
    case Kind::Choice: {
        const RECT ch{textRight - px(20), top.top, textRight, top.bottom};
        drawGlyph(dc, smallIconFont_, expanded ? kGlyphChevronUp : kGlyphChevronDown, ch, text);
        textRight = ch.left - px(12);
        if (!expanded && c.value >= 0 && static_cast<std::size_t>(c.value) < c.options.size())
            textRight = drawRightText(c.options[static_cast<std::size_t>(c.value)], textRight, px(kValueMax)) - px(12);
        break;
    }
    case Kind::Action: {
        const RECT ch{textRight - px(20), top.top, textRight, top.bottom};
        drawGlyph(dc, smallIconFont_, kGlyphChevronRight, ch, text);
        textRight = ch.left - px(12);
        if (!c.valueText.empty()) textRight = drawRightText(c.valueText, textRight, px(kValueMax)) - px(12);
        break;
    }
    }

    auto of = SelectObject(dc, font_);
    SetTextColor(dc, text);
    if (!c.description.empty()) {
        RECT t{textLeft, top.top + px(13), textRight, cy + px(2)};
        DrawTextW(dc, c.title.c_str(), -1, &t, DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(dc, smallFont_);
        SetTextColor(dc, c.enabled ? p.text2 : p.disabled);
        RECT d{textLeft, cy + px(2), textRight, top.bottom - px(10)};
        DrawTextW(dc, c.description.c_str(), -1, &d, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    } else {
        RECT t{textLeft, top.top, textRight, top.bottom};
        DrawTextW(dc, c.title.c_str(), -1, &t, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    SelectObject(dc, of);

    if (c.kind != Kind::Choice || !expanded) return;
    // Unfolded: radio buttons below a line
    GdiObj<HPEN> line(CreatePen(PS_SOLID, 1, p.bg));
    auto op = SelectObject(dc, line);
    int y = top.bottom;
    for (std::size_t o = 0; o < c.options.size(); ++o) {
        MoveToEx(dc, rect.left, y, nullptr);
        LineTo(dc, rect.right, y);
        const RECT row{rect.left, y, rect.right, y + px(kOptionHeight)};
        const int rc = (row.top + row.bottom) / 2;
        const int left = c.glyph ? row.left + px(kIconColumn) : row.left + px(kTextLeft) + px(24);
        const RECT radio{left, rc - px(kRadioSize) / 2, left + px(kRadioSize), rc - px(kRadioSize) / 2 + px(kRadioSize)};
        drawRadio(dc, radio, static_cast<int>(o) == c.value, c.enabled, back);
        RECT label{radio.right + px(12), row.top, row.right - px(kTextLeft), row.bottom};
        auto f2 = SelectObject(dc, font_);
        SetTextColor(dc, text);
        DrawTextW(dc, c.options[o].c_str(), -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        SelectObject(dc, f2);
        y = row.bottom;
    }
    SelectObject(dc, op);
}

LRESULT Page::handle(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd_, &ps);
        paint(dc);
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        layout();
        return 0;
    case WM_ACTIVATE:
        // The main window's title bar stays active while its page is
        if (LOWORD(w) != WA_INACTIVE) {
            SendMessageW(owner_, WM_NCACTIVATE, TRUE, 0);
            if (!HIWORD(w)) SetFocus(hwnd_);
        } else if (reinterpret_cast<HWND>(l) != owner_) {
            SendMessageW(owner_, WM_NCACTIVATE, FALSE, 0);
        }
        return 0;
    case WM_DPICHANGED_AFTERPARENT:
    case WM_DPICHANGED:
        dpi_ = dpiOf(owner_);
        createFonts();
        place();
        return 0;
    case WM_MOUSEMOVE: {
        if (!tracking_) {
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd_, 0};
            tracking_ = TrackMouseEvent(&t) != FALSE;
        }
        const int hit = hitAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        setHot(hitEnabled(hit) ? hit : -1);
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking_ = false;
        setHot(-1);
        return 0;
    case WM_LBUTTONDOWN: {
        const int hit = hitAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        pressed_ = hitEnabled(hit) ? hit : -1;
        focus_ = -1;
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return 0;
    }
    case WM_LBUTTONUP: {
        if (GetCapture() == hwnd_) ReleaseCapture();
        const int hit = hitAt({GET_X_LPARAM(l), GET_Y_LPARAM(l)});
        const int pressed = std::exchange(pressed_, -1);
        InvalidateRect(hwnd_, nullptr, FALSE);
        if (pressed >= 0 && pressed == hit) activate(hit);
        return 0;
    }
    case WM_XBUTTONUP:
        if (GET_XBUTTON_WPARAM(w) == XBUTTON1) {
            DestroyWindow(hwnd_);   // back button of the mouse
            return TRUE;
        }
        break;
    case WM_MOUSEWHEEL:
        setScroll(scroll_ - GET_WHEEL_DELTA_WPARAM(w) * px(kCardHeight) * 2 / WHEEL_DELTA);
        return 0;
    case WM_KEYDOWN:
        switch (w) {
        case VK_ESCAPE:
        case VK_BACK:
        case VK_BROWSER_BACK: DestroyWindow(hwnd_); return 0;
        case VK_TAB: moveFocus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); return 0;
        case VK_DOWN: moveFocus(1); return 0;
        case VK_UP: moveFocus(-1); return 0;
        case VK_RETURN:
        case VK_SPACE: activate(focus_); return 0;
        case VK_PRIOR: setScroll(scroll_ - (scrollArea().bottom - scrollArea().top) * 9 / 10); return 0;
        case VK_NEXT: setScroll(scroll_ + (scrollArea().bottom - scrollArea().top) * 9 / 10); return 0;
        case VK_HOME: setScroll(0); return 0;
        case VK_END: setScroll(maxScroll()); return 0;
        }
        break;
    case WM_SYSKEYDOWN:
        if (w == VK_LEFT) {
            DestroyWindow(hwnd_);   // Alt+Left, as in a browser
            return 0;
        }
        break;
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

Page* pageOf(HWND h) {
    wchar_t name[64]{};
    if (!h || !GetClassNameW(h, name, 64) || wcscmp(name, kClassName) != 0) return nullptr;
    return reinterpret_cast<Page*>(GetWindowLongPtrW(h, GWLP_USERDATA));
}

} // namespace

HWND show(HWND owner, HWND page, Host host) {
    if (Page* p = pageOf(page)) {
        p->refresh();
        SetForegroundWindow(page);
        return page;
    }
    auto* p = new Page(owner, std::move(host));
    if (!p->create()) {
        if (!p->hwnd()) delete p;   // otherwise the window deleted it
        return nullptr;
    }
    const HWND h = p->hwnd();
    ShowWindow(h, SW_SHOW);
    SetForegroundWindow(h);
    SetFocus(h);
    return h;
}

void place(HWND page) {
    if (Page* p = pageOf(page)) p->place();
}

void refresh(HWND page) {
    if (Page* p = pageOf(page)) {
        p->refresh();
        InvalidateRect(page, nullptr, FALSE);
    }
}

void close(HWND page) {
    if (pageOf(page)) DestroyWindow(page);
}

} // namespace lvw::settings
