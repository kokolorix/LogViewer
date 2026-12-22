# LogViewer

LogViewer ist ein nativer Windows-Viewer für die Tab-separierten Debug-Logs
von ClipWatch, infraDATA und den anderen Werkzeugen (Spalten `Zeit Prozess
Thread LogLevel Duration(ms) Message Function LogSource Detail Callstack`),
für EfConnector-Logs (XML, SOAP- und REST-Variante), für die Logs des
BrServer-Applikationsservers (`BrServerLog_*.log`) und für den SQL-Trace der
SQLite-Datenbankschicht (`SQLite-<pid>.log`) sowie für zeilenbasierte
Text-Logs der Form `[Zeit] [LEVEL] Meldung` (z. B. des Update-REST-Servers).

Er ersetzt den HTML-Viewer aus `Debug-Log.ps1`: gleiche Farben, gleiche
Filter, aber ohne HTML-Generierung, ohne 50.000-Zeilen-Limit und mit echtem
Live-Tailing statt `-Serve` und Neuladen. Die Bedienung (Tasten, Werkzeugleiste,
Seitenleiste, Verlauf, Updates) beschreibt die `README.md`; diese Seite
beschreibt den Aufbau des Codes und vor allem, **warum** er so gebaut ist.

## Überblick

- Beliebig viele offene Logs in einer Seitenleiste, jedes mit eigenem Filter,
  eigener Sortierung, Pause, Selektion und Scrollposition. Ein Log besteht
  aus einer Datei oder aus mehreren, nach Zeit zusammengeführten Dateien.
- Laden großer Dateien blockweise im Hintergrund, die ersten Einträge sind
  sofort zu sehen; danach laufen neue Einträge live ein.
- Virtuelle Tabelle (nur die sichtbaren Zeilen werden gezeichnet),
  Level-Badges, Quell-Chips, Volltext- und Regex-Suche, Excel-artige
  Wertefilter je Spalte, zusammengesetzte Filter (AND/OR/NOT) als Text in der
  Zwischenablage.
- Mehrfachselektion von Zeilen oder Zellen, Kopieren als Tab-getrennter Text,
  Auswertung der Selektion in der Statuszeile.
- Detailbereich mit Callstack (Doppelklick öffnet Datei:Zeile im Editor) bzw.
  formatierten SOAP-/JSON-Nutzlasten.
  Die Texte darin (auch der Callstack) lassen sich teilweise mit der Maus markieren (Ziehen, Shift+Klick,
  Doppelklick = Wort, Ctrl+A) und mit Ctrl+C oder dem Kontextmenü kopieren.
  Zeilenumbruch pro Abschnitt umschaltbar (Schalter „Wrap“ im Abschnittskopf oder Kontextmenü);
  Overview und Callstack brechen standardmässig nicht um, lange Zeilen werden am Rand abgeschnitten.
  Lässt sich als eigenes Fenster abdocken (Knopf ⇗ im Kopf oder Ctrl+Shift+D), z. B. auf einen
  zweiten Bildschirm, und mit ⇙ wieder andocken; die Fensterposition bleibt gespeichert.
  Abgedockt ist „Auto details“ aus (ein Klick auf eine Zeile schliesst das Fenster nicht),
  beim Andocken gilt wieder die vorherige Einstellung.
  Das abgedockte Fenster hat einen eigenen Taskleisten-Knopf und lässt sich unabhängig vom
  Hauptfenster minimieren.
  Ob die Details offen sind, bleibt gespeichert; ohne ausgewählte Zeile ist der Bereich leer.
  Bei Mehrfachauswahl zeigt die Übersicht zusätzlich Anzahl, Zeitspanne, Duration (Σ, Ø, max)
  und Fehler/Warnungen der Auswahl, wie die Statuszeile.
- Ein einziges EXE ohne Installer, das sich selbst aktualisieren kann.

## Schichten

