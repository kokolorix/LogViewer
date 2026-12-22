/**
 * @file Toolbar.h
 * @brief Toolbar at the top of the main window, as in ClipWatch.
 *
 * A native @c ToolbarWindow32 with icons from the system symbol font
 * (Segoe Fluent Icons or Segoe MDL2 Assets): no bitmaps to maintain, sharp
 * at every DPI, and the same look as Windows itself. Labels next to the
 * icons (switchable by right-click), on/off buttons for settings.
 *
 * The buttons send WM_COMMAND with the ids from Shortcuts.h to the main
 * window, so a button and its shortcut run the same code. "Open" and "Close"
 * can stand for another command of their dropdown menu, see setAction().
 */

#pragma once

#include "Util.h"

namespace lvw {

/// @brief The toolbar, see the file description.
class Toolbar {
public:
    Toolbar() = default;
    /// @brief Destroys the image lists (the window goes with its parent).
    ~Toolbar();
    Toolbar(const Toolbar&) = delete;
    Toolbar& operator=(const Toolbar&) = delete;

    /// @brief Creates the toolbar with its buttons.
    bool create(HWND parent, int id, HFONT font, bool labels);
    HWND hwnd() const { return hwnd_; }                   ///< The toolbar window.
    int height() const;                         ///< After layout().
    void layout(int width);                     ///< At the top over the full width.
    /// @brief Recreates the icons for the new DPI.
    void onDpiChanged(HFONT font);
    void applyTheme();                          ///< Glyphs and tooltips in the current theme.

    void setChecked(WORD cmd, bool on);                   ///< Shows an on/off button as pressed.
    void setEnabled(WORD cmd, bool on);                   ///< Enables or greys a button.
    /// @brief Command that button @p button runs: its own or the one set with setAction().
    WORD action(WORD button) const;
    /**
     * @brief Lets "Open" or "Close" stand for another command of its menu.
     *
     * Icon, label and tooltip show the command; the button keeps its id. Adds
     * the buttons anew, so never call it while the toolbar is sending a message.
     */
    void setAction(WORD button, WORD cmd);
    bool labels() const { return labels_; }               ///< Labels shown?
    void setLabels(bool on);                              ///< Shows or hides the labels.
    void setTouch(bool on);                               ///< Touch mode: bigger icons and buttons.
    RECT buttonRect(WORD cmd) const;            ///< Screen coordinates (to place a dropdown menu).

    /// @brief Background, tooltips; @c true = handled (@p result set).
    bool onNotify(NMHDR* hdr, LRESULT& result);

private:
    void createImages();
    /// Background of a button in custom draw state @p state (CDIS_*).
    static COLORREF buttonBackground(UINT state);
    /// Dark theme: paints the dropdown arrow light over the one of the visual style.
    void paintDropArrow(const NMTBCUSTOMDRAW& cd) const;
    void addButtons();   ///< (Re)creates the buttons for the current labels setting.

    HWND hwnd_ = nullptr;
    HIMAGELIST images_ = nullptr, disabled_ = nullptr;
    WORD openAction_ = 0, closeAction_ = 0;   ///< See setAction(); 0 = the button's own command.
    bool labels_ = true;
    bool touch_ = false;          ///< Touch mode, see setTouch().
    LPARAM defaultPadding_ = 0;   ///< TB_GETPADDING of the fresh toolbar, restored when touch mode ends.
    bool glyphs_ = false;   ///< Symbol font present; without it the buttons show text only.
};

} // namespace lvw
