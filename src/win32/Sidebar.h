#pragma once
// Seitenleiste links: Baum der offenen Logs, darunter je Log die aktiven Filter
// (Schnellfilter aus Suchfeld/Spalten-Popups und die Filterregeln, Gruppen AND/OR
// verschachtelt). Checkboxen schalten Filter ein/aus. Am Ende der Abschnitt "Recent"
// mit den zuletzt geoeffneten Logs (offene sind markiert).
//
// Die Klasse kapselt nur den TreeView (Aufbau, Zuordnung Eintrag -> Knoten);
// Benachrichtigungen landen im Hauptfenster, das die Aktionen ausfuehrt.

#include "Theme.h"
#include "Util.h"
#include "core/Document.h"
#include "core/RecentFiles.h"

#include <optional>
#include <set>
#include <unordered_map>
#include <vector>

namespace lvw {

struct SidebarRef {
    enum class Kind { Doc, Quick, Rule, RecentHeader, Recent };
    Kind kind = Kind::Doc;
    unsigned doc = 0;
    lv::QuickPart quick{};          // Kind::Quick
    lv::FilterPath path;            // Kind::Rule
    std::size_t recent = 0;         // Kind::Recent: Index in RecentFiles
    bool enabled = true;            // fuer die Darstellung
    bool group = false;

    bool sameNode(const SidebarRef& o) const {
        return kind == o.kind && doc == o.doc && (kind != Kind::Quick || quick == o.quick) &&
               (kind != Kind::Rule || path == o.path) && (kind != Kind::Recent || recent == o.recent);
    }
};

class Sidebar {
public:
    HWND create(HWND parent, int id, HFONT font);
    HWND hwnd() const { return tree_; }
    void setFont(HFONT font);
    // Verlauf fuer den Abschnitt "Recent"; missing[i]: Datei(en) von Eintrag i nicht gefunden (grau)
    void setRecent(const lv::RecentFiles* recent, std::vector<char> missing);

    // Komplett neu aufbauen (Logs geoeffnet/geschlossen, Filter geaendert).
    // Selektion und zugeklappte Logs bleiben erhalten; prefer wird bevorzugt selektiert.
    void rebuild(const lv::Workspace& ws, const std::optional<SidebarRef>& prefer = std::nullopt);
    // Nur Beschriftung (Zaehler) und Hervorhebung des aktiven Logs aktualisieren.
    void updateDoc(const lv::LogDocument& d, bool active);
    void selectDoc(unsigned id);

    std::optional<SidebarRef> refOf(HTREEITEM item) const;
    std::optional<SidebarRef> selected() const;
    HTREEITEM itemAt(POINT screen) const;
    bool onStateIcon(POINT screen) const;   // Klick auf die Checkbox?
    bool building() const { return building_; }

    // TVN_ITEMEXPANDED: zugeklappte Logs merken (bleiben beim Neuaufbau zu)
    void onExpanded(const NMTREEVIEWW& nm);
    // NM_CUSTOMDRAW: deaktivierte Filter grau, Gruppen in Akzentfarbe
    LRESULT customDraw(NMTVCUSTOMDRAW& cd) const;

private:
    HTREEITEM insert(HTREEITEM parent, const std::wstring& text, SidebarRef ref, int checkState, bool bold);
    void insertRules(HTREEITEM parent, unsigned doc, const std::vector<lv::FilterNode>& nodes, lv::FilterPath& path);
    std::wstring docLabel(const lv::LogDocument& d) const;
    static std::wstring folderOf(const std::filesystem::path& file);

    HWND tree_ = nullptr;
    std::vector<SidebarRef> refs_;                       // lParam -> Knoten
    std::unordered_map<unsigned, HTREEITEM> docItems_;
    std::set<unsigned> collapsed_;
    const lv::RecentFiles* recent_ = nullptr;
    std::vector<char> recentMissing_;
    bool recentCollapsed_ = false;
    std::set<std::string> dupTitles_;   // Titel, die mehrere offene Logs haben
    bool building_ = false;
};

} // namespace lvw
