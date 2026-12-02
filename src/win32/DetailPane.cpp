#include "DetailPane.h"

#include <algorithm>

namespace lvw {

namespace {
constexpr wchar_t kClass[] = L"LvDetailPane";
constexpr int kIdText = 200;
constexpr int kIdStack = 201;

int sc(HWND h, int v) { return MulDiv(v, static_cast<int>(dpiOf(h)), 96); }
} // namespace

HWND DetailPane::create(HWND parent, const theme::Fonts* fonts, OpenLocation open, OnClose onClose) {
    registerClass(kClass, CS_HREDRAW | CS_VREDRAW, nullptr);
    fonts_ = fonts;
    open_ = std::move(open);
    onClose_ = std::move(onClose);
    CreateWindowExW(0, kClass, L"", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 0, 0, parent, nullptr,
                    GetModuleHandleW(nullptr), this);
    return hwnd_;
}

void DetailPane::applyFonts() {
    SendMessageW(text_, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_->mono.get()), TRUE);
    SendMessageW(stack_, WM_SETFONT, reinterpret_cast<WPARAM>(fonts_->mono.get()), TRUE);
    layout();
}

RECT DetailPane::closeRect() const {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    int h = sc(hwnd_, 34);
    return {rc.right - h, 0, rc.right, h};
}

RECT DetailPane::stackLabelRect() const {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    int top = sc(hwnd_, 34);
    int avail = rc.bottom - top;
    int textH = frames_.empty() ? avail : avail * 45 / 100;
    int y = top + textH;
    return {0, y, rc.right, y + sc(hwnd_, 24)};
}

void DetailPane::layout() {
    if (!text_) return;
    RECT rc;
    GetClientRect(hwnd_, &rc);
    int top = sc(hwnd_, 34);
    RECT lab = stackLabelRect();
    MoveWindow(text_, 0, top, rc.right, lab.top - top, TRUE);
    if (frames_.empty()) {
        ShowWindow(stack_, SW_HIDE);
    } else {
        MoveWindow(stack_, 0, lab.bottom, rc.right, rc.bottom - lab.bottom, TRUE);
        ShowWindow(stack_, SW_SHOW);
        RECT lr;
        GetClientRect(stack_, &lr);
        int wNr = sc(hwnd_, 34), wMod = sc(hwnd_, 120), wFn = sc(hwnd_, 230);
        ListView_SetColumnWidth(stack_, 0, wNr);
        ListView_SetColumnWidth(stack_, 1, wMod);
        ListView_SetColumnWidth(stack_, 2, wFn);
        ListView_SetColumnWidth(stack_, 3, std::max<int>(sc(hwnd_, 200), lr.right - wNr - wMod - wFn));
    }
    InvalidateRect(hwnd_, nullptr, TRUE);
}

void DetailPane::clear() {
    entry_.reset();
    frames_.clear();
    title_.clear();
    SetWindowTextW(text_, L"");
    ListView_DeleteAllItems(stack_);
    layout();
}

