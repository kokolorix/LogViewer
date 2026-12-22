# LogViewer

Nativer Viewer für Tab-separierte Debug-Logs (Spalten `Zeit Prozess Thread LogLevel Duration(ms) Message Function LogSource Detail Callstack`)
für EfConnector-Logs (XML, SOAP- und REST-Variante), für BrServer-Logs (`BrServerLog_*.log`) und für den SQL-Trace
der SQLite-Datenbankschicht (`SQLite-<pid>.log`) sowie für zeilenbasierte Text-Logs der Form
`[YYYY-MM-DD HH:MM:SS] [LEVEL] Meldung` (z. B. `Update-REST-Server.log`).

## BrServer-Logs

Erkannt am Header (`Datum Zeit ProzessId ThreadId LogLevel Kategorie IpAdresse ClientPort Protokoll AppName Meldung Callstack`).
Datum und Zeit werden zu einer Zeitspalte zusammengefasst (Sortierung über Mitternacht stimmt), **Category** ist filterbar,
**Client** zeigt `IP:Port Protokoll`, **App** den AppName. Der Callstack steht in der Datei ohne Tab direkt nach der
Meldung, die Frames durch nacktes CR getrennt; er erscheint trotzdem im Callstack-Bereich der Details.

## SQLite-Trace

Erkannt am Header (genau `Timestamp Thread Level Duration Message Callstack`). Der Präfix der Meldung
(`Command(Dbx.SQL)`, `DbNameVonTabelle`, `OpenDatabase`) wird zur filterbaren Spalte **Operation**, die Meldung zeigt nur
noch das Statement. **Process** kommt aus dem Dateinamen (`SQLite-42260.log` → `42260`), damit mehrere Prozesse
zusammengeführt unterscheidbar bleiben. Die CR CR LF, die der Writer in mehrzeiligen Statements schreibt, gelten als ein
Zeilenumbruch.

## Text-Logs `[Zeit] [LEVEL] Meldung`

Erkannt an der ersten Zeile: beginnt sie mit einem Zeitstempel in eckigen Klammern, ist es ein Text-Log (Endung egal).
Spalten **Line**, **Time**, **Level**, **Message**; aufgefüllte Level (`INFO `, `WARN `) werden getrimmt und sind wie
gewohnt filterbar. Das Level in Klammern ist optional. Zeilen ohne Zeitstempel (Stacktraces, mehrzeilige Texte) gehören
zur Meldung davor und erscheinen im Detailbereich mit Zeilenumbruch; beim Tailing wird der Eintrag ergänzt.

## EfConnector-Logs

Das Format wird am Dateiinhalt erkannt (beginnt die Datei mit `<`, ist es ein EfConnector-Log), die Endung ist egal.
Abfrage und Antwort desselben Threads werden zu einer Zeile zusammengefasst; **Line** ist die Zeile der Abfrage.

| Variante | Spalten | Detailbereich |
|---|---|---|
| SOAP | Line, Time, Thread, Duration (s), Operation, Arguments (Blattwerte des Request-Body) | Arguments (Envelope eingerückt), Details (URL, Zeiten), Results (Antwort eingerückt) |
| REST | Line, Time, Thread, Duration (s), HTTP status, Method, Resource, Query args | Arguments (`GET pfad?query` + Body), Details (URL, Header), Results (JSON eingerückt) |

HTTP-Status ≥ 400 und SOAP-Faults zählen als ERROR, eine Abfrage ohne Antwort als WARNING („No response“).
Beim Tailing erscheint ein laufender Aufruf sofort als „No response“ und wird ersetzt, sobald die Antwort im Log steht.
Die Suche durchsucht auch Request- und Response-Inhalte; Status und Methode haben einen Wertefilter im Spaltenkopf.

Architektur und Designentscheidungen: [mainpage.md](mainpage.md) (Startseite der Doxygen-Doku), ursprünglicher Plan: [docs/ARCHITEKTUR.md](docs/ARCHITEKTUR.md)

## Bauen

**Visual Studio 2022:** `LogViewer.slnx` öffnen, Plattform x64 oder ARM64 (Windows on ARM), Debug/Release. Projekte: `LogViewer` (Win32-UI, Startprojekt), `lvcore` (Kern, statische Lib), `lvdump` (CLI), `core_tests` (Tests; Testdaten werden nach `bin\<Plattform>\<Config>\data` kopiert). Ausgabe nach `bin\<Plattform>\<Config>\`.
Für ARM64 braucht Visual Studio die Komponente „MSVC Build Tools für ARM64/ARM64EC“ (auf einem x64-Rechner wird nur gebaut, `core_tests` läuft dort nicht).

**CMake:**

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release      # Kern-Tests
```