@dot
digraph layers {
  rankdir=TB;
  node [shape=box, style="rounded,filled", fillcolor="#f7f9fb", fontname=Helvetica, fontsize=10];
  edge [fontname=Helvetica, fontsize=9];

  subgraph cluster_ui {
    label="src/win32 (LogViewer.exe)"; style=rounded; color="#2563a8"; fontname=Helvetica; fontsize=10;
    MainWindow; Sidebar; DetailPane; FilterPopup; Toolbar; Watcher [label="Watcher\n(Thread je Log)"]; Updater;
  }
  subgraph cluster_core {
    label="src/core (lvcore, plattformunabhängig)"; style=rounded; color="#0a7d3e"; fontname=Helvetica; fontsize=10;
    Workspace [label="Workspace / LogDocument"]; LogView; Selection; Filter;
    LogModel; SourceReader; Decoder [label="Encoding / Decoder"]; TsvParser; TextParser; EfConnector [label="EfParser / EfAssembler"];
  }

  MainWindow -> Workspace; MainWindow -> Selection; MainWindow -> Sidebar; MainWindow -> DetailPane;
  MainWindow -> FilterPopup; MainWindow -> Toolbar; MainWindow -> Updater;
  Watcher -> SourceReader [label="readNew()"];
  Watcher -> MainWindow [label="WM_APP_BATCH", style=dashed];
  Workspace -> LogView; Workspace -> LogModel; LogView -> LogModel; LogView -> Filter;
  LogModel -> SourceReader; SourceReader -> Decoder; SourceReader -> TsvParser; SourceReader -> TextParser; SourceReader -> EfConnector;
}
@enddot

Der **Kern** (`src/core`, Bibliothek `lvcore`) ist reines C++20 ohne
Plattformabhängigkeit. Warum: Der Kern ist der Teil, in dem die Fehler
stecken (Encoding, halbe Datensätze beim Tailing, Sortierung, Selektion), und
er lässt sich so ohne Fenster testen, unter Linux auch mit ASan/UBSan.
`core_tests` und das Kommandozeilenwerkzeug `lvdump` benutzen exakt dieselben
Klassen wie die Oberfläche. Die Oberfläche könnte ohne Änderung am Kern auch
Qt oder Dear ImGui sein.

Die **Oberfläche** (`src/win32`) ist pures Win32 mit Common Controls, wie
ClipWatch. Warum: ein einzelnes EXE von wenigen MB ohne DLLs (Qt hätte rund
20 MB mitgebracht), natives Aussehen, und alles, was eine Log-Tabelle
braucht (virtuelle ListView, Owner-Draw, Header mit Split-Buttons), gibt es
dort schon.

| Modul | Aufgabe |
|---|---|
| LogEntry.h | Ein Datensatz, Spalten (`Field`), Level, Formate |
| Encoding.h | Encoding-Erkennung und inkrementelle Dekodierung nach UTF-8 |
| TsvParser.h | Tab-separierter Parser, liefert nur vollständige Datensätze |
| TextParser.h | Eine Zeile `[Zeit] [LEVEL] Meldung` zerlegen; Zeilen und Folgezeilen fügt SourceReader zusammen |
| EfConnector.h | EfConnector-XML: `<Log>`-Elemente, Abfrage/Antwort paaren, Pretty-Printer |
| LogModel.h | `SourceReader` (eine Datei inkrementell lesen), `LogModel` (alle Einträge eines Logs) |
| LogView.h | Gefilterte, sortierte Sicht: Index-Liste für die virtuelle Tabelle |
| Filter.h | Zusammengesetzte Filter, Text-Serialisierung, Baum-Operationen |
| Selection.h | Zeilen- und Zellenselektion, Statistik, TSV-Export |
| Document.h | `LogDocument` (ein offenes Log), `Workspace` (alle offenen Logs) |
| Callstack.h | Callstack-Spalte in Frames zerlegen |
| RecentFiles.h | Verlauf der zuletzt geöffneten Logs |
| Json.h | Kleiner JSON-Leser für den Update-Mechanismus |
| GitHubRelease.h, Unzip.h | Neuestes GitHub-Release, Versionsvergleich; ZIP-Leser (Inflate, CRC-32) für das Update |
| Watcher.h | Lese-Thread je Log: Laden, Tailing, Gegendruck |
| MainWindow.h | Hauptfenster, Tabelle, Selektion per Maus/Tastatur, Layout |
| Sidebar.h, DetailPane.h, FilterPopup.h, Toolbar.h | Teile des Hauptfensters |
| Shortcuts.h, AboutDialog.h | Tastenkürzel an einer Stelle, About-Dialog |
| Updater.h, Credentials.h | Selbst-Update, Update-Quelle im Credential Manager |
| CommandLine.h, SingleInstance.h | Kommandozeile; Dateien eines zweiten Starts an die laufende Instanz übergeben |
| lvdump.cpp | Kommandozeilen-Frontend für den Kern |

