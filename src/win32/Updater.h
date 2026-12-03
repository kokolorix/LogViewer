#pragma once
// Bemerkt einen neueren LogViewer-Build, meldet ihn und ersetzt den laufenden auf
// Wunsch -- derselbe Mechanismus wie in ClipWatch.
//
// Versionsmarke
//   Der Post-Build-Schritt eines Release-Builds schreibt LogViewer.version.json
//   neben die EXE (tools/WriteBuildInfo.ps1) und verteilt beide (tools/Deploy.ps1).
//   Die Marke enthaelt Version, Branch, Commit und Dirty-Zustand aus Version.h,
//   Groesse und SHA-256 der EXE und deren Link-Zeit (TimeDateStamp des PE-Headers).
//   LogViewer liest denselben Stempel aus dem eigenen Image: ein groesserer Stempel
//   ist ein neuerer Build, auch bei gleicher Version (zwei Builds eines Commits,
//   ein Dirty-Build nach einem sauberen).
//
// Update-Quelle
//   Pro Rechner einstellbar im Update-Dialog (Systemmenue "Check for updates...",
//   About-Dialog "Updates...") und in der Windows-Anmeldeinformationsverwaltung
//   abgelegt (generische Anmeldeinformation "LogViewer/Update source"):
//   - leer: der Ordner der laufenden LogViewer.exe. Laeuft sie direkt aus dem
//     synchronisierten pCloud-Drive-Ordner, genuegt das;
//   - ein Ordner, z.B. P:\Sachen\SW\Tools\LogViewer oder dessen Unterordner x64;
//   - ein oeffentlicher pCloud-Link (Freigabelink) auf einen solchen Ordner, fuer
//     Rechner ohne pCloud Drive: gelesen ueber die oeffentliche pCloud-API
//     (showpublink, getpublinkdownload), Region US oder EU;
//   - jede andere https-URL einer LogViewer.version.json; die EXE wird daneben erwartet.
//   Ein Ordner wird erst selbst nach der Marke durchsucht, dann sein Unterordner
//   fuer die eigene Plattform (x64, ARM64, Win32), wie die Deploy-Ordner. Ohne
//   Marke geht ein lokaler Ordner trotzdem: Version und Link-Zeit stammen dann aus
//   der LogViewer.exe dort.
//
// Pruefungen
//   Die erste 20 s nach dem Start, danach alle 10 min (Ordner) bzw. stuendlich
//   (Link); der Dialog prueft sofort. Jede Pruefung laeuft in einem eigenen Thread.
//   Ein neuerer Build erscheint als Chip "Update" in der Werkzeugleiste und im
//   Systemmenue.
//
// Aktualisieren und Neustart
//   Ist die Quelle der Ordner der laufenden EXE, ist die Datei dort schon die neue
//   (oder wird es gleich, sobald pCloud synchronisiert): LogViewer startet nur neu.
//   Sonst wird die neue EXE nach LogViewer.exe.new neben die laufende kopiert bzw.
//   heruntergeladen und geprueft (Groesse, SHA-256, Link-Zeit); die laufende Datei
//   wird in LogViewer.exe.old umbenannt (das erlaubt Windows fuer ein laufendes
//   Image) und die neue bekommt ihren Namen.
//
//   Der Neustart startet die EXE mit --updated <pid> <linkTime> und den offenen
//   Logs und schliesst das Fenster. Der neue Prozess wartet auf das Ende des alten
//   (handleStartup), loescht LogViewer.exe.old und, falls sein Image noch nicht
//   der erwartete Build ist (pCloud hat die Datei erst nach dem Ende des alten
//   Prozesses ersetzt), wartet er ueber eine Kopie in %TEMP% auf die Datei und
//   startet sie noch einmal.

#include "Util.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace lvw {

// Was einen Build ausmacht: fuer den laufenden aus Version.h und dem Image, fuer
// die Quelle aus der Marke.
struct BuildInfo {
    std::wstring version;         // "major.minor.patch.count"
    std::wstring branch;          // Branch oder "detached"
    std::wstring commit;          // abgekuerzter Commit-Hash
    bool dirty = false;           // mit nicht eingecheckten Aenderungen gebaut
    std::uint32_t linkTime = 0;   // TimeDateStamp des PE-Headers (s seit 1970, UTC); 0 = unbekannt
    std::wstring file;            // Dateiname der EXE in der Quelle
    std::uint64_t size = 0;       // Groesse der EXE; 0 = unbekannt
    std::string sha256;           // SHA-256 der EXE, klein, hex; leer = unbekannt

    // z.B. "1.0.0.130 (master: 1a2b3c4), built 25.11.2026 01:10" in Ortszeit
    std::wstring describe() const;
};

// Link-Zeit in Ortszeit im Benutzerformat, "unknown" fuer 0
std::wstring formatLinkTime(std::uint32_t linkTime);

namespace updater {

inline constexpr wchar_t kMarkerName[] = L"LogViewer.version.json";

// Verbindung zum Hauptfenster
struct Host {
    HWND window = nullptr;                                    // wird beim Neustart mit WM_CLOSE geschlossen
    std::function<void()> changed;                            // Zustand geaendert (Update-Chip, Systemmenue)
    std::function<std::vector<std::wstring>()> restartArguments; // offene Logs fuer den neuen Prozess
};

// Schliesst ein Update ab; als Erstes in wWinMain aufrufen. Ohne --updated passiert
// nichts. Sonst: auf das Ende des alten Prozesses warten, LogViewer.exe.old loeschen
// und die eigenen Argumente aus args entfernen.
// false: dieser Prozess hat den erwarteten Build an seiner Stelle gestartet und soll enden.
bool handleStartup(std::vector<std::wstring>& args);

void start(Host host);         // Hilfsfenster anlegen, Pruefungen planen
void stop() noexcept;          // keine weiteren Pruefungen; eine laufende endet von selbst

const BuildInfo& running();
bool updateAvailable() noexcept;
const BuildInfo& available();  // der neuere Build, gueltig wenn updateAvailable()
std::wstring storedSource();   // gespeicherte Quelle; leer = Ordner der laufenden EXE

// Update-Dialog: Quelle, Zustand, "Check now", "Update and restart". Holt einen offenen nach vorn.
void showDialog(HWND parent);

// Ein Argument fuer CreateProcess so quoten, dass CommandLineToArgvW es wieder liefert.
std::wstring quoteArgument(const std::wstring& arg);

} // namespace updater
} // namespace lvw