Windows (MSVC): `cmake -S . -B build -G "Visual Studio 17 2022"` → Ziel `LogViewer` (Win32-UI), `lvdump`, `core_tests`.

Cross-Build von Linux (MinGW-w64, statisch gelinkte Einzel-EXE):
`cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake -DCMAKE_BUILD_TYPE=Release`

ARM64 (Windows on ARM) mit [llvm-mingw](https://github.com/mstorsjo/llvm-mingw), von Linux oder Windows aus
(GCC hat kein brauchbares `aarch64-w64-mingw32`):
`cmake -S . -B build-arm64 -DCMAKE_TOOLCHAIN_FILE=cmake/llvm-mingw-arm64.cmake -DLLVM_MINGW_ROOT=<llvm-mingw> -DCMAKE_BUILD_TYPE=Release`

MSVC für ARM64: `cmake -S . -B build-arm64 -G "Visual Studio 17 2022" -A ARM64`

## Dokumentation

Wie in ClipWatch: Das Projekt **Docs** in `LogViewer.slnx` erzeugt die Doxygen-Dokumentation nach `bin\docs\index.html`
(Rechtsklick → Erstellen; beim Solution-Build wird es nicht mitgebaut). Konfiguration: `LogViewer.dox`, Startseite: `mainpage.md`.
Version, Branch und Commit für die Kopfzeile schreibt `tools/GenerateVersion.ps1` nach `obj\generated\Version.doxyfile`.
Doxygen muss im `PATH` liegen, für die Diagramme auch Graphviz. CMake: `cmake --build build --target docs`.

## Version und Deploy

Wie in ClipWatch: Die Basisversion steht in `Version.txt` (`major.minor.patch`), der Rest kommt aus git.
Vor jedem Build schreibt `tools/GenerateVersion.ps1` (VS) bzw. `cmake/GenerateVersion.cmake` (CMake) die Datei
`Version.h` nach `obj\generated\` bzw. `<build>/generated/` (nicht eingecheckt): Version
`major.minor.patch.<Anzahl Commits>`, Branch, Commit-Hash und ob der Arbeitsbaum Änderungen hatte (`dirty`).
Daraus entstehen die VERSIONINFO der EXE (Datei-Eigenschaften) und der About-Dialog (Systemmenü oder F1).

Ein **Release**-Build in Visual Studio deployt danach automatisch:

1. `tools/WriteBuildInfo.ps1` schreibt `LogViewer.version.json` neben die EXE (Version, Branch, Commit, Link-Zeit, Größe, SHA-256).
2. `tools/Deploy.ps1` beendet einen LogViewer, der aus dem Deploy-Ordner läuft, kopiert `LogViewer.exe` und danach die JSON-Datei
   nach `P:\Sachen\SW\Tools\LogViewer\<Plattform>` (`x64` bzw. `ARM64`, pCloud Drive). Fehlt der Ordner, wird nichts deployt und der Build läuft trotzdem durch.

Der Zielordner lässt sich mit der MSBuild-Eigenschaft `LvDeployDir` überschreiben, z. B. `msbuild /p:LvDeployDir=D:\Deploy`.

## Updates

Wie in WinAlign holt sich LogViewer neue Versionen aus den **GitHub-Releases** (`src/win32/Updater.h`); Ordner und
pCloud-Link wie in ClipWatch gehen weiterhin.

- **Quelle** (Systemmenü „Check for updates…", „Updates…" im About-Dialog oder Einstellungen → *About*, pro Rechner im
  Windows Credential Manager unter `LogViewer/Update source`):
  - leer oder `github` = das neueste Release von `kokolorix/LogViewer` (weder Entwurf noch Vorabversion). Neuer ist es,
    wenn die Version im Tag (`Version1.0.0.240`) größer ist als die laufende, Feld für Feld;
  - ein Ordner (z. B. `P:\Sachen\SW\Tools\LogViewer`, der Unterordner der eigenen Plattform, `x64` bzw. `ARM64`, wird
    selbst gefunden), ein pCloud-Freigabelink auf diesen Ordner oder eine https-URL einer `LogViewer.version.json`.
    Hier entscheidet die Link-Zeit: ein größerer Wert ist ein neuerer Build.
- **Prüfung** 20 s nach dem Start, dann alle sechs Stunden (GitHub erlaubt 60 Anfragen pro Stunde ohne Anmeldung), alle
  10 min (Ordner) bzw. stündlich (Link). Abschaltbar mit „Check automatically" im Update-Dialog oder in den Einstellungen
  (*About → Check for updates automatically*, Registry `HKCU\Software\LogViewer\CheckForUpdates`); „Check now" geht immer.
  Ein neuerer Build erscheint als grüner Chip „⬆ Update" in der Werkzeugleiste und im Systemmenü.
- **Update and restart** (GitHub) lädt das ZIP der eigenen Plattform, prüft es gegen den SHA-256, den GitHub
  veröffentlicht, liest es mit einem eigenen kleinen ZIP-Leser (`src/core/Unzip.h`, Inflate + CRC-32), prüft die EXE gegen
  ihren Marker (Größe, SHA-256, Link-Zeit) und den Prozessor und tauscht `LogViewer.exe`, `LogViewer.pdb` und
  `LogViewer.version.json` über `.new`/`.old` aus. Ist der Ordner nicht beschreibbar, sagt das Update das;
  **Release page** öffnet das Release im Browser zum Herunterladen von Hand.
- **Update and restart** (Ordner, Link) holt die neue EXE, prüft Größe, SHA-256 und Link-Zeit und tauscht sie gegen die
  laufende.
- Danach startet LogViewer neu (`*.old` wird beim nächsten Start gelöscht). Die offenen Logs werden wieder geöffnet
  (zusammengeführte als `--log "a.log|b.log"`), das aktive bleibt aktiv.
- **Quelle = eigener Ordner auf pCloud Drive:** pCloud ersetzt die EXE erst, wenn kein Prozess sie mehr geladen oder
  geöffnet hat. Eine Kopie in `%TEMP%` wartet deshalb auf das Ende des alten Prozesses und beobachtet die Datei nur über
  das Verzeichnislisting (Größe, Änderungszeit), ohne sie zu öffnen; erst nach einer Änderung liest sie einmal die Link-Zeit.
  Dauert es länger als ein paar Sekunden, zeigt ein Dialog die Wartezeit, mit „Start the current file now“ und „Cancel“.

## GitHub-Release veröffentlichen

Wie in WinAlign: Das Hilfsprojekt **Release** in `LogViewer.slnx` (`release/Release.vcxproj`, nur auf Anforderung:
Rechtsklick → Erstellen) baut `LogViewer` in Release für x64 und ARM64 und ruft dann `tools/PublishRelease.ps1` auf. Das Skript

1. liest Version, Commit und dirty-Status aus `obj\generated\Version.h`,
2. bricht ab bei Änderungen im Arbeitsbaum, bei einem Commit, der noch auf keinem Remote-Branch liegt, und bei einem Tag,
   den es schon gibt,
3. packt jede Plattform in `LogViewer.Version.<v>.<Plattform>.zip` (Ordner `x64\` bzw. `ARM64\` mit `LogViewer.exe`,
   `LogViewer.pdb` und `LogViewer.version.json`) nach `bin\release\`,
4. legt mit der GitHub CLI (`gh`, angemeldet mit `gh auth login`) den Tag `Version<v>` und das Release „Version <v>" an,
   mit `release/ReleaseNotes.md` als Text (`{version}` wird ersetzt) und den ZIPs als Assets.

Vorher `release/ReleaseNotes.md` schreiben, committen und pushen. `msbuild release\Release.vcxproj -p:ReleaseDraft=true`
legt einen Entwurf an, den der Updater erst nach dem Veröffentlichen auf GitHub sieht.

## LogViewer.exe

```
LogViewer.exe [-n|--new] [-e utf-8|1252|utf-16le] [-m|--merge] [datei1.log datei2.log ...] [--log "a.log|b.log" ...]
```

Jede Datei öffnet als eigenes Log in der Seitenleiste, ein Ordner steht für alle seine Logs; mit `-m` werden alle Dateien zu einem Log zusammengeführt (nach Zeit sortiert),
`--log` führt die durch `|` getrennten Dateien zu einem Log zusammen.

Läuft LogViewer schon, öffnen sich die Dateien im zuletzt benutzten Fenster, das in den Vordergrund kommt; der neue Prozess
endet sofort. Das gilt auch für mehrere Dateien, die der Explorer gleichzeitig öffnet. `-n`/`--new` öffnet stattdessen ein
eigenes Fenster, ohne Dateien startet ohnehin ein neues. `-e` gilt dabei nur für die übergebenen Dateien.

| Taste / Aktion | Wirkung |
|---|---|
| Find (Werkzeugleiste), Strg+F | Suchleiste öffnen; ein erneuter Klick auf **Find** klappt sie wieder zu (ebenso Esc oder ×). Die Suche **filtert nicht**: sie markiert die Treffer in den Zellen und springt von Zeile zu Zeile (Enter/F3 vor, Umschalt+Enter/Umschalt+F3 zurück, ▲ ▼), Zähler „3 of 12“. Schalter wie in ClipWatch: **Aa** Groß/Klein (Alt+C), **W** ganzes Wort (Alt+W), **.\*** Regex (Alt+R, Strg+R), **≡** nur Zeilen mit Treffern zeigen (Alt+L, endet mit dem Schließen der Suchleiste). Im Touch-Modus ist die Leiste größer |
| 💾 in der Suchleiste, Strg+S | Die aktuelle Suche (mit Aa, W, .\*) als dauerhaften Filter an das Log hängen; sie erscheint als Regel im Baum der Seitenleiste und lässt sich dort wie jede Regel abschalten, negieren, kombinieren und löschen. Rechtsklick auf eine Textregel → **Edit in search bar** lädt sie in die Suchleiste („Editing filter“); 💾 schreibt die Änderung dann in diese Regel zurück (NOT und an/aus bleiben), **⧉** (Klon) speichert sie stattdessen als neue Regel. Schliessen der Suchleiste beendet das Bearbeiten. Eine eigene Filterleiste gibt es nicht mehr: **Live/Pause** und der Zähler „angezeigt / gesamt“ stehen im blauen Kopf |
| Klick auf Zeile, Enter, Strg+D | Detailbereich (Esc oder ✕ schließt) |
| F1 / Systemmenü „About LogViewer" | Version, Build-Zeit, Commit (Copy-Knopf, Tooltip mit vollem Hash und Branch), alle Tastenkürzel nach Gruppen, „Updates…" |
| ↑ / ↓ | navigieren, Detail folgt |
| Ziehen, Umschalt+Klick, Strg+Klick | mehrere Zeilen selektieren: Bereich ziehen, Block ab dem Anker, einzelne Zeilen dazu/weg (Strg+Umschalt+Klick: Block dazu); Umschalt+↑/↓/Bild/Pos1/Ende erweitert, Strg+Leertaste schaltet um, Strg+A alles |
| Strg+C / Strg+Umschalt+C | Selektion tab-getrennt kopieren (Spalten in Anzeigereihenfolge, Felder mit Tab/Zeilenumbruch/`"` in Anführungszeichen), mit bzw. ohne Kopfzeile je nach Einstellung / umgekehrt |
| Statuszeile | Zeile der Schreibmarke, Anzahl selektierter Zeilen/Zellen und Blöcke, Zeitspanne, Summe/Maximum der Dauer, Fehler/Warnungen; Kopfzeile mitkopieren und Zellenselektion sind Ein/Aus-Knöpfe der Werkzeugleiste |
| Werkzeugleiste (wie in ClipWatch) | Open (Pfeil: zuletzt geöffnete Logs), Reload, Close · Sidebar, Details, Pause, **Clear**, **Show all** · **Find** (Suchleiste auf/zu), Reset filters · Copy, **With header** (Strg+Umschalt+H), Select all, **Cells** (Strg+Umschalt+X) · Settings, About; eingeschaltete Optionen erscheinen gedrückt. Rechtsklick: Beschriftungen ein/aus. Die Einstellungen stehen auch im Kontextmenü der Tabelle und werden in `HKCU\Software\LogViewer` gespeichert |
| **Open** und **Close** (Werkzeugleiste) | führen aus, was zuletzt im Menü am Pfeil daneben gewählt wurde; Symbol, Beschriftung und Tooltip zeigen es an, im Menü steht es fett. Open: Dateien öffnen, alle Logs eines Ordners, Log im Editor, Log im Ordner zeigen (ohne offenes Log öffnen die beiden letzten den Datei-Dialog). Close: dieses Log oder alle. Einträge aus dem Verlauf, dessen Pflege und „Editor for logs…“ ändern den Standard nicht. Tastenkürzel und Kontextmenüs bleiben unverändert. Gespeichert in `HKCU\Software\LogViewer` (`OpenAction`, `CloseAction`) |
| Doppelklick auf Zeile / Callstack-Frame | Quelle im Editor für Quelldateien öffnen (Einstellungen; ohne Einstellung `LOGVIEWER_EDITOR`, sonst VS Code) |
| Strg+E, Open-Pfeil „Open log in editor“, Rechtsklick | Logdatei im Editor für Logs öffnen (eigene Einstellung; ohne Einstellung das verknüpfte Programm), an der Zeile der Schreibmarke (bei zusammengeführten Logs die Datei dieser Zeile) |
| Strg+Umschalt+E, „Show log in folder“ | Ordner der Logdatei im Explorer öffnen, die Datei(en) markiert; Rechtsklick auf eine Datei der Seitenleiste nur diese |
| Strg+, / ⚙ Settings / Systemmenü | Einstellungsseite wie in ClipWatch: Theme, Touch-Modus, Beschriftungen, Zoom, Seitenleiste, Kopieren, **Editor für Logs** und **Editor für Quelldateien** (je eine Befehlsvorlage mit `{file}`, `{folder}`, `{name}`, `{line}` und `{column}`; Spalte ist immer 1, die Logs enthalten keine). Steht in LogSource nur der Dateiname, nimmt „Quelle öffnen“ den vollen Pfad aus dem Callstack derselben Zeile, Verlauf, Updates, About. Esc, Rücktaste, Alt+← oder ← schließt sie |
| Spaltenkopf / ▼ oder Rechtsklick im Spaltenkopf | sortieren / Wertefilter (Level, Prozess, Thread, Funktion bzw. Operation/Ressource, Datei, HTTP-Status, Methode) |
| Rechtsklick | Selektion/Zelle kopieren, Einstellungen fürs Kopieren und Selektieren, „Nur X anzeigen“, „X ausblenden“, Filter zurücksetzen |
| Level-Badges im Kopf, Quell-Chips | Level bzw. Datei ein-/ausblenden |
| Blauer Kopf | Titel und daneben der volle Pfad der Logdatei (bei zusammengeführten Logs der gemeinsame Ordner); darunter Prozess, Zeitspanne, Threads, Kodierung und nach dem Laden „loaded in 0.74 s“ |
| Live/Pause (Strg+P) | Tabelle einfrieren, neue Einträge sammeln |
| Ansicht leeren (Strg+L) | Blendet alle bisherigen Einträge aus, die Datei bleibt unverändert; neue Einträge erscheinen weiter. Praktisch, um einen einzelnen Vorgang nachzuvollziehen. **Show all** (Strg+Umschalt+L) oder Reload zeigt wieder alles. Der Zähler zeigt „(N cleared)“ |
| F5, Strg+O, Drag & Drop | aktives Log neu laden, öffnen (jede Datei als eigenes Log) |
| Strg+Umschalt+O, Pfeil neben „Open“, Rechtsklick in der Seitenleiste | alle Logs eines Ordners öffnen, jedes als eigenes Log (siehe unten) |
| Strg+Umschalt+F, Feld im Kopf der Seitenleiste | offene Logs nach Namen filtern, z. B. nach Prozess-Id (siehe unten) |
| Strg+A / Strg+I (Strg+A: Fokus in der Seitenleiste) | alle Logs selektieren / Selektion der Logs umkehren |
| Drag & Drop mit Strg, Kontextmenü „Add files to this log…" | Dateien in das aktive Log einmischen |
| „Sidebar“ in der Werkzeugleiste, « in der Seitenleiste, Strg+B | Seitenleiste ein-/ausklappen |
| Klick auf ein Log, Strg+Tab / Strg+Umschalt+Tab | zwischen offenen Logs wechseln |
| Strg+W | aktives Log schließen (bzw. die temporär kombinierte Ansicht beenden) |
| Strg+Umschalt+W, Pfeil neben „Close“, Rechtsklick in der Seitenleiste | alle offenen Logs schließen |
| Strg+Klick / Umschalt+Klick auf Logs in der Seitenleiste | mehrere Logs temporär kombiniert anzeigen (siehe unten) |
| Pfeil neben „Open“, Abschnitt „Recent“ in der Seitenleiste | zuletzt geöffnete Logs (Klick oder Enter öffnet, Entf entfernt aus dem Verlauf) |

### Touch

Mit dem Finger verhalten sich Tabelle, Seitenleiste und Detailbereich wie Touch-Apps; Stift und Maus bleiben unverändert.

| Geste | Tabelle | Seitenleiste | Details |
|---|---|---|---|
| Tippen | Zeile wählen, Details öffnen | wie Klick (Checkbox, Log wechseln, Verlauf öffnen) | Abschnitt auf-/zuklappen |
| Doppeltippen | Quelle im Editor öffnen | Filter bearbeiten | Callstack-Frame öffnen |
| Halten (~0,6 s), loslassen | Kontextmenü | Kontextmenü | Kontextmenü |
| Wischen | scrollen mit Nachlauf (fast senkrechtes Wischen rastet auf die Senkrechte ein) | scrollen | scrollen |
| Kurz ruhen (~0,3 s), dann ziehen | Selektion aufziehen (am Rand scrollt es mit) | Logs selektieren (am Rand scrollt es mit) | – |
| Zwei Finger auseinander/zusammen | Zoom | Zoom | Zoom |

Die Splitter neben Seitenleiste und Detailbereich lassen sich mit dem Finger auch etwas daneben greifen. Ein Finger zieht
in der Seitenleiste nichts per Drag & Drop (er scrollt oder selektiert); dieselben Aktionen gibt es im Kontextmenü. Rechtsklick bzw.
Halten auf einen Spaltenkopf öffnet dessen Wertefilter, das kleine ▼ muss man nicht treffen.

Im Spaltenkopf: Tippen sortiert (auf ▼: Wertefilter), Halten öffnet den Wertefilter, Wischen scrollt die Tabelle seitlich,
und ein Finger auf einer Spaltengrenze zieht die Spaltenbreite.

**Touch-Modus:** Wechselt Windows in den Tablet-Modus (Windows 10) bzw. ein Convertible in die Tablet-Haltung
(Windows 11: Tastatur ab oder umgeklappt), werden Werkzeugleiste und Spaltenkopf größer, jede Spaltengrenze bekommt
einen sichtbaren Greifer, die Statusleiste wird höher (Zoomfeld in größerer Schrift), und die Checkboxen in Seitenleiste und Wertefilter werden fingergroß. Rechtsklick auf die Werkzeugleiste → „Touch mode“: „Like Windows“ (Standard, zeigt den
erkannten Zustand), „On“ oder „Off“; gespeichert in `HKCU\Software\LogViewer\TouchMode` (0/1/2).

### Zoom

Ctrl+Mausrad, Ctrl++ / Ctrl+- / Ctrl+0 oder zwei Finger zoomen Tabelle und Details (50–300 %). Rechts in der
Statusleiste steht der Zoom („Zoom 125%“, bei 100 % grau); ein Klick darauf öffnet wie in ClipWatch ein Menü mit
Vergrößern, Verkleinern und 50/75/100/150/200 % (die aktuelle Stufe markiert), ein Doppelklick setzt ihn auf 100 % zurück.

### Verlauf

Die letzten 15 geöffneten Logs (einzelne Dateien und zusammengeführte Logs) stehen im Menü am Pfeil neben „Open“ in der Werkzeugleiste (Ziffern 1–9 als Tasten) und im Abschnitt „Recent“ unten in der Seitenleiste; dort fehlen die gerade offenen. Nicht mehr vorhandene Dateien erscheinen grau mit „(not found)“ und werden beim Öffnen aus dem Verlauf entfernt; „Remove missing files from history“ räumt alle auf einmal ab. Rechtsklick auf einen Eintrag: öffnen, ins aktive Log einmischen, entfernen, Verlauf leeren.

Jeder Eintrag merkt sich die Filter, die das Log zuletzt hatte; beim erneuten Öffnen (aus dem Verlauf, per Dialog oder Kommandozeile) sind sie wieder da. In der Seitenleiste lassen sich die gemerkten Filter eines geschlossenen Logs aufklappen (grau, nur lesend) und per Drag & Drop oder „Add to the current log“ in ein offenes Log übernehmen. Ein Standardfilter wird nicht mehr angelegt – TRACE ist sichtbar, bis man es ausblendet. Im Spaltenfilter speichert LogViewer die kürzere Form: wenige Haken ergeben `function in [...]` (später auftauchende Werte bleiben ausgeblendet), wenige fehlende Haken `function not in [...]`.

### Seitenleiste: offene Logs und Filter

Jedes offene Log behält seinen eigenen Zustand: Filter, Suche, Sortierung, Pause, Selektion und Scrollposition. Logs im Hintergrund werden weiter live nachgeladen, der Wechsel ist sofort da.

Unter jedem Log stehen bei zusammengeführten Logs zuerst die Dateien (in ihrer Quellfarbe), dann seine aktiven Filter als Kindknoten: die Schnellfilter (Suchfeld, Spaltenfilter, Level-Badges) und zusätzliche Filterregeln, die per Einfügen und Kombinieren entstehen.

**Fett** ist im Baum, woher die in der Tabelle selektierten Zeilen kommen: das angezeigte Log und bei zusammengeführten Logs die Datei(en) der selektierten Zeilen. In der temporär kombinierten Ansicht (siehe unten) sind es die Logs der selektierten Zeilen, ohne Selektion keines; liegt keines davon im sichtbaren Bereich, scrollt der Baum beim Selektieren dorthin.

| Aktion im Baum | Wirkung |
|---|---|
| Checkbox / Leertaste | Filter aus-/einschalten |
| Entf | Filter entfernen (auf einem Log: Log schließen) |
| Strg+C | Filter kopieren (auf einem Log: alle Filter als AND-Gruppe) |
| Strg+V | Filter aus der Zwischenablage zum Log hinzufügen – auch in ein anderes Log |
| Rechtsklick | Negieren (NOT), „Paste and combine with AND/OR", „Combine with next filter (AND/OR)", AND↔OR umschalten, Gruppe auflösen |

**Viele Logs** (z. B. eine Datei je Prozess-Id):

- **Filter im Kopf der Seitenleiste** (Strg+Umschalt+F, ab zwei offenen Logs): zeigt nur die Logs, deren Dateiname den Text enthält, Groß/Klein egal. Leerzeichen heißt „und“, `|` heißt „oder“: `262|113`. Klammern und Punkte zählen wörtlich, es ist keine Regex. Der Zähler zeigt „12 / 98“. Enter oder ↓ springt zum ersten Treffer, Esc oder × löscht den Filter. Ausgeblendete Logs bleiben offen; Strg+Tab und Umschalt+Klick überspringen sie. Der Abschnitt „Recent“ wird nicht gefiltert.
- **Alle Logs eines Ordners öffnen:** Strg+Umschalt+O, Rechtsklick auf ein Log → „Open all logs of this folder“, einen Ordner ins Fenster ziehen oder auf der Kommandozeile angeben. Genommen werden alle `*.log` direkt im Ordner (ohne Unterordner), sortiert nach Namen; nur wenn es keine gibt, `*.txt`, `*.csv` und `*.tsv`. Bereits offene Logs werden nicht doppelt geöffnet, ab 200 Dateien fragt LogViewer nach.
- **Alle selektieren** (Strg+A in der Seitenleiste) und **Selektion umkehren** (Strg+I), auch per Rechtsklick auf ein Log oder den Kopf der Seitenleiste: wirken auf die Logs, die der Filter zeigt. Selektierte Logs erscheinen als temporär kombinierte Ansicht (siehe unten), Entf schließt sie. Sind selektierte Logs gerade ausgeblendet, fragt Entf vorher nach.

- **Selektieren wie in der Tabelle:** auf ein Log klicken, kurz halten (0,3 s) und nach oben oder unten ziehen wählt einen Bereich, am Rand scrollt die Seitenleiste mit; die kombinierte Ansicht wird erst beim Loslassen geladen. Sofort ziehen bleibt Drag & Drop. Umschalt+Klick bzw. Umschalt+↑/↓/Bild/Pos1/Ende wählt ab dem Anker (dem zuletzt ohne Umschalt angeklickten Log), Strg+Klick oder Strg+Halten+Ziehen nimmt Logs dazu oder weg, Strg+Umschalt+Klick nimmt einen Bereich dazu. Mit dem Finger: kurz ruhen, dann ziehen.
- **Nach Namen sortieren:** Klick auf „OPEN LOGS“ sortiert aufsteigend, nochmals absteigend (▲/▼), Zahlen nach Wert (8120 vor 11316). Neu geöffnete Logs werden einsortiert. „Sort logs“ im Kontextmenü bietet zusätzlich „Own order“; ein Log von Hand zu verschieben schaltet ebenfalls darauf um. Gespeichert in `HKCU\Software\LogViewer\LogSort`.

**Drag & Drop** (wie im Explorer: Ziehen verschiebt, mit Strg wird kopiert, Esc bricht ab; Einfügemarke bzw. hervorgehobenes Ziel zeigen, was passiert):

| Ziehen … | … auf | Wirkung |
|---|---|---|
| Filter | zwischen andere Filter / auf eine AND/OR-Gruppe | an diese Stelle bzw. in die Gruppe verschieben (Strg: kopieren) |
| Filter | auf einen anderen Filter (Mitte der Zeile) oder Schnellfilter | fragt „Combine with AND / OR“ und verknüpft beide zu einer Gruppe (Strg: kopieren) |
| Filter | ein anderes Log | dorthin verschieben (Strg: kopieren) |
| Log | ein anderes Log | zusammenführen (Strg: das gezogene Log bleibt zusätzlich offen) |
| Log | zwischen zwei Logs | Reihenfolge ändern |
| Datei eines zusammengeführten Logs | ein anderes Log | in dieses Log verschieben (Strg: kopieren) |
| Datei eines zusammengeführten Logs | zwischen zwei Logs / unter die Logs | als eigenes Log abtrennen (behält die Filter) |
| Eintrag aus „Recent“ | ein Log / zwischen Logs | einmischen / an dieser Stelle öffnen |
| Dateien oder Ordner aus dem Explorer | ein Log / sonst | einmischen / je als eigenes Log öffnen (Ordner: alle seine Logs) |

**Temporär kombinierte Ansicht:** Strg+Klick auf weitere Logs in der Seitenleiste nimmt sie zur Auswahl dazu (bzw. wieder heraus), Umschalt+Klick wählt alle Logs vom Anker bis zum angeklickten. Ab zwei ausgewählten Logs zeigt die Tabelle deren Dateien zusammengeführt, nach Zeit sortiert, wie bei einem zusammengeführten Log; im Titel steht „(temporary)“. Die ausgewählten Logs bleiben dabei unverändert, die Ansicht hat keinen eigenen Eintrag in der Seitenleiste und im Verlauf und wird nach einem Neustart nicht wiederhergestellt. Sie übernimmt Filter und Sortierung der bisherigen Ansicht; Filter, die man darin setzt, gelten nur für sie. Ein normaler Klick in der Seitenleiste, Strg+Tab oder Strg+W beendet sie. Rechtsklick auf eines der ausgewählten Logs: „Keep as merged log“ macht daraus ein dauerhaft zusammengeführtes Log (mit den Filtern der Ansicht, hinter dem letzten ausgewählten Log), „End combined view“, „Close the N selected logs“ (auch Entf), „Close all logs“.

Filter lassen sich auch als Text in einen Editor oder in ein zweites LogViewer-Fenster ziehen. Ohne Maus: Rechtsklick auf eine Datei → „Open as a separate log“, „Remove from this log“ (Entf), auf ein Log → „Split into separate logs“.

Kombinieren macht aus dem Knoten eine Gruppe (`and(…)` / `or(…)`), Gruppen lassen sich beliebig verschachteln. Ein Schnellfilter wird dabei automatisch zur Regel. Filter landen als lesbarer Text in der Zwischenablage und können auch von Hand geschrieben werden, z. B.:

```
and(level not in ["TRACE", "DEBUG"], or(text "hotkey", regex "clip(board)?"), not thread in ["19972 (MainThread)"])
```

Spalten: `level`, `process`, `thread`, `function`, `file`; Blätter: `text "…"` (Volltext wie das Suchfeld), `regex "…"`, `<spalte> in [...]` / `<spalte> not in [...]`; Präfixe `not` und `disabled`.

Spaltenbreiten, Fensterposition, Breite des Detailbereichs, Breite und Sichtbarkeit der Seitenleiste sowie der Verlauf (`RecentFiles`, die gemerkten Filter in `RecentFilters`) liegen unter `HKCU\Software\LogViewer`.

### Dunkles Design

Im Systemmenü (Klick aufs Fenstersymbol oder Alt+Leertaste) unter „Theme“ und per Rechtsklick auf die Werkzeugleiste: „Use Windows setting“ (Standard, folgt „App-Modus“ in den Windows-Farbeinstellungen und wechselt sofort mit), „Light“ oder „Dark“. Die Wahl steht in `HKCU\Software\LogViewer\Theme` (0 = Windows, 1 = hell, 2 = dunkel).

Dunkel werden Tabelle, Kopfzeile der Tabelle, Detailbereich, Seitenleiste, Werkzeugleiste, Filter-Popup, Kontext- und Systemmenüs, Scrollbalken, Tooltips, Titelleiste und die Dialoge „About“ und „Updates“. Hell bleiben Meldungsfenster (`MessageBox`) und der Datei-öffnen-Dialog, die Windows selbst zeichnet. Bei aktivem Kontrastmodus bleibt LogViewer bei „Use Windows setting“ hell. Dunkle Steuerelemente und Menüs brauchen Windows 10 1903 oder neuer; auf älteren Versionen ist nur das selbst Gezeichnete dunkel.

## lvdump (CLI zum Kern)

```
lvdump ClipWatch.exe-Debug.log                       # neueste zuerst, TRACE aus
lvdump -s hotkey ClipWatch.exe-Debug.log             # Volltext
lvdump -r -s "clipboard (formats|image)" a.log       # Regex
lvdump -x level=DEBUG --sort duration a.log          # Filter + Sortierung
lvdump --detail 7 a.log                              # Detail + Callstack von Zeile 7
lvdump -f server.log client.log                      # zusammenführen + live folgen
```
