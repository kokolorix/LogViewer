/**
 * @file AboutDialog.h
 * @brief About dialog as in ClipWatch.
 *
 * Icon, name and version, copyright, commit with copy button (tooltip and
 * click on the hash), a note for a dirty build, the list of shortcuts by
 * group, a button to the update dialog. The commit is there because builds
 * are deployed from many branches; it answers "which code is this?".
 */

#pragma once

#include "Util.h"

namespace lvw {

/**
 * @brief Shows the dialog (modal).
 *
 * @return IDC_ABOUT_UPDATES if the user wants the update dialog, otherwise
 *         IDOK/IDCANCEL. The caller opens the update dialog after the About
 *         dialog has closed, because an update restarts the program and must
 *         not happen with a modal dialog on the stack.
 */
INT_PTR showAboutDialog(HWND parent);

} // namespace lvw
