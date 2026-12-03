#pragma once
// About-Dialog wie in ClipWatch: Icon, Name und Version, Copyright, Commit mit
// Copy-Knopf (Tooltip und Klick auf den Hash), Hinweis bei Dirty-Build, Liste der
// Tastenkuerzel nach Gruppen, Knopf zum Update-Dialog.

#include "Util.h"

namespace lvw {

// Modal. Liefert IDC_ABOUT_UPDATES, wenn der Benutzer den Update-Dialog will
// (der Aufrufer oeffnet ihn, nachdem der About-Dialog zu ist), sonst IDOK/IDCANCEL.
INT_PTR showAboutDialog(HWND parent);

} // namespace lvw
