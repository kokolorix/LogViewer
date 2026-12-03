#pragma once
// Werkzeugleiste oben im Hauptfenster, wie in ClipWatch: ToolbarWindow32 mit Symbolen aus
// der System-Symbolschrift (Segoe Fluent Icons bzw. Segoe MDL2 Assets), Beschriftung
// neben dem Symbol (abschaltbar per Rechtsklick), Ein/Aus-Knoepfe fuer Einstellungen.
// Die Knoepfe schicken WM_COMMAND mit den IDs aus Shortcuts.h an das Hauptfenster.

#include "Util.h"

namespace lvw {

class Toolbar {
public:
    Toolbar() = default;
    ~Toolbar();
    Toolbar(const Toolbar&) = delete;
    Toolbar& operator=(const Toolbar&) = delete;

    bool create(HWND parent, int id, HFONT font, bool labels);
    HWND hwnd() const { return hwnd_; }
    int height() const;                         // nach layout()
    void layout(int width);                     // oben ueber die ganze Breite
    void onDpiChanged(HFONT font);

    void setChecked(WORD cmd, bool on);
    void setEnabled(WORD cmd, bool on);
    bool labels() const { return labels_; }
    void setLabels(bool on);
    RECT buttonRect(WORD cmd) const;            // Bildschirmkoordinaten

    // Hintergrund, Tooltips; true = behandelt (result gesetzt)
    bool onNotify(NMHDR* hdr, LRESULT& result);

private:
    void createImages();
    void applyLabels();

    HWND hwnd_ = nullptr;
    HIMAGELIST images_ = nullptr, disabled_ = nullptr;
    bool labels_ = true;
    bool glyphs_ = false;   // Symbolschrift vorhanden
};

} // namespace lvw