## Datenfluss: Laden und Tailing

1. `MainWindow` öffnet ein Log als `LogDocument` (genauer: `MainWindow::Doc`,
   das zusätzlich den `Watcher` trägt). Das `LogModel` registriert die
   Dateien, liest aber noch nichts.
2. Der `Watcher`-Thread ruft reihum für jede Quelle
   `SourceReader::readNew()` auf. Das liest höchstens einen Block (32 MiB),
   dekodiert ihn, parst die vollständigen Datensätze und liefert einen
   `SourceReader::Batch`.
3. Der Batch geht per `PostMessage(WM_APP_BATCH)` an das Hauptfenster.
   Erst dort, auf dem UI-Thread, hängt `LogModel::apply()` die Einträge an.
4. `LogDocument::flush()` bringt neue Einträge in die Sicht:
   `LogView::appendFrom()` sortiert nur die neuen und mischt sie mit
   `std::inplace_merge` ein.
5. Die Tabelle bekommt nur die neue Zeilenzahl; gezeichnet werden die
   sichtbaren Zeilen, deren Text erst dann nach UTF-16 umgewandelt wird.

### Warum blockweise laden

Ein Log mit mehreren hundert MB in einem Stück zu lesen hieße: die ganze Datei
im Speicher, danach dekodiert noch einmal, und so lange keine Rückmeldung.
Blöcke von 32 MiB begrenzen die Speicherspitze, die ersten Einträge stehen
nach einem Bruchteil einer Sekunde in der Tabelle, und der Fortschritt ist im
Kopfband und im Taskleisten-Icon zu sehen.

Zwei Bremsen gehören dazu:

- **Gegendruck im Watcher**: höchstens drei Blöcke dürfen auf die UI warten.
  Sonst läse der Thread schneller, als die UI anwenden kann, und die
  Nachrichtenschlange würde so groß wie die Datei.
- **Gedrosseltes Nachziehen der Tabelle**: Während des Ladens wird die Sicht
  höchstens einmal pro Sekunde aktualisiert, weil jedes `appendFrom()` beim
  Einmischen O(n) kostet. Der letzte Block wird sofort übernommen.

### Warum Tailing so funktioniert

- **Datei pro Poll neu öffnen, mit vollem Sharing**: Der schreibende Prozess
  wird nie blockiert, und das Log darf rotiert oder gelöscht werden, während
  es angezeigt wird.
- **Größe über das offene Handle**: NTFS aktualisiert den Verzeichniseintrag
  einer Datei, die gerade beschrieben wird, nur verzögert. `file_size()`
  würde neue Daten erst Sekunden später melden.
- **Änderungsbenachrichtigung plus Polling**: `FindFirstChangeNotification`
  auf die Ordner sorgt für schnelle Reaktion; das Polling alle 500 ms bleibt
  als Sicherheitsnetz, weil Größenänderungen offener Dateien nicht
  zuverlässig gemeldet werden.
- **Nur vollständige Datensätze**: `TsvParser` und `EfParser` liefern nur
  komplette Datensätze und melden, wie viel sie verbraucht haben. Ein halb
  geschriebener Callstack in Anführungszeichen oder ein CR, dessen LF noch
  fehlt, wird beim nächsten Poll einfach noch einmal geparst. Das ist
  einfacher und robuster als eine fortsetzbare Zustandsmaschine.
- **Halbe Zeichen**: Der `Decoder` hält unvollständige UTF-8-Sequenzen und
  UTF-16-Bytes am Blockende zurück, statt sie zu U+FFFD zu machen.
- **Rotation**: Ist die Datei kleiner als gelesen oder haben sich die ersten
  64 Bytes geändert, wird die Quelle neu eingelesen und die Sicht neu
  aufgebaut.

## Designentscheidungen im Kern

### UTF-8 intern

Der ganze Kern arbeitet mit UTF-8. Die Logs sind fast nur ASCII, UTF-8 ist
also kompakt; UTF-16 entsteht erst an der UI-Grenze für die sichtbaren Zellen
(etwa 50 Zeilen × 11 Spalten pro Paint, vernachlässigbar).

