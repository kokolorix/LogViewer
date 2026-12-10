/**
 * @file FilterPopup.cpp
 * @brief Value filter popup.
 */

#include "FilterPopup.h"

#include "Theme.h"

#include <algorithm>
#include <cwctype>

namespace lvw {

namespace {
constexpr int kIdSearch = 100;
constexpr int kIdList = 101;
constexpr wchar_t kClass[] = L"LvFilterPopup";

/// Lower case, for the search field of the popup.
std::wstring lower(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(std::towlower(c));
    return s;
}
} // namespace

HWND FilterPopup::show(HWND owner, const RECT& anchor, std::wstring title,
                       std::vector<lv::LogView::ValueCount> values, HFONT font, OnOk onOk, OnClosed onClosed) {
    registerClass(kClass, CS_DROPSHADOW, GetSysColorBrush(COLOR_WINDOW));
    auto* self = new FilterPopup;
    self->title_ = std::move(title);
    self->font_ = font;
    self->onOk_ = std::move(onOk);
    self->onClosed_ = std::move(onClosed);
    for (auto& v : values)
        self->items_.push_back({v.value, v.value.empty() ? L"(empty)" : widenCell(v.value), v.count, !v.excluded});

    UINT dpi = dpiOf(owner);
    int w = MulDiv(280, static_cast<int>(dpi), 96), h = MulDiv(340, static_cast<int>(dpi), 96);
    int x = std::max<LONG>(anchor.right - w, anchor.left - w / 2);
    HMONITOR mon = MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    x = std::clamp<int>(x, mi.rcWork.left, mi.rcWork.right - w);
    int y = anchor.bottom + 2;
    if (y + h > mi.rcWork.bottom) y = anchor.top - h - 2;

    CreateWindowExW(WS_EX_TOOLWINDOW, kClass, self->title_.c_str(), WS_POPUP | WS_BORDER | WS_CLIPCHILDREN, x, y, w,
                    h, owner, nullptr, GetModuleHandleW(nullptr), self);
    if (!self->hwnd()) {
        delete self;
        return nullptr;
    }
    HWND hwnd = self->hwnd();
    ShowWindow(hwnd, SW_SHOW);
    SetFocus(self->search_);
    return hwnd;
}

void FilterPopup::onFinalDestroy() {
    if (onClosed_) onClosed_();
    delete this;
}

void FilterPopup::createChildren() {
    auto inst = GetModuleHandleW(nullptr);
    search_ = CreateWindowExW(0, WC_EDITW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 0,
                              0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdSearch)), inst, nullptr);
    SendMessageW(search_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Search\u2026"));
    theme::applyEdit(search_);

    list_ = CreateWindowExW(0, WC_LISTVIEWW, L"",
                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_BORDER | LVS_REPORT | LVS_NOCOLUMNHEADER |
                                LVS_SINGLESEL | LVS_SHOWSELALWAYS,
                            0, 0, 0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdList)), inst, nullptr);
    // Theme before LVS_EX_CHECKBOXES: the check box images are drawn from the theme set at that moment
    theme::applyListView(list_, nullptr);
    ListView_SetExtendedListViewStyle(list_, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    if (touch_) {
        // Big check boxes; the rows grow with the state images
        HIMAGELIST mine = theme::checkboxImages(MulDiv(26, static_cast<int>(dpiOf(hwnd_)), 96), false);
        if (HIMAGELIST prev = ListView_SetImageList(list_, mine, LVSIL_STATE)) ImageList_Destroy(prev);
    }
    LVCOLUMNW col{};
    col.mask = LVCF_WIDTH | LVCF_FMT;
    col.fmt = LVCFMT_LEFT;
    col.cx = 100;
    ListView_InsertColumn(list_, 0, &col);
    col.fmt = LVCFMT_RIGHT;
    ListView_InsertColumn(list_, 1, &col);

    cancel_ = CreateWindowExW(0, WC_BUTTONW, L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 0, 0,
                              0, 0, hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)), inst, nullptr);
    ok_ = CreateWindowExW(0, WC_BUTTONW, L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 0, 0,
                          hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)), inst, nullptr);
    for (HWND h : {search_, list_, cancel_, ok_}) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    theme::applyButton(cancel_);
    theme::applyButton(ok_);
    repopulate();
}

void FilterPopup::layout() {
    RECT rc;
    GetClientRect(hwnd_, &rc);
    UINT dpi = dpiOf(hwnd_);
    auto s = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };
    int pad = s(8), editH = s(24), btnH = s(26), btnW = s(80);
    int cw = rc.right - 2 * pad;
    MoveWindow(search_, pad, pad, cw, editH, TRUE);
    int listTop = pad + editH + s(6);
    int btnTop = rc.bottom - pad - btnH;
    MoveWindow(list_, pad, listTop, cw, btnTop - s(8) - listTop, TRUE);
    MoveWindow(ok_, rc.right - pad - btnW, btnTop, btnW, btnH, TRUE);
    MoveWindow(cancel_, rc.right - pad - 2 * btnW - s(6), btnTop, btnW, btnH, TRUE);

    RECT lr;
    GetClientRect(list_, &lr);
    int countW = s(60);
    ListView_SetColumnWidth(list_, 1, countW);
    ListView_SetColumnWidth(list_, 0, lr.right - countW);
}

