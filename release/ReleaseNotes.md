## New: Updates from GitHub

LogViewer now notices a newer release on GitHub by itself and installs it on request.

- 20 seconds after the start and then every six hours, LogViewer asks GitHub for the latest release. A newer one appears as the chip **⬆ Update** in the toolbar and in the system menu.
- **Update and restart** in the update dialog downloads the ZIP for your platform (x64 or ARM64), checks it against the SHA-256 GitHub publishes, replaces `LogViewer.exe`, `LogViewer.pdb` and `LogViewer.version.json` and starts the new version with the open logs.
- **Release page** opens the release in the browser, for the notes or a download by hand, e.g. when LogViewer runs from a folder it may not write to.
- The automatic check can be turned off in the update dialog or in the settings (*About → Check for updates automatically*).
- A folder, a pCloud share link or the URL of a `LogViewer.version.json` still work as the update source; an empty source now means GitHub.

## For developers

- New helper project **Release** in the solution: builds x64 and ARM64 in Release, packs both into ZIPs, creates the tag and the GitHub release with `release\ReleaseNotes.md` as its text.
