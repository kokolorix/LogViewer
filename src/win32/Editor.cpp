/**
 * @file Editor.cpp
 * @brief External editor, Explorer, and the editor settings dialog.
 */

#include "Editor.h"

#include "Resource.h"
#include "Theme.h"

#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <uxtheme.h>

#include <algorithm>
#include <cwctype>
#include <thread>

namespace lvw::editor {

namespace {

constexpr wchar_t kRegKey[] = L"Software\\LogViewer";
/// Registry value per target: "Editor" (as before: source locations), "LogEditor".
const wchar_t* regValue(Target t) { return t == Target::Log ? L"LogEditor" : L"Editor"; }
constexpr wchar_t kEnvVar[] = L"LOGVIEWER_EDITOR";
constexpr wchar_t kDefault[] = L"code -g \"{file}:{line}\"";

std::wstring trimmed(std::wstring s) {
    auto ws = [](wchar_t c) { return std::iswspace(c) != 0; };
    s.erase(s.begin(), std::find_if_not(s.begin(), s.end(), ws));
    s.erase(std::find_if_not(s.rbegin(), s.rend(), ws).base(), s.end());
    return s;
}

std::wstring replaceAll(std::wstring s, std::wstring_view key, const std::wstring& value) {
    for (std::size_t p = s.find(key); p != std::wstring::npos; p = s.find(key, p + value.size()))
        s.replace(p, key.size(), value);
    return s;
}

std::wstring envCommand() {
    wchar_t buf[2048];
    const DWORD n = GetEnvironmentVariableW(kEnvVar, buf, static_cast<DWORD>(std::size(buf)));
    return n && n < std::size(buf) ? trimmed(buf) : std::wstring{};
}

std::wstring quoted(const std::wstring& s) { return L"\"" + s + L"\""; }

/// Exit codes of cmd.exe when the program of the command does not exist.
bool commandNotFound(DWORD code) {
    return code == 9009            // "... is not recognized as an internal or external command"
           || code == ERROR_PATH_NOT_FOUND || code == ERROR_FILE_NOT_FOUND;
}

/// Opens @p file with the program Windows associates with it, Notepad as the last resort.
void openAssociated(const std::wstring& file) {
    auto r = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", file.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (r <= 32) ShellExecuteW(nullptr, nullptr, L"notepad.exe", quoted(file).c_str(), nullptr, SW_SHOWNORMAL);
}

/// Path of a program registered under "App Paths" (how Windows finds notepad++.exe & co.), or empty.
std::wstring appPath(const wchar_t* exe) {
    const std::wstring key = std::wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\") + exe;
    for (HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        wchar_t buf[MAX_PATH * 2];
        DWORD sz = sizeof(buf);
        if (RegGetValueW(root, key.c_str(), nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, buf, &sz) ==
            ERROR_SUCCESS) {
            std::wstring p = trimmed(buf);
            if (p.size() >= 2 && p.front() == L'"' && p.back() == L'"') p = p.substr(1, p.size() - 2);
            if (!p.empty()) return p;
        }
    }
    return {};
}

/// First existing of the App Paths entry and the candidates (with %variables%); else the first candidate as is.
std::wstring findProgram(const wchar_t* exe, std::initializer_list<const wchar_t*> candidates) {
    if (auto p = appPath(exe); !p.empty()) return p;
    for (const wchar_t* c : candidates) {
        wchar_t buf[MAX_PATH * 2];
        if (ExpandEnvironmentStringsW(c, buf, static_cast<DWORD>(std::size(buf))) &&
            GetFileAttributesW(buf) != INVALID_FILE_ATTRIBUTES)
            return buf;
    }
    return *candidates.begin();   // cmd.exe expands the %variables% when it runs
}

/// Template for a program the user picked; editors that can jump to a line get the line.
std::wstring templateFor(const std::wstring& exe) {
    std::wstring name = std::filesystem::path(exe).filename().wstring();
    for (auto& c : name) c = static_cast<wchar_t>(std::towlower(c));
    const std::wstring q = quoted(exe);
    if (name == L"notepad++.exe") return q + L" -n{line} \"{file}\"";
    if (name == L"code.exe" || name == L"code.cmd" || name == L"code - insiders.exe" || name == L"cursor.exe")
        return q + L" -g \"{file}:{line}\"";
    if (name == L"subl.exe" || name == L"sublime_text.exe") return q + L" \"{file}:{line}\"";
    // Edit.GoTo is reliable in a running instance; a fresh start may get it too early
    if (name == L"devenv.exe") return q + L" /Edit \"{file}\" /Command \"Edit.GoTo {line}\"";
    if (name == L"notepad3.exe" || name == L"notepad2.exe") return q + L" /g {line} \"{file}\"";
    if (name == L"gvim.exe" || name == L"vim.exe") return q + L" +{line} \"{file}\"";
    return q + L" \"{file}\"";
}

/// A preset of the dialog: label and how to build its template (empty template = default).
struct Preset {
    const wchar_t* label;
    std::wstring (*make)();
};

const Preset kPresets[] = {
    {L"Default (see below)", [] { return std::wstring{}; }},
    {L"Notepad", [] { return std::wstring(L"notepad.exe \"{file}\""); }},
    {L"Notepad++",
     [] {
         return templateFor(findProgram(L"notepad++.exe", {L"%ProgramFiles%\\Notepad++\\notepad++.exe",
                                                           L"%ProgramFiles(x86)%\\Notepad++\\notepad++.exe"}));
     }},
    {L"Visual Studio Code", [] { return std::wstring(kDefault); }},
    {L"Sublime Text",
     [] { return templateFor(findProgram(L"subl.exe", {L"%ProgramFiles%\\Sublime Text\\subl.exe"})); }},
    {L"Visual Studio",
     [] {
         return templateFor(findProgram(
             L"devenv.exe",
             {L"%ProgramFiles%\\Microsoft Visual Studio\\2022\\Professional\\Common7\\IDE\\devenv.exe",
              L"%ProgramFiles%\\Microsoft Visual Studio\\2022\\Enterprise\\Common7\\IDE\\devenv.exe",
              L"%ProgramFiles%\\Microsoft Visual Studio\\2022\\Community\\Common7\\IDE\\devenv.exe",
              L"%ProgramFiles%\\Microsoft Visual Studio\\18\\Professional\\Common7\\IDE\\devenv.exe",
              L"%ProgramFiles%\\Microsoft Visual Studio\\18\\Enterprise\\Common7\\IDE\\devenv.exe",
              L"%ProgramFiles%\\Microsoft Visual Studio\\18\\Community\\Common7\\IDE\\devenv.exe"}));
     }},
};

std::wstring itemText(HWND dlg, int id) {
    HWND h = GetDlgItem(dlg, id);
    std::wstring t(static_cast<std::size_t>(GetWindowTextLengthW(h)) + 1, L'\0');
    t.resize(static_cast<std::size_t>(GetWindowTextW(h, t.data(), static_cast<int>(t.size()))));
    return t;
}

/// Under the field: what runs when the field is empty.
Target targetOf(HWND dlg) { return static_cast<Target>(GetWindowLongPtrW(dlg, DWLP_USER)); }

/// What runs when the field is empty.
std::wstring defaultText(Target t) {
    if (t == Target::Log) return L"Empty: the program Windows associates with the file (no line)";
    const std::wstring env = envCommand();
    return env.empty() ? L"Empty: VS Code (" + std::wstring(kDefault) + L")" : L"Empty: LOGVIEWER_EDITOR (" + env + L")";
}

void showEffective(HWND dlg) {
    const bool empty = trimmed(itemText(dlg, IDC_EDITOR_COMMAND)).empty();
    SetDlgItemTextW(dlg, IDC_EDITOR_EFFECTIVE, empty ? defaultText(targetOf(dlg)).c_str() : L"");
}

void browse(HWND dlg) {
    wchar_t file[MAX_PATH * 2]{};
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = dlg;
    ofn.lpstrFilter = L"Programs (*.exe;*.cmd;*.bat)\0*.exe;*.cmd;*.bat\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = static_cast<DWORD>(std::size(file));
    ofn.lpstrTitle = L"Choose the editor";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_DONTADDTORECENT;
    if (!GetOpenFileNameW(&ofn)) return;
    SetDlgItemTextW(dlg, IDC_EDITOR_COMMAND, templateFor(file).c_str());
    SendDlgItemMessageW(dlg, IDC_EDITOR_PRESET, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
}

INT_PTR CALLBACK dialogProc(HWND dlg, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_INITDIALOG: {
        const auto target = static_cast<Target>(l);
        SetWindowLongPtrW(dlg, DWLP_USER, static_cast<LONG_PTR>(target));
        SetWindowTextW(dlg, target == Target::Log ? L"Editor for logs" : L"Editor for source files");
        SetDlgItemTextW(dlg, IDC_EDITOR_INTRO,
                        target == Target::Log
                            ? L"Command that opens a log file (Ctrl+E, at the row with the caret). {file} is replaced by "
                              L"the file, {line} by the line number. It runs through cmd.exe, so programs on the PATH and "
                              L"%variables% work. If the program is not found, the file opens with the program Windows "
                              L"associates with it."
                            : L"Command that opens a source location of a log entry (double-click, call stack). {file} is "
                              L"replaced by the file, {line} by the line number. It runs through cmd.exe, so programs on "
                              L"the PATH and %variables% work. If the program is not found, the file opens with the "
                              L"program Windows associates with it.");
        HWND combo = GetDlgItem(dlg, IDC_EDITOR_PRESET);
        for (const Preset& p : kPresets) SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(p.label));
        SendMessageW(combo, CB_SETCUEBANNER, 0, reinterpret_cast<LPARAM>(L"Choose to fill in the command"));
        SetDlgItemTextW(dlg, IDC_EDITOR_COMMAND, storedCommand(target).c_str());
        SendDlgItemMessageW(dlg, IDC_EDITOR_COMMAND, EM_SETCUEBANNER, TRUE,
                            reinterpret_cast<LPARAM>(L"e.g. notepad.exe \"{file}\""));
        showEffective(dlg);
        theme::applyDialog(dlg);
        // The closed drop-down list stays light with the Explorer style; the style of the
        // common file dialog paints it dark (its list gets WM_CTLCOLORLISTBOX below)
        if (theme::isDark()) SetWindowTheme(combo, L"DarkMode_CFD", nullptr);
        return TRUE;
    }
    case WM_CTLCOLORDLG:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        return reinterpret_cast<INT_PTR>(theme::ctlColor(msg, w, l));
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case IDC_EDITOR_PRESET:
            if (HIWORD(w) == CBN_SELCHANGE) {
                auto i = SendDlgItemMessageW(dlg, IDC_EDITOR_PRESET, CB_GETCURSEL, 0, 0);
                if (i >= 0 && static_cast<std::size_t>(i) < std::size(kPresets))
                    SetDlgItemTextW(dlg, IDC_EDITOR_COMMAND, kPresets[i].make().c_str());
            }
            return TRUE;
        case IDC_EDITOR_COMMAND:
            if (HIWORD(w) == EN_CHANGE) showEffective(dlg);
            return TRUE;
        case IDC_EDITOR_BROWSE: browse(dlg); return TRUE;
        case IDOK: {
            const std::wstring cmd = trimmed(itemText(dlg, IDC_EDITOR_COMMAND));
            if (!cmd.empty() && cmd.find(L"{file}") == std::wstring::npos) {
                if (MessageBoxW(dlg,
                                L"The command does not contain {file}, so the editor will not get the file.\n\n"
                                L"Store it anyway?",
                                L"LogViewer", MB_ICONQUESTION | MB_YESNO) != IDYES)
                    return TRUE;
            }
            storeCommand(targetOf(dlg), cmd);
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        case IDCANCEL: EndDialog(dlg, IDCANCEL); return TRUE;
        }
        break;
    }
    return FALSE;
}

} // namespace