void DetailPane::show(const lv::LogModel& model, std::uint32_t idx) {
    if (entry_ == idx) return;
    entry_ = idx;
    const lv::LogEntry& e = model.entry(idx);
    using lv::Field;

    title_ = L"Zeile " + std::to_wstring(e.line) + L" — " + widen(e.field(Field::Time)) + L" — " +
             widen(e.field(Field::Level));
    if (model.multiFile()) title_ += L" — " + widen(model.source(e.source).tag);

    std::wstring t;
    auto row = [&](const wchar_t* k, std::string_view v) {
        if (v.empty()) return;
        t += k;
        t += widenCell(v);
        t += L"\r\n";
    };
    row(L"Zeit       ", e.field(Field::Time));
    row(L"Prozess    ", e.field(Field::Process));
    row(L"Thread     ", e.field(Field::Thread));
    row(L"Level      ", e.field(Field::Level));
    row(L"Dauer(ms)  ", e.field(Field::Duration));
    row(L"Funktion   ", e.field(Field::Function));
    row(L"Quelle     ", e.field(Field::LogSource));
    if (model.multiFile()) {
        auto u8 = model.source(e.source).path.u8string();
        row(L"Datei      ", std::string_view(reinterpret_cast<const char*>(u8.data()), u8.size()));
    }
    t += L"\r\n── Meldung ──\r\n";
    t += widenMultiline(e.field(Field::Message));
    if (!e.field(Field::Detail).empty()) {
        t += L"\r\n\r\n── Detail ──\r\n";
        t += widenMultiline(e.field(Field::Detail));
    }
    SetWindowTextW(text_, t.c_str());

    frames_ = lv::parseCallstack(e.field(Field::Callstack));
    SendMessageW(stack_, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(stack_);
    for (std::size_t i = 0; i < frames_.size(); ++i) {
        auto& f = frames_[i];
        std::wstring cols[4];
        if (f.number.empty()) {
            cols[3] = widen(f.raw);
        } else {
            cols[0] = widen(f.number);
            cols[1] = widen(f.module);
            cols[2] = widen(f.function);
            cols[3] = widen(f.location);
        }
        LVITEMW it{};
        it.mask = LVIF_TEXT;
        it.iItem = static_cast<int>(i);
        it.pszText = cols[0].data();
        int item = ListView_InsertItem(stack_, &it);
        for (int c = 1; c < 4; ++c) ListView_SetItemText(stack_, item, c, cols[c].data());
    }
    SendMessageW(stack_, WM_SETREDRAW, TRUE, 0);
    layout();
}

std::wstring DetailPane::callstackText() const {
    std::wstring s;
    for (auto& f : frames_) {
        s += f.number.empty() ? widen(f.raw)
                              : widen(f.number) + L"  # " + widen(f.module) + L"  " + widen(f.function) +
                                    (f.location.empty() ? L"" : L"  " + widen(f.location));
        s += L"\r\n";
    }
    return s;
}

void DetailPane::paint(HDC dc) {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    int top = sc(hwnd_, 34);
    RECT hdr{0, 0, rc.right, top};
    theme::fillRect(dc, hdr, theme::kHeader);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, theme::kHeaderTx);
    auto of = SelectObject(dc, fonts_->uiBold);
    RECT tr = hdr;
    tr.left += sc(hwnd_, 12);
    tr.right = closeRect().left;
    DrawTextW(dc, title_.empty() ? L"Details" : title_.c_str(), -1, &tr,
              DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    RECT cr = closeRect();
    if (hotClose_) theme::fillRect(dc, cr, hex(0xab3535));
    DrawTextW(dc, L"✕", -1, &cr, DT_SINGLELINE | DT_VCENTER | DT_CENTER);

    if (!frames_.empty()) {
        RECT lab = stackLabelRect();
        theme::fillRect(dc, lab, theme::kAccentL);
        SetTextColor(dc, theme::kAccent);
        SelectObject(dc, fonts_->uiSmallBold);
        lab.left += sc(hwnd_, 12);
        std::wstring s = L"CALLSTACK  (" + std::to_wstring(frames_.size()) + L" Frames, Doppelklick öffnet Datei)";
        DrawTextW(dc, s.c_str(), -1, &lab, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    }
    SelectObject(dc, of);
}

LRESULT DetailPane::handle(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE: {
        auto inst = GetModuleHandleW(nullptr);
        text_ = CreateWindowExW(0, WC_EDITW, L"",
                                WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL |
                                    ES_NOHIDESEL,
                                0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdText)), inst, nullptr);
        SendMessageW(text_, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(sc(hwnd_, 10), sc(hwnd_, 6)));
        stack_ = CreateWindowExW(0, WC_LISTVIEWW, L"",
                                 WS_CHILD | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_NOSORTHEADER, 0, 0,
                                 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdStack)), inst, nullptr);
        ListView_SetExtendedListViewStyle(stack_, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
        const wchar_t* names[] = {L"#", L"Modul", L"Funktion", L"Ort"};
        for (int i = 0; i < 4; ++i) {
            LVCOLUMNW c{};
            c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
            c.fmt = i == 0 ? LVCFMT_RIGHT : LVCFMT_LEFT;
            c.cx = 80;
            c.pszText = const_cast<wchar_t*>(names[i]);
            ListView_InsertColumn(stack_, i, &c);
        }
        applyFonts();
        return 0;
    }
    case WM_SIZE:
        layout();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd_, &ps);
        paint(dc);
        EndPaint(hwnd_, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC: // read-only EDIT
        SetBkColor(reinterpret_cast<HDC>(w), theme::kCard);
        SetTextColor(reinterpret_cast<HDC>(w), theme::kText1);
        SetDCBrushColor(reinterpret_cast<HDC>(w), theme::kCard);
        return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
    case WM_MOUSEMOVE: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        RECT cr = closeRect();
        bool hot = PtInRect(&cr, p) != 0;
        if (hot != hotClose_) {
            hotClose_ = hot;
            InvalidateRect(hwnd_, &cr, FALSE);
            if (hot) {
                TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, hwnd_, 0};
                TrackMouseEvent(&tme);
            }
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (hotClose_) {
            hotClose_ = false;
            RECT cr = closeRect();
            InvalidateRect(hwnd_, &cr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP: {
        POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        RECT cr = closeRect();
        if (PtInRect(&cr, p) && onClose_) onClose_();
        return 0;
    }
    case WM_NOTIFY: {
        auto* hdr = reinterpret_cast<NMHDR*>(l);
        if (hdr->hwndFrom == stack_ && (hdr->code == NM_DBLCLK || hdr->code == NM_RETURN)) {
            int i = ListView_GetNextItem(stack_, -1, LVNI_SELECTED);
            if (i >= 0 && static_cast<std::size_t>(i) < frames_.size() && !frames_[i].file.empty() && open_)
                open_(frames_[i].file, frames_[i].line);
            return 0;
        }
        break;
    }
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

} // namespace lvw
