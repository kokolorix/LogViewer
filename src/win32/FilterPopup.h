#pragma once
// Excel-artiges Wertefilter-Popup fuer eine Spalte (wie _cfOpen im HTML-Viewer):
// Suchfeld, "(Alles)", Checkbox-Liste mit Haeufigkeit, OK/Abbrechen.
// Schliesst sich bei Fokusverlust (= Abbrechen). Zerstoert sich selbst.

#include "Util.h"
#include "core/LogView.h"

#include <functional>
#include <set>
#include <string>
#include <vector>

namespace lvw {

class FilterPopup : public Window<FilterPopup> {
public:
    using OnOk = std::function<void(std::set<std::string> excluded)>;
    using OnClosed = std::function<void()>;

    // anchor: Bildschirmrechteck des Header-Buttons. Gibt das Popup-Fenster zurueck.
    static HWND show(HWND owner, const RECT& anchor, std::wstring title,
                     std::vector<lv::LogView::ValueCount> values, HFONT font, OnOk onOk, OnClosed onClosed);

    LRESULT handle(UINT m, WPARAM w, LPARAM l);

private:
    friend class Window<FilterPopup>;
    struct Item {
        std::string value;
        std::wstring label;
        std::size_t count;
        bool checked;
    };

    FilterPopup() = default;
    void onFinalDestroy() override;
    void createChildren();
    void layout();
    void repopulate();
    void syncAllCheck();
    void commit();

    std::wstring title_;
    std::vector<Item> items_;
    std::vector<std::size_t> visible_;   // Listenzeile i+1 -> items_[visible_[i]]
    HFONT font_ = nullptr;
    HWND search_ = nullptr, list_ = nullptr, ok_ = nullptr, cancel_ = nullptr;
    bool populating_ = false;
    bool closing_ = false;
    OnOk onOk_;
    OnClosed onClosed_;
};

} // namespace lvw
