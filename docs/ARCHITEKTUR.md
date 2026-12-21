# LogViewer – Architekturvorschlag

Ziel: nativer Viewer für die Tab-separierten Debug-Logs (ClipWatch & Co.) mit etwa dem Funktionsumfang von `Debug-Log.ps1` – aber ohne HTML-Generierung, ohne 50.000-Zeilen-Limit und mit echtem Live-Tailing statt `-Serve`/Reload.

## Schichten

```
┌───────────────────────────────────────────────────────────────┐
│ UI (Win32 – Vorschlag, siehe unten)                           │
│  MainWindow · LogTable (virtuell) · FilterPopup · DetailPane  │
└──────────────▲───────────────────────────────▲────────────────┘
               │ rows/cellText/distinctValues  │ WM_APP_LOGDATA (Batch)
┌──────────────┴─────────────┐  ┌──────────────┴────────────────┐
│ LogView   (UI-Thread)      │  │ Watcher-Thread                │
│  Filter, Suche, Sortierung │  │  SourceReader::readNew() je   │
│  appendFrom() inkrementell │  │  Datei, Change-Notification   │
└──────────────▲─────────────┘  └──────────────▲────────────────┘
               │                               │
┌──────────────┴───────────────────────────────┴────────────────┐
│ LogModel: Quellen, Einträge, StringPools, Level-Counts         │
│ SourceReader: Encoding → Decoder → TsvParser → LogEntry        │
└────────────────────────────────────────────────────────────────┘
```

Der Kern (`src/core`, `lvcore`) ist reines C++20 ohne Plattformabhängigkeit und ist unter Linux mit ASan/UBSan getestet. Er funktioniert unverändert mit Win32, Qt oder Dear ImGui.

## Kern – was schon steht

| Datei | Aufgabe | Entsprechung im PS-Skript |
|---|---|---|
| `Encoding.*` | BOM, UTF-8-Validierung, Fallback 1252, zusätzlich UTF-16 ohne BOM und „ASCII bis zum ersten Umlaut“; inkrementeller Decoder (halbe Sequenzen an Chunk-Grenzen) | `Detect-FileEncoding` |
| `TsvParser.*` | Tab-CSV mit Quotes, `""`, eingebettetem CR/LF (Callstacks nutzen nacktes CR); endet der erste Datensatz mit (CR)LF, ist ein nacktes CR danach Daten (BrServer: `"Meldung"` CR Callstack-Frames ohne Tab); liefert nur vollständige Datensätze → Tailing-fähig | `ConvertFrom-Csv -Delimiter "`t"` |
| `TextParser.*` | Eine Zeile `[Zeit] [LEVEL] Meldung` zerlegen (Level optional, aufgefüllte Level getrimmt); Zeilen ohne Zeitstempel hängt der SourceReader an die Meldung davor (als Update, falls schon geliefert) | – |
| `LogModel.*` | Quellen + Tags (`ClipWatch.exe-Debug.log` → `ClipWatch`), Header-Mapping per Name (DE/EN), BrServer-Logs am Header erkannt (Datum+Zeit → Zeit, Kategorie → Function, AppName → LogSource, IP/Port/Protokoll → Detail), SQLite-Trace am exakten Header-Satz erkannt (Präfix der Meldung → Function, PID aus dem Dateinamen → Process, CR CR LF → ein Umbruch), Text-Logs `[Zeit] [LEVEL] Meldung` an der ersten Zeile erkannt (Folgezeilen ohne Zeitstempel → an die Meldung davor), Interning der Filterspalten, Level-Counts, Zeitspanne, Rotation/Truncate-Erkennung | `MakeFileTag`, `$levelCounts`, `-Update` |
| `LogView.*` | Filter (Ausschlusslisten je Spalte, kein Default-Filter; Textform von `FilterState` für den Verlauf), Volltext/Regex über die sichtbaren Spalten, Sortierung mit Totalordnung (Zeit → Quelle → Zeile), `appendFrom()` per `inplace_merge`, `rowOf()` für Selektion | `applyF`, `doSort`, `_cf` |
| `Callstack.*` | Frames → Nr / Modul / Funktion / Datei / Zeile | `fCS` |
| `EfConnector.*` | EfConnector-XML-Logs: `EfParser` liefert vollständige `<Log>`-Elemente (Tailing-fähig, ohne DOM), `EfAssembler` paart Abfrage/Antwort je Prozess+Thread; Pretty-Printer für XML/JSON; Abbildung auf die `LogEntry`-Felder (`efFields`) | `EfConnectorLog-html.xslt` |
| `Filter.*` | Zusammengesetzte Filter (Text/Regex, Spalte ∈ Werte, AND/OR-Gruppen, NOT, deaktiviert), Text-Serialisierung für die Zwischenablage, Baum-Operationen (kombinieren, entfernen, auflösen) | – |
| `Document.*` | `LogDocument`: ein offenes Log mit eigenem Modell, eigener Sicht, Pause, „Ansicht leeren“ (Index-Grenze in `LogView::setFirstEntry`, Datei bleibt unverändert) und gemerkter Position (`ViewAnchor`); `Workspace`: offene Logs der Seitenleiste, aktives Log | – |
| `LogNames.*` | Namensfilter der offenen Logs (Wörter = und, `\|` = oder), Logdateien eines Ordners auflisten, natürliche Sortierung (Prozess-Ids nach Zahlenwert), damit auch `Workspace::sortByTitle()` | – |
| `Selection.*` | Mehrfachselektion von Zeilen oder Zellen: Spaltenmaske je Eintrag (übersteht Sortieren/Filtern/Tailing), Bereich vom Anker gegen eine Basis (Ziehen verkleinert wieder), Auswertung für die Statuszeile, Export als Tab-getrennter Text mit optionaler Kopfzeile | – |
| `RecentFiles.*` | Verlauf der zuletzt geöffneten Logs (MRU, ohne Duplikate, Text-Serialisierung, fehlende Dateien entfernen), je Eintrag die zuletzt aktiven Filter (eigener Registry-Wert, über die Dateimenge zugeordnet – ältere Builds lesen den Verlauf weiter) | – |
| `tools/lvdump` | CLI-Frontend (Suche, Filter, Sortierung, `--detail`, `-f` Follow) | – |