### Encoding-Erkennung

Wie `Detect-FileEncoding`: BOM, sonst UTF-8-Validierung der ersten 100 KB,
sonst Windows-1252. Dazu UTF-16 ohne BOM (Null-Bytes in jedem zweiten Byte)
und der Zwischenzustand `Encoding::Ascii`: Ein Log, das beim Öffnen nur ASCII
enthält und seinen ersten Umlaut erst später beim Tailing schreibt, würde
sonst zu früh und womöglich falsch festgelegt. Das erste Byte über 0x7F
entscheidet endgültig.

### Ein Puffer pro Eintrag

`LogEntry` hält alle Felder hintereinander in einem `std::string` mit
Offsets, statt zehn einzelne Strings. Das ist eine Allokation statt zehn pro
Zeile; bei 200.000 Einträgen ist das der Unterschied zwischen einer
spürbaren Pause und keiner. Was Sortieren und Filtern ständig brauchen
(Zeitschlüssel, Dauer, Level, internierte Filterwerte, kleingeschriebener
Suchtext), wird einmal beim Anlegen berechnet.

Messung (Release, Linux): 127 MB / 210.000 Einträge laden und sortieren in
0,74 s; ein Regex-Filter über alles etwa 0,5 s zusätzlich.

### Spalten über den Header, nicht über die Position

Die Schreiber unterscheiden sich in Reihenfolge und Sprache der Kopfzeile
(`Zeit`/`Time`, `Meldung`/`Message`). Spalten werden deshalb über den Namen
zugeordnet; erst ab zwei bekannten Namen gilt eine Zeile als Kopfzeile, sonst
greift die Standardreihenfolge.

**infraDATA** schreibt `Message<TAB>Duration(ms)` in den Header, die Daten
aber in der Reihenfolge Duration, Message. Dem Header zu glauben hieße, jede
Meldung landet in der Dauer-Spalte. `SourceReader::checkColumnOrder()`
entscheidet deshalb am ersten eindeutigen Datensatz: Text in der
Duration-Spalte und eine leere oder numerische Message heißt tauschen, eine
Zahl in Duration und Text in Message heißt, der Header stimmt. Danach ist die
Zuordnung für die Datei fest, damit ein späterer Ausreißer sie nicht hin und
her kippt.

### Filter als Ausschlussliste

Die Wertefilter der Spalten merken sich, was **ausgeblendet** ist, nicht was
erlaubt ist. Werte, die erst beim Tailing auftauchen (ein neuer Thread, eine
neue Funktion), sind dadurch sichtbar; der HTML-Viewer hat mit seiner
Erlaubt-Liste hier eine Lücke. Ein vorab ausgeschlossener Wert (der Standard
blendet TRACE aus) bleibt trotzdem ausgeblendet, wenn er zum ersten Mal
erscheint. Verglichen werden IDs aus einem `StringPool`, keine Strings.

Zusammengesetzte Filter (`FilterNode`) lassen sich als Text serialisieren,
z. B. `and(level not in ["TRACE"], or(text "hotkey", regex "clip(board)?"))`.
Text statt Binär- oder JSON-Format, weil der Weg über die Zwischenablage geht:
aus einem Log kopieren, in ein anderes einfügen, per Mail weitergeben oder von
Hand schreiben.

### Sortierung als strikte Totalordnung

Nach der gewählten Spalte wird immer weiter nach Zeit, Quelle und Zeile
sortiert. Das macht das Zusammenführen mehrerer Dateien deterministisch, und
es erlaubt zwei Dinge, die beim Tailing wichtig sind: neue Einträge mit
`std::inplace_merge` einmischen statt alles neu sortieren, und mit
`LogView::rowOf()` per binärer Suche die Zeile eines Eintrags finden, damit
Schreibmarke und Scrollposition stehen bleiben, während Einträge einlaufen.

### Selektion an Einträgen statt an Zeilen

Die native ListView-Selektion kennt keine Zellen und verrutscht beim
Neusortieren. `lv::Selection` speichert deshalb je Eintrag eine Spaltenmaske;
die Selektion übersteht Sortieren, Filtern und neue Einträge. Bereiche
(Ziehen, Umschalt) arbeiten gegen eine Basis, damit ein Bereich beim Ziehen
auch wieder kleiner werden kann.

