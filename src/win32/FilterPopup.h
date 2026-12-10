/**
 * @file FilterPopup.h
 * @brief Excel-like value filter popup for a column (like _cfOpen in the HTML viewer).
 *
 * Search field, "(All)", checkbox list with frequency, OK/Cancel. It closes
 * on focus loss (= cancel), as a dropdown does, and destroys itself; the
 * caller holds no pointer that could dangle and learns the result through
 * the callbacks.
 */

#pragma once

#include "Util.h"
#include "core/LogView.h"

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace lvw {

/// @brief The value filter popup, see the file description.
class FilterPopup : public Window<FilterPopup> {
public:
    /// Called with the unchecked values (the new exclusion list of the column).
    /// OK: the ticked and the unticked values (the caller picks the shorter form, see lv::FilterState::included).
    using OnOk = std::function<void(std::set<std::string> shown, std::set<std::string> hidden)>;
    /// Called when the popup is gone, after OK or cancel.
    using OnClosed = std::function<void()>;

    /**
     * @brief Shows the popup.
     * @param owner    Main window; the popup is owned by it.
     * @param anchor   Screen rectangle of the header button; the popup opens below it.
     * @param title    Column title shown in the popup.
     * @param values   Values of the column with frequency and current exclusion.
     * @param font     UI font.
     * @param onOk     Called with the new exclusion list on OK.
     * @param onClosed Called when the popup is gone.
     * @return The popup window.
     */
    static HWND show(HWND owner, const RECT& anchor, std::wstring title,
                     std::vector<lv::LogView::ValueCount> values, HFONT font, OnOk onOk, OnClosed onClosed);

    LRESULT handle(UINT m, WPARAM w, LPARAM l);
    /// Touch mode: big check boxes in popups opened from now on.
    static void setTouch(bool on) { touch_ = on; }

private:
    friend class Window<FilterPopup>;
    struct Item {
        std::string value;
        std::wstring label;
        std::size_t count;
        bool checked;
    };

    FilterPopup() = default;
    static inline bool touch_ = false;
    void onFinalDestroy() override;
    void createChildren();
    void layout();
    void repopulate();
    void syncAllCheck();
    void commit();

    std::wstring title_;
    std::vector<Item> items_;
    std::vector<std::size_t> visible_;   ///< List row i+1 -> items_[visible_[i]] (row 0 is "(All)").
    HFONT font_ = nullptr;
    HWND search_ = nullptr, list_ = nullptr, ok_ = nullptr, cancel_ = nullptr;
    bool populating_ = false;
    bool closing_ = false;
    OnOk onOk_;
    OnClosed onClosed_;
};

} // namespace lvw