std::wstring storedCommand(Target t) {
    const wchar_t* value = regValue(t);
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, value, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS ||
        bytes < sizeof(wchar_t))
        return {};
    std::wstring s(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, value, RRF_RT_REG_SZ, nullptr, s.data(), &bytes) != ERROR_SUCCESS)
        return {};
    s.resize(wcslen(s.c_str()));
    return trimmed(s);
}

void storeCommand(Target t, const std::wstring& command) {
    const wchar_t* value = regValue(t);
    HKEY key;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;
    const std::wstring c = trimmed(command);
    if (c.empty()) RegDeleteValueW(key, value);
    else
        RegSetValueExW(key, value, 0, REG_SZ, reinterpret_cast<const BYTE*>(c.c_str()),
                       static_cast<DWORD>((c.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
}

std::wstring command(Target t) {
    if (auto s = storedCommand(t); !s.empty()) return s;
    if (t == Target::Log) return {};
    if (auto e = envCommand(); !e.empty()) return e;
    return kDefault;
}

std::wstring expand(const std::wstring& tmpl, const std::wstring& file, int line) {
    return replaceAll(replaceAll(tmpl, L"{file}", file), L"{line}", std::to_wstring(std::max(1, line)));
}

void open(HWND owner, const std::filesystem::path& file, int line, Target t) {
    const std::wstring wf = file.wstring();
    if (GetFileAttributesW(wf.c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(owner, (L"File not found:\n" + wf).c_str(), L"LogViewer", MB_ICONINFORMATION);
        return;
    }
    // Through cmd.exe: PATH, .cmd wrappers (VS Code) and %variables% work.
    // cmd /c "..." strips the outer quotes and keeps the inner ones.
    wchar_t sys[MAX_PATH];
    const UINT n = GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring app = n && n < MAX_PATH ? std::wstring(sys) + L"\\cmd.exe" : std::wstring{};
    const std::wstring tmpl = command(t);
    if (tmpl.empty()) {
        openAssociated(wf);
        return;
    }
    std::wstring cmd = L"cmd.exe /c \"" + expand(tmpl, wf, line) + L"\"";
    std::thread([app, cmd, wf]() mutable {
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        bool ok = false;
        if (CreateProcessW(app.empty() ? nullptr : app.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                           nullptr, nullptr, &si, &pi)) {
            // Still running after 10 s: a GUI editor that cmd waits for; it started, so no fallback.
            // Only "program not found" counts as failure: editors such as devenv /Edit
            // return other codes although they opened the file, and a second editor
            // on top of the first one is worse than none.
            if (WaitForSingleObject(pi.hProcess, 10000) == WAIT_TIMEOUT) {
                ok = true;
            } else {
                DWORD code = 0;
                ok = !GetExitCodeProcess(pi.hProcess, &code) || !commandNotFound(code);
            }
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
        if (!ok) openAssociated(wf);
    }).detach();
}

void showInFolder(HWND owner, const std::vector<std::filesystem::path>& files) {
    // Group by folder, in the order of the files
    std::vector<std::pair<std::filesystem::path, std::vector<std::filesystem::path>>> groups;
    for (const auto& f : files) {
        auto dir = f.parent_path();
        auto it = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.first == dir; });
        if (it == groups.end()) groups.push_back({dir, {f}});
        else it->second.push_back(f);
    }
    for (const auto& [dir, list] : groups) {
        if (GetFileAttributesW(dir.c_str()) == INVALID_FILE_ATTRIBUTES) {
            MessageBoxW(owner, (L"Folder not found:\n" + dir.wstring()).c_str(), L"LogViewer", MB_ICONINFORMATION);
            continue;
        }
        bool done = false;
        if (PIDLIST_ABSOLUTE folder = ILCreateFromPathW(dir.c_str())) {
            std::vector<PIDLIST_ABSOLUTE> items;
            for (const auto& f : list)
                if (GetFileAttributesW(f.c_str()) != INVALID_FILE_ATTRIBUTES)
                    if (PIDLIST_ABSOLUTE p = ILCreateFromPathW(f.c_str())) items.push_back(p);
            // Needs COM on this thread (main.cpp: OleInitialize)
            std::vector<LPCITEMIDLIST> children(items.begin(), items.end());
            done = SUCCEEDED(SHOpenFolderAndSelectItems(folder, static_cast<UINT>(children.size()),
                                                        children.empty() ? nullptr : children.data(), 0));
            for (auto p : items) ILFree(p);
            ILFree(folder);
        }
        if (!done) {
            // Fallback: explorer /select, (one file) or just the folder
            std::wstring args = GetFileAttributesW(list.front().c_str()) != INVALID_FILE_ATTRIBUTES
                                    ? L"/select," + quoted(list.front().wstring())
                                    : quoted(dir.wstring());
            ShellExecuteW(owner, nullptr, L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        }
    }
}

bool showDialog(HWND parent, Target t) {
    return DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_EDITOR), parent, dialogProc,
                           static_cast<LPARAM>(t)) == IDOK;
}

} // namespace lvw::editor
