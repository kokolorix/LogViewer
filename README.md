# LogViewer

Nativer Viewer für Tab-separierte Debug-Logs (Spalten `Zeit Prozess Thread LogLevel Duration(ms) Message Function LogSource Detail Callstack`).

Architektur und Plan: [docs/ARCHITEKTUR.md](docs/ARCHITEKTUR.md)

## Bauen

**Visual Studio 2022:** `LogViewer.sln` öffnen, x64 Debug/Release. Projekte: `LogViewer` (Win32-UI, Startprojekt), `lvcore` (Kern, statische Lib), `lvdump` (CLI), `core_tests` (Tests; Testdaten werden nach `bin\x64\<Config>\data` kopiert). Ausgabe nach `bin\x64\<Config>\`.

**CMake:**

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release      # Kern-Tests
```

Windows (MSVC): `cmake -S . -B build -G "Visual Studio 17 2022"` → Ziel `LogViewer` (Win32-UI), `lvdump`, `core_tests`.

Cross-Build von Linux (MinGW-w64, statisch gelinkte Einzel-EXE):
`cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake -DCMAKE_BUILD_TYPE=Release`

## LogViewer.exe

```
LogViewer.exe [-e utf-8|1252|utf-16le] [datei1.log datei2.log ...]
```

| Taste / Aktion | Wirkung |
|---|---|
| Strg+F / Strg+R | Suche fokussieren / Regex an-aus |
| Klick auf Zeile, Enter, Strg+D | Detailbereich (Esc oder ✕ schließt) |
| ↑ / ↓ | navigieren, Detail folgt |
| Doppelklick auf Zeile / Callstack-Frame | Quelle im Editor öffnen (`LOGVIEWER_EDITOR`, Standard `code -g "{file}:{line}"`) |
| Spaltenkopf / ▼ im Spaltenkopf | sortieren / Wertefilter (Level, Prozess, Thread, Funktion, Datei) |
| Rechtsklick | Zeile/Zelle kopieren, „Nur X anzeigen“, „X ausblenden“, Filter zurücksetzen |
| Level-Badges im Kopf, Quell-Chips | Level bzw. Datei ein-/ausblenden |
| Live/Pause (Strg+P) | Tabelle einfrieren, neue Einträge sammeln |
| F5, Strg+O, Drag & Drop (Strg = hinzufügen) | neu laden, öffnen |

Spaltenbreiten, Fensterposition und Breite des Detailbereichs liegen unter `HKCU\Software\LogViewer`.

## lvdump (CLI zum Kern)

```
lvdump ClipWatch.exe-Debug.log                       # neueste zuerst, TRACE aus
lvdump -s hotkey ClipWatch.exe-Debug.log             # Volltext
lvdump -r -s "clipboard (formats|image)" a.log       # Regex
lvdump -x level=DEBUG --sort duration a.log          # Filter + Sortierung
lvdump --detail 7 a.log                              # Detail + Callstack von Zeile 7
lvdump -f server.log client.log                      # zusammenführen + live folgen
```
