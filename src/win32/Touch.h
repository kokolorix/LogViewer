/**
 * @file Touch.h
 * @brief Touch gestures for a window: tap, double tap, press and hold, pan with inertia, pinch.
 *
 * Windows turns touch into mouse messages if a window does not handle the
 * pointer messages itself. For the table and the sidebar that is wrong: a
 * finger dragged over the table would extend the selection instead of
 * scrolling, and in the sidebar it would start drag and drop of a filter.
 * TouchGestures therefore takes over the touch pointers (@c PT_TOUCH) of a
 * window, recognises the gestures and reports them through callbacks, which
 * map them onto what the window already does for the mouse:
 *
 * | Gesture                          | Callback     | Usual meaning              |
 * |----------------------------------|--------------|----------------------------|
 * | Tap                              | tap          | click                      |
 * | Second tap in the double-click time | doubleTap | double-click               |
 * | Hold still (~0.6 s), then lift   | press        | right-click / context menu |
 * | Drag                             | pan          | scroll, with inertia       |
 * | Rest ~0.3 s, then drag           | drag...      | extend the selection       |
 * | Two fingers apart / together     | zoom         | Ctrl+mouse wheel           |
 * | Touch near a splitter            | grab...      | drag the splitter          |
 *
 * Pen and mouse are not touched: they still arrive as mouse messages.
 *
 * The recogniser is our own instead of the InteractionContext API, because
 * that API is missing from the MinGW headers and libraries, and what is
 * needed here (one-axis pan, fling, tap/hold) is small.
 */

#pragma once

#include <windows.h>

#include <functional>

namespace lvw {

class TouchGestures {
public:
    /// What the window does with the gestures; every callback is optional. Points are client coordinates unless stated.
    struct Callbacks {
        std::function<void(POINT)> tap;
        std::function<void(POINT)> doubleTap;   ///< Instead of the second tap (the first was reported as tap).
        std::function<void(POINT)> press;       ///< Press and hold, reported on lifting the finger (as in Explorer).
        /// Finger movement in pixels, also while gliding out after a fling. The content follows the finger:
        /// positive @p dy = finger moved down = show what is above.
        std::function<void(int dx, int dy)> pan;
        /// Touch, rest briefly (~0.3 s), then drag: drag instead of pan, e.g. to extend a selection.
        /// Also after a hold. Without dragStart such a movement pans as usual.
        std::function<void(POINT start)> dragStart;
        std::function<void(POINT)> dragMove;
        std::function<void(POINT)> dragEnd;
        std::function<void(int steps)> zoom;    ///< Pinch: +1 per step apart, -1 per step together.
        /// Touch down at @p screen: return true to take this touch (e.g. a splitter next to the window);
        /// it then goes to grabMove / grabEnd instead of the gestures.
        std::function<bool(POINT screen)> grab;
        std::function<void(POINT screen)> grabMove;
        std::function<void()> grabEnd;
    };

    /**
     * @brief Attaches the recogniser to @p h as a window subclass.
     *
     * Lives as long as the window (deleted at @c WM_NCDESTROY). Uses the
     * timer ids 0x70C1 and 0x70C2 on @p h.
     */
    static void attach(HWND h, Callbacks cb);
};

/**
 * @brief Is Windows in its touch mode?
 *
 * Windows 10: tablet mode (setting @c TabletMode under ImmersiveShell).
 * Windows 11 has no tablet mode any more; it switches to its touch layout
 * when a convertible is folded or its keyboard taken off, reported as
 * @c SM_CONVERTIBLESLATEMODE = 0. Desktops report that too, so it only counts
 * with a built-in touch screen. Changes arrive as @c WM_SETTINGCHANGE
 * ("ConvertibleSlateMode", "UserInteractionMode").
 */
bool systemTouchMode();

/// Does this mouse message come from touch or pen (promoted by Windows)? Call while handling the message.
inline bool mouseFromTouch() {
    // MI_WP_SIGNATURE in the extra info of promoted mouse messages
    return (GetMessageExtraInfo() & 0xFFFFFF00) == 0xFF515700;
}

} // namespace lvw