void FilterPopup::repopulate() {
    wchar_t buf[256];
    GetWindowTextW(search_, buf, 256);
    std::wstring q = lower(buf);

    visible_.clear();
    for (std::size_t i = 0; i < items_.size(); ++i)
        if (q.empty() || lower(items_[i].label).find(q) != std::wstring::npos) visible_.push_back(i);

    populating_ = true;
    SendMessageW(list_, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(list_);
    LVITEMW it{};
    it.mask = LVIF_TEXT;
    it.iItem = 0;
    it.pszText = const_cast<wchar_t*>(L"(Select all)");
    ListView_InsertItem(list_, &it);
    for (std::size_t r = 0; r < visible_.size(); ++r) {
        auto& item = items_[visible_[r]];
        it.iItem = static_cast<int>(r + 1);
        it.iSubItem = 0;
        it.pszText = item.label.data();
        int idx = ListView_InsertItem(list_, &it);
        std::wstring cnt = std::to_wstring(item.count);
        ListView_SetItemText(list_, idx, 1, cnt.data());
        ListView_SetCheckState(list_, idx, item.checked);
    }
    syncAllCheck();
    SendMessageW(list_, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list_, nullptr, TRUE);
    populating_ = false;
}

void FilterPopup::syncAllCheck() {
    bool all = std::all_of(visible_.begin(), visible_.end(), [&](std::size_t i) { return items_[i].checked; });
    bool was = populating_;
    populating_ = true;
    ListView_SetCheckState(list_, 0, all);
    populating_ = was;
}

void FilterPopup::commit() {
    std::set<std::string> shown, hidden;
    for (auto& i : items_) (i.checked ? shown : hidden).insert(i.value);
    auto cb = std::move(onOk_);
    closing_ = true;
    DestroyWindow(hwnd_);
    if (cb) cb(std::move(shown), std::move(hidden));
}

LRESULT FilterPopup::handle(UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_CREATE:
        createChildren();
        layout();
        return 0;
    case WM_SIZE:
        layout();
        return 0;
    case WM_ACTIVATE:
        // click outside = cancel (like document-click in the HTML viewer)
        if (LOWORD(w) == WA_INACTIVE && !closing_) {
            closing_ = true;
            PostMessageW(hwnd_, WM_CLOSE, 0, 0);
        }
        return 0;
    case WM_CLOSE:
        closing_ = true;
        DestroyWindow(hwnd_);
        return 0;
    case WM_COMMAND:
        if (LOWORD(w) == IDOK) { commit(); return 0; }
        if (LOWORD(w) == IDCANCEL) { closing_ = true; DestroyWindow(hwnd_); return 0; }
        if (LOWORD(w) == kIdSearch && HIWORD(w) == EN_CHANGE) { repopulate(); return 0; }
        break;
    case WM_NOTIFY: {
        auto* hdr = reinterpret_cast<NMHDR*>(l);
        if (hdr->hwndFrom == list_ && hdr->code == LVN_ITEMCHANGED && !populating_) {
            auto* nm = reinterpret_cast<NMLISTVIEW*>(l);
            if (!(nm->uChanged & LVIF_STATE) || ((nm->uNewState ^ nm->uOldState) & LVIS_STATEIMAGEMASK) == 0) break;
            bool checked = ListView_GetCheckState(list_, nm->iItem) != 0;
            if (nm->iItem == 0) {
                populating_ = true;
                for (std::size_t r = 0; r < visible_.size(); ++r) {
                    items_[visible_[r]].checked = checked;
                    ListView_SetCheckState(list_, static_cast<int>(r + 1), checked);
                }
                populating_ = false;
            } else if (static_cast<std::size_t>(nm->iItem - 1) < visible_.size()) {
                items_[visible_[nm->iItem - 1]].checked = checked;
                syncAllCheck();
            }
            return 0;
        }
        if (hdr->hwndFrom == list_ && hdr->code == NM_DBLCLK) {
            // double-click = show only this value
            auto* ia = reinterpret_cast<NMITEMACTIVATE*>(l);
            if (ia->iItem > 0 && static_cast<std::size_t>(ia->iItem - 1) < visible_.size()) {
                for (auto& i : items_) i.checked = false;
                items_[visible_[ia->iItem - 1]].checked = true;
                commit();
            }
            return 0;
        }
        break;
    }
    case WM_ERASEBKGND:
        if (!theme::isDark()) break;   // class brush (window colour)
        {
            RECT rc;
            GetClientRect(hwnd_, &rc);
            theme::fillRect(reinterpret_cast<HDC>(w), rc, theme::pal().card);
        }
        return 1;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        if (HBRUSH b = theme::ctlColor(m, w, l)) return reinterpret_cast<LRESULT>(b);
        break;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(hwnd_, &ps);
        EndPaint(hwnd_, &ps);
        return 0;
    }
    }
    return DefWindowProcW(hwnd_, m, w, l);
}

} // namespace lvw