Messung (Release, Linux): 127 MB / 210.000 Einträge laden + sortieren in 0,74 s; Regex-Filter über alles ca. 0,5 s zusätzlich.

### Designentscheidungen

- **UTF-8 intern**, UTF-16 nur an der UI-Grenze für die sichtbaren Zellen (ca. 50 × 11 Konvertierungen pro Paint – vernachlässigbar).
- **Ein Puffer pro Eintrag** (`LogEntry::text` + Offsets) statt 10 `std::string` → eine Allokation pro Zeile.
- **Filter als Ausschlussliste per Wert-String**: Werte, die beim Tailing neu auftauchen (neuer Thread), sind sichtbar; ein ausgeschlossener Wert (z. B. TRACE) bleibt auch beim ersten Auftauchen ausgeblendet. Der HTML-Viewer hat hier eine Lücke (Whitelist).
- **Zeile** = Datensatznummer in der jeweiligen Datei (Header = 1). Im HTML-Viewer ist es bei mehreren Dateien die Position nach dem Merge; pro Datei ist beim Springen in den Editor sinnvoller.
- **Rotation**: Datei kleiner als gelesen oder die ersten 64 Byte haben sich geändert → Quelle wird neu eingelesen, die View komplett neu aufgebaut.
- **Regex** über `TextMatcher`-Interface; `std::regex` ist der Platzhalter. Bei großen Logs auf PCRE2 (JIT) oder RE2 wechseln.

### Offene Punkte im Kern

- Zeit ohne Datum: Merges über Mitternacht sortieren falsch (wie im PS-Skript). Abhilfe wäre das Datum aus der Datei-mtime oder ein Datumswechsel-Erkennung pro Quelle.
- Letzter Datensatz ohne abschließenden Zeilenumbruch wird beim Tailing erst angezeigt, wenn der Zeilenumbruch kommt.
- Kleinschreibung für die Suche deckt ASCII und Latin-1 ab, keine volle Unicode-Faltung.

## UI – Vorschlag Win32 (wie ClipWatch)

| HTML-Viewer | Win32-Umsetzung |
|---|---|
| Header mit Titel, Prozess, Zeitspanne, Threads, Level-Badges | eigenes, custom-gezeichnetes Header-Band (GDI/Direct2D), Badges klickbar = Level-Filter |
| Suchfeld + `.*`-Button, Trefferzähler, Regex-Fehler rot | `EDIT` + Toggle-Button, 200-ms-Debounce per `SetTimer`, Filter im Worker bei > 100k Einträgen |
| Quell-Buttons (Farben src0–4) | Toggle-Buttons im Toolbar, Farbpalette identisch zum HTML |
| Virtualisierte Tabelle | `SysListView32` mit `LVS_OWNERDATA` + `LVN_GETDISPINFO`; `NM_CUSTOMDRAW` für Level-Badge, ERROR/WARNING-Randfarbe, Zebra, Quell-Tag |
| Sortieren / Spaltenbreite | `HDN_ITEMCLICK` → `LogView::setSort`, Breite nativ, Reihenfolge per `LVS_EX_HEADERDRAGDROP`; persistiert in JSON/Registry |
| Excel-Spaltenfilter | `HDF_SPLITBUTTON` + `HDN_DROPDOWN` → Popup mit Suchfeld, Checkbox-ListView (mit Anzahl), (Alles), OK/Abbrechen |
| Detail-Panel (Übersicht, Meldung, Detail, Callstack) | rechter Splitter-Pane: Übersicht als Property-Grid, Meldung/Detail als RichEdit, Callstack als ListView (Nr/Modul/Funktion/Ort); Doppelklick öffnet Datei:Zeile in VS/VS Code |
| Ctrl+F, Esc, ↑/↓ | Accelerator-Tabelle; ↑/↓ nativ in der ListView, Selektion bleibt via `rowOf()` stabil |
| `-Serve` + Aktualisieren | Watcher-Thread: `ReadDirectoryChangesW` auf die Ordner + 500-ms-Polling als Fallback; neue Einträge laufen automatisch ein, „Pause“-Button friert die Ansicht ein |
| – | Drag & Drop von Dateien, Kommandozeile `LogViewer.exe a.log b.log`, Dark Mode wie ClipWatch, Kopieren als TSV |

Alternativen: **Qt 6** (`QTableView` + eigenes `QAbstractTableModel`, `QFileSystemWatcher`) ist am schnellsten komplett und portabel, bringt aber ~20 MB DLLs mit. **Dear ImGui** hat Sortierung, Resize und Clipping fertig eingebaut, sieht aber nicht nativ aus.

## Nächste Schritte (nach Framework-Entscheidung)

1. Hauptfenster, virtuelle Tabelle, Laden per Kommandozeile/Drag & Drop
2. Suche, Level-Badges, Quell-Buttons
3. Spaltenfilter-Popup
4. Detail-Pane mit Callstack
5. Watcher-Thread (Live-Tailing), Pause
6. Einstellungen (Spalten, Fenster, Theme) persistieren
