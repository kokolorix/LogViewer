/**
 * @file SettingsPage.h
 * @brief The settings of LogViewer on one page, in the style of the Windows 11
 *        settings, as in ClipWatch: cards with switches, choices that unfold,
 *        and actions.
 *
 * Opened with the Settings button of the toolbar, Ctrl+, or the system menu.
 * The page covers the client area of the main window, with a back button at
 * the top left; Esc, Backspace, Alt+Left and the back button of the mouse
 * close it too. It scrolls with the wheel, the keys and the finger.
 *
 * Unlike ClipWatch, LogViewer has no menu bar the page could mirror. The page
 * therefore holds no state of its own and asks its Host instead: model()
 * describes the cards as they are now (checked, chosen, current value), and
 * activate() carries out a click. The main window keeps doing what it did for
 * its other menus (toolbar menu, system menu, zoom menu) and saves the
 * settings as before, so all ways to a setting agree.
 */

#pragma once

#include "Util.h"

#include <functional>
#include <string>
#include <vector>

namespace lvw::settings {

/// @brief What a card does.
enum class Kind {
    Toggle,   ///< On or off: a switch.
    Choice,   ///< One of several: unfolds to radio buttons, shows the chosen one when folded.
    Action,   ///< Opens a dialog or does something: a chevron.
};

/// @brief A card as the host describes it.
struct Card {
    int id = 0;                         ///< The host's id, passed back to Host::activate().
    Kind kind = Kind::Action;
    wchar_t glyph = 0;                  ///< Segoe Fluent Icons code point; 0: no icon.
    std::wstring title;
    std::wstring description;           ///< Empty: one line.
    std::vector<std::wstring> options;  ///< Kind::Choice.
    int value = 0;                      ///< Toggle: 0/1; Choice: the chosen option (-1: none).
    std::wstring valueText;             ///< Action: shown at the right (e.g. the current editor); optional.
    bool enabled = true;
};

/// @brief A group heading with its cards.
struct Group {
    std::wstring title;
    std::vector<Card> cards;
};

/// @brief What the page needs from the window.
struct Host {
    std::function<std::vector<Group>()> model;              ///< The cards as they are now.
    /// A click: Toggle and Action with @p option = -1, Choice with the option.
    std::function<void(int id, int option)> activate;
    std::function<void()> closed;                           ///< The page was closed (window destroyed).
};

/**
 * @brief Shows the settings page over @p owner, creating it if needed.
 * @param page The page shown before, or @c nullptr; reused if it still exists.
 * @return The page, or @c nullptr if it could not be created.
 */
HWND show(HWND owner, HWND page, Host host);
/// @brief Follows the owner's client area after it moved or changed size; nothing for @c nullptr.
void place(HWND page);
/// @brief Reads the model again and repaints (after a change from elsewhere, a theme switch).
void refresh(HWND page);
/// @brief Closes the page; nothing for @c nullptr.
void close(HWND page);

} // namespace lvw::settings
