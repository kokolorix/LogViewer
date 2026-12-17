/**
 * @file DetailPane.h
 * @brief Detail pane on the right (like \#panel in the HTML viewer).
 *
 * Caption with maximise/close, below it scrollable content with collapsible
 * sections Overview, Message, Detail, Callstack, or for EfConnector logs
 * Overview, Arguments, Details (collapsed at first), Results.
 *
 * The content is painted completely by the pane itself, instead of a
 * RichEdit plus list view as first planned: sections, level badge and
 * callstack rows then scroll as one surface, follow the zoom of the table
 * and use the same colours. Double-clicking a callstack frame opens
 * file:line in the editor, right-click offers copying.
 *
 * The texts (overview values, message, detail, callstack frames and the EfConnector sections)
 * are laid out line by line by the pane itself, so parts of them can be
 * selected with the mouse like in an edit control: drag, Shift+click,
 * double-click selects a word, Ctrl+C copies, Ctrl+A selects everything.
 * A selection may span several sections; copying joins them with line breaks.
 *
 * The pane can be undocked into a window of its own (DetailFrame), e.g. to put
 * it on a second screen: the same window is re-parented, so content, scroll
 * position and selection stay. The caption then shows "dock" instead of
 * "float" and "maximise", and dragging it moves the floating window.
 */

#pragma once

#include "Theme.h"
#include "Util.h"
#include "core/Callstack.h"
#include "core/LogModel.h"

#include <array>
#include <compare>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace lvw {

class DetailPane;

/// @brief Scrollable content area (a window of its own, so the scroll bar does not run beside the caption).
class DetailBody : public Window<DetailBody> {
public:
    /// @brief Creates the window as child of @p parent.
    HWND create(HWND parent, DetailPane* pane);
    /// @brief Window procedure; forwards everything to DetailPane::bodyMessage().
    LRESULT handle(UINT m, WPARAM w, LPARAM l);

private:
    friend class DetailPane;
    friend class Window<DetailBody>;
    DetailPane* pane_ = nullptr;
};

/// @brief The detail pane, see the file description.
class DetailPane : public Window<DetailPane> {
public:
    /// Opens file:line in the editor (provided by the main window).
    using OpenLocation = std::function<void(const std::string& file, int line)>;
    /// Callback for the caption buttons.
    using Action = std::function<void()>;

    /**
     * @brief Creates the pane.
     * @param parent     Main window.
     * @param fonts     Fonts of the caption (not zoomed).
     * @param bodyFonts Fonts of the content, already scaled with the zoom.
     * @param open       Opens file:line (double-click on a callstack frame).
     * @param onClose    Close button.
     * @param onMaximize Maximise button and double-click on the caption.
     * @param onFloat    Float / dock button.
     */
    HWND create(HWND parent, const theme::Fonts* fonts, const theme::Fonts* bodyFonts, OpenLocation open,
                Action onClose, Action onMaximize, Action onFloat);
    /**
     * @brief Shows an entry.
     *
     * The texts are prepared once here (EfConnector payloads pretty printed,
     * callstack parsed), so painting and scrolling only draw.
     */
    void show(const lv::LogModel& model, std::uint32_t entry);
    /// @brief Rereads the shown entry (it was replaced: the response of an EfConnector call arrived).
    void refresh(const lv::LogModel& model);
    /// @brief Shows nothing (an empty pane: the details stay open without a selected row).
    void clear();
    /// A label/value row for setSelectionInfo().
    using InfoRow = std::pair<std::wstring, std::wstring>;
    /**
     * @brief Summary of a multiple selection (rows, time span, durations, errors),
     * shown at the end of the overview; empty: a single row, nothing extra.
     */
    void setSelectionInfo(std::vector<InfoRow> rows);
    /// @brief Fonts changed (DPI or zoom): re-layout.
    void applyFonts();
    /// @brief Scroll bar of the body in the current theme; repaints. Call refresh() before for the badge colours.
    void applyTheme();
    /// @brief Scales the content (not the caption); recreate the body fonts before.
    void setZoom(int percent);
    /// @brief Shows the maximise button as active or not.
    void setMaximized(bool m);
    /// @brief In a DetailFrame of its own: caption shows "dock" instead of "float" and "maximise", and moves the frame.
    void setFloating(bool f);
    bool floating() const { return floating_; }
    /// @brief Entry shown, if any.
    std::optional<std::uint32_t> current() const { return entry_; }
    /// @brief The content window (for focus and zoom by mouse wheel).
    HWND body() const { return body_.hwnd(); }
    void scrollBy(int dy) { scrollTo(scrollY_ + dy); }   ///< Touch pan.
    /// @brief All sections as text, for "copy all".
    std::wstring allText() const;
    /// @brief Whether a part of the texts is selected.
    bool hasSelection() const { return anchor_ != caret_; }
    /// @brief Copies the selected text to the clipboard; false if nothing is selected.
    bool copySelection();
    /// @brief Selects all visible texts (Ctrl+A in the pane).
    void selectAll();
    /// @brief Removes the selection (Esc in the pane).
    void clearSelection();
    /// @brief Word wrap per section as bit mask (bit = Section), for saving in the settings.
    unsigned wrapMask() const;
    /// @brief Restores the word wrap saved with wrapMask().
    void setWrapMask(unsigned mask);

