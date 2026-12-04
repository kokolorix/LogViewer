/**
 * @file DragDrop.h
 * @brief Thin OLE drag and drop helpers: a drop target forwarding to callbacks, and starting a drag.
 *
 * OLE drag and drop rather than a hand-made SetCapture loop, because it is
 * what Windows users know: the system cursors for move/copy/none, Ctrl to
 * copy, Esc to cancel, drag images from Explorer, and drops from and to other
 * programs (files from Explorer onto a log, a filter as text into an editor
 * or into a second LogViewer) come for free.
 *
 * Requires OleInitialize() on the UI thread (see main.cpp).
 */

#pragma once

#include "Util.h"

#include <ole2.h>
#include <shlobj.h>

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace lvw::dnd {

/**
 * @brief Callbacks of a DropTarget.
 *
 * @c over is called on enter and on every move and returns the effect to show
 * (DROPEFFECT_NONE if the spot does not accept the data); @c drop does the same
 * for the final spot and returns the effect that was carried out.
 * @c leave is called when the drag leaves the window or ends.
 */
struct DropCallbacks {
    std::function<void(IDataObject* data)> enter;                                  ///< Drag entered the window.
    std::function<DWORD(POINT screen, DWORD keys, DWORD allowed)> over;            ///< Feedback for a spot.
    std::function<void()> leave;                                                   ///< Left, cancelled or dropped.
    std::function<DWORD(POINT screen, DWORD keys, DWORD allowed)> drop;            ///< The drop itself.
};

/**
 * @brief Registers @p hwnd as OLE drop target with the given callbacks.
 *
 * The registration lives until revoke() (call it before the window is
 * destroyed). Also forwards to the shell's IDropTargetHelper, so that drag
 * images from Explorer stay visible over the window.
 * @return @c false if RegisterDragDrop failed (e.g. OLE not initialised).
 */
bool registerTarget(HWND hwnd, DropCallbacks callbacks);
/// @brief Revokes the registration of registerTarget().
void revokeTarget(HWND hwnd);

/**
 * @brief Runs a drag from @p source (modal until the drop or Esc).
 *
 * The data object carries @p text as CF_UNICODETEXT, so the item can be
 * dropped into other programs as text. The drag image is taken from the
 * window (TreeView/ListView answer DI_GETDRAGIMAGE).
 * @return The effect the target carried out, DROPEFFECT_NONE if cancelled.
 */
DWORD doDrag(HWND source, const std::wstring& text, DWORD allowed);

/// @brief Files of a CF_HDROP in @p data (e.g. dragged from Explorer); empty if there are none.
std::vector<std::filesystem::path> filesOf(IDataObject* data);
/// @brief CF_UNICODETEXT of @p data, if it has some.
std::optional<std::wstring> textOf(IDataObject* data);

/**
 * @brief The effect by Windows convention: Ctrl copies, Shift moves, otherwise move if allowed.
 *
 * @p preferCopy for sources whose default is a copy (e.g. from another program).
 */
DWORD chooseEffect(DWORD keys, DWORD allowed, bool preferCopy = false);

} // namespace lvw::dnd
