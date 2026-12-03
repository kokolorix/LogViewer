/**
 * @file Credentials.cpp
 * @brief Credential Manager access (CredReadW/CredWriteW).
 */

#include "Credentials.h"

#include "Util.h"

#include <wincred.h>

namespace lvw::credentials {

namespace {
/// Failures go to the debugger output only: a missing credential is normal.
void debugLog(const std::wstring& what) { OutputDebugStringW((L"LogViewer: " + what + L"\n").c_str()); }
} // namespace

std::optional<std::wstring> read(const wchar_t* target) {
    PCREDENTIALW cred = nullptr;
    if (!CredReadW(target, CRED_TYPE_GENERIC, 0, &cred)) {
        if (DWORD e = GetLastError(); e != ERROR_NOT_FOUND)
            debugLog(L"credential " + std::wstring(target) + L" could not be read, error " + std::to_wstring(e));
        return std::nullopt;
    }
    std::wstring value(reinterpret_cast<const wchar_t*>(cred->CredentialBlob),
                       cred->CredentialBlobSize / sizeof(wchar_t));
    SecureZeroMemory(cred->CredentialBlob, cred->CredentialBlobSize);
    CredFree(cred);
    return value;
}

bool write(const wchar_t* target, const std::wstring& value) {
    if (value.empty()) {
        if (CredDeleteW(target, CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND) return true;
        debugLog(L"credential " + std::wstring(target) + L" could not be deleted, error " +
                 std::to_wstring(GetLastError()));
        return false;
    }
    CREDENTIALW cred{};
    cred.Type = CRED_TYPE_GENERIC;
    cred.TargetName = const_cast<LPWSTR>(target);
    cred.CredentialBlobSize = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    cred.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<wchar_t*>(value.data()));
    // Per machine: another machine may sync from another folder or link.
    cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
    cred.UserName = const_cast<LPWSTR>(L"LogViewer");
    if (!CredWriteW(&cred, 0)) {
        debugLog(L"credential " + std::wstring(target) + L" could not be stored, error " +
                 std::to_wstring(GetLastError()));
        return false;
    }
    return true;
}

} // namespace lvw::credentials