    LRESULT handle(UINT m, WPARAM w, LPARAM l);

private:
    friend class DetailBody;

    /// Sections; which exist depends on the format (hasSection()).
    enum Section { Overview, Message, Detail, Callstack, Arguments, EfDetails, Results, SectionCount };
    /// A row of the overview (label/value, optionally as coloured badge).
    struct Field {
        std::wstring label, value;
        bool badge = false;
        theme::Pair colors{};
    };
    /// A laid-out element of the content, for painting and hit testing.
    struct Item {
        enum Kind { Header, Body, StackRow } kind;
        int index;   ///< Section or frame index.
        RECT rc;     ///< Content coordinates (without scroll offset).
    };

    /// Scales to the DPI (caption).
    int s(int v) const { return MulDiv(v, static_cast<int>(dpiOf(hwnd_)), 96); }
    int zs(int v) const { return MulDiv(v, static_cast<int>(dpiOf(hwnd_)) * zoom_, 96 * 100); }   ///< Content: scaled to DPI and zoom.
    bool hasSection(int sec) const;
    std::wstring sectionTitle(int sec) const;
    std::wstring sectionText(int sec) const;
    const std::wstring* textOf(int sec) const;   ///< Pure text sections, otherwise nullptr.
    void relayout();
    void updateScroll();
    void scrollTo(int y);
    void paintTitle(HDC dc);
    void paintBody(HDC dc, const RECT& client);
    const Item* hit(POINT clientPt) const;

    // Selectable text
    /// Text colour of a part of a block (resolved at paint time, so a theme switch needs no rebuild).
    enum class Ink { Text1, Text2, Accent, Link };
    /// A selectable text: an overview value, a text section or a callstack frame, in display order.
    struct TextBlock {
        std::wstring text;   ///< As displayed: tabs expanded to spaces.
        bool visible = false; ///< Laid out (its section is not collapsed).
        std::vector<std::pair<int, Ink>> spans;   ///< Colour runs: (end, ink), ascending; empty = all Text1.
    };
    /// A laid-out line of a block.
    struct TextLine {
        int block;
        int start, len;   ///< Characters of the block's text (without the line break).
        int x, y, width;  ///< Content coordinates; width = available width.
        bool brk;         ///< A hard line break follows (shown as selected when the selection goes past it).
        bool clip = false; ///< Not wrapped: may be wider than width, cut off at the right edge when painted.
    };
    /// A position in the texts: character index in a block.
    struct TextPos {
        int block = 0, pos = 0;
        auto operator<=>(const TextPos&) const = default;
    };
    void buildBlocks();
    /// Lays out block @p b at x/y with the given width; returns the height. Without @p wrap only hard breaks split lines.
    int layoutText(HDC dc, int b, int x, int y, int width, bool wrap);
    /// The "Wrap" toggle in a section header (client coordinates of the header rectangle).
    RECT wrapRect(const RECT& header) const;
    void toggleWrap(int sec);
    void paintLines(HDC dc, int b, int dy, const RECT& client);
    /// Text position nearest to a point in client coordinates (nullopt: no texts).
    std::optional<TextPos> textPosAt(POINT clientPt) const;
    /// Whether the point lies on a text (I-beam cursor).
    bool onText(POINT clientPt) const;
    std::wstring selectedText() const;
    void selectWordAt(TextPos p);
    void autoScroll();