### EfConnector-Logs ohne DOM

Die Datei wird laufend fortgeschrieben und hat nie ein schließendes
`</EfConnectorLog>`; sie ist also nie wohlgeformtes XML. `EfParser` sucht nur
vollständige `<Log>`-Elemente, `EfAssembler` paart Abfrage und Antwort je
Prozess und Thread. Eine Abfrage ohne Antwort erscheint sofort als
„No response“ (ein hängender Aufruf soll sichtbar sein, während er hängt) und
wird ersetzt, sobald die Antwort im Log steht (`SourceReader::Batch::updates`).
Das Ergebnis wird auf die normalen `LogEntry`-Felder abgebildet, sodass
Tabelle, Filter und Suche keinen Sonderweg brauchen.

## Designentscheidungen in der Oberfläche

### Threading

Genau ein Thread pro offenem Log liest; alles andere passiert auf dem
UI-Thread. Weil die Batches per Fenster-Nachricht übergeben werden, braucht
weder das Modell noch die Sicht einen Lock, und der Zeichencode darf sie
jederzeit lesen. Nachzügler eines beendeten oder neu geladenen Watchers
erkennt das Hauptfenster an der Generation (`BatchMsg::generation`).

### `small` ist ein Makro

`rpcndr.h`, das über `shobjidl.h` hereinkommt (für `ITaskbarList3`), enthält
`#define small char`. Ein Member namens `small` wird dadurch in jeder Datei,
die die Shell-Header einbindet, stillschweigend zu einem Syntaxfehler oder,
schlimmer, zu etwas anderem. Deshalb heißen die kleinen Schriften in
`theme::Fonts` `uiSmall` und `uiSmallBold`.

### Virtuelle Tabelle mit Owner-Draw

`SysListView32` mit `LVS_OWNERDATA`: Die ListView kennt nur die Zeilenzahl,
gezeichnet wird in `MainWindow::drawRow()` direkt aus der `LogView`. Damit
kosten 200.000 Zeilen nicht mehr als 50, und Level-Badges, farbige Ränder für
ERROR/WARNING, Zebra-Streifen und die Zellenselektion sehen aus wie im
HTML-Viewer.

### Zähler und Chip-Layout

Die Zähler im Kopfband ändern sich bei jedem Batch. Neu angeordnet werden die
Chips nur, wenn sich die Stellenzahl ändert (`MainWindow::chipSignature()`),
nicht bei jeder neuen Zeile; sonst würde die Leiste beim Tailing flackern.

### Tastenkürzel an einer Stelle

`Shortcuts.h` enthält Befehle und Tasten als Tabellen. Daraus entstehen die
Accelerator-Tabelle und die Liste im About-Dialog, sie können also nicht
auseinanderlaufen.

### Updates

Derselbe Mechanismus wie in ClipWatch und WinAlign (siehe Updater.h). Ohne
eigene Quelle fragt LogViewer GitHub nach dem neuesten Release; dort
entscheidet die Version im Tag, denn ein Release ist immer ein sauberer Build
eines gepushten Commits. Bei einem Ordner oder Link entscheidet die Link-Zeit
des PE-Headers, nicht die Versionsnummer, damit auch zwei Builds desselben
Commits oder ein Dirty-Build unterscheidbar sind. Das ZIP eines Releases liest
ein eigener kleiner Leser (Unzip.h): Windows hat keine öffentliche
Deflate-API, und der ZIP-Ordner der Shell ist ein COM-Objekt mit UI. Die laufende EXE
wird umbenannt statt überschrieben, weil Windows das für ein laufendes Image
erlaubt. Die Update-Quelle liegt im Credential Manager, weil ein
pCloud-Freigabelink ein Geheimnis ist.

### Eine laufende Instanz öffnet die Dateien

