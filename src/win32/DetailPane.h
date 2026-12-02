#pragma once
// Detailbereich rechts (wie #panel im HTML-Viewer): Titelzeile, Uebersicht +
// Meldung + Detail als Text, Callstack als Liste. Doppelklick auf einen Frame
// oeffnet Datei:Zeile im Editor.

#include "Theme.h"
#include "Util.h"
#include "core/Callstack.h"
#include "core/LogModel.h"

#include <functional>
#include <optional>
#include <vector>

namespace lvw {

class DetailPane : public Window<DetailPane> {
public:
    using OpenLocation = std::function<void(const std::string& file, int line)>;
    using OnClose = std::function<void()>;

    HWND create(HWND parent, const theme::Fonts* fonts, OpenLocation open, OnClose onClose);
    void show(const lv::LogModel& model, std::uint32_t entry);
    void clear();
    void applyFonts();
    std::optional<std::uint32_t> current() const { return entry_; }
    HWND callstackList() const { return stack_; }
    std::wstring callstackText() const;

    LRESULT handle(UINT m, WPARAM w, LPARAM l);

private:
    void layout();
    void paint(HDC dc);
    RECT closeRect() const;
    RECT stackLabelRect() const;

    const theme::Fonts* fonts_ = nullptr;
    HWND text_ = nullptr, stack_ = nullptr;
    std::wstring title_;
    std::optional<std::uint32_t> entry_;
    std::vector<lv::StackFrame> frames_;
    OpenLocation open_;
    OnClose onClose_;
    bool hotClose_ = false;
};

} // namespace lvw
