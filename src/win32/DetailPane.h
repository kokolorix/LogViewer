#pragma once
// Detailbereich rechts (wie #panel im HTML-Viewer): Titelzeile mit Maximieren/Schliessen,
// darunter scrollbarer Inhalt mit klappbaren Abschnitten Overview, Message, Detail, Callstack
// bzw. bei EfConnector-Logs Overview, Arguments, Details (anfangs zugeklappt), Results.
// Der Inhalt wird komplett selbst gezeichnet; Doppelklick auf einen Callstack-Frame oeffnet
// Datei:Zeile im Editor, Rechtsklick bietet Kopieren an.

#include "Theme.h"
#include "Util.h"
#include "core/Callstack.h"
#include "core/LogModel.h"

#include <array>
#include <functional>
#include <optional>
#include <vector>

namespace lvw {

class DetailPane;

// Scrollbarer Inhaltsbereich (eigenes Fenster, damit die Scrollbar nicht neben der Titelzeile liegt)
class DetailBody : public Window<DetailBody> {
public:
    HWND create(HWND parent, DetailPane* pane);
    LRESULT handle(UINT m, WPARAM w, LPARAM l);

private:
    friend class DetailPane;
    friend class Window<DetailBody>;
    DetailPane* pane_ = nullptr;
};

class DetailPane : public Window<DetailPane> {
public:
    using OpenLocation = std::function<void(const std::string& file, int line)>;
    using Action = std::function<void()>;

    // fonts: Titelzeile; bodyFonts: Inhalt, bereits mit dem Zoom skaliert
    HWND create(HWND parent, const theme::Fonts* fonts, const theme::Fonts* bodyFonts, OpenLocation open,
                Action onClose, Action onMaximize);
    void show(const lv::LogModel& model, std::uint32_t entry);
    void refresh(const lv::LogModel& model);   // angezeigten Eintrag neu lesen (wurde ersetzt)
    void clear();
    void applyFonts();
    void setZoom(int percent);   // Inhalt (nicht die Titelzeile) skalieren; Schriften vorher neu erzeugen
    void setMaximized(bool m);
    std::optional<std::uint32_t> current() const { return entry_; }
    HWND body() const { return body_.hwnd(); }
    std::wstring allText() const;

    LRESULT handle(UINT m, WPARAM w, LPARAM l);

private:
    friend class DetailBody;

    enum Section { Overview, Message, Detail, Callstack, Arguments, EfDetails, Results, SectionCount };
    struct Field {
        std::wstring label, value;
        bool badge = false;
        theme::Pair colors{};
    };
    struct Item {
        enum Kind { Header, Body, StackRow } kind;
        int index;   // Section bzw. Frame-Index
        RECT rc;     // Inhaltskoordinaten (ohne Scroll-Offset)
    };

    int s(int v) const { return MulDiv(v, static_cast<int>(dpiOf(hwnd_)), 96); }
    int zs(int v) const { return MulDiv(v, static_cast<int>(dpiOf(hwnd_)) * zoom_, 96 * 100); }   // Inhalt, gezoomt
    bool hasSection(int sec) const;
    std::wstring sectionTitle(int sec) const;
    std::wstring sectionText(int sec) const;
    const std::wstring* textOf(int sec) const;   // reine Textabschnitte, sonst nullptr
    void relayout();
    void updateScroll();
    void scrollTo(int y);
    void paintTitle(HDC dc);
    void paintBody(HDC dc, const RECT& client);
    const Item* hit(POINT clientPt) const;
    RECT closeRect() const;
    RECT maxRect() const;

    // Body-Ereignisse
    LRESULT bodyMessage(UINT m, WPARAM w, LPARAM l);
    void bodyContextMenu(POINT screenPt);

    const theme::Fonts* fonts_ = nullptr;
    const theme::Fonts* bodyFonts_ = nullptr;
    int zoom_ = 100;
    DetailBody body_;
    OpenLocation open_;
    Action onClose_, onMaximize_;

    std::optional<std::uint32_t> entry_;
    std::wstring title_;
    std::vector<Field> overview_;
    std::wstring message_, detail_;
    std::wstring arguments_, efDetails_, results_;   // EfConnector: formatiertes XML/JSON
    std::vector<lv::StackFrame> frames_;
    // bleibt beim Wechsel der Zeile erhalten; EfConnector-Details wie im HTML-Viewer anfangs zu
    std::array<bool, SectionCount> collapsed_{false, false, false, false, false, true, false};

    std::vector<Item> items_;
    int contentHeight_ = 0;
    int scrollY_ = 0;
    int hotItem_ = -1;
    int hotButton_ = 0;      // 1 = maximieren, 2 = schliessen
    bool maximized_ = false;
};

} // namespace lvw