`LogViewer.exe a.log` übergibt die Dateien per `WM_COPYDATA` an das zuletzt
benutzte LogViewer-Fenster (gefunden über die Fensterklasse) und endet. Die
Kommandozeile geht in kanonischer Form hinüber (absolute Pfade, jedes Log als
`--log`), damit der Empfänger weder Arbeitsverzeichnis noch `-m` des Senders
kennen muss; beide Seiten benutzen denselben Parser. Der Empfänger öffnet erst
nach einem `PostMessage`, damit ein Meldungsfenster beim Öffnen den Sender
nicht blockiert. Ein benannter Mutex serialisiert gleichzeitige Starts (der
Explorer startet bei Mehrfachauswahl einen Prozess je Datei), bis der erste
sein Fenster hat. Ohne Dateien, mit `-n` oder beim Neustart nach einem Update
startet ein eigenes Fenster.

## Persistenz

Einstellungen liegen unter `HKCU\Software\LogViewer`: Fensterposition,
Zeilenumbruch je Detail-Abschnitt (`DetailWrap`, Bitmaske), Details per Klick öffnen (`AutoDetail`),
offener (`DetailOpen`) und abgedockter Detailbereich (`DetailFloating`) und die Position seines Fensters
(`DetailWindow`, `WINDOWPLACEMENT`, auch maximiert und auf dem zweiten Bildschirm),
Spaltenbreiten (getrennt für TSV- und EfConnector-Logs, in 96-DPI-Einheiten,
damit sie auf jedem Monitor stimmen), Breite des Detailbereichs, Breite und
Sichtbarkeit der Seitenleiste, Zoom, die Ein/Aus-Einstellungen der
Werkzeugleiste, die Standardfunktion von „Open“ und „Close“ (`OpenAction`,
`CloseAction`, Index in `kOpenActions` bzw. `kCloseActions`) und der Verlauf (`RecentFiles`). Es gibt zwei Editoren, je
eine Befehlsvorlage mit `{file}`, `{folder}`, `{name}`, `{line}` und `{column}`, einstellbar auf der
Einstellungsseite: `LogEditor` für die Logdateien (Standard: die verknüpfte
Anwendung) und `Editor` für Quellstellen (Standard: `LOGVIEWER_EDITOR`, sonst
`code -g "{file}:{line}"`). Wird das Programm nicht gefunden, öffnet die
verknüpfte Anwendung (siehe Editor.h).

Die Einstellungsseite (SettingsPage.h) übernimmt Aufbau und Aussehen aus
ClipWatch, hält aber keinen eigenen Zustand: Das Hauptfenster beschreibt die
Karten (MainWindow::settingsModel) und führt Klicks aus, mit denselben
Funktionen wie Werkzeugleiste, Systemmenü und Zoom-Menü.

## Offene Punkte

- Zeit ohne Datum: Zusammenführungen über Mitternacht sortieren falsch (wie
  im PowerShell-Skript). Abhilfe wäre das Datum aus der Datei-mtime oder eine
  Datumswechsel-Erkennung je Quelle.
- Ein letzter Datensatz ohne abschließenden Zeilenumbruch erscheint beim
  Tailing erst, wenn der Zeilenumbruch kommt.
- Die Kleinschreibung für die Suche deckt ASCII und Latin-1 ab, keine volle
  Unicode-Faltung.
- Regex über `std::regex`, austauschbar über `TextMatcher`; bei sehr großen
  Logs wäre PCRE2 (JIT) oder RE2 schneller.

## Bauen und Dokumentation

**Visual Studio:** `LogViewer.slnx`, x64 und ARM64, Debug/Release. Projekte: `LogViewer`
(Win32-UI), `lvcore` (Kern), `lvdump` (CLI), `core_tests` (Tests) und `Docs`.

**CMake:**

```
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release
```

**Dokumentation:** Das Projekt `Docs` in der Solution wird nicht beim
Solution-Build mitgebaut, sondern bei Bedarf (Rechtsklick, Erstellen). Es
schreibt zuerst `obj/generated/Version.doxyfile` (Version, Branch und Commit
für die Kopfzeile, `LogViewer.dox` holt es per `@INCLUDE`) und ruft dann
`doxygen LogViewer.dox` auf. Ergebnis: `bin/docs/index.html`. Doxygen muss im
`PATH` liegen, für die Diagramme auch Graphviz (`dot`); fehlt Doxygen, gibt
der Build nur einen Hinweis aus. Mit CMake: `cmake --build build --target docs`.

Die Doxygen-Kommentare im Code sind englisch und beschreiben neben dem Was vor
allem das Warum. Die ursprüngliche Planung steht in `docs/ARCHITEKTUR.md`.