    RECT closeRect() const;
    RECT maxRect() const;    ///< Empty while floating.
    RECT floatRect() const;  ///< Float / dock button.
    int buttonAt(POINT p) const;   ///< 0 = none, 1 = maximise, 2 = close, 3 = float / dock.

    // Body events
    LRESULT bodyMessage(UINT m, WPARAM w, LPARAM l);
    void bodyContextMenu(POINT screenPt);

    const theme::Fonts* fonts_ = nullptr;
    const theme::Fonts* bodyFonts_ = nullptr;
    int zoom_ = 100;
    DetailBody body_;
    OpenLocation open_;
    Action onClose_, onMaximize_, onFloat_;

    std::optional<std::uint32_t> entry_;
    std::wstring title_;
    std::vector<Field> overview_;
    std::size_t overviewBase_ = 0;          ///< Fields of the entry itself; the selection info follows.
    std::vector<InfoRow> selInfo_;
    void appendSelectionInfo();             ///< Appends #selInfo_ to the overview (after the entry's fields).
    std::wstring message_, detail_;
    std::wstring arguments_, efDetails_, results_;   ///< EfConnector: formatted XML/JSON.
    std::vector<lv::StackFrame> frames_;
    /// Kept when the row changes (who closed Callstack wants it closed for the next row too);
    /// EfConnector details collapsed at first, as in the HTML viewer.
    std::array<bool, SectionCount> collapsed_{false, false, false, false, false, true, false};
    /// Word wrap per section, toggled in the section header; kept when the row changes like collapsed_.
    /// Overview and callstack are tables of short rows: not wrapped, long values are cut at the right edge.
    std::array<bool, SectionCount> wrap_{false, true, true, false, true, true, true};

    std::vector<Item> items_;
    int contentHeight_ = 0;
    int scrollY_ = 0;
    int hotItem_ = -1;
    int hotButton_ = 0;      ///< 1 = maximise, 2 = close, 3 = float / dock.
    bool maximized_ = false;
    bool floating_ = false;

    std::vector<TextBlock> blocks_;
    std::vector<int> overviewBlock_;                 ///< Per overview field: block index or -1 (badge).
    std::array<int, SectionCount> sectionBlock_{};   ///< Per section: block index or -1 (Callstack: first frame).
    std::vector<int> overviewRowY_;                  ///< Per overview field: top of its row (content coordinates).
    std::vector<TextLine> lines_;                    ///< Sorted by block, then y.
    int lineH_ = 1;
    TextPos anchor_, caret_;                         ///< Selection; equal = nothing selected.
    bool selecting_ = false;                         ///< Mouse drag in progress.
    POINT lastMouse_{};                              ///< For auto scrolling while dragging.
    HWND focusBefore_ = nullptr;                     ///< Gets the focus back after a click that selected nothing.
};

/**
 * @brief Top-level window that holds the undocked DetailPane.
 *
 * Not owned by the main window: it has a taskbar button of its own and both
 * can be minimised independently (the main window destroys it on exit). Closing it hides the details
 * (like the ✕ of the pane), it is not destroyed; the pane goes back into the
 * main window when docking. Its last position is kept in placement(), also
 * after the window is gone, so the main window can save it on exit.
 */
class DetailFrame : public Window<DetailFrame> {
public:
    /// @brief Creates the frame hidden; @p onClose: close button of the frame (Alt+F4).
    HWND create(std::function<void()> onClose);
    /// @brief The window it holds: fills the client area, gets the focus.
    void setContent(HWND content, HWND focus);
    /**
     * @brief Shows the frame without taking the focus from the table.
     *
     * The first time at @p placement (if given, saved from the last session;
     * maximised again if it was), otherwise as it was.
     */
    void show(const WINDOWPLACEMENT* placement);
    void hide();
    /// @brief Brings it back if minimised.
    void restore();
    bool minimized() const { return hwnd_ && IsIconic(hwnd_); }
    /// @brief Position at the last move or resize while shown, if any.
    const std::optional<WINDOWPLACEMENT>& placement() const { return placement_; }
    LRESULT handle(UINT m, WPARAM w, LPARAM l);

private:
    friend class Window<DetailFrame>;
    std::function<void()> onClose_;
    HWND content_ = nullptr, focus_ = nullptr;
    std::optional<WINDOWPLACEMENT> placement_;
    bool shown_ = false;   ///< Shown at least once (the saved placement is applied only then).
};

} // namespace lvw
