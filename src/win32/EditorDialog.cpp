/**
 * @file EditorDialog.cpp
 * @brief Dialog for the editor command line.
 */

#include "EditorDialog.h"

#include "Resource.h"
#include "Theme.h"
#include "core/EditorCommand.h"

#include <commdlg.h>

#include <string>

namespace lvw {

namespace {

constexpr wchar_t kRegKey[] = L"Software\\LogViewer";
constexpr wchar_t kRegValue[] = L"EditorCommand";

/// Example path used for the preview line.
constexpr char kExampleFile[] = R"(D:\Projects\App\src\AppController.cpp)";
constexpr int kExampleLine = 193;

/// @brief The value stored in the registry, or empty.
std::wstring storedCommand() {
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, kRegValue, RRF_RT_REG_SZ, nullptr, nullptr, &bytes) != ERROR_SUCCESS)
        return {};
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, kRegValue, RRF_RT_REG_SZ, nullptr, value.data(), &bytes) !=
        ERROR_SUCCESS)
        return {};
    value.resize(wcslen(value.c_str()));
    return value;
}

/// @brief Stores @p command; an empty one removes the value (back to LOGVIEWER_EDITOR or the default).
bool storeCommand(const std::wstring& command) {
    if (command.empty()) {
        const LSTATUS s = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRegKey, kRegValue);
        return s == ERROR_SUCCESS || s == ERROR_FILE_NOT_FOUND;
    }
    return RegSetKeyValueW(HKEY_CURRENT_USER, kRegKey, kRegValue, REG_SZ, command.c_str(),
                           static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

std::wstring itemText(HWND dlg, int id) {
    HWND h = GetDlgItem(dlg, id);
    std::wstring text(static_cast<std::size_t>(GetWindowTextLengthW(h)) + 1, L'\0');
    text.resize(static_cast<std::size_t>(GetWindowTextW(h, text.data(), static_cast<int>(text.size()))));
    return text;
}

/// @brief Selects the preset matching the edit field, or "Custom" (the last entry).
void syncPreset(HWND dlg) {
    const std::string command = narrow(itemText(dlg, IDC_EDITOR_COMMAND));
    const auto presets = lv::editorPresets();
    int index = static_cast<int>(presets.size());   // Custom
    for (std::size_t i = 0; i < presets.size(); ++i)
        if (command == presets[i].command) index = static_cast<int>(i);
    SendDlgItemMessageW(dlg, IDC_EDITOR_PRESET, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
    const char* note = index < static_cast<int>(presets.size()) ? presets[static_cast<std::size_t>(index)].note : "";
    SetDlgItemTextW(dlg, IDC_EDITOR_NOTE, widen(note).c_str());
}

/// @brief Shows what the current text expands to for an example file.
void updatePreview(HWND dlg) {
    const std::string command = narrow(itemText(dlg, IDC_EDITOR_COMMAND));
    const std::string expanded =
        command.empty() ? std::string() : lv::expandEditorCommand(command, kExampleFile, kExampleLine);
    SetDlgItemTextW(dlg, IDC_EDITOR_PREVIEW, widen(expanded).c_str());
}

/**
 * @brief Lets the user pick the editor's EXE and puts it at the front of the command.
 *
 * The program part of the current command (the first token, quoted or not,
 * after an optional @c start "") is replaced; the arguments stay.
 */
void browseProgram(HWND dlg) {
    wchar_t file[MAX_PATH] = {};
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = dlg;
    ofn.lpstrFilter = L"Programs (*.exe;*.cmd;*.bat)\0*.exe;*.cmd;*.bat\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrTitle = L"Choose the editor";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;

    std::wstring command = itemText(dlg, IDC_EDITOR_COMMAND);
    std::wstring rest;
    std::size_t pos = command.find_first_not_of(L' ');
    if (pos != std::wstring::npos && command.compare(pos, 9, L"start \"\" ") == 0) pos += 9;
    if (pos != std::wstring::npos && pos < command.size()) {
        std::size_t end;
        if (command[pos] == L'"') {
            end = command.find(L'"', pos + 1);
            end = end == std::wstring::npos ? command.size() : end + 1;
        } else {
            end = command.find(L' ', pos);
            if (end == std::wstring::npos) end = command.size();
        }
        rest = command.substr(end);
    }
    if (rest.find(L"{file}") == std::wstring::npos) rest = L" \"{file}\"";
    command = L"\"" + std::wstring(file) + L"\"" + rest;
    SetDlgItemTextW(dlg, IDC_EDITOR_COMMAND, command.c_str());   // EN_CHANGE syncs preset and preview
}

INT_PTR CALLBACK dialogProc(HWND dlg, UINT msg, WPARAM w, LPARAM l) {
    switch (msg) {
    case WM_INITDIALOG: {
        for (const auto& p : lv::editorPresets())
            SendDlgItemMessageW(dlg, IDC_EDITOR_PRESET, CB_ADDSTRING, 0,
                                reinterpret_cast<LPARAM>(widen(p.name).c_str()));
        SendDlgItemMessageW(dlg, IDC_EDITOR_PRESET, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Custom"));
        SendDlgItemMessageW(dlg, IDC_EDITOR_COMMAND, EM_SETCUEBANNER, TRUE,
                            reinterpret_cast<LPARAM>(widen(lv::kDefaultEditorCommand).c_str()));
        SetDlgItemTextW(dlg, IDC_EDITOR_COMMAND, editorCommand().c_str());
        syncPreset(dlg);
        updatePreview(dlg);
        theme::applyDialog(dlg);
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
                const auto index = static_cast<std::size_t>(SendDlgItemMessageW(dlg, IDC_EDITOR_PRESET, CB_GETCURSEL, 0, 0));
                const auto presets = lv::editorPresets();
                if (index < presets.size()) SetDlgItemTextW(dlg, IDC_EDITOR_COMMAND, widen(presets[index].command).c_str());
                else SetFocus(GetDlgItem(dlg, IDC_EDITOR_COMMAND));   // Custom: edit the text
            }
            return TRUE;
        case IDC_EDITOR_COMMAND:
            if (HIWORD(w) == EN_CHANGE) {
                syncPreset(dlg);
                updatePreview(dlg);
            }
            return TRUE;
        case IDC_EDITOR_BROWSE: browseProgram(dlg); return TRUE;
        case IDOK: {
            std::wstring command = itemText(dlg, IDC_EDITOR_COMMAND);
            const std::size_t first = command.find_first_not_of(L" \t");
            command = first == std::wstring::npos ? std::wstring() : command.substr(first, command.find_last_not_of(L" \t") - first + 1);
            if (!command.empty() && command.find(L"{file}") == std::wstring::npos &&
                command.find(L"{folder}") == std::wstring::npos &&
                MessageBoxW(dlg, L"The command contains neither {file} nor {folder}, so the editor will not know which file to open.\n\nSave it anyway?",
                            L"LogViewer", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
                return TRUE;
            if (!storeCommand(command)) {
                MessageBoxW(dlg, L"The editor command could not be stored in the registry.", L"LogViewer",
                            MB_OK | MB_ICONWARNING);
                return TRUE;
            }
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

std::wstring editorCommand() {
    if (std::wstring stored = storedCommand(); !stored.empty()) return stored;
    wchar_t env[1024];
    const DWORD n = GetEnvironmentVariableW(L"LOGVIEWER_EDITOR", env, static_cast<DWORD>(std::size(env)));
    if (n > 0 && n < std::size(env)) return env;
    return widen(lv::kDefaultEditorCommand);
}

bool showEditorDialog(HWND parent) {
    return DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_EDITOR), parent, dialogProc, 0) == IDOK;
}

} // namespace lvw
